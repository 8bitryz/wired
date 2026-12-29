/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_deleted_archive.h"
#include "wiredgram/wiredgram_edit_history.h"
#include "wiredgram/wiredgram_expiring_media.h"
#include "wiredgram/wiredgram_local_database.h"
#include "wiredgram/wiredgram_settings.h"

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>
#include <rpl/producer.h>

#include <array>

namespace WiredGram {

struct ArchivePruneReport {
	int deletedMessagesPruned = 0;
	int editRevisionsPruned = 0;
	int expiringMediaRowsPruned = 0;
	int orphanedTtlFilesPruned = 0;

	[[nodiscard]] int totalPruned() const {
		return deletedMessagesPruned
			+ editRevisionsPruned
			+ expiringMediaRowsPruned
			+ orphanedTtlFilesPruned;
	}

	friend inline bool operator==(
		const ArchivePruneReport &,
		const ArchivePruneReport &) = default;
};

struct ArchiveStorageUsage {
	int64 databaseBytes = 0;
	int64 ttlMediaBytes = 0;
	int64 deletedMessageCount = 0;
	int64 editRevisionCount = 0;
	int64 expiringMediaCount = 0;

	[[nodiscard]] int64 totalBytes() const {
		return databaseBytes + ttlMediaBytes;
	}
	[[nodiscard]] int64 totalRecords() const {
		return deletedMessageCount + editRevisionCount + expiringMediaCount;
	}
	[[nodiscard]] bool empty() const {
		return (totalRecords() == 0) && (ttlMediaBytes == 0);
	}

	friend inline bool operator==(
		const ArchiveStorageUsage &,
		const ArchiveStorageUsage &) = default;
};

class ArchiveManager final {
public:
	static constexpr auto kRetentionForever = 0;
	static constexpr auto kRetentionOptionsDays = std::array<int, 4>{
		0,
		30,
		90,
		365,
	};
	static constexpr auto kPeriodicPruneIntervalMs = int64(60) * 60 * 1000;

	ArchiveManager(
		Settings &settings,
		DeletedMessageArchive &deletedArchive,
		EditHistoryArchive &editHistory,
		ExpiringMediaArchive &expiringMedia,
		LocalDatabase *database = nullptr);
	ArchiveManager(const ArchiveManager &) = delete;
	ArchiveManager &operator=(const ArchiveManager &) = delete;

	void setDatabase(LocalDatabase *database);
	[[nodiscard]] LocalDatabase *database() const;

	[[nodiscard]] int retentionDays() const;
	[[nodiscard]] rpl::producer<int> retentionDaysValue() const;
	bool setRetentionDays(int days);

	[[nodiscard]] bool hasDeletedMessagesForPeer(uint64 peerId) const;
	[[nodiscard]] bool hasArchiveForPeer(uint64 peerId) const;
	[[nodiscard]] bool shouldShowViewDeleted(
		uint64 peerId,
		bool isBroadcastChannel = false) const;

	[[nodiscard]] DbResult<ArchiveStorageUsage> peerUsage(uint64 peerId) const;
	[[nodiscard]] DbResult<ArchiveStorageUsage> storageUsage() const;

	DbResult<ArchivePruneReport> runRetentionPruning(int64 nowSeconds);
	DbStatus clearChatArchive(uint64 peerId);
	DbStatus clearAllArchive();

	[[nodiscard]] rpl::producer<> archiveChanged() const;

private:
	Settings &_settings;
	DeletedMessageArchive &_deletedArchive;
	EditHistoryArchive &_editHistory;
	ExpiringMediaArchive &_expiringMedia;
	LocalDatabase *_database = nullptr;
	bool _suppressForwarding = false;
	rpl::event_stream<> _archiveChanged;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram
