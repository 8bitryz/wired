/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_local_database.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace WiredGram {

enum class ExpiringMediaKind : uint8 {
	None,
	Photo,
	Video,
	Voice,
	VideoNote,
	Document,
	Other,
};

struct ExpiringMediaLimits {
	int64 maxFileBytes = int64(50) * 1024 * 1024;
	int64 maxTotalBytes = int64(500) * 1024 * 1024;

	friend inline bool operator==(
		const ExpiringMediaLimits &,
		const ExpiringMediaLimits &) = default;
};

struct ExpiringMediaMetadata {
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 msgId = 0;
	ExpiringMediaKind mediaKind = ExpiringMediaKind::None;
	int64 ttlSeconds = 0;
	int64 storedAt = 0;
	int64 lastAccessedAt = 0;
	int64 byteSize = 0;
	bool expired = false;
	int64 expiredAt = 0;
	QString blobId;
	QString mimeType;
	QString fileName;
	QByteArray sha256;
	QByteArray rawMtpMedia;

	friend inline bool operator==(
		const ExpiringMediaMetadata &,
		const ExpiringMediaMetadata &) = default;
};

enum class ExpiringStoreOutcome : uint8 {
	Stored,
	Disabled,
	FileTooLarge,
	InvalidArgument,
	NotConfigured,
	EncryptionFailed,
	IoError,
	DatabaseError,
};

struct ExpiringStoreResult {
	ExpiringStoreOutcome outcome = ExpiringStoreOutcome::Disabled;
	ExpiringMediaMetadata metadata;
	std::vector<std::pair<uint64, int64>> evictedMessages;
	DbStatus dbStatus;
	QString errorMessage;

	[[nodiscard]] bool ok() const {
		return outcome == ExpiringStoreOutcome::Stored;
	}
	[[nodiscard]] explicit operator bool() const {
		return ok();
	}
};

struct ExpiringReadResult {
	DbStatus status;
	ExpiringMediaMetadata metadata;
	QByteArray mediaBytes;

	[[nodiscard]] bool ok() const {
		return status.ok();
	}
	[[nodiscard]] explicit operator bool() const {
		return ok();
	}
};

class ExpiringMediaArchive final {
public:
	static constexpr auto kMaxFileBytes = int64(50) * 1024 * 1024;
	static constexpr auto kMaxTotalBytes = int64(500) * 1024 * 1024;
	static constexpr auto kSingleViewTtlSeconds = int64(0x7FFFFFFF);

	[[nodiscard]] static QString SaveExpiringMediaKey();
	[[nodiscard]] static QString StorageDirName();

	[[nodiscard]] static QByteArray SerializeMetadataPayload(
		const ExpiringMediaMetadata &metadata);
	[[nodiscard]] static auto DeserializeMetadataPayload(
		QByteArrayView bytes,
		uint64 peerId,
		int64 topicId,
		int64 msgId,
		int64 storedAt,
		int64 lastAccessedAt,
		int64 byteSize)
	-> std::optional<ExpiringMediaMetadata>;

	[[nodiscard]] static DbStatus RemoveDirectory(const QString &dirPath);
	[[nodiscard]] static DbStatus RemoveDomainDirectories(
		const QString &tdataDir,
		const QString &domainDataName);
	[[nodiscard]] static int64 DirectoryDiskUsageBytes(const QString &dirPath);

	explicit ExpiringMediaArchive(
		Settings &settings,
		Settings::AccountId accountId = 0,
		LocalDatabase *database = nullptr,
		QString storageDir = QString(),
		std::shared_ptr<const PayloadCipher> cipher = nullptr,
		ExpiringMediaLimits limits = {});
	ExpiringMediaArchive(const ExpiringMediaArchive &) = delete;
	ExpiringMediaArchive &operator=(const ExpiringMediaArchive &) = delete;

	[[nodiscard]] Settings::AccountId accountId() const;
	[[nodiscard]] const QString &storageDir() const;
	[[nodiscard]] LocalDatabase *database() const;
	[[nodiscard]] ExpiringMediaLimits limits() const;
	void setLimits(ExpiringMediaLimits limits);

	void setStorage(
		LocalDatabase *database,
		QString storageDir,
		std::shared_ptr<const PayloadCipher> cipher = nullptr);
	void reloadFromDatabase();
	void clearLocalState();

	[[nodiscard]] bool saveExpiringMedia() const;
	[[nodiscard]] rpl::producer<bool> saveExpiringMediaValue() const;
	bool setSaveExpiringMedia(bool enabled);

	[[nodiscard]] auto entriesChanged() const
	-> rpl::producer<std::pair<uint64, int64>>;

	[[nodiscard]] bool hasEntry(uint64 peerId, int64 msgId) const;
	[[nodiscard]] bool hasBlob(uint64 peerId, int64 msgId) const;
	[[nodiscard]] bool isExpired(uint64 peerId, int64 msgId) const;
	[[nodiscard]] auto cachedEntries() const
	-> std::vector<std::pair<uint64, int64>>;

	ExpiringStoreResult storeMedia(
		const ExpiringMediaMetadata &metadata,
		QByteArrayView mediaBytes,
		int64 nowSeconds = 0);

	DbStatus markExpired(
		uint64 peerId,
		int64 msgId,
		int64 expiredAt = 0,
		const std::optional<ExpiringMediaMetadata> &fallbackMeta
			= std::nullopt);

	[[nodiscard]] ExpiringReadResult readMedia(
		uint64 peerId,
		int64 msgId,
		int64 nowSeconds = 0,
		bool touchLru = true) const;
	[[nodiscard]] DbResult<ExpiringMediaMetadata> findMetadata(
		uint64 peerId,
		int64 msgId) const;

	DbStatus burnMessage(uint64 peerId, int64 msgId);
	DbStatus burnPeer(uint64 peerId);
	DbResult<int> pruneExpired(int64 nowSeconds, int retentionDays);
	DbResult<int> pruneOrphanedFiles() const;
	DbStatus wipeAll();

	[[nodiscard]] int64 diskUsageBytes() const;
	[[nodiscard]] DbResult<int64> totalBytes() const;
	[[nodiscard]] DbResult<int64> count(
		std::optional<uint64> peerId = std::nullopt) const;

private:
	struct Key {
		uint64 peerId = 0;
		int64 msgId = 0;

		friend inline bool operator==(const Key &, const Key &) = default;
	};

	struct KeyHash {
		[[nodiscard]] size_t operator()(const Key &key) const noexcept;
	};

	struct IndexEntry {
		bool expired = false;
		bool hasBlob = false;
	};

	[[nodiscard]] bool computeEnabled() const;
	void refreshFromSettings();
	[[nodiscard]] QString blobFilePath(const QString &blobId) const;
	bool removeBlobFile(const QString &blobId) const;
	[[nodiscard]] std::shared_ptr<const PayloadCipher> activeCipher() const;
	[[nodiscard]] auto enforceTotalCap(
		uint64 protectedPeerId,
		int64 protectedMsgId)
	-> std::vector<std::pair<uint64, int64>>;

	Settings &_settings;
	const Settings::AccountId _accountId = 0;
	LocalDatabase *_database = nullptr;
	QString _storageDir;
	std::shared_ptr<const PayloadCipher> _cipher;
	ExpiringMediaLimits _limits;

	rpl::variable<bool> _enabledState;
	rpl::event_stream<std::pair<uint64, int64>> _entriesChanged;
	std::unordered_map<Key, IndexEntry, KeyHash> _index;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram
