/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_ghost_mode.h"
#include "wiredgram/wiredgram_local_database.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <cstddef>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace WiredGram {

enum class ArchivePeerKind : uint8 {
	User,
	BasicGroup,
	Supergroup,
	BroadcastChannel,
};

enum class ArchivedMediaKind : uint8 {
	None,
	Photo,
	Video,
	Audio,
	Voice,
	VideoNote,
	Document,
	Sticker,
	Animation,
	Contact,
	Geo,
	Poll,
	WebPage,
	Dice,
	Story,
	PaidMedia,
	Giveaway,
	Other,
};

enum class ArchiveRecordFlag : uint32 {
	None = 0,
	HasRawMtp = (1U << 0),
	FallbackOnly = (1U << 1),
	KeepLocally = (1U << 2),
	ServiceMessage = (1U << 3),
	Outgoing = (1U << 4),
};

struct ArchiveTextEntity {
	int32 type = 0;
	int32 offset = 0;
	int32 length = 0;
	QString data;

	friend inline bool operator==(
		const ArchiveTextEntity &,
		const ArchiveTextEntity &) = default;
};

struct ArchiveText {
	QString text;
	std::vector<ArchiveTextEntity> entities;

	[[nodiscard]] bool empty() const {
		return text.isEmpty();
	}

	friend inline bool operator==(
		const ArchiveText &,
		const ArchiveText &) = default;
};

struct ArchivedMessageMetadata {
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 msgId = 0;
	uint64 fromId = 0;
	QString authorName;
	uint64 groupedId = 0;
	int64 sentAt = 0;
	bool isService = false;
	bool outgoing = false;
	ArchivedMediaKind mediaKind = ArchivedMediaKind::None;
	QString mediaSummary;

	friend inline bool operator==(
		const ArchivedMessageMetadata &,
		const ArchivedMessageMetadata &) = default;
};

struct BufferedMessage {
	ArchivedMessageMetadata meta;
	QByteArray rawMtp;
	ArchiveText formattedText;

	[[nodiscard]] bool hasContent() const {
		return !rawMtp.isEmpty()
			|| !formattedText.text.isEmpty()
			|| (meta.mediaKind != ArchivedMediaKind::None)
			|| !meta.mediaSummary.isEmpty()
			|| meta.isService;
	}

	friend inline bool operator==(
		const BufferedMessage &,
		const BufferedMessage &) = default;
};

struct ArchivedDeletedMessage {
	ArchivedMessageMetadata meta;
	int64 deletedAt = 0;
	QByteArray rawMtp;
	ArchiveText formattedText;
	uint32 flags = 0;

	friend inline bool operator==(
		const ArchivedDeletedMessage &,
		const ArchivedDeletedMessage &) = default;
};

struct ArchiveSettings {
	bool saveDeletedMessages = false;
	bool includeChannels = false;
	QString deletedMark;
	bool fadeDeletedMessages = true;
	int retentionDays = 0;

	friend inline bool operator==(
		const ArchiveSettings &,
		const ArchiveSettings &) = default;
};

enum class ResurrectionKind : uint8 {
	RawMtp,
	FallbackText,
	Skipped,
};

struct ResurrectedEntry {
	ArchivedDeletedMessage message;
	ResurrectionKind kind = ResurrectionKind::Skipped;
	ArchiveText fallbackText;
};

struct InlineSliceMergeResult {
	std::vector<int64> mergedIds;
	std::vector<ResurrectedEntry> resurrected;
	std::vector<int64> staleUnreadPurgeIds;
};

struct DeletedReplyQuoteRequest {
	bool targetIsDeleted = false;
	QString authorName;
	ArchiveText targetText;
	QString mediaSummary;
	ArchiveText outgoingText;
	int32 boldEntityType = 0;
	int32 blockquoteEntityType = 0;
	int maxQuoteChars = 280;
	QString fallbackAuthor;
	QString fallbackEmptyBody;
};

struct DeletedReplyQuotePlan {
	bool stripServerReplyTarget = false;
	ArchiveText resultText;
};

enum class OwnDeletionAction : uint8 {
	UpstreamDelete,
	RevokeAndKeepLocally,
	ErasePermanentlyLocally,
};

class RawMessageBuffer final {
public:
	static constexpr auto kDefaultCapacity = size_t(50000);

	explicit RawMessageBuffer(size_t capacity = kDefaultCapacity);

	[[nodiscard]] size_t capacity() const;
	[[nodiscard]] size_t size() const;
	[[nodiscard]] bool empty() const;

	void put(BufferedMessage message);
	[[nodiscard]] const BufferedMessage *find(
		uint64 peerId,
		int64 msgId) const;
	[[nodiscard]] std::optional<BufferedMessage> take(
		uint64 peerId,
		int64 msgId);
	bool erase(uint64 peerId, int64 msgId);
	size_t eraseForPeer(uint64 peerId);
	void clear();

private:
	struct Key {
		uint64 peerId = 0;
		int64 msgId = 0;

		friend inline bool operator==(const Key &, const Key &) = default;
	};

	struct KeyHash {
		[[nodiscard]] size_t operator()(const Key &key) const noexcept;
	};

	using Entry = std::pair<Key, BufferedMessage>;
	using List = std::list<Entry>;
	using Map = std::unordered_map<Key, List::iterator, KeyHash>;

	size_t _capacity = kDefaultCapacity;
	mutable List _lru;
	Map _index;

};

class DeletedMessageArchive final {
public:
	static constexpr auto kDefaultBufferCapacity =
		RawMessageBuffer::kDefaultCapacity;
	static constexpr auto kDeletedBubbleOpacity = 0.55;
	static constexpr auto kFadeDurationMs = 200;
	static constexpr auto kSecondsPerDay = int64(86400);

	[[nodiscard]] static QString DefaultDeletedMark();
	[[nodiscard]] static QString SaveDeletedMessagesKey();
	[[nodiscard]] static QString IncludeChannelsKey();
	[[nodiscard]] static QString DeletedMarkKey();
	[[nodiscard]] static QString FadeDeletedMessagesKey();
	[[nodiscard]] static QString RetentionDaysKey();
	[[nodiscard]] static int64 RetentionCutoff(
		int64 nowSeconds,
		int retentionDays);

	[[nodiscard]] static QByteArray SerializeArchivedPayload(
		const ArchivedDeletedMessage &message);
	[[nodiscard]] static auto DeserializeArchivedPayload(
		QByteArrayView bytes,
		uint64 peerId,
		int64 topicId,
		int64 msgId,
		int64 sentAt,
		int64 deletedAt)
	-> std::optional<ArchivedDeletedMessage>;

	[[nodiscard]] static ArchiveText BuildFallbackDisplayText(
		const ArchivedDeletedMessage &message);
	[[nodiscard]] static InlineSliceMergeResult MergeInlineSlice(
		const std::vector<int64> &serverMsgIds,
		const std::vector<ArchivedDeletedMessage> &archivedMessages,
		const Fn<bool(QByteArrayView)> &canDecodeRawMtp);

	[[nodiscard]] static DeletedReplyQuotePlan FormatDeletedReplyQuote(
		const DeletedReplyQuoteRequest &request);
	[[nodiscard]] static OwnDeletionAction EvaluateDeletionAction(
		bool alreadyDeleted,
		bool keepLocallyChecked);
	[[nodiscard]] static QString FormatServiceDeletedHint(
		const QString &serviceText,
		const QString &deletedMark);
	[[nodiscard]] static bool MatchesSearchQuery(
		const ArchivedDeletedMessage &message,
		const QString &query);
	[[nodiscard]] static auto FilterMessagesByQuery(
		const std::vector<ArchivedDeletedMessage> &messages,
		const QString &query)
	-> std::vector<ArchivedDeletedMessage>;
	[[nodiscard]] static QString FormatMessagesForCopy(
		const std::vector<ArchivedDeletedMessage> &messages,
		const Fn<QString(int64)> &formatTimestamp = nullptr);
	[[nodiscard]] static ArchiveText FormatMessagesForForward(
		const std::vector<ArchivedDeletedMessage> &messages,
		int32 boldEntityType,
		int32 blockquoteEntityType,
		const Fn<QString(int64)> &formatTimestamp = nullptr);

	explicit DeletedMessageArchive(
		Settings &settings,
		Settings::AccountId accountId = 0,
		LocalDatabase *database = nullptr,
		GhostModePolicy *privacyRules = nullptr,
		size_t maxBufferEntries = kDefaultBufferCapacity);
	DeletedMessageArchive(const DeletedMessageArchive &) = delete;
	DeletedMessageArchive &operator=(const DeletedMessageArchive &) = delete;

	[[nodiscard]] Settings::AccountId accountId() const;
	void setDatabase(LocalDatabase *database);
	[[nodiscard]] LocalDatabase *database() const;
	void reloadFromDatabase();
	void clearLocalState();

	[[nodiscard]] ArchiveSettings settings() const;
	[[nodiscard]] rpl::producer<ArchiveSettings> settingsValue() const;

	[[nodiscard]] bool saveDeletedMessages() const;
	[[nodiscard]] rpl::producer<bool> saveDeletedMessagesValue() const;
	bool setSaveDeletedMessages(bool enabled);

	[[nodiscard]] bool includeChannels() const;
	[[nodiscard]] rpl::producer<bool> includeChannelsValue() const;
	bool setIncludeChannels(bool enabled);

	[[nodiscard]] QString deletedMark() const;
	[[nodiscard]] rpl::producer<QString> deletedMarkValue() const;
	bool setDeletedMark(const QString &mark);

	[[nodiscard]] bool fadeDeletedMessages() const;
	[[nodiscard]] rpl::producer<bool> fadeDeletedMessagesValue() const;
	bool setFadeDeletedMessages(bool enabled);

	[[nodiscard]] int retentionDays() const;
	[[nodiscard]] rpl::producer<int> retentionDaysValue() const;
	bool setRetentionDays(int days);

	[[nodiscard]] auto messagesChanged() const
	-> rpl::producer<std::pair<uint64, int64>>;

	[[nodiscard]] bool shouldArchivePeer(ArchivePeerKind kind) const;
	[[nodiscard]] bool shouldArchivePeer(bool isBroadcastChannel) const;

	[[nodiscard]] bool keepDeletedLocally(uint64 peerId) const;
	DbStatus setKeepDeletedLocally(
		uint64 peerId,
		bool enabled,
		int64 updatedAt = 0);

	[[nodiscard]] RawMessageBuffer &buffer();
	[[nodiscard]] const RawMessageBuffer &buffer() const;

	bool captureMessage(
		BufferedMessage message,
		bool isBroadcastChannel = false);
	DbStatus archiveOnDeletion(
		uint64 peerId,
		int64 msgId,
		int64 deletedAt,
		const std::optional<BufferedMessage> &fallbackSnapshot = std::nullopt,
		bool isBroadcastChannel = false,
		bool forceKeepLocally = false);

	[[nodiscard]] DbResult<ArchivedDeletedMessage> findArchivedMessage(
		uint64 peerId,
		int64 msgId) const;
	[[nodiscard]] auto listArchivedMessages(
		uint64 peerId,
		std::optional<int64> topicId = std::nullopt,
		std::optional<int64> minMsgId = std::nullopt,
		std::optional<int64> maxMsgId = std::nullopt,
		int limit = 200,
		bool ascending = true) const
	-> DbResult<std::vector<ArchivedDeletedMessage>>;
	[[nodiscard]] auto searchArchivedMessages(
		uint64 peerId,
		const QString &query,
		std::optional<int64> topicId = std::nullopt,
		int64 nowSeconds = 0,
		int maxResults = 500,
		bool ascending = true) const
	-> DbResult<std::vector<ArchivedDeletedMessage>>;
	DbResult<int> pruneExpired(int64 nowSeconds);
	DbStatus permanentlyEraseMessage(uint64 peerId, int64 msgId);
	DbStatus deleteArchivedMessagesForPeer(uint64 peerId);
	DbStatus deleteAllArchivedMessages();
	[[nodiscard]] DbResult<int64> countArchivedMessages(
		std::optional<uint64> peerId = std::nullopt) const;

private:
	[[nodiscard]] ArchiveSettings computeSettings() const;
	void refreshFromSettings();
	void reloadKeepLocallyRules();

	Settings &_settings;
	const Settings::AccountId _accountId = 0;
	LocalDatabase *_database = nullptr;
	GhostModePolicy *_privacyRules = nullptr;

	rpl::variable<ArchiveSettings> _settingsState;
	rpl::event_stream<std::pair<uint64, int64>> _messagesChanged;
	RawMessageBuffer _buffer;
	std::unordered_map<uint64, bool> _keepLocallyPeers;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram
