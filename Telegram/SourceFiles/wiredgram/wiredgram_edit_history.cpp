/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_edit_history.h"

#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace WiredGram {
namespace {

constexpr auto kPayloadMagic = std::array<char, 4>{ 'W', 'G', 'E', '1' };
constexpr auto kPayloadVersion = uint8(1);
constexpr auto kMaxPayloadStringBytes = int32(4 * 1024 * 1024);
constexpr auto kMaxPayloadEntities = int32(16384);
constexpr auto kRetentionCacheRefreshIntervalSec = int64(60);

[[nodiscard]] bool ReadBoundedBytes(
		QDataStream &stream,
		int32 maxSize,
		QByteArray &out) {
	auto size = int32(0);
	stream >> size;
	if (stream.status() != QDataStream::Ok || size < 0 || size > maxSize) {
		return false;
	}
	if (size == 0) {
		out.clear();
		return true;
	}
	out.resize(size);
	const auto read = stream.readRawData(out.data(), size);
	return (read == size) && (stream.status() == QDataStream::Ok);
}

void WriteBytes(QDataStream &stream, const QByteArray &bytes) {
	const auto size = int32(std::min<qsizetype>(
		bytes.size(),
		std::numeric_limits<int32>::max()));
	stream << size;
	if (size > 0) {
		stream.writeRawData(bytes.constData(), size);
	}
}

[[nodiscard]] bool ReadUtf8String(
		QDataStream &stream,
		int32 maxSize,
		QString &out) {
	auto raw = QByteArray();
	if (!ReadBoundedBytes(stream, maxSize, raw)) {
		return false;
	}
	out = QString::fromUtf8(raw);
	return true;
}

void WriteUtf8String(QDataStream &stream, const QString &value) {
	WriteBytes(stream, value.toUtf8());
}

} // namespace

QString EditHistoryArchive::DefaultEditedMark() {
	return u"edited"_q;
}

QString EditHistoryArchive::SaveEditHistoryKey() {
	return u"saveEditHistory"_q;
}

QString EditHistoryArchive::EditedMarkStyleKey() {
	return u"editedMarkStyle"_q;
}

QString EditHistoryArchive::EditedMarkKey() {
	return u"editedMark"_q;
}

QString EditHistoryArchive::SerializeEditedMarkStyle(EditedMarkStyle style) {
	return (style == EditedMarkStyle::Icon) ? u"icon"_q : u"text"_q;
}

EditedMarkStyle EditHistoryArchive::ParseEditedMarkStyle(QStringView value) {
	return (value.compare(u"icon"_q, Qt::CaseInsensitive) == 0)
		? EditedMarkStyle::Icon
		: EditedMarkStyle::Text;
}

int64 EditHistoryArchive::RetentionCutoff(
		int64 nowSeconds,
		int retentionDays) {
	if (retentionDays <= 0 || nowSeconds <= 0) {
		return 0;
	}
	const auto span = int64(retentionDays) * kSecondsPerDay;
	return (nowSeconds > span) ? (nowSeconds - span) : 0;
}

QByteArray EditHistoryArchive::SerializeRevisionPayload(
		const SavedEditRevision &revision) {
	auto out = QByteArray();
	auto stream = QDataStream(&out, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::LittleEndian);

	stream.writeRawData(kPayloadMagic.data(), int(kPayloadMagic.size()));
	stream << kPayloadVersion;
	stream << uint64(revision.meta.fromId);
	stream << uint8(revision.meta.outgoing ? 1 : 0);

	WriteUtf8String(stream, revision.meta.authorName);
	WriteUtf8String(stream, revision.formattedText.text);

	const auto entityCount = int32(std::min<size_t>(
		revision.formattedText.entities.size(),
		size_t(kMaxPayloadEntities)));
	stream << entityCount;
	for (auto i = int32(0); i < entityCount; ++i) {
		const auto &entity = revision.formattedText.entities[size_t(i)];
		stream << int32(entity.type);
		stream << int32(entity.offset);
		stream << int32(entity.length);
		WriteUtf8String(stream, entity.data);
	}
	return out;
}

auto EditHistoryArchive::DeserializeRevisionPayload(
		QByteArrayView bytes,
		int64 id,
		uint64 peerId,
		int64 topicId,
		int64 msgId,
		int64 editDate,
		int64 capturedAt)
-> std::optional<SavedEditRevision> {
	if (bytes.size() < qsizetype(kPayloadMagic.size()) + 1) {
		return std::nullopt;
	}
	if (std::memcmp(bytes.data(), kPayloadMagic.data(), kPayloadMagic.size())
		!= 0) {
		return std::nullopt;
	}
	const auto raw = QByteArray::fromRawData(bytes.data(), bytes.size());
	auto stream = QDataStream(raw);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::LittleEndian);
	stream.skipRawData(int(kPayloadMagic.size()));

	auto version = uint8(0);
	stream >> version;
	if (stream.status() != QDataStream::Ok || version != kPayloadVersion) {
		return std::nullopt;
	}

	auto result = SavedEditRevision();
	result.id = id;
	result.meta.peerId = peerId;
	result.meta.topicId = topicId;
	result.meta.msgId = msgId;
	result.editDate = editDate;
	result.capturedAt = capturedAt;

	auto outgoing = uint8(0);
	stream >> result.meta.fromId;
	stream >> outgoing;
	if (stream.status() != QDataStream::Ok) {
		return std::nullopt;
	}
	result.meta.outgoing = (outgoing != 0);

	if (!ReadUtf8String(stream, kMaxPayloadStringBytes, result.meta.authorName)
		|| !ReadUtf8String(
			stream,
			kMaxPayloadStringBytes,
			result.formattedText.text)) {
		return std::nullopt;
	}

	auto entityCount = int32(0);
	stream >> entityCount;
	if (stream.status() != QDataStream::Ok
		|| entityCount < 0
		|| entityCount > kMaxPayloadEntities) {
		return std::nullopt;
	}
	result.formattedText.entities.reserve(size_t(entityCount));
	for (auto i = int32(0); i < entityCount; ++i) {
		auto entity = ArchiveTextEntity();
		stream >> entity.type >> entity.offset >> entity.length;
		if (stream.status() != QDataStream::Ok
			|| !ReadUtf8String(stream, kMaxPayloadStringBytes, entity.data)) {
			return std::nullopt;
		}
		result.formattedText.entities.push_back(std::move(entity));
	}
	return result;
}

auto EditHistoryArchive::FilterRevisionsByQuery(
		const std::vector<SavedEditRevision> &revisions,
		const QString &query)
-> std::vector<SavedEditRevision> {
	const auto needle = query.trimmed();
	if (needle.isEmpty()) {
		return revisions;
	}
	auto result = std::vector<SavedEditRevision>();
	result.reserve(revisions.size());
	for (const auto &revision : revisions) {
		if (revision.formattedText.text.contains(needle, Qt::CaseInsensitive)
			|| revision.meta.authorName.contains(needle, Qt::CaseInsensitive)) {
			result.push_back(revision);
		}
	}
	return result;
}

EditHistoryArchive::EditHistoryArchive(
	Settings &settings,
	Settings::AccountId accountId,
	LocalDatabase *database)
: _settings(settings)
, _accountId(accountId)
, _database(database)
, _settingsState(computeSettings()) {
	_settings.changes() | rpl::on_next([=] {
		refreshFromSettings();
	}, _lifetime);
}

Settings::AccountId EditHistoryArchive::accountId() const {
	return _accountId;
}

void EditHistoryArchive::setDatabase(LocalDatabase *database) {
	if (_database == database) {
		return;
	}
	_database = database;
	invalidatePeerCache();
}

LocalDatabase *EditHistoryArchive::database() const {
	return _database;
}

void EditHistoryArchive::reloadFromDatabase() {
	invalidatePeerCache();
}

void EditHistoryArchive::clearLocalState() {
	invalidatePeerCache();
}

EditHistorySettings EditHistoryArchive::settings() const {
	return _settingsState.current();
}

rpl::producer<EditHistorySettings> EditHistoryArchive::settingsValue() const {
	return _settingsState.value();
}

bool EditHistoryArchive::saveEditHistory() const {
	return _settingsState.current().saveEditHistory;
}

rpl::producer<bool> EditHistoryArchive::saveEditHistoryValue() const {
	return _settingsState.value() | rpl::map([](const EditHistorySettings &s) {
		return s.saveEditHistory;
	}) | rpl::distinct_until_changed();
}

bool EditHistoryArchive::setSaveEditHistory(bool enabled) {
	const auto changed = _settings.setBool(
		Settings::Section::Archive,
		SaveEditHistoryKey(),
		enabled);
	refreshFromSettings();
	return changed;
}

bool EditHistoryArchive::includeChannels() const {
	return _settingsState.current().includeChannels;
}

rpl::producer<bool> EditHistoryArchive::includeChannelsValue() const {
	return _settingsState.value() | rpl::map([](const EditHistorySettings &s) {
		return s.includeChannels;
	}) | rpl::distinct_until_changed();
}

bool EditHistoryArchive::setIncludeChannels(bool enabled) {
	const auto changed = _settings.setBool(
		Settings::Section::Archive,
		DeletedMessageArchive::IncludeChannelsKey(),
		enabled);
	refreshFromSettings();
	return changed;
}

EditedMarkStyle EditHistoryArchive::editedMarkStyle() const {
	return _settingsState.current().editedMarkStyle;
}

rpl::producer<EditedMarkStyle> EditHistoryArchive::editedMarkStyleValue() const {
	return _settingsState.value() | rpl::map([](const EditHistorySettings &s) {
		return s.editedMarkStyle;
	}) | rpl::distinct_until_changed();
}

bool EditHistoryArchive::setEditedMarkStyle(EditedMarkStyle style) {
	const auto changed = _settings.setString(
		Settings::Section::Archive,
		EditedMarkStyleKey(),
		SerializeEditedMarkStyle(style));
	refreshFromSettings();
	return changed;
}

QString EditHistoryArchive::editedMark() const {
	return _settingsState.current().editedMark;
}

rpl::producer<QString> EditHistoryArchive::editedMarkValue() const {
	return _settingsState.value() | rpl::map([](const EditHistorySettings &s) {
		return s.editedMark;
	}) | rpl::distinct_until_changed();
}

bool EditHistoryArchive::setEditedMark(const QString &mark) {
	const auto changed = _settings.setString(
		Settings::Section::Archive,
		EditedMarkKey(),
		mark);
	refreshFromSettings();
	return changed;
}

int EditHistoryArchive::retentionDays() const {
	return _settingsState.current().retentionDays;
}

rpl::producer<int> EditHistoryArchive::retentionDaysValue() const {
	return _settingsState.value() | rpl::map([](const EditHistorySettings &s) {
		return s.retentionDays;
	}) | rpl::distinct_until_changed();
}

bool EditHistoryArchive::setRetentionDays(int days) {
	const auto clamped = std::max(0, days);
	const auto changed = _settings.setInt(
		Settings::Section::Archive,
		DeletedMessageArchive::RetentionDaysKey(),
		clamped);
	refreshFromSettings();
	return changed;
}

rpl::producer<> EditHistoryArchive::markConfigChanges() const {
	return _markConfigChanges.events();
}

auto EditHistoryArchive::revisionsChanged() const
-> rpl::producer<std::pair<uint64, int64>> {
	return _revisionsChanged.events();
}

bool EditHistoryArchive::shouldCapturePeer(ArchivePeerKind kind) const {
	return shouldCapturePeer(kind == ArchivePeerKind::BroadcastChannel);
}

bool EditHistoryArchive::shouldCapturePeer(bool isBroadcastChannel) const {
	const auto current = _settingsState.current();
	if (!current.saveEditHistory) {
		return false;
	}
	if (isBroadcastChannel && !current.includeChannels) {
		return false;
	}
	return true;
}

EditCaptureResult EditHistoryArchive::captureEdit(
		const EditCaptureInput &input) {
	const auto current = _settingsState.current();
	if (!current.saveEditHistory) {
		return { .outcome = EditCaptureOutcome::Disabled };
	}
	if (input.isBroadcastChannel && !current.includeChannels) {
		return { .outcome = EditCaptureOutcome::ExcludedChannel };
	}
	if (input.isServiceMessage
		|| input.isLocalPlaceholder
		|| input.isTtlCoveredMedia
		|| !input.meta.peerId
		|| input.meta.msgId <= 0) {
		return { .outcome = EditCaptureOutcome::ExcludedPrivacy };
	}
	if (input.isEditHide) {
		return { .outcome = EditCaptureOutcome::IgnoredSilentEdit };
	}
	if (input.previousText.text.trimmed().isEmpty()) {
		return { .outcome = EditCaptureOutcome::IgnoredEmptyText };
	}
	if (input.previousText == input.nextText) {
		return { .outcome = EditCaptureOutcome::IgnoredUnchanged };
	}
	if (!_database || !_database->isOpen()) {
		return {
			.outcome = EditCaptureOutcome::DatabaseError,
			.status = { DbError::NotOpen, u"Archive database is not open"_q },
		};
	}

	const auto cutoff = RetentionCutoff(
		input.capturedAt,
		current.retentionDays);
	if (const auto latest = _database->listEditRevisions(
			input.meta.peerId,
			input.meta.msgId,
			1,
			0)) {
		if (!latest.value.empty()) {
			const auto &row = latest.value.front();
			if (cutoff <= 0 || row.capturedAt >= cutoff) {
				if (const auto parsed = DeserializeRevisionPayload(
						row.payload,
						row.id,
						row.peerId,
						row.topicId,
						row.msgId,
						row.editDate,
						row.capturedAt)) {
					if (parsed->formattedText == input.previousText) {
						return {
							.outcome = EditCaptureOutcome::IgnoredDuplicate,
						};
					}
				}
			}
		}
	}

	auto revision = SavedEditRevision{
		.meta = input.meta,
		.editDate = input.previousEditDate,
		.capturedAt = input.capturedAt,
		.formattedText = input.previousText,
	};
	const auto inserted = _database->appendEditRevision(EditRevisionRecord{
		.peerId = revision.meta.peerId,
		.topicId = revision.meta.topicId,
		.msgId = revision.meta.msgId,
		.editDate = revision.editDate,
		.capturedAt = revision.capturedAt,
		.payload = SerializeRevisionPayload(revision),
	});
	if (!inserted) {
		return {
			.outcome = EditCaptureOutcome::DatabaseError,
			.status = inserted.status,
		};
	}

	if (const auto it = _peerIndexCache.find(revision.meta.peerId)
		; it != _peerIndexCache.end()) {
		it->second.msgIds.insert(revision.meta.msgId);
	}
	_revisionsChanged.fire({ revision.meta.peerId, revision.meta.msgId });
	return {
		.outcome = EditCaptureOutcome::Saved,
		.revisionId = inserted.value,
	};
}

bool EditHistoryArchive::hasRevisions(
		uint64 peerId,
		int64 msgId,
		int64 nowSeconds) const {
	if (!peerId || msgId <= 0 || !_database || !_database->isOpen()) {
		return false;
	}
	ensurePeerCacheLoaded(peerId, nowSeconds);
	const auto it = _peerIndexCache.find(peerId);
	return (it != _peerIndexCache.end())
		&& it->second.msgIds.contains(msgId);
}

auto EditHistoryArchive::listRevisions(
		uint64 peerId,
		int64 msgId,
		int64 nowSeconds,
		int limit) const
-> DbResult<std::vector<SavedEditRevision>> {
	if (!peerId || msgId <= 0) {
		return { { DbError::InvalidArgument, u"Invalid peerId or msgId"_q }, {} };
	}
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, {} };
	}
	const auto rows = _database->listEditRevisions(peerId, msgId, limit, 0);
	if (!rows) {
		return { rows.status, {} };
	}
	const auto cutoff = RetentionCutoff(
		nowSeconds,
		_settingsState.current().retentionDays);
	auto result = std::vector<SavedEditRevision>();
	result.reserve(rows.value.size());
	for (const auto &row : rows.value) {
		if (cutoff > 0 && row.capturedAt < cutoff) {
			continue;
		}
		if (auto parsed = DeserializeRevisionPayload(
				row.payload,
				row.id,
				row.peerId,
				row.topicId,
				row.msgId,
				row.editDate,
				row.capturedAt)) {
			result.push_back(std::move(*parsed));
		}
	}
	std::sort(
		result.begin(),
		result.end(),
		[](const SavedEditRevision &a, const SavedEditRevision &b) {
			if (a.editDate != b.editDate) {
				return a.editDate < b.editDate;
			}
			if (a.capturedAt != b.capturedAt) {
				return a.capturedAt < b.capturedAt;
			}
			return a.id < b.id;
		});
	return { {}, std::move(result) };
}

DbResult<int> EditHistoryArchive::pruneExpired(int64 nowSeconds) {
	const auto days = _settingsState.current().retentionDays;
	if (days <= 0 || nowSeconds <= 0) {
		return { {}, 0 };
	}
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	const auto cutoff = RetentionCutoff(nowSeconds, days);
	const auto evicted = _database->evictEditRevisionsOlderThan(cutoff);
	if (evicted && evicted.value > 0) {
		invalidatePeerCache();
		_revisionsChanged.fire({ 0, 0 });
	}
	return evicted;
}

DbStatus EditHistoryArchive::deleteRevisionsForMessage(
		uint64 peerId,
		int64 msgId) {
	if (!peerId || msgId <= 0) {
		return { DbError::InvalidArgument, u"Invalid peerId or msgId"_q };
	}
	if (const auto it = _peerIndexCache.find(peerId)
		; it != _peerIndexCache.end()) {
		it->second.msgIds.erase(msgId);
	}
	if (!_database || !_database->isOpen()) {
		return {};
	}
	const auto status = _database->deleteEditRevisionsForMessage(peerId, msgId);
	if (status) {
		_revisionsChanged.fire({ peerId, msgId });
	}
	return status;
}

DbStatus EditHistoryArchive::deleteRevisionsForPeer(uint64 peerId) {
	if (!peerId) {
		return { DbError::InvalidArgument, u"Invalid peerId"_q };
	}
	_peerIndexCache.erase(peerId);
	if (!_database || !_database->isOpen()) {
		return {};
	}
	const auto status = _database->deleteEditRevisionsForPeer(peerId);
	if (status) {
		_revisionsChanged.fire({ peerId, 0 });
	}
	return status;
}

DbStatus EditHistoryArchive::deleteAllRevisions() {
	invalidatePeerCache();
	if (!_database || !_database->isOpen()) {
		return {};
	}
	const auto status = _database->deleteAllEditRevisions();
	if (status) {
		_revisionsChanged.fire({ 0, 0 });
	}
	return status;
}

DbResult<int64> EditHistoryArchive::countRevisions(
		std::optional<uint64> peerId,
		std::optional<int64> msgId) const {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	return _database->countEditRevisions(peerId, msgId);
}

auto EditHistoryArchive::cachedEditedMessages() const
-> std::vector<std::pair<uint64, int64>> {
	auto result = std::vector<std::pair<uint64, int64>>();
	for (const auto &[peerId, entry] : _peerIndexCache) {
		for (const auto msgId : entry.msgIds) {
			result.emplace_back(peerId, msgId);
		}
	}
	return result;
}

EditHistorySettings EditHistoryArchive::computeSettings() const {
	const auto section = _settings.sectionObject(Settings::Section::Archive);
	const auto hasMark = section.contains(EditedMarkKey())
		&& section.value(EditedMarkKey()).isString();
	return EditHistorySettings{
		.saveEditHistory = _settings.boolValue(
			Settings::Section::Archive,
			SaveEditHistoryKey(),
			false),
		.includeChannels = _settings.boolValue(
			Settings::Section::Archive,
			DeletedMessageArchive::IncludeChannelsKey(),
			false),
		.editedMarkStyle = ParseEditedMarkStyle(
			_settings.stringValue(
				Settings::Section::Archive,
				EditedMarkStyleKey(),
				u"text"_q)),
		.editedMark = hasMark
			? section.value(EditedMarkKey()).toString()
			: DefaultEditedMark(),
		.retentionDays = std::max(
			0,
			_settings.intValue(
				Settings::Section::Archive,
				DeletedMessageArchive::RetentionDaysKey(),
				0)),
	};
}

void EditHistoryArchive::refreshFromSettings() {
	const auto previous = _settingsState.current();
	const auto next = computeSettings();
	const auto markChanged = (previous.editedMarkStyle != next.editedMarkStyle)
		|| (previous.editedMark != next.editedMark);
	const auto retentionChanged = (previous.retentionDays != next.retentionDays);
	_settingsState = next;
	if (retentionChanged) {
		invalidatePeerCache();
	}
	if (markChanged || retentionChanged) {
		_markConfigChanges.fire({});
	}
}

void EditHistoryArchive::invalidatePeerCache() {
	_peerIndexCache.clear();
}

void EditHistoryArchive::ensurePeerCacheLoaded(
		uint64 peerId,
		int64 nowSeconds) const {
	const auto days = _settingsState.current().retentionDays;
	const auto cutoff = RetentionCutoff(nowSeconds, days);
	const auto it = _peerIndexCache.find(peerId);
	if (it != _peerIndexCache.end()) {
		const auto retentionUnchanged = (cutoff <= 0 && it->second.minCapturedAt <= 0)
			|| (cutoff > 0
				&& it->second.minCapturedAt == cutoff)
			|| (cutoff > 0
				&& it->second.minCapturedAt > 0
				&& nowSeconds >= it->second.loadedAt
				&& (nowSeconds - it->second.loadedAt)
					< kRetentionCacheRefreshIntervalSec);
		if (retentionUnchanged) {
			return;
		}
	}
	const auto listed = _database->listEditedMessageIdsForPeer(peerId, cutoff);
	if (!listed) {
		return;
	}
	auto entry = PeerIndexCache{
		.minCapturedAt = cutoff,
		.loadedAt = nowSeconds,
	};
	entry.msgIds.reserve(listed.value.size());
	for (const auto msgId : listed.value) {
		if (msgId > 0) {
			entry.msgIds.insert(msgId);
		}
	}
	_peerIndexCache[peerId] = std::move(entry);
}

} // namespace WiredGram
