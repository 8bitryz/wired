/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>

#include <memory>
#include <mutex>
#include <optional>
#include <vector>

struct sqlite3;

namespace WiredGram {

enum class DbError {
	None,
	NotOpen,
	InvalidArgument,
	NotFound,
	EncryptionFailed,
	DecryptionFailed,
	SqliteError,
	SchemaVersionTooNew,
	IoError,
};

struct DbStatus {
	DbError error = DbError::None;
	QString message;

	[[nodiscard]] bool ok() const {
		return error == DbError::None;
	}
	[[nodiscard]] explicit operator bool() const {
		return ok();
	}
};

template <typename T>
struct DbResult {
	DbStatus status;
	T value{};

	[[nodiscard]] bool ok() const {
		return status.ok();
	}
	[[nodiscard]] explicit operator bool() const {
		return ok();
	}
};

class PayloadCipher {
public:
	virtual ~PayloadCipher() = default;

	[[nodiscard]] virtual std::optional<QByteArray> encrypt(
		QByteArrayView plaintext) const = 0;
	[[nodiscard]] virtual std::optional<QByteArray> decrypt(
		QByteArrayView ciphertext) const = 0;

};

class BlockPayloadCipher final : public PayloadCipher {
public:
	using BlockTransform = Fn<bool(
		const void *src,
		void *dst,
		uint32 len,
		const void *key128)>;

	BlockPayloadCipher(
		BlockTransform encryptBlock,
		BlockTransform decryptBlock);

	[[nodiscard]] std::optional<QByteArray> encrypt(
		QByteArrayView plaintext) const override;
	[[nodiscard]] std::optional<QByteArray> decrypt(
		QByteArrayView ciphertext) const override;

private:
	BlockTransform _encryptBlock;
	BlockTransform _decryptBlock;

};

struct ArchivedMessageRecord {
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 msgId = 0;
	int64 sentAt = 0;
	int64 archivedAt = 0;
	QByteArray payload;
};

struct ArchivedMessageQuery {
	uint64 peerId = 0;
	std::optional<int64> topicId;
	std::optional<int64> beforeMsgId;
	std::optional<int64> afterMsgId;
	int limit = 50;
	bool ascending = false;
};

struct EditRevisionRecord {
	int64 id = 0;
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 msgId = 0;
	int64 editDate = 0;
	int64 capturedAt = 0;
	QByteArray payload;
};

struct GhostReadWatermarkRecord {
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 updatedAt = 0;
	QByteArray payload;
};

struct ChatPrivacyRuleRecord {
	uint64 peerId = 0;
	int64 updatedAt = 0;
	QByteArray payload;
};

struct HiddenParticipantRecord {
	uint64 channelId = 0;
	uint64 userId = 0;
	int64 lastSeenAt = 0;
	QByteArray payload;
};

struct HiddenParticipantQuery {
	uint64 channelId = 0;
	std::optional<int64> beforeLastSeenAt;
	int limit = 100;
	int offset = 0;
};

struct ExpiringMediaRecord {
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 msgId = 0;
	int64 storedAt = 0;
	int64 lastAccessedAt = 0;
	int64 byteSize = 0;
	QByteArray payload;
};

class LocalDatabase final {
public:
	static constexpr int kSchemaVersion = 2;
	static constexpr int kBusyTimeoutMs = 5000;

	LocalDatabase() = default;
	~LocalDatabase();

	LocalDatabase(const LocalDatabase &) = delete;
	LocalDatabase &operator=(const LocalDatabase &) = delete;

	[[nodiscard]] DbStatus open(
		const QString &path,
		std::shared_ptr<const PayloadCipher> cipher);
	void close();

	[[nodiscard]] bool isOpen() const;
	[[nodiscard]] QString path() const;
	[[nodiscard]] int schemaVersion() const;
	[[nodiscard]] QString journalMode() const;
	[[nodiscard]] std::shared_ptr<const PayloadCipher> payloadCipher() const;

	[[nodiscard]] DbStatus upsertArchivedMessage(
		const ArchivedMessageRecord &record);
	[[nodiscard]] DbResult<ArchivedMessageRecord> findArchivedMessage(
		uint64 peerId,
		int64 msgId) const;
	[[nodiscard]] auto listArchivedMessages(
		const ArchivedMessageQuery &query) const
	-> DbResult<std::vector<ArchivedMessageRecord>>;
	[[nodiscard]] DbStatus deleteArchivedMessage(
		uint64 peerId,
		int64 msgId);
	[[nodiscard]] DbStatus deleteArchivedMessagesForPeer(uint64 peerId);
	[[nodiscard]] DbStatus deleteAllArchivedMessages();
	[[nodiscard]] DbResult<int> evictArchivedMessagesOlderThan(
		int64 archivedBefore);
	[[nodiscard]] DbResult<int> evictArchivedMessagesToLimit(int maxRows);
	[[nodiscard]] DbResult<int64> countArchivedMessages(
		std::optional<uint64> peerId = std::nullopt) const;

	[[nodiscard]] DbResult<int64> appendEditRevision(
		const EditRevisionRecord &record);
	[[nodiscard]] auto listEditRevisions(
		uint64 peerId,
		int64 msgId,
		int limit = 100,
		int offset = 0) const
	-> DbResult<std::vector<EditRevisionRecord>>;
	[[nodiscard]] DbStatus deleteEditRevision(int64 id);
	[[nodiscard]] DbStatus deleteEditRevisionsForMessage(
		uint64 peerId,
		int64 msgId);
	[[nodiscard]] DbStatus deleteEditRevisionsForPeer(uint64 peerId);
	[[nodiscard]] DbStatus deleteAllEditRevisions();
	[[nodiscard]] DbResult<int> evictEditRevisionsOlderThan(
		int64 capturedBefore);
	[[nodiscard]] DbResult<int> evictEditRevisionsToLimit(int maxRows);
	[[nodiscard]] auto listEditedMessageIdsForPeer(
		uint64 peerId,
		int64 minCapturedAt = 0) const
	-> DbResult<std::vector<int64>>;
	[[nodiscard]] DbResult<int64> countEditRevisions(
		std::optional<uint64> peerId = std::nullopt,
		std::optional<int64> msgId = std::nullopt) const;

	[[nodiscard]] DbStatus upsertGhostReadWatermark(
		const GhostReadWatermarkRecord &record);
	[[nodiscard]] DbResult<GhostReadWatermarkRecord> findGhostReadWatermark(
		uint64 peerId,
		int64 topicId = 0) const;
	[[nodiscard]] auto listGhostReadWatermarks(
		int limit = 500,
		int offset = 0) const
	-> DbResult<std::vector<GhostReadWatermarkRecord>>;
	[[nodiscard]] DbStatus deleteGhostReadWatermark(
		uint64 peerId,
		int64 topicId = 0);
	[[nodiscard]] DbStatus deleteGhostReadWatermarksForPeer(uint64 peerId);

	[[nodiscard]] DbStatus upsertChatPrivacyRule(
		const ChatPrivacyRuleRecord &record);
	[[nodiscard]] DbResult<ChatPrivacyRuleRecord> findChatPrivacyRule(
		uint64 peerId) const;
	[[nodiscard]] auto listChatPrivacyRules(
		int limit = 500,
		int offset = 0) const
	-> DbResult<std::vector<ChatPrivacyRuleRecord>>;
	[[nodiscard]] DbStatus deleteChatPrivacyRule(uint64 peerId);

	[[nodiscard]] DbStatus upsertHiddenParticipant(
		const HiddenParticipantRecord &record);
	[[nodiscard]] DbResult<HiddenParticipantRecord> findHiddenParticipant(
		uint64 channelId,
		uint64 userId) const;
	[[nodiscard]] auto listHiddenParticipants(
		const HiddenParticipantQuery &query) const
	-> DbResult<std::vector<HiddenParticipantRecord>>;
	[[nodiscard]] auto listHiddenParticipantChannelIds() const
	-> DbResult<std::vector<uint64>>;
	[[nodiscard]] DbStatus deleteHiddenParticipant(
		uint64 channelId,
		uint64 userId);
	[[nodiscard]] DbStatus deleteHiddenParticipantsForChannel(
		uint64 channelId);
	[[nodiscard]] DbStatus deleteAllHiddenParticipants();
	[[nodiscard]] DbResult<int> evictHiddenParticipantsToLimit(
		uint64 channelId,
		int maxPerChannel);
	[[nodiscard]] DbResult<int64> countHiddenParticipants(
		std::optional<uint64> channelId = std::nullopt) const;

	[[nodiscard]] DbStatus upsertExpiringMedia(
		const ExpiringMediaRecord &record);
	[[nodiscard]] DbResult<ExpiringMediaRecord> findExpiringMedia(
		uint64 peerId,
		int64 msgId) const;
	[[nodiscard]] DbStatus touchExpiringMedia(
		uint64 peerId,
		int64 msgId,
		int64 lastAccessedAt);
	[[nodiscard]] auto listExpiringMediaOldest(int limit = 256) const
	-> DbResult<std::vector<ExpiringMediaRecord>>;
	[[nodiscard]] auto listExpiringMediaForPeer(
		uint64 peerId,
		int limit = 500) const
	-> DbResult<std::vector<ExpiringMediaRecord>>;
	[[nodiscard]] auto listAllExpiringMedia(int limit = 5000) const
	-> DbResult<std::vector<ExpiringMediaRecord>>;
	[[nodiscard]] auto listExpiringMediaPage(
		std::optional<std::pair<uint64, int64>> afterKey,
		int limit = 500) const
	-> DbResult<std::vector<ExpiringMediaRecord>>;
	[[nodiscard]] auto listExpiringMediaOlderThan(
		int64 storedBefore,
		int limit = 500) const
	-> DbResult<std::vector<ExpiringMediaRecord>>;
	[[nodiscard]] DbStatus deleteExpiringMedia(uint64 peerId, int64 msgId);
	[[nodiscard]] DbStatus deleteExpiringMediaForPeer(uint64 peerId);
	[[nodiscard]] DbStatus deleteAllExpiringMedia();
	[[nodiscard]] DbResult<int64> totalExpiringMediaBytes() const;
	[[nodiscard]] DbResult<int64> countExpiringMedia(
		std::optional<uint64> peerId = std::nullopt) const;
	[[nodiscard]] DbStatus reclaimSpace();
	[[nodiscard]] int64 diskUsageBytes() const;

	[[nodiscard]] static int64 DatabaseDiskUsageBytes(const QString &dbPath);
	[[nodiscard]] static DbStatus RemoveFiles(const QString &dbPath);
	[[nodiscard]] static DbStatus RemoveDomainDatabases(
		const QString &tdataDir,
		const QString &domainDataName);

private:
	[[nodiscard]] DbStatus configurePragmasLocked();
	[[nodiscard]] DbStatus runMigrationsLocked();
	[[nodiscard]] DbResult<int> queryUserVersionLocked() const;
	[[nodiscard]] DbResult<QByteArray> encryptLocked(
		QByteArrayView plaintext) const;
	[[nodiscard]] DbResult<QByteArray> decryptLocked(
		QByteArrayView ciphertext) const;
	void closeLocked();

	mutable std::mutex _mutex;
	sqlite3 *_db = nullptr;
	QString _path;
	std::shared_ptr<const PayloadCipher> _cipher;

};

} // namespace WiredGram
