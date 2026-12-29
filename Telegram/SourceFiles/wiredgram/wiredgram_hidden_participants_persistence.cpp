/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_hidden_participants_persistence.h"

#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

namespace WiredGram {
namespace {

constexpr auto kPayloadMagic = std::array<char, 4>{ 'W', 'G', 'H', '1' };
constexpr auto kPayloadVersion = uint8(1);
constexpr auto kMaxProfileFieldBytes = int32(4096);

void WriteUtf8String(QDataStream &stream, const QString &value) {
	const auto utf8 = value.toUtf8();
	const auto size = int32(std::min<qsizetype>(
		utf8.size(),
		std::numeric_limits<int32>::max()));
	stream << size;
	if (size > 0) {
		stream.writeRawData(utf8.constData(), size);
	}
}

[[nodiscard]] bool ReadUtf8String(
		QDataStream &stream,
		int32 maxBytes,
		QString &out) {
	auto size = int32(0);
	stream >> size;
	if (stream.status() != QDataStream::Ok || size < 0 || size > maxBytes) {
		return false;
	}
	if (size == 0) {
		out.clear();
		return true;
	}
	auto raw = QByteArray(size, Qt::Uninitialized);
	const auto read = stream.readRawData(raw.data(), size);
	if (read != size || stream.status() != QDataStream::Ok) {
		return false;
	}
	out = QString::fromUtf8(raw);
	return true;
}

[[nodiscard]] HiddenParticipantSource ParseSource(uint8 raw) {
	switch (static_cast<HiddenParticipantSource>(raw)) {
	case HiddenParticipantSource::MessageAuthor:
	case HiddenParticipantSource::HistorySweep:
	case HiddenParticipantSource::ServiceAction:
	case HiddenParticipantSource::ReplyHeader:
	case HiddenParticipantSource::SelfMembership:
	case HiddenParticipantSource::RecentReaction:
		return static_cast<HiddenParticipantSource>(raw);
	}
	return HiddenParticipantSource::MessageAuthor;
}

} // namespace

QByteArray SerializeHiddenParticipantPayload(
		const HiddenParticipantEntry &entry) {
	auto out = QByteArray();
	auto stream = QDataStream(&out, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::LittleEndian);

	stream.writeRawData(kPayloadMagic.data(), int(kPayloadMagic.size()));
	stream << kPayloadVersion;
	stream << quint64(entry.profile.accessHash);
	stream << uint8(entry.lastSource);
	WriteUtf8String(stream, entry.profile.firstName);
	WriteUtf8String(stream, entry.profile.lastName);
	WriteUtf8String(stream, entry.profile.username);
	return out;
}

auto DeserializeHiddenParticipantPayload(
		uint64 channelId,
		uint64 userId,
		int64 lastSeenAt,
		const QByteArray &payload)
-> std::optional<HiddenParticipantEntry> {
	if (channelId == 0
		|| userId == 0
		|| payload.size() < qsizetype(kPayloadMagic.size()) + 1) {
		return std::nullopt;
	}
	auto stream = QDataStream(payload);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::LittleEndian);

	auto magic = std::array<char, 4>{};
	if (stream.readRawData(magic.data(), int(magic.size()))
			!= int(magic.size())
		|| std::memcmp(magic.data(), kPayloadMagic.data(), magic.size()) != 0) {
		return std::nullopt;
	}

	auto version = uint8(0);
	auto accessHash = quint64(0);
	auto rawSource = uint8(0);
	stream >> version >> accessHash >> rawSource;
	if (stream.status() != QDataStream::Ok || version != kPayloadVersion) {
		return std::nullopt;
	}

	auto profile = HiddenParticipantProfile();
	profile.accessHash = uint64(accessHash);
	if (!ReadUtf8String(stream, kMaxProfileFieldBytes, profile.firstName)
		|| !ReadUtf8String(stream, kMaxProfileFieldBytes, profile.lastName)
		|| !ReadUtf8String(stream, kMaxProfileFieldBytes, profile.username)) {
		return std::nullopt;
	}
	if (!stream.atEnd()) {
		return std::nullopt;
	}

	return HiddenParticipantEntry{
		.channelId = channelId,
		.userId = userId,
		.lastSeenAt = lastSeenAt,
		.lastSource = ParseSource(rawSource),
		.profile = std::move(profile),
	};
}

SqlHiddenParticipantsPersistence::SqlHiddenParticipantsPersistence(
	LocalDatabase *database,
	int maxEntriesPerChannel)
: _database(database)
, _maxEntriesPerChannel(std::max(1, maxEntriesPerChannel)) {
}

void SqlHiddenParticipantsPersistence::onUpsert(
		const HiddenParticipantEntry &entry) {
	if (!_database
		|| !_database->isOpen()
		|| entry.channelId == 0
		|| entry.userId == 0) {
		return;
	}
	const auto record = HiddenParticipantRecord{
		.channelId = entry.channelId,
		.userId = entry.userId,
		.lastSeenAt = entry.lastSeenAt,
		.payload = SerializeHiddenParticipantPayload(entry),
	};
	if (!_database->upsertHiddenParticipant(record)) {
		return;
	}
	if (!_database->evictHiddenParticipantsToLimit(
			entry.channelId,
			_maxEntriesPerChannel)) {
		return;
	}
}

void SqlHiddenParticipantsPersistence::onRemove(
		uint64 channelId,
		uint64 userId) {
	if (!_database || !_database->isOpen() || channelId == 0 || userId == 0) {
		return;
	}
	if (!_database->deleteHiddenParticipant(channelId, userId)) {
		return;
	}
}

void SqlHiddenParticipantsPersistence::onPurgeChannel(uint64 channelId) {
	if (!_database || !_database->isOpen() || channelId == 0) {
		return;
	}
	if (!_database->deleteHiddenParticipantsForChannel(channelId)) {
		return;
	}
}

void SqlHiddenParticipantsPersistence::onClearAll() {
	if (!_database || !_database->isOpen()) {
		return;
	}
	if (!_database->deleteAllHiddenParticipants()) {
		return;
	}
}

std::vector<uint64> SqlHiddenParticipantsPersistence::loadChannelIds() const {
	if (!_database || !_database->isOpen()) {
		return {};
	}
	auto result = _database->listHiddenParticipantChannelIds();
	return result ? std::move(result.value) : std::vector<uint64>();
}

auto SqlHiddenParticipantsPersistence::loadChannel(uint64 channelId) const
-> std::vector<HiddenParticipantEntry> {
	if (!_database || !_database->isOpen() || channelId == 0) {
		return {};
	}
	const auto rows = _database->listHiddenParticipants({
		.channelId = channelId,
		.limit = _maxEntriesPerChannel,
		.offset = 0,
	});
	if (!rows) {
		return {};
	}
	auto result = std::vector<HiddenParticipantEntry>();
	result.reserve(rows.value.size());
	for (const auto &row : rows.value) {
		if (auto entry = DeserializeHiddenParticipantPayload(
				row.channelId,
				row.userId,
				row.lastSeenAt,
				row.payload)) {
			result.push_back(std::move(*entry));
		}
	}
	return result;
}

int64 SqlHiddenParticipantsPersistence::persistedCount(
		std::optional<uint64> channelId) const {
	if (!_database || !_database->isOpen()) {
		return 0;
	}
	const auto count = _database->countHiddenParticipants(channelId);
	return count ? count.value : 0;
}

int SqlHiddenParticipantsPersistence::maxEntriesPerChannel() const {
	return _maxEntriesPerChannel;
}

auto HydrateHiddenParticipantEntry(
		HiddenParticipantEntry &entry,
		HiddenParticipantUserHydrator &hydrator)
-> HiddenParticipantHydrationDecision {
	if (entry.userId == 0) {
		return HiddenParticipantHydrationDecision::SkippedMissingAccessHash;
	}
	const auto live = hydrator.inspectUser(entry.userId);
	if (live.state != HiddenParticipantUserLoadState::NotLoaded) {
		entry.profile = live.profile;
		return HiddenParticipantHydrationDecision::ReusedLiveUser;
	}
	if (!IsValidHiddenParticipantAccessHash(entry.profile.accessHash)) {
		return HiddenParticipantHydrationDecision::SkippedMissingAccessHash;
	}
	hydrator.hydrateMinimalUser(entry.userId, entry.profile);
	return HiddenParticipantHydrationDecision::HydratedMinimalUser;
}

HiddenParticipantsHydrationStats HydrateHiddenParticipantsChannel(
		uint64 channelId,
		const SqlHiddenParticipantsPersistence &persistence,
		HiddenParticipantsStore &store,
		HiddenParticipantUserHydrator &hydrator) {
	auto stats = HiddenParticipantsHydrationStats();
	if (channelId == 0 || store.isChannelHydrated(channelId)) {
		return stats;
	}
	auto persisted = persistence.loadChannel(channelId);
	auto hydrated = std::vector<HiddenParticipantEntry>();
	hydrated.reserve(persisted.size());
	for (auto &entry : persisted) {
		switch (HydrateHiddenParticipantEntry(entry, hydrator)) {
		case HiddenParticipantHydrationDecision::ReusedLiveUser:
			++stats.reusedLiveUsers;
			hydrated.push_back(std::move(entry));
			break;
		case HiddenParticipantHydrationDecision::HydratedMinimalUser:
			++stats.hydratedMinimalUsers;
			hydrated.push_back(std::move(entry));
			break;
		case HiddenParticipantHydrationDecision::SkippedMissingAccessHash:
			++stats.skippedMissingAccessHash;
			break;
		}
	}
	store.hydrateChannel(channelId, std::move(hydrated));
	stats.channelsHydrated = 1;
	return stats;
}

HiddenParticipantsHydrationStats HydrateAllHiddenParticipants(
		const SqlHiddenParticipantsPersistence &persistence,
		HiddenParticipantsStore &store,
		HiddenParticipantUserHydrator &hydrator) {
	auto total = HiddenParticipantsHydrationStats();
	for (const auto channelId : persistence.loadChannelIds()) {
		const auto part = HydrateHiddenParticipantsChannel(
			channelId,
			persistence,
			store,
			hydrator);
		total.channelsHydrated += part.channelsHydrated;
		total.reusedLiveUsers += part.reusedLiveUsers;
		total.hydratedMinimalUsers += part.hydratedMinimalUsers;
		total.skippedMissingAccessHash += part.skippedMissingAccessHash;
	}
	return total;
}

} // namespace WiredGram
