/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_archive_manager.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"

#include <sqlite3.h>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <array>
#include <memory>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::ArchivedDeletedMessage;
using WiredGram::ArchivedMediaKind;
using WiredGram::ArchivedMessageMetadata;
using WiredGram::ArchiveManager;
using WiredGram::ArchiveText;
using WiredGram::ArchiveTextEntity;
using WiredGram::BlockPayloadCipher;
using WiredGram::BufferedMessage;
using WiredGram::ChatPrivacyRuleRecord;
using WiredGram::DbError;
using WiredGram::DeletedMessageArchive;
using WiredGram::EditCaptureInput;
using WiredGram::EditHistoryArchive;
using WiredGram::EditRevisionMetadata;
using WiredGram::ExpiringMediaArchive;
using WiredGram::ExpiringMediaKind;
using WiredGram::ExpiringMediaMetadata;
using WiredGram::ExpiringMediaRecord;
using WiredGram::GhostModePolicy;
using WiredGram::GhostReadWatermarkRecord;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;
using WiredGram::Settings;

constexpr auto kAccount = Settings::AccountId(42042);
constexpr auto kPeerA = uint64(8101);
constexpr auto kPeerB = uint64(8102);
constexpr auto kPeerChannel = uint64(8103);
constexpr auto kTopic10 = int64(10);
constexpr auto kTopic20 = int64(20);
constexpr auto kBaseTime = int64(1'720'000'000);
constexpr auto kDay = int64(86400);

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QByteArray KeystreamBlock(
		const QByteArray &masterKey,
		const void *key128,
		uint32 blockIndex) {
	auto hash = QCryptographicHash(QCryptographicHash::Sha256);
	hash.addData(masterKey);
	hash.addData(QByteArrayView(static_cast<const char*>(key128), 16));
	const auto indexBytes = std::array<uchar, 4>{
		uchar(blockIndex & 0xFF),
		uchar((blockIndex >> 8) & 0xFF),
		uchar((blockIndex >> 16) & 0xFF),
		uchar((blockIndex >> 24) & 0xFF),
	};
	hash.addData(QByteArrayView(
		reinterpret_cast<const char*>(indexBytes.data()),
		4));
	return hash.result();
}

[[nodiscard]] std::shared_ptr<const PayloadCipher> MakeTestCipher(
		QByteArray masterKey) {
	auto xorStream = [key = std::move(masterKey)](
			const void *src,
			void *dst,
			uint32 len,
			const void *key128) {
		if (!src || !dst || !key128 || (len & 0x0F)) {
			return false;
		}
		const auto in = static_cast<const uchar*>(src);
		const auto out = static_cast<uchar*>(dst);
		for (auto offset = uint32(0); offset < len; offset += 16) {
			const auto mask = KeystreamBlock(key, key128, offset / 16);
			for (auto i = uint32(0); i < 16; ++i) {
				out[offset + i] = in[offset + i] ^ uchar(mask[i]);
			}
		}
		return true;
	};
	return std::make_shared<BlockPayloadCipher>(xorStream, xorStream);
}

[[nodiscard]] QByteArray ReadFileBytes(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	return file.readAll();
}

[[nodiscard]] bool WriteRawFile(const QString &path, QByteArrayView data) {
	const auto dir = QFileInfo(path).dir();
	if (!dir.exists() && !dir.mkpath(u"."_q)) {
		return false;
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		return false;
	}
	return file.write(data.data(), data.size()) == data.size();
}

struct ArchiveTestEnv {
	QTemporaryDir dir;
	Settings settings;
	std::shared_ptr<const PayloadCipher> cipher;
	LocalDatabase db;
	std::unique_ptr<GhostModePolicy> ghost;
	std::unique_ptr<DeletedMessageArchive> deleted;
	std::unique_ptr<EditHistoryArchive> edits;
	std::unique_ptr<ExpiringMediaArchive> expiring;
	std::unique_ptr<ArchiveManager> manager;

	[[nodiscard]] QString dbPath() const {
		return dir.filePath(u"wiredgram.db"_q);
	}

	[[nodiscard]] QString ttlDir() const {
		return dir.filePath(ExpiringMediaArchive::StorageDirName());
	}

	[[nodiscard]] QString init(bool enableArchiving = true) {
		if (!dir.isValid()) {
			return u"Failed to create temporary directory"_q;
		}
		settings.setPath(dir.filePath(u"wiredgram.json"_q));
		cipher = MakeTestCipher("wiredgram-archive-manager-test-key");
		if (const auto status = db.open(dbPath(), cipher); !status) {
			return u"Failed to open LocalDatabase: "_q + status.message;
		}
		ghost = std::make_unique<GhostModePolicy>(settings, kAccount, &db);
		deleted = std::make_unique<DeletedMessageArchive>(
			settings,
			kAccount,
			&db,
			ghost.get());
		edits = std::make_unique<EditHistoryArchive>(settings, kAccount, &db);
		expiring = std::make_unique<ExpiringMediaArchive>(
			settings,
			kAccount,
			&db,
			ttlDir(),
			cipher);
		manager = std::make_unique<ArchiveManager>(
			settings,
			*deleted,
			*edits,
			*expiring,
			&db);
		if (enableArchiving) {
			deleted->setSaveDeletedMessages(true);
			edits->setSaveEditHistory(true);
			expiring->setSaveExpiringMedia(true);
		}
		return QString();
	}

	[[nodiscard]] bool archiveDeleted(
			uint64 peerId,
			int64 msgId,
			int64 sentAt,
			int64 deletedAt,
			QString text,
			QString author = u"Alice"_q,
			int64 topicId = 0,
			ArchivedMediaKind mediaKind = ArchivedMediaKind::None,
			QString mediaSummary = QString()) {
		auto msg = BufferedMessage{
			.meta = ArchivedMessageMetadata{
				.peerId = peerId,
				.topicId = topicId,
				.msgId = msgId,
				.fromId = 5001,
				.authorName = std::move(author),
				.sentAt = sentAt,
				.mediaKind = mediaKind,
				.mediaSummary = std::move(mediaSummary),
			},
			.formattedText = ArchiveText{ .text = std::move(text) },
		};
		return bool(deleted->archiveOnDeletion(
			peerId,
			msgId,
			deletedAt,
			msg));
	}

	[[nodiscard]] bool captureEdit(
			uint64 peerId,
			int64 msgId,
			int64 editDate,
			int64 capturedAt,
			QString previousText,
			QString nextText,
			int64 topicId = 0) {
		const auto res = edits->captureEdit(EditCaptureInput{
			.meta = EditRevisionMetadata{
				.peerId = peerId,
				.topicId = topicId,
				.msgId = msgId,
				.fromId = 5001,
				.authorName = u"Alice"_q,
			},
			.previousText = ArchiveText{ .text = std::move(previousText) },
			.nextText = ArchiveText{ .text = std::move(nextText) },
			.previousEditDate = editDate,
			.capturedAt = capturedAt,
		});
		return res.saved();
	}

	[[nodiscard]] QString storeExpiring(
			uint64 peerId,
			int64 msgId,
			int64 storedAt,
			QByteArrayView payload,
			int64 topicId = 0) {
		const auto res = expiring->storeMedia(
			ExpiringMediaMetadata{
				.peerId = peerId,
				.topicId = topicId,
				.msgId = msgId,
				.mediaKind = ExpiringMediaKind::Photo,
				.ttlSeconds = 10,
				.storedAt = storedAt,
				.lastAccessedAt = storedAt,
				.mimeType = u"image/jpeg"_q,
				.fileName = u"ttl.jpg"_q,
			},
			payload,
			storedAt);
		return res ? res.metadata.blobId : QString();
	}
};

QString TestDecryptedChatScopedSearchAndNoFts5() {
	auto env = ArchiveTestEnv();
	if (const auto err = env.init(); !err.isEmpty()) {
		return err;
	}

	const auto secretToken = u"QuantumPineappleSecret99"_q;
	if (!env.archiveDeleted(
			kPeerA,
			10,
			kBaseTime - 500,
			kBaseTime - 400,
			u"First message with "_q + secretToken,
			u"Alice"_q,
			kTopic10)) {
		return u"Failed to archive msg 10"_q;
	}
	if (!env.archiveDeleted(
			kPeerA,
			20,
			kBaseTime - 300,
			kBaseTime - 200,
			u"Unrelated body in topic 20"_q,
			u"BobReporter"_q,
			kTopic20)) {
		return u"Failed to archive msg 20"_q;
	}
	if (!env.archiveDeleted(
			kPeerA,
			30,
			kBaseTime - 200,
			kBaseTime - 100,
			QString(),
			u"Charlie"_q,
			kTopic10,
			ArchivedMediaKind::Document,
			u"File: quarterly_budget.pdf"_q)) {
		return u"Failed to archive media-only msg 30"_q;
	}
	if (!env.archiveDeleted(
			kPeerB,
			40,
			kBaseTime - 150,
			kBaseTime - 50,
			u"Other chat containing "_q + secretToken,
			u"Mallory"_q,
			0)) {
		return u"Failed to archive peerB msg 40"_q;
	}

	const auto caseInsensitive = env.deleted->searchArchivedMessages(
		kPeerA,
		u"quantumpineapplesecret99"_q);
	const auto byAuthor = env.deleted->searchArchivedMessages(
		kPeerA,
		u"bobreporter"_q);
	const auto byMedia = env.deleted->searchArchivedMessages(
		kPeerA,
		u"quarterly_budget"_q);
	const auto topic10Only = env.deleted->searchArchivedMessages(
		kPeerA,
		QString(),
		kTopic10);
	const auto topic20SearchMiss = env.deleted->searchArchivedMessages(
		kPeerA,
		secretToken,
		kTopic20);

	// Verify zero plaintext leakage on disk and no FTS5 virtual tables.
	auto rawDiskBytes = ReadFileBytes(env.dbPath());
	rawDiskBytes.append(ReadFileBytes(env.dbPath() + u"-wal"_q));
	const auto leaked = rawDiskBytes.contains(secretToken.toUtf8())
		|| rawDiskBytes.contains("quarterly_budget");

	auto hasFts5 = false;
	sqlite3 *rawDb = nullptr;
	if (sqlite3_open_v2(
			env.dbPath().toUtf8().constData(),
			&rawDb,
			SQLITE_OPEN_READONLY,
			nullptr) == SQLITE_OK) {
		sqlite3_stmt *stmt = nullptr;
		const auto sql = "SELECT sql FROM sqlite_master WHERE sql IS NOT NULL;";
		if (sqlite3_prepare_v2(rawDb, sql, -1, &stmt, nullptr) == SQLITE_OK) {
			while (sqlite3_step(stmt) == SQLITE_ROW) {
				const auto text = reinterpret_cast<const char*>(
					sqlite3_column_text(stmt, 0));
				if (text
					&& QString::fromUtf8(text).contains(
						u"fts5"_q,
						Qt::CaseInsensitive)) {
					hasFts5 = true;
				}
			}
			sqlite3_finalize(stmt);
		}
		sqlite3_close(rawDb);
	}

	return FirstFailure({
		ExpectTrue("caseInsensitive ok", caseInsensitive.ok()),
		ExpectTrue(
			"caseInsensitive isolated to peerA",
			caseInsensitive.value.size() == 1
				&& caseInsensitive.value[0].meta.peerId == kPeerA
				&& caseInsensitive.value[0].meta.msgId == 10),
		ExpectTrue(
			"byAuthor finds msg 20",
			byAuthor.ok()
				&& byAuthor.value.size() == 1
				&& byAuthor.value[0].meta.msgId == 20),
		ExpectTrue(
			"byMedia finds media-only msg 30",
			byMedia.ok()
				&& byMedia.value.size() == 1
				&& byMedia.value[0].meta.msgId == 30),
		ExpectTrue(
			"topic10Only returns msgs 10 and 30 in ascending order",
			topic10Only.ok()
				&& topic10Only.value.size() == 2
				&& topic10Only.value[0].meta.msgId == 10
				&& topic10Only.value[1].meta.msgId == 30),
		ExpectTrue(
			"topic20SearchMiss returns empty",
			topic20SearchMiss.ok() && topic20SearchMiss.value.empty()),
		ExpectTrue("no plaintext leaked in SQLite files", !leaked),
		ExpectTrue("no SQLite FTS5 tables exist", !hasFts5),
	});
}

QString TestSearchScansAllPagesBeforeLimiting() {
	auto env = ArchiveTestEnv();
	if (const auto err = env.init(); !err.isEmpty()) {
		return err;
	}

	// Insert 620 messages (> 1 scan page of 500) with target at oldest msgId=1.
	if (!env.archiveDeleted(
			kPeerA,
			1,
			kBaseTime - 1000,
			kBaseTime - 900,
			u"NeedleAtOldestRecord"_q,
			u"Alice"_q)) {
		return u"Failed to archive oldest msg"_q;
	}
	for (auto id = int64(2); id <= 620; ++id) {
		if (!env.archiveDeleted(
				kPeerA,
				id,
				kBaseTime - 900 + id,
				kBaseTime - 800 + id,
				u"Filler message "_q + QString::number(id),
				u"Alice"_q)) {
			return u"Failed to archive filler msg"_q;
		}
	}

	const auto foundOldest = env.deleted->searchArchivedMessages(
		kPeerA,
		u"NeedleAtOldestRecord"_q,
		std::nullopt,
		0,
		10,
		true);
	const auto limitedNewest = env.deleted->searchArchivedMessages(
		kPeerA,
		u"Filler message"_q,
		std::nullopt,
		0,
		5,
		true);

	return FirstFailure({
		ExpectTrue(
			"search scans across pages and finds msgId 1",
			foundOldest.ok()
				&& foundOldest.value.size() == 1
				&& foundOldest.value[0].meta.msgId == 1),
		ExpectTrue(
			"limited search keeps newest 5 in chronological order",
			limitedNewest.ok()
				&& limitedNewest.value.size() == 5
				&& limitedNewest.value.front().meta.msgId == 616
				&& limitedNewest.value.back().meta.msgId == 620),
	});
}

QString TestCopyAndForwardFormatting() {
	auto msg1 = ArchivedDeletedMessage{
		.meta = ArchivedMessageMetadata{
			.peerId = kPeerA,
			.msgId = 1,
			.authorName = u"Alice"_q,
			.sentAt = 1000,
		},
		.deletedAt = 2000,
		.formattedText = ArchiveText{
			.text = u"Hello world"_q,
			.entities = {
				ArchiveTextEntity{ .type = 3, .offset = 6, .length = 5 },
			},
		},
	};
	auto msg2 = ArchivedDeletedMessage{
		.meta = ArchivedMessageMetadata{
			.peerId = kPeerA,
			.msgId = 2,
			.authorName = u"Bob"_q,
			.sentAt = 1100,
			.mediaKind = ArchivedMediaKind::Photo,
			.mediaSummary = u"Photo"_q,
		},
		.deletedAt = 2100,
	};

	const auto fmtTs = [](int64 ts) {
		return u"T"_q + QString::number(ts);
	};
	const auto copied = DeletedMessageArchive::FormatMessagesForCopy(
		{ msg1, msg2 },
		fmtTs);
	const auto forwarded = DeletedMessageArchive::FormatMessagesForForward(
		{ msg1, msg2 },
		/*bold=*/1,
		/*blockquote=*/2,
		fmtTs);

	auto foundShiftedInner = false;
	for (const auto &entity : forwarded.entities) {
		if (entity.type == 3) {
			const auto slice = forwarded.text.mid(entity.offset, entity.length);
			if (slice == u"world"_q) {
				foundShiftedInner = true;
			}
		}
	}
	auto blockquoteCount = 0;
	auto boldCount = 0;
	for (const auto &entity : forwarded.entities) {
		if (entity.type == 2) {
			++blockquoteCount;
		} else if (entity.type == 1) {
			++boldCount;
		}
	}

	return FirstFailure({
		ExpectTrue("copied contains Alice and timestamp", copied.contains(u"Alice [T1000]:\nHello world"_q)),
		ExpectTrue("copied contains media fallback", copied.contains(u"Bob [T1100]:\n[Photo]"_q)),
		ExpectTrue("forwarded contains both authors", forwarded.text.contains(u"Alice (T1000)"_q) && forwarded.text.contains(u"Bob (T1100)"_q)),
		ExpectTrue("forwarded preserves inner entity offset", foundShiftedInner),
		ExpectTrue("forwarded emits 2 blockquotes and 2 bold headers", blockquoteCount == 2 && boldCount == 2),
	});
}

QString TestRetentionPruningAcrossAllStoresAndOrphans() {
	auto env = ArchiveTestEnv();
	if (const auto err = env.init(); !err.isEmpty()) {
		return err;
	}

	// Default retention must be Forever (0).
	if (env.manager->retentionDays() != 0) {
		return u"Expected default retentionDays == 0 (Forever)"_q;
	}

	// Seed records at 40 days old, 20 days old, and 5 days old.
	const auto t40 = kBaseTime - 40 * kDay;
	const auto t20 = kBaseTime - 20 * kDay;
	const auto t5 = kBaseTime - 5 * kDay;

	if (!env.archiveDeleted(kPeerA, 1, t40 - 60, t40, u"Deleted 40d"_q)
		|| !env.archiveDeleted(kPeerA, 2, t20 - 60, t20, u"Deleted 20d"_q)
		|| !env.archiveDeleted(kPeerA, 3, t5 - 60, t5, u"Deleted 5d"_q)) {
		return u"Failed to seed deleted messages"_q;
	}
	if (!env.captureEdit(kPeerA, 10, t40 - 60, t40, u"Edit 40d"_q, u"Edit now"_q)
		|| !env.captureEdit(kPeerA, 11, t20 - 60, t20, u"Edit 20d"_q, u"Edit now"_q)
		|| !env.captureEdit(kPeerA, 12, t5 - 60, t5, u"Edit 5d"_q, u"Edit now"_q)) {
		return u"Failed to seed edit revisions"_q;
	}
	const auto blob40 = env.storeExpiring(kPeerA, 20, t40, "ttl-blob-40d-bytes");
	const auto blob20 = env.storeExpiring(kPeerA, 21, t20, "ttl-blob-20d-bytes");
	const auto blob5 = env.storeExpiring(kPeerA, 22, t5, "ttl-blob-5d-bytes");
	if (blob40.isEmpty() || blob20.isEmpty() || blob5.isEmpty()) {
		return u"Failed to seed expiring TTL blobs"_q;
	}

	// Plant an orphaned .wgt file on disk with no DB row.
	const auto orphanPath = QDir(env.ttlDir()).filePath(
		u"deadbeef00112233445566778899aabb.wgt"_q);
	if (!WriteRawFile(orphanPath, "orphan-encrypted-bytes")) {
		return u"Failed to plant orphan TTL file"_q;
	}

	// With Forever (0): no rows pruned, but orphaned TTL file IS removed.
	const auto foreverPrune = env.manager->runRetentionPruning(kBaseTime);
	const auto foreverChecks = FirstFailure({
		ExpectTrue("forever prune ok", foreverPrune.ok()),
		ExpectTrue("forever deleted pruned == 0", foreverPrune.value.deletedMessagesPruned == 0),
		ExpectTrue("forever edits pruned == 0", foreverPrune.value.editRevisionsPruned == 0),
		ExpectTrue("forever expiring pruned == 0", foreverPrune.value.expiringMediaRowsPruned == 0),
		ExpectTrue("forever orphan pruned == 1", foreverPrune.value.orphanedTtlFilesPruned == 1),
		ExpectTrue("orphan file removed", !QFileInfo::exists(orphanPath)),
		ExpectTrue("live blob40 preserved", QFileInfo::exists(QDir(env.ttlDir()).filePath(blob40 + u".wgt"_q))),
	});
	if (!foreverChecks.isEmpty()) {
		return foreverChecks;
	}

	// Track reactive retentionDaysValue().
	auto observedRetention = -1;
	auto lifetime = rpl::lifetime();
	env.manager->retentionDaysValue() | rpl::on_next([&](int days) {
		observedRetention = days;
	}, lifetime);

	// Configure 30-day retention and prune at kBaseTime.
	env.manager->setRetentionDays(30);
	const auto prune30 = env.manager->runRetentionPruning(kBaseTime);

	const auto blob40Path = QDir(env.ttlDir()).filePath(blob40 + u".wgt"_q);
	const auto blob20Path = QDir(env.ttlDir()).filePath(blob20 + u".wgt"_q);
	const auto blob5Path = QDir(env.ttlDir()).filePath(blob5 + u".wgt"_q);

	const auto after30Checks = FirstFailure({
		ExpectTrue("reactive retention updated to 30", observedRetention == 30),
		ExpectTrue("prune30 ok", prune30.ok()),
		ExpectTrue("prune30 deleted == 1", prune30.value.deletedMessagesPruned == 1),
		ExpectTrue("prune30 edits == 1", prune30.value.editRevisionsPruned == 1),
		ExpectTrue("prune30 expiring == 1", prune30.value.expiringMediaRowsPruned == 1),
		ExpectTrue("msg 1 gone", !env.deleted->findArchivedMessage(kPeerA, 1).ok()),
		ExpectTrue("msg 2 kept", env.deleted->findArchivedMessage(kPeerA, 2).ok()),
		ExpectTrue("edit 10 gone", !env.edits->hasRevisions(kPeerA, 10, kBaseTime)),
		ExpectTrue("edit 11 kept", env.edits->hasRevisions(kPeerA, 11, kBaseTime)),
		ExpectTrue("blob40 removed from disk", !QFileInfo::exists(blob40Path)),
		ExpectTrue("blob20 kept on disk and readable", QFileInfo::exists(blob20Path) && env.expiring->readMedia(kPeerA, 21).ok()),
		ExpectTrue("blob5 kept on disk", QFileInfo::exists(blob5Path)),
	});
	if (!after30Checks.isEmpty()) {
		return after30Checks;
	}

	// Simulate periodic pruning 15 days later: 20d-old entries are now 35d old -> pruned; 5d-old are 20d -> kept.
	const auto prunePeriodic = env.manager->runRetentionPruning(kBaseTime + 15 * kDay);
	return FirstFailure({
		ExpectTrue("periodic prune ok", prunePeriodic.ok()),
		ExpectTrue("periodic deleted == 1", prunePeriodic.value.deletedMessagesPruned == 1),
		ExpectTrue("periodic edits == 1", prunePeriodic.value.editRevisionsPruned == 1),
		ExpectTrue("periodic expiring == 1", prunePeriodic.value.expiringMediaRowsPruned == 1),
		ExpectTrue("msg 2 now gone", !env.deleted->findArchivedMessage(kPeerA, 2).ok()),
		ExpectTrue("msg 3 still kept", env.deleted->findArchivedMessage(kPeerA, 3).ok()),
		ExpectTrue("blob20 now removed", !QFileInfo::exists(blob20Path)),
		ExpectTrue("blob5 still readable", env.expiring->readMedia(kPeerA, 22).ok()),
	});
}

QString TestFailClosedOnMalformedExpiringMetadata() {
	auto env = ArchiveTestEnv();
	if (const auto err = env.init(); !err.isEmpty()) {
		return err;
	}

	const auto validBlob = env.storeExpiring(
		kPeerA,
		1,
		kBaseTime - 40 * kDay,
		"valid-expiring-payload");
	const auto freshBlob = env.storeExpiring(
		kPeerA,
		2,
		kBaseTime - 2 * kDay,
		"fresh-expiring-payload");
	if (validBlob.isEmpty() || freshBlob.isEmpty()) {
		return u"Failed to store expiring blobs"_q;
	}

	// Insert a malformed metadata row into expiring_media.
	if (!env.db.upsertExpiringMedia(ExpiringMediaRecord{
			.peerId = kPeerA,
			.msgId = 999,
			.storedAt = kBaseTime - 50 * kDay,
			.lastAccessedAt = kBaseTime - 50 * kDay,
			.byteSize = 10,
			.payload = QByteArray("CORRUPT_NOT_WGT1"),
		})) {
		return u"Failed to inject malformed expiring row"_q;
	}

	const auto orphanPath = QDir(env.ttlDir()).filePath(
		u"0123456789abcdef0123456789abcdef.wgt"_q);
	if (!WriteRawFile(orphanPath, "orphan-bytes")) {
		return u"Failed to plant orphan file"_q;
	}

	// pruneOrphanedFiles MUST fail closed and delete ZERO files when any row is malformed.
	const auto orphanRes = env.expiring->pruneOrphanedFiles();
	const auto validPath = QDir(env.ttlDir()).filePath(validBlob + u".wgt"_q);
	const auto freshPath = QDir(env.ttlDir()).filePath(freshBlob + u".wgt"_q);
	const auto orphanExistsAfterFailClosed = QFileInfo::exists(orphanPath);
	const auto validExistsAfterFailClosed = QFileInfo::exists(validPath);
	const auto freshExistsAfterFailClosed = QFileInfo::exists(freshPath);

	// pruneExpired with 30d retention: must still prune valid expired msg 1 without infinite loop,
	// return DecryptionFailed for corrupt msg 999, and leave corrupt msg 999 intact in DB.
	const auto expiredRes = env.expiring->pruneExpired(kBaseTime, 30);

	return FirstFailure({
		ExpectTrue("orphan cleanup failed closed", !orphanRes.ok() && orphanRes.status.error == DbError::DecryptionFailed),
		ExpectTrue("orphan cleanup removed 0 files", orphanRes.value == 0),
		ExpectTrue("orphan file untouched on fail-closed", orphanExistsAfterFailClosed),
		ExpectTrue("valid blob untouched on fail-closed", validExistsAfterFailClosed),
		ExpectTrue("fresh blob untouched on fail-closed", freshExistsAfterFailClosed),
		ExpectTrue("pruneExpired reported error for corrupt row", !expiredRes.ok() && expiredRes.status.error == DbError::DecryptionFailed),
		ExpectTrue("pruneExpired still pruned valid expired msg 1", expiredRes.value == 1),
		ExpectTrue("valid expired blob removed", !QFileInfo::exists(validPath)),
		ExpectTrue("fresh blob preserved", QFileInfo::exists(freshPath)),
		ExpectTrue("corrupt row retained rather than dropped", env.db.findExpiringMedia(kPeerA, 999).ok()),
	});
}

QString TestPerChatVisibilityAndClearChatArchive() {
	auto env = ArchiveTestEnv();
	if (const auto err = env.init(/*enableArchiving=*/false); !err.isEmpty()) {
		return err;
	}

	// Fresh install defaults: hidden everywhere.
	const auto freshChecks = FirstFailure({
		ExpectTrue("fresh hasArchiveForPeer false", !env.manager->hasArchiveForPeer(kPeerA)),
		ExpectTrue("fresh shouldShowViewDeleted false", !env.manager->shouldShowViewDeleted(kPeerA, false)),
	});
	if (!freshChecks.isEmpty()) {
		return freshChecks;
	}

	env.deleted->setSaveDeletedMessages(true);
	const auto enabledChecks = FirstFailure({
		ExpectTrue("dm shouldShowViewDeleted true when enabled", env.manager->shouldShowViewDeleted(kPeerA, false)),
		ExpectTrue("channel shouldShowViewDeleted false until includeChannels", !env.manager->shouldShowViewDeleted(kPeerChannel, true)),
		ExpectTrue("empty chat still hides Clear Chat Archive", !env.manager->hasArchiveForPeer(kPeerA)),
	});
	if (!enabledChecks.isEmpty()) {
		return enabledChecks;
	}

	env.edits->setSaveEditHistory(true);
	env.expiring->setSaveExpiringMedia(true);

	// Verify hasArchiveForPeer triggers for each store independently.
	if (!env.captureEdit(kPeerA, 50, kBaseTime - 10, kBaseTime, u"before"_q, u"after"_q)) {
		return u"Failed to capture edit for peerA"_q;
	}
	const auto hasOnlyEdit = env.manager->hasArchiveForPeer(kPeerA);
	if (!env.archiveDeleted(kPeerA, 51, kBaseTime - 20, kBaseTime, u"deleted A"_q)) {
		return u"Failed to archive deleted for peerA"_q;
	}
	const auto blobA = env.storeExpiring(kPeerA, 52, kBaseTime, "ttl-peerA-secret");
	// Also put an entry in RawMessageBuffer for peerA.
	env.deleted->captureMessage(BufferedMessage{
		.meta = ArchivedMessageMetadata{
			.peerId = kPeerA,
			.msgId = 53,
			.sentAt = kBaseTime,
		},
		.formattedText = ArchiveText{ .text = u"buffered A"_q },
	});

	// Populate peerB and non-archive tables for peerA (watermarks + privacy rules).
	if (!env.archiveDeleted(kPeerB, 61, kBaseTime - 20, kBaseTime, u"deleted B"_q)
		|| !env.captureEdit(kPeerB, 62, kBaseTime - 10, kBaseTime, u"edit B"_q, u"edit B2"_q)) {
		return u"Failed to seed peerB"_q;
	}
	const auto blobB = env.storeExpiring(kPeerB, 63, kBaseTime, "ttl-peerB-secret");
	if (!env.db.upsertGhostReadWatermark(GhostReadWatermarkRecord{
			.peerId = kPeerA,
			.topicId = 0,
			.updatedAt = kBaseTime,
			.payload = QByteArray("wm-A"),
		})
		|| !env.db.upsertChatPrivacyRule(ChatPrivacyRuleRecord{
			.peerId = kPeerA,
			.updatedAt = kBaseTime,
			.payload = QByteArray("rule-A"),
		})) {
		return u"Failed to seed ghost tables"_q;
	}

	// Even with saveDeletedMessages turned OFF, View Deleted remains visible while rows exist.
	env.deleted->setSaveDeletedMessages(false);
	const auto showWhileRowsExist = env.manager->shouldShowViewDeleted(kPeerA, false);

	auto changeEvents = 0;
	auto lifetime = rpl::lifetime();
	env.manager->archiveChanged() | rpl::on_next([&] {
		++changeEvents;
	}, lifetime);

	const auto clearStatus = env.manager->clearChatArchive(kPeerA);
	const auto blobAPath = QDir(env.ttlDir()).filePath(blobA + u".wgt"_q);
	const auto blobBPath = QDir(env.ttlDir()).filePath(blobB + u".wgt"_q);

	return FirstFailure({
		ExpectTrue("hasArchiveForPeer true with edit only", hasOnlyEdit),
		ExpectTrue("shouldShowViewDeleted stays true while rows exist", showWhileRowsExist),
		ExpectTrue("clearChatArchive ok", clearStatus.ok()),
		ExpectTrue("archiveChanged fired", changeEvents > 0),
		ExpectTrue("peerA hasArchiveForPeer now false", !env.manager->hasArchiveForPeer(kPeerA)),
		ExpectTrue("peerA deleted count == 0", env.deleted->countArchivedMessages(kPeerA).value == 0),
		ExpectTrue("peerA buffer cleared", env.deleted->buffer().find(kPeerA, 53) == nullptr),
		ExpectTrue("peerA edit count == 0", env.edits->countRevisions(kPeerA).value == 0),
		ExpectTrue("peerA expiring count == 0", env.expiring->count(kPeerA).value == 0),
		ExpectTrue("peerA TTL blob removed from disk", !QFileInfo::exists(blobAPath)),
		ExpectTrue("peerB deleted preserved", env.deleted->countArchivedMessages(kPeerB).value == 1),
		ExpectTrue("peerB edits preserved", env.edits->countRevisions(kPeerB).value == 1),
		ExpectTrue("peerB TTL blob preserved and readable", QFileInfo::exists(blobBPath) && env.expiring->readMedia(kPeerB, 63).ok()),
		ExpectTrue("peerA ghost watermark preserved", env.db.findGhostReadWatermark(kPeerA, 0).ok()),
		ExpectTrue("peerA privacy rule preserved", env.db.findChatPrivacyRule(kPeerA).ok()),
	});
}

QString TestStorageUsageAndClearAllArchive() {
	auto env = ArchiveTestEnv();
	if (const auto err = env.init(); !err.isEmpty()) {
		return err;
	}

	for (auto i = int64(1); i <= 15; ++i) {
		if (!env.archiveDeleted(
				(i % 2 == 0) ? kPeerA : kPeerB,
				i,
				kBaseTime - 100 + i,
				kBaseTime + i,
				QString(1024, QChar('A' + int(i % 26))))) {
			return u"Failed to seed deleted messages"_q;
		}
	}
	if (!env.captureEdit(kPeerA, 100, kBaseTime - 50, kBaseTime, u"v1"_q, u"v2"_q)
		|| !env.captureEdit(kPeerB, 101, kBaseTime - 40, kBaseTime, u"b1"_q, u"b2"_q)) {
		return u"Failed to seed edits"_q;
	}
	const auto payload1 = QByteArray(16 * 1024, 'x');
	const auto payload2 = QByteArray(24 * 1024, 'y');
	const auto blob1 = env.storeExpiring(kPeerA, 200, kBaseTime, payload1);
	const auto blob2 = env.storeExpiring(kPeerB, 201, kBaseTime, payload2);
	if (blob1.isEmpty() || blob2.isEmpty()) {
		return u"Failed to seed expiring blobs"_q;
	}
	if (!env.db.upsertGhostReadWatermark(GhostReadWatermarkRecord{
			.peerId = kPeerA,
			.topicId = 0,
			.updatedAt = kBaseTime,
			.payload = QByteArray("keep-me"),
		})) {
		return u"Failed to seed watermark"_q;
	}

	const auto before = env.manager->storageUsage();
	const auto beforeChecks = FirstFailure({
		ExpectTrue("storageUsage before ok", before.ok()),
		ExpectTrue("databaseBytes > 0", before.value.databaseBytes > 0),
		ExpectTrue("ttlMediaBytes >= 40 KiB", before.value.ttlMediaBytes >= int64(40 * 1024)),
		ExpectTrue("totalBytes == db + ttl", before.value.totalBytes() == before.value.databaseBytes + before.value.ttlMediaBytes),
		ExpectTrue("deletedMessageCount == 15", before.value.deletedMessageCount == 15),
		ExpectTrue("editRevisionCount == 2", before.value.editRevisionCount == 2),
		ExpectTrue("expiringMediaCount == 2", before.value.expiringMediaCount == 2),
	});
	if (!beforeChecks.isEmpty()) {
		return beforeChecks;
	}

	auto changeEvents = 0;
	auto lifetime = rpl::lifetime();
	env.manager->archiveChanged() | rpl::on_next([&] {
		++changeEvents;
	}, lifetime);

	const auto clearStatus = env.manager->clearAllArchive();
	const auto after = env.manager->storageUsage();

	return FirstFailure({
		ExpectTrue("clearAllArchive ok", clearStatus.ok()),
		ExpectTrue("archiveChanged fired", changeEvents > 0),
		ExpectTrue("storageUsage after ok", after.ok()),
		ExpectTrue("deletedMessageCount == 0", after.value.deletedMessageCount == 0),
		ExpectTrue("editRevisionCount == 0", after.value.editRevisionCount == 0),
		ExpectTrue("expiringMediaCount == 0", after.value.expiringMediaCount == 0),
		ExpectTrue("ttlMediaBytes == 0", after.value.ttlMediaBytes == 0),
		ExpectTrue("TTL directory removed", !QDir(env.ttlDir()).exists()),
		ExpectTrue("hasArchiveForPeer A false", !env.manager->hasArchiveForPeer(kPeerA)),
		ExpectTrue("hasArchiveForPeer B false", !env.manager->hasArchiveForPeer(kPeerB)),
		ExpectTrue("non-archive watermark preserved", env.db.findGhostReadWatermark(kPeerA, 0).ok()),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
			Check{
				"decrypted_chat_scoped_search_and_no_fts5",
				TestDecryptedChatScopedSearchAndNoFts5,
			},
			Check{
				"search_scans_all_pages_before_limiting",
				TestSearchScansAllPagesBeforeLimiting,
			},
			Check{
				"copy_and_forward_formatting",
				TestCopyAndForwardFormatting,
			},
			Check{
				"retention_pruning_across_all_stores_and_orphans",
				TestRetentionPruningAcrossAllStoresAndOrphans,
			},
			Check{
				"fail_closed_on_malformed_expiring_metadata",
				TestFailClosedOnMalformedExpiringMetadata,
			},
			Check{
				"per_chat_visibility_and_clear_chat_archive",
				TestPerChatVisibilityAndClearChatArchive,
			},
			Check{
				"storage_usage_and_clear_all_archive",
				TestStorageUsageAndClearAllArchive,
			},
		});
}
