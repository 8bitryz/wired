/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_archive_manager.h"

#include <gsl/gsl>

#include <algorithm>

namespace WiredGram {

ArchiveManager::ArchiveManager(
	Settings &settings,
	DeletedMessageArchive &deletedArchive,
	EditHistoryArchive &editHistory,
	ExpiringMediaArchive &expiringMedia,
	LocalDatabase *database)
: _settings(settings)
, _deletedArchive(deletedArchive)
, _editHistory(editHistory)
, _expiringMedia(expiringMedia)
, _database(database ? database : deletedArchive.database()) {
	_deletedArchive.messagesChanged(
	) | rpl::on_next([=](const std::pair<uint64, int64> &) {
		if (!_suppressForwarding) {
			_archiveChanged.fire({});
		}
	}, _lifetime);
	_editHistory.revisionsChanged(
	) | rpl::on_next([=](const std::pair<uint64, int64> &) {
		if (!_suppressForwarding) {
			_archiveChanged.fire({});
		}
	}, _lifetime);
	_expiringMedia.entriesChanged(
	) | rpl::on_next([=](const std::pair<uint64, int64> &) {
		if (!_suppressForwarding) {
			_archiveChanged.fire({});
		}
	}, _lifetime);
}

void ArchiveManager::setDatabase(LocalDatabase *database) {
	_database = database;
}

LocalDatabase *ArchiveManager::database() const {
	return _database;
}

int ArchiveManager::retentionDays() const {
	return _deletedArchive.retentionDays();
}

rpl::producer<int> ArchiveManager::retentionDaysValue() const {
	return _deletedArchive.retentionDaysValue();
}

bool ArchiveManager::setRetentionDays(int days) {
	const auto clamped = std::max(0, days);
	const auto changed = _settings.setInt(
		Settings::Section::Archive,
		DeletedMessageArchive::RetentionDaysKey(),
		clamped);
	return changed;
}

bool ArchiveManager::hasDeletedMessagesForPeer(uint64 peerId) const {
	if (!peerId) {
		return false;
	}
	const auto count = _deletedArchive.countArchivedMessages(peerId);
	return count && (count.value > 0);
}

bool ArchiveManager::hasArchiveForPeer(uint64 peerId) const {
	if (!peerId) {
		return false;
	}
	const auto deleted = _deletedArchive.countArchivedMessages(peerId);
	if (deleted && deleted.value > 0) {
		return true;
	}
	const auto edits = _editHistory.countRevisions(peerId);
	if (edits && edits.value > 0) {
		return true;
	}
	const auto expiring = _expiringMedia.count(peerId);
	return expiring && (expiring.value > 0);
}

bool ArchiveManager::shouldShowViewDeleted(
		uint64 peerId,
		bool isBroadcastChannel) const {
	if (!peerId) {
		return false;
	}
	return _deletedArchive.shouldArchivePeer(isBroadcastChannel)
		|| hasDeletedMessagesForPeer(peerId);
}

DbResult<ArchiveStorageUsage> ArchiveManager::peerUsage(uint64 peerId) const {
	if (!peerId) {
		return { { DbError::InvalidArgument, u"Invalid peerId"_q }, {} };
	}
	auto usage = ArchiveStorageUsage();
	const auto deleted = _deletedArchive.countArchivedMessages(peerId);
	if (!deleted) {
		return { deleted.status, {} };
	}
	const auto edits = _editHistory.countRevisions(peerId);
	if (!edits) {
		return { edits.status, {} };
	}
	const auto expiring = _expiringMedia.count(peerId);
	if (!expiring) {
		return { expiring.status, {} };
	}
	usage.deletedMessageCount = deleted.value;
	usage.editRevisionCount = edits.value;
	usage.expiringMediaCount = expiring.value;
	return { {}, usage };
}

DbResult<ArchiveStorageUsage> ArchiveManager::storageUsage() const {
	auto usage = ArchiveStorageUsage();
	usage.ttlMediaBytes = _expiringMedia.diskUsageBytes();
	if (!_database || !_database->isOpen()) {
		return { {}, usage };
	}
	usage.databaseBytes = _database->diskUsageBytes();
	if (const auto deleted = _deletedArchive.countArchivedMessages()) {
		usage.deletedMessageCount = deleted.value;
	}
	if (const auto edits = _editHistory.countRevisions()) {
		usage.editRevisionCount = edits.value;
	}
	if (const auto expiring = _expiringMedia.count()) {
		usage.expiringMediaCount = expiring.value;
	}
	return { {}, usage };
}

DbResult<ArchivePruneReport> ArchiveManager::runRetentionPruning(
		int64 nowSeconds) {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, {} };
	}
	auto report = ArchivePruneReport();
	auto firstError = DbStatus();

	_suppressForwarding = true;
	const auto guard = gsl::finally([&] {
		_suppressForwarding = false;
	});

	const auto days = retentionDays();
	if (days > 0 && nowSeconds > 0) {
		const auto deleted = _deletedArchive.pruneExpired(nowSeconds);
		if (deleted) {
			report.deletedMessagesPruned = deleted.value;
		} else if (firstError.ok()) {
			firstError = deleted.status;
		}

		const auto edits = _editHistory.pruneExpired(nowSeconds);
		if (edits) {
			report.editRevisionsPruned = edits.value;
		} else if (firstError.ok()) {
			firstError = edits.status;
		}

		const auto expiring = _expiringMedia.pruneExpired(nowSeconds, days);
		if (expiring) {
			report.expiringMediaRowsPruned = expiring.value;
		} else if (firstError.ok()) {
			firstError = expiring.status;
		}
	}

	const auto orphans = _expiringMedia.pruneOrphanedFiles();
	if (orphans) {
		report.orphanedTtlFilesPruned = orphans.value;
	} else if (firstError.ok()) {
		firstError = orphans.status;
	}

	if (report.totalPruned() > 0) {
		_archiveChanged.fire({});
	}
	return { firstError, report };
}

DbStatus ArchiveManager::clearChatArchive(uint64 peerId) {
	if (!peerId) {
		return { DbError::InvalidArgument, u"Invalid peerId"_q };
	}
	auto firstError = DbStatus();
	{
		_suppressForwarding = true;
		const auto guard = gsl::finally([&] {
			_suppressForwarding = false;
		});

		if (const auto s = _deletedArchive.deleteArchivedMessagesForPeer(peerId)
			; !s && firstError.ok()) {
			firstError = s;
		}
		if (const auto s = _editHistory.deleteRevisionsForPeer(peerId)
			; !s && firstError.ok()) {
			firstError = s;
		}
		if (const auto s = _expiringMedia.burnPeer(peerId)
			; !s && firstError.ok()) {
			firstError = s;
		}
	}
	_archiveChanged.fire({});
	return firstError;
}

DbStatus ArchiveManager::clearAllArchive() {
	auto firstError = DbStatus();
	{
		_suppressForwarding = true;
		const auto guard = gsl::finally([&] {
			_suppressForwarding = false;
		});

		if (const auto s = _deletedArchive.deleteAllArchivedMessages()
			; !s && firstError.ok()) {
			firstError = s;
		}
		if (const auto s = _editHistory.deleteAllRevisions()
			; !s && firstError.ok()) {
			firstError = s;
		}
		if (const auto s = _expiringMedia.wipeAll()
			; !s && firstError.ok()) {
			firstError = s;
		}
		if (_database && _database->isOpen()) {
			if (const auto s = _database->reclaimSpace()
				; !s && firstError.ok()) {
				firstError = s;
			}
		}
	}
	_archiveChanged.fire({});
	return firstError;
}

rpl::producer<> ArchiveManager::archiveChanged() const {
	return _archiveChanged.events();
}

} // namespace WiredGram
