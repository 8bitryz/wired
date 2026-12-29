/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_deleted_archive.h"

#include <QtCore/QDataStream>
#include <QtCore/QIODevice>

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_set>

namespace WiredGram {
namespace {

constexpr auto kPayloadMagic = std::array<char, 4>{ 'W', 'G', 'A', '1' };
constexpr auto kPayloadVersion = uint8(1);
constexpr auto kMaxPayloadStringBytes = int32(4 * 1024 * 1024);
constexpr auto kMaxPayloadRawMtpBytes = int32(16 * 1024 * 1024);
constexpr auto kMaxPayloadEntities = int32(16384);
constexpr auto kDefaultKeepLocallyPageSize = 500;
constexpr auto kSearchPageSize = 500;

[[nodiscard]] ArchiveText MergeFormattedText(
		const ArchiveText &primary,
		const ArchiveText &fallback) {
	return !primary.text.isEmpty() ? primary : fallback;
}

[[nodiscard]] QString MediaKindLabel(ArchivedMediaKind kind) {
	switch (kind) {
	case ArchivedMediaKind::Photo: return u"Photo"_q;
	case ArchivedMediaKind::Video: return u"Video"_q;
	case ArchivedMediaKind::Audio: return u"Audio"_q;
	case ArchivedMediaKind::Voice: return u"Voice message"_q;
	case ArchivedMediaKind::VideoNote: return u"Video message"_q;
	case ArchivedMediaKind::Document: return u"File"_q;
	case ArchivedMediaKind::Sticker: return u"Sticker"_q;
	case ArchivedMediaKind::Animation: return u"GIF"_q;
	case ArchivedMediaKind::Contact: return u"Contact"_q;
	case ArchivedMediaKind::Geo: return u"Location"_q;
	case ArchivedMediaKind::Poll: return u"Poll"_q;
	case ArchivedMediaKind::WebPage: return u"Web page"_q;
	case ArchivedMediaKind::Dice: return u"Dice"_q;
	case ArchivedMediaKind::Story: return u"Story"_q;
	case ArchivedMediaKind::PaidMedia: return u"Paid media"_q;
	case ArchivedMediaKind::Giveaway: return u"Giveaway"_q;
	case ArchivedMediaKind::Other: return u"Media"_q;
	case ArchivedMediaKind::None: return QString();
	}
	return QString();
}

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

[[nodiscard]] ArchiveText TruncateArchiveText(
		const ArchiveText &source,
		int maxChars) {
	if (maxChars <= 0 || source.text.size() <= maxChars) {
		return source;
	}
	auto result = ArchiveText();
	const auto keep = std::max(1, maxChars - 1);
	result.text = source.text.left(keep) + QChar(0x2026);
	for (const auto &entity : source.entities) {
		if (entity.offset >= keep || entity.length <= 0) {
			continue;
		}
		auto clipped = entity;
		const auto end = std::min(keep, entity.offset + entity.length);
		clipped.length = end - entity.offset;
		if (clipped.length > 0) {
			result.entities.push_back(std::move(clipped));
		}
	}
	return result;
}

} // namespace

size_t RawMessageBuffer::KeyHash::operator()(const Key &key) const noexcept {
	const auto h1 = std::hash<uint64>{}(key.peerId);
	const auto h2 = std::hash<int64>{}(key.msgId);
	return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
}

RawMessageBuffer::RawMessageBuffer(size_t capacity)
: _capacity(capacity) {
}

size_t RawMessageBuffer::capacity() const {
	return _capacity;
}

size_t RawMessageBuffer::size() const {
	return _index.size();
}

bool RawMessageBuffer::empty() const {
	return _index.empty();
}

void RawMessageBuffer::put(BufferedMessage message) {
	if (_capacity == 0 || !message.meta.peerId || message.meta.msgId <= 0) {
		return;
	}
	const auto key = Key{ message.meta.peerId, message.meta.msgId };
	if (const auto it = _index.find(key); it != _index.end()) {
		it->second->second = std::move(message);
		_lru.splice(_lru.begin(), _lru, it->second);
		return;
	}
	while (_index.size() >= _capacity && !_lru.empty()) {
		const auto oldestKey = _lru.back().first;
		_lru.pop_back();
		_index.erase(oldestKey);
	}
	_lru.emplace_front(key, std::move(message));
	_index.emplace(key, _lru.begin());
}

const BufferedMessage *RawMessageBuffer::find(
		uint64 peerId,
		int64 msgId) const {
	const auto it = _index.find(Key{ peerId, msgId });
	if (it == _index.end()) {
		return nullptr;
	}
	_lru.splice(_lru.begin(), _lru, it->second);
	return &it->second->second;
}

std::optional<BufferedMessage> RawMessageBuffer::take(
		uint64 peerId,
		int64 msgId) {
	const auto it = _index.find(Key{ peerId, msgId });
	if (it == _index.end()) {
		return std::nullopt;
	}
	auto result = std::move(it->second->second);
	_lru.erase(it->second);
	_index.erase(it);
	return result;
}

bool RawMessageBuffer::erase(uint64 peerId, int64 msgId) {
	const auto it = _index.find(Key{ peerId, msgId });
	if (it == _index.end()) {
		return false;
	}
	_lru.erase(it->second);
	_index.erase(it);
	return true;
}

size_t RawMessageBuffer::eraseForPeer(uint64 peerId) {
	auto removed = size_t(0);
	for (auto it = _lru.begin(); it != _lru.end();) {
		if (it->first.peerId == peerId) {
			_index.erase(it->first);
			it = _lru.erase(it);
			++removed;
		} else {
			++it;
		}
	}
	return removed;
}

void RawMessageBuffer::clear() {
	_index.clear();
	_lru.clear();
}

QString DeletedMessageArchive::DefaultDeletedMark() {
	return u"deleted"_q;
}

QString DeletedMessageArchive::SaveDeletedMessagesKey() {
	return u"saveDeletedMessages"_q;
}

QString DeletedMessageArchive::IncludeChannelsKey() {
	return u"includeChannels"_q;
}

QString DeletedMessageArchive::DeletedMarkKey() {
	return u"deletedMark"_q;
}

QString DeletedMessageArchive::FadeDeletedMessagesKey() {
	return u"fadeDeletedMessages"_q;
}

QString DeletedMessageArchive::RetentionDaysKey() {
	return u"retentionDays"_q;
}

int64 DeletedMessageArchive::RetentionCutoff(
		int64 nowSeconds,
		int retentionDays) {
	if (retentionDays <= 0 || nowSeconds <= 0) {
		return 0;
	}
	const auto span = int64(retentionDays) * kSecondsPerDay;
	return (nowSeconds > span) ? (nowSeconds - span) : 0;
}

QByteArray DeletedMessageArchive::SerializeArchivedPayload(
		const ArchivedDeletedMessage &message) {
	auto out = QByteArray();
	auto stream = QDataStream(&out, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::LittleEndian);

	stream.writeRawData(kPayloadMagic.data(), int(kPayloadMagic.size()));
	stream << kPayloadVersion;
	stream << uint64(message.meta.fromId);
	stream << uint64(message.meta.groupedId);
	stream << uint32(message.flags);
	stream << uint8(message.meta.isService ? 1 : 0);
	stream << uint8(message.meta.outgoing ? 1 : 0);
	stream << uint8(message.meta.mediaKind);

	WriteUtf8String(stream, message.meta.authorName);
	WriteUtf8String(stream, message.meta.mediaSummary);
	WriteUtf8String(stream, message.formattedText.text);

	const auto entityCount = int32(std::min<size_t>(
		message.formattedText.entities.size(),
		size_t(kMaxPayloadEntities)));
	stream << entityCount;
	for (auto i = int32(0); i < entityCount; ++i) {
		const auto &entity = message.formattedText.entities[size_t(i)];
		stream << int32(entity.type);
		stream << int32(entity.offset);
		stream << int32(entity.length);
		WriteUtf8String(stream, entity.data);
	}

	WriteBytes(stream, message.rawMtp);
	return out;
}

auto DeletedMessageArchive::DeserializeArchivedPayload(
		QByteArrayView bytes,
		uint64 peerId,
		int64 topicId,
		int64 msgId,
		int64 sentAt,
		int64 deletedAt)
-> std::optional<ArchivedDeletedMessage> {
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

	auto result = ArchivedDeletedMessage();
	result.meta.peerId = peerId;
	result.meta.topicId = topicId;
	result.meta.msgId = msgId;
	result.meta.sentAt = sentAt;
	result.deletedAt = deletedAt;

	auto isService = uint8(0);
	auto outgoing = uint8(0);
	auto mediaKind = uint8(0);
	stream >> result.meta.fromId;
	stream >> result.meta.groupedId;
	stream >> result.flags;
	stream >> isService;
	stream >> outgoing;
	stream >> mediaKind;
	if (stream.status() != QDataStream::Ok) {
		return std::nullopt;
	}
	result.meta.isService = (isService != 0);
	result.meta.outgoing = (outgoing != 0);
	result.meta.mediaKind = (mediaKind <= uint8(ArchivedMediaKind::Other))
		? static_cast<ArchivedMediaKind>(mediaKind)
		: ArchivedMediaKind::Other;

	if (!ReadUtf8String(stream, kMaxPayloadStringBytes, result.meta.authorName)
		|| !ReadUtf8String(
			stream,
			kMaxPayloadStringBytes,
			result.meta.mediaSummary)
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

	if (!ReadBoundedBytes(stream, kMaxPayloadRawMtpBytes, result.rawMtp)) {
		return std::nullopt;
	}
	return result;
}

ArchiveText DeletedMessageArchive::BuildFallbackDisplayText(
		const ArchivedDeletedMessage &message) {
	if (!message.formattedText.text.isEmpty()) {
		return message.formattedText;
	}
	if (!message.meta.mediaSummary.isEmpty()) {
		return { u"[%1]"_q.arg(message.meta.mediaSummary), {} };
	}
	const auto label = MediaKindLabel(message.meta.mediaKind);
	if (!label.isEmpty()) {
		return { u"[%1]"_q.arg(label), {} };
	}
	return {};
}

InlineSliceMergeResult DeletedMessageArchive::MergeInlineSlice(
		const std::vector<int64> &serverMsgIds,
		const std::vector<ArchivedDeletedMessage> &archivedMessages,
		const Fn<bool(QByteArrayView)> &canDecodeRawMtp) {
	auto result = InlineSliceMergeResult();
	auto serverSet = std::unordered_set<int64>();
	serverSet.reserve(serverMsgIds.size());
	result.mergedIds.reserve(serverMsgIds.size() + archivedMessages.size());

	for (const auto id : serverMsgIds) {
		if (id > 0 && serverSet.insert(id).second) {
			result.mergedIds.push_back(id);
		}
	}

	auto seenArchived = std::unordered_set<int64>();
	seenArchived.reserve(archivedMessages.size());
	for (const auto &entry : archivedMessages) {
		const auto id = entry.meta.msgId;
		if (id <= 0 || serverSet.contains(id) || !seenArchived.insert(id).second) {
			continue;
		}
		result.staleUnreadPurgeIds.push_back(id);

		const auto rawValid = !entry.rawMtp.isEmpty()
			&& canDecodeRawMtp
			&& canDecodeRawMtp(entry.rawMtp);
		if (rawValid) {
			result.mergedIds.push_back(id);
			result.resurrected.push_back(ResurrectedEntry{
				.message = entry,
				.kind = ResurrectionKind::RawMtp,
			});
			continue;
		}
		auto fallback = BuildFallbackDisplayText(entry);
		if (!fallback.empty()) {
			result.mergedIds.push_back(id);
			result.resurrected.push_back(ResurrectedEntry{
				.message = entry,
				.kind = ResurrectionKind::FallbackText,
				.fallbackText = std::move(fallback),
			});
		} else {
			result.resurrected.push_back(ResurrectedEntry{
				.message = entry,
				.kind = ResurrectionKind::Skipped,
			});
		}
	}

	std::sort(result.mergedIds.begin(), result.mergedIds.end());
	std::sort(
		result.resurrected.begin(),
		result.resurrected.end(),
		[](const ResurrectedEntry &a, const ResurrectedEntry &b) {
			return a.message.meta.msgId < b.message.meta.msgId;
		});
	std::sort(
		result.staleUnreadPurgeIds.begin(),
		result.staleUnreadPurgeIds.end());
	return result;
}

DeletedReplyQuotePlan DeletedMessageArchive::FormatDeletedReplyQuote(
		const DeletedReplyQuoteRequest &request) {
	if (!request.targetIsDeleted) {
		return DeletedReplyQuotePlan{
			.stripServerReplyTarget = false,
			.resultText = request.outgoingText,
		};
	}

	const auto author = !request.authorName.trimmed().isEmpty()
		? request.authorName.trimmed()
		: (!request.fallbackAuthor.isEmpty()
			? request.fallbackAuthor
			: u"Deleted message"_q);

	auto body = TruncateArchiveText(request.targetText, request.maxQuoteChars);
	if (body.text.trimmed().isEmpty()) {
		body.entities.clear();
		if (!request.mediaSummary.trimmed().isEmpty()) {
			body.text = request.mediaSummary.trimmed();
		} else if (!request.fallbackEmptyBody.isEmpty()) {
			body.text = request.fallbackEmptyBody;
		} else {
			body.text = u"Deleted message"_q;
		}
	}

	auto combined = ArchiveText();
	combined.text = author + u"\n"_q + body.text;
	const auto quoteLength = int32(combined.text.size());
	const auto authorLength = int32(author.size());
	const auto bodyOffset = authorLength + 1;

	combined.entities.push_back(ArchiveTextEntity{
		.type = request.blockquoteEntityType,
		.offset = 0,
		.length = quoteLength,
	});
	combined.entities.push_back(ArchiveTextEntity{
		.type = request.boldEntityType,
		.offset = 0,
		.length = authorLength,
	});
	for (auto entity : body.entities) {
		if (entity.length <= 0 || entity.offset < 0) {
			continue;
		}
		if (entity.type == request.blockquoteEntityType) {
			continue;
		}
		entity.offset += bodyOffset;
		combined.entities.push_back(std::move(entity));
	}

	if (!request.outgoingText.text.isEmpty()) {
		combined.text += u"\n"_q;
		const auto outgoingOffset = int32(combined.text.size());
		combined.text += request.outgoingText.text;
		for (auto entity : request.outgoingText.entities) {
			if (entity.length <= 0 || entity.offset < 0) {
				continue;
			}
			entity.offset += outgoingOffset;
			combined.entities.push_back(std::move(entity));
		}
	}

	return DeletedReplyQuotePlan{
		.stripServerReplyTarget = true,
		.resultText = std::move(combined),
	};
}

OwnDeletionAction DeletedMessageArchive::EvaluateDeletionAction(
		bool alreadyDeleted,
		bool keepLocallyChecked) {
	if (alreadyDeleted) {
		return OwnDeletionAction::ErasePermanentlyLocally;
	}
	return keepLocallyChecked
		? OwnDeletionAction::RevokeAndKeepLocally
		: OwnDeletionAction::UpstreamDelete;
}

QString DeletedMessageArchive::FormatServiceDeletedHint(
		const QString &serviceText,
		const QString &deletedMark) {
	const auto trimmedMark = deletedMark.trimmed();
	if (trimmedMark.isEmpty()) {
		return serviceText;
	}
	const auto suffix = u" (%1)"_q.arg(trimmedMark);
	if (serviceText.endsWith(suffix)) {
		return serviceText;
	}
	return serviceText.isEmpty()
		? u"(%1)"_q.arg(trimmedMark)
		: (serviceText + suffix);
}

bool DeletedMessageArchive::MatchesSearchQuery(
		const ArchivedDeletedMessage &message,
		const QString &query) {
	const auto needle = query.trimmed();
	if (needle.isEmpty()) {
		return true;
	}
	if (message.formattedText.text.contains(needle, Qt::CaseInsensitive)
		|| message.meta.authorName.contains(needle, Qt::CaseInsensitive)
		|| message.meta.mediaSummary.contains(needle, Qt::CaseInsensitive)) {
		return true;
	}
	const auto fallback = BuildFallbackDisplayText(message);
	return fallback.text.contains(needle, Qt::CaseInsensitive);
}

auto DeletedMessageArchive::FilterMessagesByQuery(
		const std::vector<ArchivedDeletedMessage> &messages,
		const QString &query)
-> std::vector<ArchivedDeletedMessage> {
	const auto needle = query.trimmed();
	if (needle.isEmpty()) {
		return messages;
	}
	auto result = std::vector<ArchivedDeletedMessage>();
	result.reserve(messages.size());
	for (const auto &message : messages) {
		if (MatchesSearchQuery(message, needle)) {
			result.push_back(message);
		}
	}
	return result;
}

QString DeletedMessageArchive::FormatMessagesForCopy(
		const std::vector<ArchivedDeletedMessage> &messages,
		const Fn<QString(int64)> &formatTimestamp) {
	if (messages.empty()) {
		return QString();
	}
	auto blocks = QStringList();
	blocks.reserve(qsizetype(messages.size()));
	for (const auto &message : messages) {
		const auto author = message.meta.authorName.trimmed();
		const auto sentStr = (formatTimestamp && message.meta.sentAt > 0)
			? formatTimestamp(message.meta.sentAt)
			: QString();
		const auto header = [&] {
			if (!author.isEmpty() && !sentStr.isEmpty()) {
				return u"%1 [%2]"_q.arg(author, sentStr);
			}
			if (!author.isEmpty()) {
				return author;
			}
			if (!sentStr.isEmpty()) {
				return u"[%1]"_q.arg(sentStr);
			}
			return QString();
		}();

		const auto body = [&] {
			if (!message.formattedText.text.isEmpty()) {
				const auto mediaLabel = !message.meta.mediaSummary.trimmed().isEmpty()
					? message.meta.mediaSummary.trimmed()
					: MediaKindLabel(message.meta.mediaKind);
				return mediaLabel.isEmpty()
					? message.formattedText.text
					: u"[%1]\n%2"_q.arg(mediaLabel, message.formattedText.text);
			}
			return BuildFallbackDisplayText(message).text;
		}();

		if (messages.size() == 1 && header.isEmpty()) {
			blocks.push_back(body);
		} else if (!header.isEmpty() && !body.isEmpty()) {
			blocks.push_back(u"%1:\n%2"_q.arg(header, body));
		} else if (!body.isEmpty()) {
			blocks.push_back(body);
		} else if (!header.isEmpty()) {
			blocks.push_back(header);
		}
	}
	return blocks.join(u"\n\n"_q);
}

ArchiveText DeletedMessageArchive::FormatMessagesForForward(
		const std::vector<ArchivedDeletedMessage> &messages,
		int32 boldEntityType,
		int32 blockquoteEntityType,
		const Fn<QString(int64)> &formatTimestamp) {
	auto combined = ArchiveText();
	for (const auto &message : messages) {
		const auto author = !message.meta.authorName.trimmed().isEmpty()
			? message.meta.authorName.trimmed()
			: u"Deleted message"_q;
		const auto sentStr = (formatTimestamp && message.meta.sentAt > 0)
			? formatTimestamp(message.meta.sentAt)
			: QString();
		const auto header = sentStr.isEmpty()
			? author
			: u"%1 (%2)"_q.arg(author, sentStr);

		auto body = message.formattedText;
		const auto mediaLabel = !message.meta.mediaSummary.trimmed().isEmpty()
			? message.meta.mediaSummary.trimmed()
			: MediaKindLabel(message.meta.mediaKind);
		if (body.text.isEmpty()) {
			body = BuildFallbackDisplayText(message);
		} else if (!mediaLabel.isEmpty()) {
			const auto prefix = u"[%1]\n"_q.arg(mediaLabel);
			const auto shift = int32(prefix.size());
			body.text.prepend(prefix);
			for (auto &entity : body.entities) {
				entity.offset += shift;
			}
		}

		if (!combined.text.isEmpty()) {
			combined.text += u"\n\n"_q;
		}
		const auto blockStart = int32(combined.text.size());
		combined.text += header;
		const auto headerLength = int32(header.size());
		if (!body.text.isEmpty()) {
			combined.text += u"\n"_q;
			const auto bodyOffset = int32(combined.text.size());
			combined.text += body.text;
			for (auto entity : body.entities) {
				if (entity.length <= 0 || entity.offset < 0) {
					continue;
				}
				if (entity.type == blockquoteEntityType) {
					continue;
				}
				entity.offset += bodyOffset;
				combined.entities.push_back(std::move(entity));
			}
		}
		const auto blockLength = int32(combined.text.size()) - blockStart;
		combined.entities.push_back(ArchiveTextEntity{
			.type = blockquoteEntityType,
			.offset = blockStart,
			.length = blockLength,
		});
		combined.entities.push_back(ArchiveTextEntity{
			.type = boldEntityType,
			.offset = blockStart,
			.length = headerLength,
		});
	}
	return combined;
}

DeletedMessageArchive::DeletedMessageArchive(
	Settings &settings,
	Settings::AccountId accountId,
	LocalDatabase *database,
	GhostModePolicy *privacyRules,
	size_t maxBufferEntries)
: _settings(settings)
, _accountId(accountId)
, _database(database)
, _privacyRules(privacyRules)
, _settingsState(computeSettings())
, _buffer(maxBufferEntries) {
	_settings.changes() | rpl::on_next([=] {
		refreshFromSettings();
	}, _lifetime);
	if (_database && _database->isOpen() && !_privacyRules) {
		reloadKeepLocallyRules();
	}
}

Settings::AccountId DeletedMessageArchive::accountId() const {
	return _accountId;
}

void DeletedMessageArchive::setDatabase(LocalDatabase *database) {
	if (_database == database) {
		return;
	}
	_database = database;
	_keepLocallyPeers.clear();
	if (_database && _database->isOpen() && !_privacyRules) {
		reloadKeepLocallyRules();
	}
}

LocalDatabase *DeletedMessageArchive::database() const {
	return _database;
}

void DeletedMessageArchive::reloadFromDatabase() {
	if (_privacyRules) {
		_privacyRules->reloadFromDatabase();
		return;
	}
	reloadKeepLocallyRules();
}

void DeletedMessageArchive::clearLocalState() {
	_buffer.clear();
	_keepLocallyPeers.clear();
}

ArchiveSettings DeletedMessageArchive::settings() const {
	return _settingsState.current();
}

rpl::producer<ArchiveSettings> DeletedMessageArchive::settingsValue() const {
	return _settingsState.value();
}

bool DeletedMessageArchive::saveDeletedMessages() const {
	return _settingsState.current().saveDeletedMessages;
}

rpl::producer<bool> DeletedMessageArchive::saveDeletedMessagesValue() const {
	return _settingsState.value() | rpl::map([](const ArchiveSettings &s) {
		return s.saveDeletedMessages;
	}) | rpl::distinct_until_changed();
}

bool DeletedMessageArchive::setSaveDeletedMessages(bool enabled) {
	const auto changed = _settings.setBool(
		Settings::Section::Archive,
		SaveDeletedMessagesKey(),
		enabled);
	if (!enabled) {
		_buffer.clear();
	}
	refreshFromSettings();
	return changed;
}

bool DeletedMessageArchive::includeChannels() const {
	return _settingsState.current().includeChannels;
}

rpl::producer<bool> DeletedMessageArchive::includeChannelsValue() const {
	return _settingsState.value() | rpl::map([](const ArchiveSettings &s) {
		return s.includeChannels;
	}) | rpl::distinct_until_changed();
}

bool DeletedMessageArchive::setIncludeChannels(bool enabled) {
	const auto changed = _settings.setBool(
		Settings::Section::Archive,
		IncludeChannelsKey(),
		enabled);
	refreshFromSettings();
	return changed;
}

QString DeletedMessageArchive::deletedMark() const {
	return _settingsState.current().deletedMark;
}

rpl::producer<QString> DeletedMessageArchive::deletedMarkValue() const {
	return _settingsState.value() | rpl::map([](const ArchiveSettings &s) {
		return s.deletedMark;
	}) | rpl::distinct_until_changed();
}

bool DeletedMessageArchive::setDeletedMark(const QString &mark) {
	const auto changed = _settings.setString(
		Settings::Section::Archive,
		DeletedMarkKey(),
		mark);
	refreshFromSettings();
	return changed;
}

bool DeletedMessageArchive::fadeDeletedMessages() const {
	return _settingsState.current().fadeDeletedMessages;
}

rpl::producer<bool> DeletedMessageArchive::fadeDeletedMessagesValue() const {
	return _settingsState.value() | rpl::map([](const ArchiveSettings &s) {
		return s.fadeDeletedMessages;
	}) | rpl::distinct_until_changed();
}

bool DeletedMessageArchive::setFadeDeletedMessages(bool enabled) {
	const auto changed = _settings.setBool(
		Settings::Section::Archive,
		FadeDeletedMessagesKey(),
		enabled);
	refreshFromSettings();
	return changed;
}

int DeletedMessageArchive::retentionDays() const {
	return _settingsState.current().retentionDays;
}

rpl::producer<int> DeletedMessageArchive::retentionDaysValue() const {
	return _settingsState.value() | rpl::map([](const ArchiveSettings &s) {
		return s.retentionDays;
	}) | rpl::distinct_until_changed();
}

bool DeletedMessageArchive::setRetentionDays(int days) {
	const auto clamped = std::max(0, days);
	const auto changed = _settings.setInt(
		Settings::Section::Archive,
		RetentionDaysKey(),
		clamped);
	refreshFromSettings();
	return changed;
}

auto DeletedMessageArchive::messagesChanged() const
-> rpl::producer<std::pair<uint64, int64>> {
	return _messagesChanged.events();
}

bool DeletedMessageArchive::shouldArchivePeer(ArchivePeerKind kind) const {
	return shouldArchivePeer(kind == ArchivePeerKind::BroadcastChannel);
}

bool DeletedMessageArchive::shouldArchivePeer(bool isBroadcastChannel) const {
	const auto current = _settingsState.current();
	if (!current.saveDeletedMessages) {
		return false;
	}
	if (isBroadcastChannel && !current.includeChannels) {
		return false;
	}
	return true;
}

bool DeletedMessageArchive::keepDeletedLocally(uint64 peerId) const {
	if (!peerId) {
		return false;
	}
	if (_privacyRules) {
		return _privacyRules->chatPrivacyOverrides(peerId).keepDeletedLocally;
	}
	const auto it = _keepLocallyPeers.find(peerId);
	return (it != _keepLocallyPeers.end()) && it->second;
}

DbStatus DeletedMessageArchive::setKeepDeletedLocally(
		uint64 peerId,
		bool enabled,
		int64 updatedAt) {
	if (!peerId) {
		return { DbError::InvalidArgument, u"Invalid peerId"_q };
	}
	if (_privacyRules) {
		auto overrides = _privacyRules->chatPrivacyOverrides(peerId);
		overrides.keepDeletedLocally = enabled;
		return _privacyRules->setChatPrivacyOverrides(
			peerId,
			overrides,
			updatedAt);
	}
	if (enabled) {
		_keepLocallyPeers[peerId] = true;
	} else {
		_keepLocallyPeers.erase(peerId);
	}
	if (!_database || !_database->isOpen()) {
		return {};
	}
	auto overrides = ChatPrivacyOverrides();
	if (const auto existing = _database->findChatPrivacyRule(peerId)) {
		if (const auto parsed = GhostModePolicy::DeserializeChatPrivacyOverrides(
				existing.value.payload)) {
			overrides = *parsed;
		}
	}
	overrides.keepDeletedLocally = enabled;
	if (overrides.isDefault()) {
		return _database->deleteChatPrivacyRule(peerId);
	}
	return _database->upsertChatPrivacyRule(ChatPrivacyRuleRecord{
		.peerId = peerId,
		.updatedAt = updatedAt,
		.payload = GhostModePolicy::SerializeChatPrivacyOverrides(overrides),
	});
}

RawMessageBuffer &DeletedMessageArchive::buffer() {
	return _buffer;
}

const RawMessageBuffer &DeletedMessageArchive::buffer() const {
	return _buffer;
}

bool DeletedMessageArchive::captureMessage(
		BufferedMessage message,
		bool isBroadcastChannel) {
	if (!shouldArchivePeer(isBroadcastChannel)) {
		return false;
	}
	if (!message.meta.peerId || message.meta.msgId <= 0 || !message.hasContent()) {
		return false;
	}
	_buffer.put(std::move(message));
	return true;
}

DbStatus DeletedMessageArchive::archiveOnDeletion(
		uint64 peerId,
		int64 msgId,
		int64 deletedAt,
		const std::optional<BufferedMessage> &fallbackSnapshot,
		bool isBroadcastChannel,
		bool forceKeepLocally) {
	if (!peerId || msgId <= 0) {
		return { DbError::InvalidArgument, u"Invalid peerId or msgId"_q };
	}
	if (!forceKeepLocally && !shouldArchivePeer(isBroadcastChannel)) {
		return {};
	}

	auto buffered = _buffer.take(peerId, msgId);
	auto chosen = BufferedMessage();
	if (buffered && fallbackSnapshot) {
		chosen = std::move(*buffered);
		if (chosen.meta.topicId == 0) {
			chosen.meta.topicId = fallbackSnapshot->meta.topicId;
		}
		if (chosen.meta.fromId == 0) {
			chosen.meta.fromId = fallbackSnapshot->meta.fromId;
		}
		if (chosen.meta.authorName.isEmpty()) {
			chosen.meta.authorName = fallbackSnapshot->meta.authorName;
		}
		if (chosen.meta.groupedId == 0) {
			chosen.meta.groupedId = fallbackSnapshot->meta.groupedId;
		}
		if (chosen.meta.sentAt == 0) {
			chosen.meta.sentAt = fallbackSnapshot->meta.sentAt;
		}
		if (chosen.meta.mediaKind == ArchivedMediaKind::None) {
			chosen.meta.mediaKind = fallbackSnapshot->meta.mediaKind;
		}
		if (chosen.meta.mediaSummary.isEmpty()) {
			chosen.meta.mediaSummary = fallbackSnapshot->meta.mediaSummary;
		}
		if (!chosen.meta.isService) {
			chosen.meta.isService = fallbackSnapshot->meta.isService;
		}
		if (!chosen.meta.outgoing) {
			chosen.meta.outgoing = fallbackSnapshot->meta.outgoing;
		}
		if (chosen.rawMtp.isEmpty()) {
			chosen.rawMtp = fallbackSnapshot->rawMtp;
		}
		chosen.formattedText = MergeFormattedText(
			fallbackSnapshot->formattedText,
			chosen.formattedText);
	} else if (buffered) {
		chosen = std::move(*buffered);
	} else if (fallbackSnapshot) {
		chosen = *fallbackSnapshot;
	} else {
		return { DbError::NotFound, u"Message not found in buffer"_q };
	}

	chosen.meta.peerId = peerId;
	chosen.meta.msgId = msgId;
	if (!chosen.hasContent()) {
		return { DbError::InvalidArgument, u"Message has no archivable content"_q };
	}

	auto archived = ArchivedDeletedMessage();
	archived.meta = std::move(chosen.meta);
	archived.deletedAt = deletedAt;
	archived.rawMtp = std::move(chosen.rawMtp);
	archived.formattedText = std::move(chosen.formattedText);
	archived.flags = uint32(ArchiveRecordFlag::None);
	if (!archived.rawMtp.isEmpty()) {
		archived.flags |= uint32(ArchiveRecordFlag::HasRawMtp);
	} else {
		archived.flags |= uint32(ArchiveRecordFlag::FallbackOnly);
	}
	if (forceKeepLocally) {
		archived.flags |= uint32(ArchiveRecordFlag::KeepLocally);
	}
	if (archived.meta.isService) {
		archived.flags |= uint32(ArchiveRecordFlag::ServiceMessage);
	}
	if (archived.meta.outgoing) {
		archived.flags |= uint32(ArchiveRecordFlag::Outgoing);
	}

	if (!_database || !_database->isOpen()) {
		return { DbError::NotOpen, u"Archive database is not open"_q };
	}
	const auto status = _database->upsertArchivedMessage(ArchivedMessageRecord{
		.peerId = archived.meta.peerId,
		.topicId = archived.meta.topicId,
		.msgId = archived.meta.msgId,
		.sentAt = archived.meta.sentAt,
		.archivedAt = archived.deletedAt,
		.payload = SerializeArchivedPayload(archived),
	});
	if (status) {
		_messagesChanged.fire({ peerId, msgId });
	}
	return status;
}

DbResult<ArchivedDeletedMessage> DeletedMessageArchive::findArchivedMessage(
		uint64 peerId,
		int64 msgId) const {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, {} };
	}
	const auto row = _database->findArchivedMessage(peerId, msgId);
	if (!row) {
		return { row.status, {} };
	}
	auto parsed = DeserializeArchivedPayload(
		row.value.payload,
		row.value.peerId,
		row.value.topicId,
		row.value.msgId,
		row.value.sentAt,
		row.value.archivedAt);
	if (!parsed) {
		return {
			{ DbError::InvalidArgument, u"Corrupt archived message payload"_q },
			{},
		};
	}
	return { {}, std::move(*parsed) };
}

auto DeletedMessageArchive::listArchivedMessages(
		uint64 peerId,
		std::optional<int64> topicId,
		std::optional<int64> minMsgId,
		std::optional<int64> maxMsgId,
		int limit,
		bool ascending) const
-> DbResult<std::vector<ArchivedDeletedMessage>> {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, {} };
	}
	auto query = ArchivedMessageQuery{
		.peerId = peerId,
		.topicId = topicId,
		.limit = limit,
		.ascending = ascending,
	};
	if (minMsgId && *minMsgId > 1) {
		query.afterMsgId = *minMsgId - 1;
	}
	if (maxMsgId && *maxMsgId < std::numeric_limits<int64>::max()) {
		query.beforeMsgId = *maxMsgId + 1;
	}
	const auto rows = _database->listArchivedMessages(query);
	if (!rows) {
		return { rows.status, {} };
	}
	auto result = std::vector<ArchivedDeletedMessage>();
	result.reserve(rows.value.size());
	for (const auto &row : rows.value) {
		if (auto parsed = DeserializeArchivedPayload(
				row.payload,
				row.peerId,
				row.topicId,
				row.msgId,
				row.sentAt,
				row.archivedAt)) {
			result.push_back(std::move(*parsed));
		}
	}
	return { {}, std::move(result) };
}

auto DeletedMessageArchive::searchArchivedMessages(
		uint64 peerId,
		const QString &query,
		std::optional<int64> topicId,
		int64 nowSeconds,
		int maxResults,
		bool ascending) const
-> DbResult<std::vector<ArchivedDeletedMessage>> {
	if (!peerId) {
		return { { DbError::InvalidArgument, u"Invalid peerId"_q }, {} };
	}
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, {} };
	}
	if (maxResults <= 0) {
		return { {}, {} };
	}
	const auto cutoff = RetentionCutoff(
		nowSeconds,
		_settingsState.current().retentionDays);
	const auto needle = query.trimmed();

	auto matches = std::vector<ArchivedDeletedMessage>();
	auto cursor = std::optional<int64>();
	while (true) {
		auto pageQuery = ArchivedMessageQuery{
			.peerId = peerId,
			.topicId = topicId,
			.beforeMsgId = cursor,
			.limit = kSearchPageSize,
			.ascending = false,
		};
		const auto page = _database->listArchivedMessages(pageQuery);
		if (!page) {
			return { page.status, {} };
		}
		if (page.value.empty()) {
			break;
		}
		for (const auto &row : page.value) {
			cursor = row.msgId;
			if (cutoff > 0 && row.archivedAt < cutoff) {
				continue;
			}
			auto parsed = DeserializeArchivedPayload(
				row.payload,
				row.peerId,
				row.topicId,
				row.msgId,
				row.sentAt,
				row.archivedAt);
			if (!parsed) {
				continue;
			}
			if (needle.isEmpty() || MatchesSearchQuery(*parsed, needle)) {
				matches.push_back(std::move(*parsed));
			}
		}
		if (int(page.value.size()) < kSearchPageSize) {
			break;
		}
	}
	if (int(matches.size()) > maxResults) {
		matches.resize(size_t(maxResults));
	}
	if (ascending) {
		std::reverse(matches.begin(), matches.end());
	}
	return { {}, std::move(matches) };
}

DbResult<int> DeletedMessageArchive::pruneExpired(int64 nowSeconds) {
	const auto days = _settingsState.current().retentionDays;
	if (days <= 0 || nowSeconds <= 0) {
		return { {}, 0 };
	}
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	const auto cutoff = RetentionCutoff(nowSeconds, days);
	const auto evicted = _database->evictArchivedMessagesOlderThan(cutoff);
	if (evicted && evicted.value > 0) {
		_messagesChanged.fire({ 0, 0 });
	}
	return evicted;
}

DbStatus DeletedMessageArchive::permanentlyEraseMessage(
		uint64 peerId,
		int64 msgId) {
	_buffer.erase(peerId, msgId);
	if (!_database || !_database->isOpen()) {
		return {};
	}
	const auto status = _database->deleteArchivedMessage(peerId, msgId);
	if (status) {
		_messagesChanged.fire({ peerId, msgId });
	}
	return status;
}

DbStatus DeletedMessageArchive::deleteArchivedMessagesForPeer(uint64 peerId) {
	_buffer.eraseForPeer(peerId);
	if (!_database || !_database->isOpen()) {
		return {};
	}
	const auto status = _database->deleteArchivedMessagesForPeer(peerId);
	if (status) {
		_messagesChanged.fire({ peerId, 0 });
	}
	return status;
}

DbStatus DeletedMessageArchive::deleteAllArchivedMessages() {
	_buffer.clear();
	if (!_database || !_database->isOpen()) {
		return {};
	}
	const auto status = _database->deleteAllArchivedMessages();
	if (status) {
		_messagesChanged.fire({ 0, 0 });
	}
	return status;
}

DbResult<int64> DeletedMessageArchive::countArchivedMessages(
		std::optional<uint64> peerId) const {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	return _database->countArchivedMessages(peerId);
}

ArchiveSettings DeletedMessageArchive::computeSettings() const {
	const auto section = _settings.sectionObject(Settings::Section::Archive);
	const auto hasMark = section.contains(DeletedMarkKey())
		&& section.value(DeletedMarkKey()).isString();
	return ArchiveSettings{
		.saveDeletedMessages = _settings.boolValue(
			Settings::Section::Archive,
			SaveDeletedMessagesKey(),
			false),
		.includeChannels = _settings.boolValue(
			Settings::Section::Archive,
			IncludeChannelsKey(),
			false),
		.deletedMark = hasMark
			? section.value(DeletedMarkKey()).toString()
			: DefaultDeletedMark(),
		.fadeDeletedMessages = _settings.boolValue(
			Settings::Section::Archive,
			FadeDeletedMessagesKey(),
			true),
		.retentionDays = std::max(
			0,
			_settings.intValue(
				Settings::Section::Archive,
				RetentionDaysKey(),
				0)),
	};
}

void DeletedMessageArchive::refreshFromSettings() {
	const auto next = computeSettings();
	if (!next.saveDeletedMessages) {
		_buffer.clear();
	}
	_settingsState = next;
}

void DeletedMessageArchive::reloadKeepLocallyRules() {
	_keepLocallyPeers.clear();
	if (!_database || !_database->isOpen()) {
		return;
	}
	auto offset = 0;
	while (true) {
		const auto page = _database->listChatPrivacyRules(
			kDefaultKeepLocallyPageSize,
			offset);
		if (!page || page.value.empty()) {
			break;
		}
		for (const auto &row : page.value) {
			if (const auto parsed
					= GhostModePolicy::DeserializeChatPrivacyOverrides(
						row.payload)) {
				if (parsed->keepDeletedLocally) {
					_keepLocallyPeers[row.peerId] = true;
				}
			}
		}
		if (int(page.value.size()) < kDefaultKeepLocallyPageSize) {
			break;
		}
		offset += int(page.value.size());
	}
}

} // namespace WiredGram
