/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_local_database.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <sqlite3.h>

#include <cstring>
#include <memory>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::ArchivedMessageQuery;
using WiredGram::ArchivedMessageRecord;
using WiredGram::BlockPayloadCipher;
using WiredGram::ChatPrivacyRuleRecord;
using WiredGram::DbError;
using WiredGram::EditRevisionRecord;
using WiredGram::GhostReadWatermarkRecord;
using WiredGram::HiddenParticipantQuery;
using WiredGram::HiddenParticipantRecord;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;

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
	hash.addData(QByteArrayView(
		static_cast<const char*>(key128),
		16));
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

[[nodiscard]] QString CheckCipherRoundTripAndAuthenticity() {
	const auto cipherA = MakeTestCipher("account-local-key-alpha-0123456789"_q);
	const auto cipherB = MakeTestCipher("account-local-key-bravo-9876543210"_q);

	const auto secret = "Sensitive WiredGram payload 12345"_q;
	const auto enc1 = cipherA->encrypt(secret);
	const auto enc2 = cipherA->encrypt(secret);
	const auto encEmpty = cipherA->encrypt(QByteArrayView());
	if (!enc1 || !enc2 || !encEmpty) {
		return u"encrypt failed"_q;
	}

	const auto dec1 = cipherA->decrypt(*enc1);
	const auto dec2 = cipherA->decrypt(*enc2);
	const auto decEmpty = cipherA->decrypt(*encEmpty);
	const auto wrongKey = cipherB->decrypt(*enc1);

	auto tamperedVersion = *enc1;
	tamperedVersion[0] = char(tamperedVersion[0] ^ 0x01);
	auto tamperedNonce = *enc1;
	tamperedNonce[5] = char(tamperedNonce[5] ^ 0x80);
	auto tamperedBody = *enc1;
	tamperedBody[tamperedBody.size() / 2] = char(
		tamperedBody[tamperedBody.size() / 2] ^ 0x40);
	auto tamperedTail = *enc1;
	tamperedTail[tamperedTail.size() - 1] = char(
		tamperedTail[tamperedTail.size() - 1] ^ 0x01);
	const auto truncated = enc1->left(enc1->size() - 1);

	return FirstFailure({
		ExpectTrue("ciphertexts are unique", *enc1 != *enc2),
		ExpectTrue("plaintext absent from ciphertext", !enc1->contains(secret)),
		ExpectTrue("decrypt1 matches", dec1 && (*dec1 == secret)),
		ExpectTrue("decrypt2 matches", dec2 && (*dec2 == secret)),
		ExpectTrue("empty decrypt matches", decEmpty && decEmpty->isEmpty()),
		ExpectTrue("wrong key rejected", !wrongKey.has_value()),
		ExpectTrue(
			"tampered version rejected",
			!cipherA->decrypt(tamperedVersion).has_value()),
		ExpectTrue(
			"tampered nonce rejected",
			!cipherA->decrypt(tamperedNonce).has_value()),
		ExpectTrue(
			"tampered body rejected",
			!cipherA->decrypt(tamperedBody).has_value()),
		ExpectTrue(
			"tampered tail rejected",
			!cipherA->decrypt(tamperedTail).has_value()),
		ExpectTrue(
			"truncated ciphertext rejected",
			!cipherA->decrypt(truncated).has_value()),
	});
}

[[nodiscard]] QString CheckOpenWalAndMigrations() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto dbPath = tempDir.filePath(u"user_data/wiredgram.db"_q);
	const auto cipher = MakeTestCipher("wal-migration-key"_q);

	auto db = LocalDatabase();
	const auto openStatus = db.open(dbPath, cipher);
	if (!openStatus) {
		return u"open failed: "_q + openStatus.message;
	}
	const auto initialVersion = db.schemaVersion();
	const auto initialJournal = db.journalMode();
	const auto initialPath = db.path();
	db.close();

	sqlite3 *raw = nullptr;
	if (sqlite3_open(dbPath.toUtf8().constData(), &raw) != SQLITE_OK) {
		return u"raw sqlite3_open failed"_q;
	}
	const auto closeRaw = gsl::finally([&] {
		sqlite3_close(raw);
	});
	auto ftsCount = -1;
	{
		sqlite3_stmt *stmt = nullptr;
		const auto rc = sqlite3_prepare_v2(
			raw,
			"SELECT COUNT(*) FROM sqlite_master "
			"WHERE LOWER(COALESCE(sql, '')) LIKE '%fts5%' "
			"OR LOWER(COALESCE(sql, '')) LIKE '%fts4%' "
			"OR LOWER(COALESCE(sql, '')) LIKE '%fts3%';",
			-1,
			&stmt,
			nullptr);
		if (rc != SQLITE_OK || !stmt) {
			return u"failed to query sqlite_master"_q;
		}
		const auto finalize = gsl::finally([&] {
			sqlite3_finalize(stmt);
		});
		if (sqlite3_step(stmt) == SQLITE_ROW) {
			ftsCount = sqlite3_column_int(stmt, 0);
		}
	}

	const auto reopenStatus = db.open(dbPath, cipher);
	const auto reopenVersion = db.schemaVersion();
	db.close();

	const auto bumpSql = u"PRAGMA user_version = %1;"_q
		.arg(LocalDatabase::kSchemaVersion + 1)
		.toUtf8();
	if (sqlite3_exec(raw, bumpSql.constData(), nullptr, nullptr, nullptr)
			!= SQLITE_OK) {
		return u"failed to bump user_version"_q;
	}
	const auto tooNewStatus = db.open(dbPath, cipher);

	return FirstFailure({
		ExpectTrue(
			"schema version matches kSchemaVersion",
			initialVersion == LocalDatabase::kSchemaVersion),
		ExpectTrue(
			"journal mode is wal",
			initialJournal.compare(u"wal"_q, Qt::CaseInsensitive) == 0),
		ExpectTrue("path recorded", initialPath == dbPath),
		ExpectTrue("no FTS tables exist", ftsCount == 0),
		ExpectTrue("reopen succeeds", reopenStatus.ok()),
		ExpectTrue(
			"reopen preserves schema version",
			reopenVersion == LocalDatabase::kSchemaVersion),
		ExpectTrue(
			"future schema rejected",
			tooNewStatus.error == DbError::SchemaVersionTooNew),
		ExpectTrue("db stays closed on rejection", !db.isOpen()),
	});
}

[[nodiscard]] QString CheckArchivedMessagesCrudPaginationAndEviction() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	auto db = LocalDatabase();
	if (const auto s = db.open(
			tempDir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("archive-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}

	const auto peerA = uint64(0x1000'0000'0000'0042ULL);
	const auto peerB = uint64(0x2000'0000'0000'0099ULL);

	const auto rows = std::vector<ArchivedMessageRecord>{
		{ peerA, 0, 10, 1000, 2001, "raw-mtp-10"_q },
		{ peerA, 7, 20, 1010, 2002, "raw-mtp-20-topic7"_q },
		{ peerA, 7, 30, 1020, 2003, "raw-mtp-30-topic7"_q },
		{ peerA, 7, 40, 1030, 2004, "raw-mtp-40-topic7"_q },
		{ peerB, 0, 15, 1015, 2005, "raw-mtp-peerB-15"_q },
	};
	for (const auto &row : rows) {
		if (const auto s = db.upsertArchivedMessage(row); !s) {
			return u"upsert failed: "_q + s.message;
		}
	}

	if (const auto s = db.upsertArchivedMessage(
			{ peerA, 7, 30, 1020, 2010, "raw-mtp-30-updated"_q }); !s) {
		return u"upsert update failed: "_q + s.message;
	}

	const auto found30 = db.findArchivedMessage(peerA, 30);
	const auto missing = db.findArchivedMessage(peerA, 999);

	const auto page1 = db.listArchivedMessages({
		.peerId = peerA,
		.topicId = 7,
		.limit = 2,
	});
	const auto page2 = db.listArchivedMessages({
		.peerId = peerA,
		.topicId = 7,
		.beforeMsgId = (page1 && !page1.value.empty())
			? std::optional<int64>(page1.value.back().msgId)
			: std::nullopt,
		.limit = 2,
	});
	const auto ascRange = db.listArchivedMessages({
		.peerId = peerA,
		.afterMsgId = 10,
		.limit = 10,
		.ascending = true,
	});

	const auto delSingle = db.deleteArchivedMessage(peerA, 20);
	const auto afterDelSingle = db.findArchivedMessage(peerA, 20);

	const auto evicted = db.evictArchivedMessagesToLimit(2);
	const auto countAll = db.countArchivedMessages();
	const auto kept30 = db.findArchivedMessage(peerA, 30);
	const auto keptB = db.findArchivedMessage(peerB, 15);
	const auto evicted10 = db.findArchivedMessage(peerA, 10);

	const auto delPeerA = db.deleteArchivedMessagesForPeer(peerA);
	const auto countPeerA = db.countArchivedMessages(peerA);
	const auto countPeerB = db.countArchivedMessages(peerB);

	return FirstFailure({
		ExpectTrue("found30 ok", found30.ok()),
		ExpectTrue(
			"found30 payload updated",
			found30.value.payload == "raw-mtp-30-updated"_q),
		ExpectTrue(
			"missing returns NotFound",
			missing.status.error == DbError::NotFound),
		ExpectTrue(
			"page1 returns 40, 30",
			page1.ok()
				&& page1.value.size() == 2
				&& page1.value[0].msgId == 40
				&& page1.value[1].msgId == 30),
		ExpectTrue(
			"page2 returns 20",
			page2.ok()
				&& page2.value.size() == 1
				&& page2.value[0].msgId == 20),
		ExpectTrue(
			"ascending range returns 20, 30, 40",
			ascRange.ok()
				&& ascRange.value.size() == 3
				&& ascRange.value[0].msgId == 20
				&& ascRange.value[1].msgId == 30
				&& ascRange.value[2].msgId == 40),
		ExpectTrue("delete single ok", delSingle.ok()),
		ExpectTrue(
			"deleted single is NotFound",
			afterDelSingle.status.error == DbError::NotFound),
		ExpectTrue("evicted 2 rows", evicted.ok() && evicted.value == 2),
		ExpectTrue("2 rows remain", countAll.ok() && countAll.value == 2),
		ExpectTrue("kept newest peerA/30", kept30.ok()),
		ExpectTrue("kept second newest peerB/15", keptB.ok()),
		ExpectTrue(
			"oldest peerA/10 evicted",
			evicted10.status.error == DbError::NotFound),
		ExpectTrue("delete peerA ok", delPeerA.ok()),
		ExpectTrue("peerA count 0", countPeerA.ok() && countPeerA.value == 0),
		ExpectTrue("peerB count 1", countPeerB.ok() && countPeerB.value == 1),
	});
}

[[nodiscard]] QString CheckEditRevisionsCrudPaginationAndEviction() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	auto db = LocalDatabase();
	if (const auto s = db.open(
			tempDir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("edit-revisions-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}

	const auto peerA = uint64(5001);
	const auto peerB = uint64(5002);

	const auto id1 = db.appendEditRevision(
		{ 0, peerA, 0, 100, 1000, 3001, "v1-original"_q });
	const auto id2 = db.appendEditRevision(
		{ 0, peerA, 0, 100, 1050, 3002, "v2-edited"_q });
	const auto id3 = db.appendEditRevision(
		{ 0, peerA, 0, 100, 1100, 3003, "v3-edited-again"_q });
	const auto idOther = db.appendEditRevision(
		{ 0, peerB, 0, 200, 1020, 3004, "peerB-v1"_q });
	if (!id1 || !id2 || !id3 || !idOther) {
		return u"appendEditRevision failed"_q;
	}

	const auto allRevs = db.listEditRevisions(peerA, 100, 10, 0);
	const auto paged = db.listEditRevisions(peerA, 100, 1, 1);

	const auto delOne = db.deleteEditRevision(id2.value);
	const auto afterDelOne = db.listEditRevisions(peerA, 100, 10, 0);

	const auto evictedOld = db.evictEditRevisionsOlderThan(3002);
	const auto afterAgeEvict = db.listEditRevisions(peerA, 100, 10, 0);

	const auto delPeer = db.deleteEditRevisionsForPeer(peerB);
	const auto peerBRevs = db.listEditRevisions(peerB, 200, 10, 0);

	return FirstFailure({
		ExpectTrue(
			"newest-first revision order",
			allRevs.ok()
				&& allRevs.value.size() == 3
				&& allRevs.value[0].payload == "v3-edited-again"_q
				&& allRevs.value[1].payload == "v2-edited"_q
				&& allRevs.value[2].payload == "v1-original"_q),
		ExpectTrue(
			"offset pagination returns v2",
			paged.ok()
				&& paged.value.size() == 1
				&& paged.value[0].id == id2.value),
		ExpectTrue("delete single revision ok", delOne.ok()),
		ExpectTrue(
			"2 revisions remain after single delete",
			afterDelOne.ok() && afterDelOne.value.size() == 2),
		ExpectTrue(
			"age eviction deleted v1",
			evictedOld.ok() && evictedOld.value == 1),
		ExpectTrue(
			"only v3 remains for peerA",
			afterAgeEvict.ok()
				&& afterAgeEvict.value.size() == 1
				&& afterAgeEvict.value[0].id == id3.value),
		ExpectTrue("delete peerB revisions ok", delPeer.ok()),
		ExpectTrue(
			"peerB has 0 revisions",
			peerBRevs.ok() && peerBRevs.value.empty()),
	});
}

[[nodiscard]] QString CheckGhostModeMetadataCrud() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	auto db = LocalDatabase();
	if (const auto s = db.open(
			tempDir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("ghost-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}

	const auto peerA = uint64(8001);
	const auto peerB = uint64(8002);

	if (const auto s = db.upsertGhostReadWatermark(
			{ peerA, 0, 1000, "{\"max_id\":42}"_q }); !s) {
		return u"upsert watermark A0 failed: "_q + s.message;
	}
	if (const auto s = db.upsertGhostReadWatermark(
			{ peerA, 9, 1005, "{\"max_id\":99}"_q }); !s) {
		return u"upsert watermark A9 failed: "_q + s.message;
	}
	if (const auto s = db.upsertGhostReadWatermark(
			{ peerA, 0, 1010, "{\"max_id\":45}"_q }); !s) {
		return u"update watermark A0 failed: "_q + s.message;
	}
	if (const auto s = db.upsertGhostReadWatermark(
			{ peerB, 0, 1020, "{\"max_id\":7}"_q }); !s) {
		return u"upsert watermark B0 failed: "_q + s.message;
	}

	const auto wmA0 = db.findGhostReadWatermark(peerA, 0);
	const auto wmList = db.listGhostReadWatermarks();
	const auto delA0 = db.deleteGhostReadWatermark(peerA, 0);
	const auto afterDelA0 = db.findGhostReadWatermark(peerA, 0);
	const auto delPeerA = db.deleteGhostReadWatermarksForPeer(peerA);
	const auto afterDelPeerA = db.listGhostReadWatermarks();

	if (const auto s = db.upsertChatPrivacyRule(
			{ peerA, 2000, "{\"ghost\":true,\"archive\":false}"_q }); !s) {
		return u"upsert privacy rule A failed: "_q + s.message;
	}
	if (const auto s = db.upsertChatPrivacyRule(
			{ peerB, 2005, "{\"ghost\":false,\"archive\":true}"_q }); !s) {
		return u"upsert privacy rule B failed: "_q + s.message;
	}
	const auto ruleA = db.findChatPrivacyRule(peerA);
	const auto rules = db.listChatPrivacyRules();
	const auto delRuleA = db.deleteChatPrivacyRule(peerA);
	const auto missingRuleA = db.findChatPrivacyRule(peerA);

	return FirstFailure({
		ExpectTrue(
			"watermark A0 updated",
			wmA0.ok() && wmA0.value.payload == "{\"max_id\":45}"_q),
		ExpectTrue("3 watermarks listed", wmList.ok() && wmList.value.size() == 3),
		ExpectTrue("delete watermark A0 ok", delA0.ok()),
		ExpectTrue(
			"deleted watermark A0 NotFound",
			afterDelA0.status.error == DbError::NotFound),
		ExpectTrue("delete peerA watermarks ok", delPeerA.ok()),
		ExpectTrue(
			"only peerB watermark remains",
			afterDelPeerA.ok()
				&& afterDelPeerA.value.size() == 1
				&& afterDelPeerA.value[0].peerId == peerB),
		ExpectTrue(
			"privacy rule A matches",
			ruleA.ok() && ruleA.value.payload == "{\"ghost\":true,\"archive\":false}"_q),
		ExpectTrue("2 privacy rules listed", rules.ok() && rules.value.size() == 2),
		ExpectTrue("delete rule A ok", delRuleA.ok()),
		ExpectTrue(
			"deleted rule A NotFound",
			missingRuleA.status.error == DbError::NotFound),
	});
}

[[nodiscard]] QString CheckHiddenParticipantsCrudPaginationAndLru() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	auto db = LocalDatabase();
	if (const auto s = db.open(
			tempDir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("hidden-participant-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}

	const auto channelA = uint64(90001);
	const auto channelB = uint64(90002);

	const auto initial = std::vector<HiddenParticipantRecord>{
		{ channelA, 101, 1000, "{\"name\":\"Alice\"}"_q },
		{ channelA, 102, 1010, "{\"name\":\"Bob\"}"_q },
		{ channelA, 103, 1020, "{\"name\":\"Carol\"}"_q },
		{ channelA, 104, 1030, "{\"name\":\"Dave\"}"_q },
		{ channelB, 201, 1005, "{\"name\":\"Eve\"}"_q },
	};
	for (const auto &rec : initial) {
		if (const auto s = db.upsertHiddenParticipant(rec); !s) {
			return u"upsert hidden participant failed: "_q + s.message;
		}
	}

	if (const auto s = db.upsertHiddenParticipant(
			{ channelA, 101, 1050, "{\"name\":\"Alice Updated\"}"_q }); !s) {
		return u"update Alice failed: "_q + s.message;
	}

	const auto foundAlice = db.findHiddenParticipant(channelA, 101);
	const auto page1 = db.listHiddenParticipants({
		.channelId = channelA,
		.limit = 2,
		.offset = 0,
	});
	const auto page2 = db.listHiddenParticipants({
		.channelId = channelA,
		.limit = 2,
		.offset = 2,
	});

	const auto evicted = db.evictHiddenParticipantsToLimit(channelA, 2);
	const auto remainingA = db.listHiddenParticipants({
		.channelId = channelA,
		.limit = 10,
	});
	const auto countB = db.countHiddenParticipants(channelB);

	const auto delDave = db.deleteHiddenParticipant(channelA, 104);
	const auto countAAfterSingle = db.countHiddenParticipants(channelA);
	const auto delChannelA = db.deleteHiddenParticipantsForChannel(channelA);
	const auto countAAfterWipe = db.countHiddenParticipants(channelA);
	const auto countTotal = db.countHiddenParticipants();

	return FirstFailure({
		ExpectTrue(
			"Alice updated",
			foundAlice.ok()
				&& foundAlice.value.lastSeenAt == 1050
				&& foundAlice.value.payload == "{\"name\":\"Alice Updated\"}"_q),
		ExpectTrue(
			"page1 returns Alice (101), Dave (104)",
			page1.ok()
				&& page1.value.size() == 2
				&& page1.value[0].userId == 101
				&& page1.value[1].userId == 104),
		ExpectTrue(
			"page2 returns Carol (103), Bob (102)",
			page2.ok()
				&& page2.value.size() == 2
				&& page2.value[0].userId == 103
				&& page2.value[1].userId == 102),
		ExpectTrue("evicted 2 from channelA", evicted.ok() && evicted.value == 2),
		ExpectTrue(
			"channelA kept Alice and Dave",
			remainingA.ok()
				&& remainingA.value.size() == 2
				&& remainingA.value[0].userId == 101
				&& remainingA.value[1].userId == 104),
		ExpectTrue("channelB untouched", countB.ok() && countB.value == 1),
		ExpectTrue("delete Dave ok", delDave.ok()),
		ExpectTrue(
			"channelA count is 1",
			countAAfterSingle.ok() && countAAfterSingle.value == 1),
		ExpectTrue("delete channelA ok", delChannelA.ok()),
		ExpectTrue(
			"channelA count is 0",
			countAAfterWipe.ok() && countAAfterWipe.value == 0),
		ExpectTrue("total count is 1", countTotal.ok() && countTotal.value == 1),
	});
}

[[nodiscard]] QString CheckNoPlaintextOnDiskDbAndWal() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto dbPath = tempDir.filePath(u"wiredgram.db"_q);
	const auto walPath = dbPath + u"-wal"_q;

	const auto markers = std::vector<QByteArray>{
		"SECRET_DELETED_MSG_MARKER_987654"_q,
		"SECRET_EDIT_REVISION_MARKER_654321"_q,
		"SECRET_GHOST_WATERMARK_MARKER_112233"_q,
		"SECRET_PRIVACY_RULE_MARKER_445566"_q,
		"SECRET_HIDDEN_PARTICIPANT_MARKER_778899"_q,
	};

	auto db = LocalDatabase();
	if (const auto s = db.open(dbPath, MakeTestCipher("disk-scan-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}
	if (!db.upsertArchivedMessage({ 10, 0, 1, 100, 200, markers[0] })
		|| !db.appendEditRevision({ 0, 10, 0, 1, 150, 250, markers[1] })
		|| !db.upsertGhostReadWatermark({ 10, 0, 300, markers[2] })
		|| !db.upsertChatPrivacyRule({ 10, 350, markers[3] })
		|| !db.upsertHiddenParticipant({ 20, 30, 400, markers[4] })) {
		return u"failed to insert sensitive test rows"_q;
	}

	auto openDbBytes = QByteArray();
	auto openWalBytes = QByteArray();
	if (!WiredGram::ReadFileBytes(dbPath, openDbBytes)) {
		return u"failed to read open db file"_q;
	}
	const auto walExistedWhileOpen = QFileInfo::exists(walPath);
	if (walExistedWhileOpen && !WiredGram::ReadFileBytes(walPath, openWalBytes)) {
		return u"failed to read open wal file"_q;
	}

	db.close();

	auto closedDbBytes = QByteArray();
	if (!WiredGram::ReadFileBytes(dbPath, closedDbBytes)) {
		return u"failed to read closed db file"_q;
	}

	auto checks = std::vector<QString>{
		ExpectTrue("wal file existed while open", walExistedWhileOpen),
		ExpectTrue("wal file non-empty while open", !openWalBytes.isEmpty()),
		ExpectTrue("closed db file non-empty", !closedDbBytes.isEmpty()),
	};
	for (const auto &marker : markers) {
		checks.push_back(ExpectTrue(
			"open db has no plaintext",
			!openDbBytes.contains(marker)));
		checks.push_back(ExpectTrue(
			"open wal has no plaintext",
			!openWalBytes.contains(marker)));
		checks.push_back(ExpectTrue(
			"closed db has no plaintext",
			!closedDbBytes.contains(marker)));
	}
	for (const auto &check : checks) {
		if (!check.isEmpty()) {
			return check;
		}
	}
	return {};
}

[[nodiscard]] QString CheckUniqueCiphertextsWrongKeyAndTamper() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto dbPath = tempDir.filePath(u"wiredgram.db"_q);
	const auto keyPrimary = MakeTestCipher("same-local-key-across-passcode-wrap"_q);
	const auto keyWrong = MakeTestCipher("completely-different-local-key"_q);
	const auto repeated = "IDENTICAL_SENSITIVE_TEXT_REPEAT"_q;

	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, keyPrimary); !s) {
			return u"open failed: "_q + s.message;
		}
		if (!db.upsertArchivedMessage({ 1, 0, 10, 100, 200, repeated })
			|| !db.upsertArchivedMessage({ 1, 0, 11, 101, 201, repeated })
			|| !db.appendEditRevision({ 0, 1, 0, 10, 120, 220, repeated })
			|| !db.upsertGhostReadWatermark({ 1, 0, 300, repeated })
			|| !db.upsertChatPrivacyRule({ 1, 301, repeated })
			|| !db.upsertHiddenParticipant({ 50, 77, 400, repeated })) {
			return u"failed to populate test rows"_q;
		}
		db.close();
	}

	auto blob10 = QByteArray();
	auto blob11 = QByteArray();
	{
		sqlite3 *raw = nullptr;
		if (sqlite3_open(dbPath.toUtf8().constData(), &raw) != SQLITE_OK) {
			return u"raw sqlite3_open failed"_q;
		}
		const auto closeRaw = gsl::finally([&] {
			sqlite3_close(raw);
		});
		sqlite3_stmt *stmt = nullptr;
		if (sqlite3_prepare_v2(
				raw,
				"SELECT msg_id, payload FROM archived_messages "
				"WHERE peer_id = 1 ORDER BY msg_id ASC;",
				-1,
				&stmt,
				nullptr) != SQLITE_OK) {
			return u"failed to prepare raw blob select"_q;
		}
		const auto fin = gsl::finally([&] {
			sqlite3_finalize(stmt);
		});
		while (sqlite3_step(stmt) == SQLITE_ROW) {
			const auto msgId = sqlite3_column_int64(stmt, 0);
			const auto ptr = static_cast<const char*>(
				sqlite3_column_blob(stmt, 1));
			const auto len = sqlite3_column_bytes(stmt, 1);
			auto blob = QByteArray(ptr, len);
			if (msgId == 10) {
				blob10 = std::move(blob);
			} else if (msgId == 11) {
				blob11 = std::move(blob);
			}
		}
	}

	auto wrongMsg = DbError::None;
	auto wrongList = DbError::None;
	auto wrongRev = DbError::None;
	auto wrongWm = DbError::None;
	auto wrongRule = DbError::None;
	auto wrongHp = DbError::None;
	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, keyWrong); !s) {
			return u"open with wrong key failed: "_q + s.message;
		}
		wrongMsg = db.findArchivedMessage(1, 10).status.error;
		wrongList = db.listArchivedMessages({ .peerId = 1 }).status.error;
		wrongRev = db.listEditRevisions(1, 10).status.error;
		wrongWm = db.findGhostReadWatermark(1, 0).status.error;
		wrongRule = db.findChatPrivacyRule(1).status.error;
		wrongHp = db.findHiddenParticipant(50, 77).status.error;
		db.close();
	}

	auto sameKeyMsgOk = false;
	auto sameKeyHpOk = false;
	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, keyPrimary); !s) {
			return u"reopen with same key failed: "_q + s.message;
		}
		const auto msg = db.findArchivedMessage(1, 10);
		const auto hp = db.findHiddenParticipant(50, 77);
		sameKeyMsgOk = msg.ok() && (msg.value.payload == repeated);
		sameKeyHpOk = hp.ok() && (hp.value.payload == repeated);
		db.close();
	}

	{
		auto corrupted = blob10;
		corrupted[corrupted.size() / 2] = char(
			corrupted[corrupted.size() / 2] ^ 0xFF);
		sqlite3 *raw = nullptr;
		if (sqlite3_open(dbPath.toUtf8().constData(), &raw) != SQLITE_OK) {
			return u"raw sqlite3_open for tamper failed"_q;
		}
		const auto closeRaw = gsl::finally([&] {
			sqlite3_close(raw);
		});
		sqlite3_stmt *stmt = nullptr;
		if (sqlite3_prepare_v2(
				raw,
				"UPDATE archived_messages SET payload = ?1 "
				"WHERE peer_id = 1 AND msg_id = 10;",
				-1,
				&stmt,
				nullptr) != SQLITE_OK) {
			return u"prepare tamper update failed"_q;
		}
		const auto fin = gsl::finally([&] {
			sqlite3_finalize(stmt);
		});
		sqlite3_bind_blob(
			stmt,
			1,
			corrupted.constData(),
			int(corrupted.size()),
			SQLITE_TRANSIENT);
		if (sqlite3_step(stmt) != SQLITE_DONE) {
			return u"tamper update step failed"_q;
		}
	}

	auto corruptErr = DbError::None;
	auto untouchedOk = false;
	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, keyPrimary); !s) {
			return u"reopen after tamper failed: "_q + s.message;
		}
		corruptErr = db.findArchivedMessage(1, 10).status.error;
		const auto untouched = db.findArchivedMessage(1, 11);
		untouchedOk = untouched.ok() && (untouched.value.payload == repeated);
		db.close();
	}

	return FirstFailure({
		ExpectTrue("both raw blobs populated", !blob10.isEmpty() && !blob11.isEmpty()),
		ExpectTrue("identical plaintexts produce distinct blobs", blob10 != blob11),
		ExpectTrue("wrong key archived msg fails", wrongMsg == DbError::DecryptionFailed),
		ExpectTrue("wrong key archived list fails", wrongList == DbError::DecryptionFailed),
		ExpectTrue("wrong key edit revisions fail", wrongRev == DbError::DecryptionFailed),
		ExpectTrue("wrong key ghost watermark fails", wrongWm == DbError::DecryptionFailed),
		ExpectTrue("wrong key privacy rule fails", wrongRule == DbError::DecryptionFailed),
		ExpectTrue("wrong key hidden participant fails", wrongHp == DbError::DecryptionFailed),
		ExpectTrue("same key reopen reads archived msg", sameKeyMsgOk),
		ExpectTrue("same key reopen reads hidden participant", sameKeyHpOk),
		ExpectTrue("corrupted blob fails explicitly", corruptErr == DbError::DecryptionFailed),
		ExpectTrue("untouched row still decrypts", untouchedOk),
	});
}

[[nodiscard]] QString CheckRemoveFilesAndDomainCleanup() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto tdataDir = tempDir.filePath(u"tdata"_q);
	const auto slot0Db = tdataDir + u"/user_data/wiredgram.db"_q;
	const auto slot1Db = tdataDir + u"/user_data#2/wiredgram.db"_q;
	const auto slot6Db = tdataDir + u"/user_data#7/wiredgram.db"_q;
	const auto otherDb = tdataDir + u"/user_other/wiredgram.db"_q;
	const auto settingsJson = tdataDir + u"/wiredgram_settings.json"_q;

	const auto seedDbWithSidecars = [](const QString &dbPath) {
		auto db = LocalDatabase();
		if (!db.open(dbPath, MakeTestCipher("cleanup-key"_q))) {
			return false;
		}
		if (!db.upsertArchivedMessage({ 1, 0, 1, 10, 20, "payload"_q })) {
			return false;
		}
		db.close();
		return WiredGram::WriteFileAtomic(dbPath + u"-wal"_q, "wal-bytes"_q)
			&& WiredGram::WriteFileAtomic(dbPath + u"-shm"_q, "shm-bytes"_q);
	};

	if (!seedDbWithSidecars(slot0Db)
		|| !seedDbWithSidecars(slot1Db)
		|| !seedDbWithSidecars(slot6Db)
		|| !seedDbWithSidecars(otherDb)
		|| !WiredGram::WriteFileAtomic(settingsJson, "{\"version\":1}"_q)) {
		return u"failed to seed cleanup fixture"_q;
	}

	const auto removeSingle = LocalDatabase::RemoveFiles(slot0Db);
	const auto slot0Gone = !QFileInfo::exists(slot0Db)
		&& !QFileInfo::exists(slot0Db + u"-wal"_q)
		&& !QFileInfo::exists(slot0Db + u"-shm"_q);
	const auto slot1StillThere = QFileInfo::exists(slot1Db);

	if (!seedDbWithSidecars(slot0Db)) {
		return u"failed to re-seed slot0"_q;
	}
	const auto removeDomain = LocalDatabase::RemoveDomainDatabases(
		tdataDir,
		u"data"_q);

	const auto allDomainGone = !QFileInfo::exists(slot0Db)
		&& !QFileInfo::exists(slot0Db + u"-wal"_q)
		&& !QFileInfo::exists(slot0Db + u"-shm"_q)
		&& !QFileInfo::exists(slot1Db)
		&& !QFileInfo::exists(slot1Db + u"-wal"_q)
		&& !QFileInfo::exists(slot1Db + u"-shm"_q)
		&& !QFileInfo::exists(slot6Db)
		&& !QFileInfo::exists(slot6Db + u"-wal"_q)
		&& !QFileInfo::exists(slot6Db + u"-shm"_q);

	return FirstFailure({
		ExpectTrue("RemoveFiles succeeded", removeSingle.ok()),
		ExpectTrue("slot0 db and sidecars removed", slot0Gone),
		ExpectTrue("slot1 untouched by slot0 remove", slot1StillThere),
		ExpectTrue("RemoveDomainDatabases succeeded", removeDomain.ok()),
		ExpectTrue("all domain slot dbs and sidecars removed", allDomainGone),
		ExpectTrue("other domain db untouched", QFileInfo::exists(otherDb)),
		ExpectTrue("settings json untouched", QFileInfo::exists(settingsJson)),
	});
}

[[nodiscard]] QString CheckEdgeCasesAndErrorHandling() {
	auto closedDb = LocalDatabase();
	const auto closedFind = closedDb.findArchivedMessage(1, 1);
	const auto closedUpsert = closedDb.upsertHiddenParticipant({ 1, 2, 3, "x"_q });
	const auto invalidOpen = closedDb.open(QString(), nullptr);
	const auto invalidRemove = LocalDatabase::RemoveFiles(QString());

	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	auto db = LocalDatabase();
	if (const auto s = db.open(
			tempDir.filePath(u"edge.db"_q),
			MakeTestCipher("edge-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}
	if (!db.upsertArchivedMessage({ 1, 0, 1, 100, 500, "old"_q })
		|| !db.upsertArchivedMessage({ 1, 0, 2, 101, 1500, "new"_q })
		|| !db.appendEditRevision({ 0, 1, 0, 1, 10, 100, "r1"_q })
		|| !db.appendEditRevision({ 0, 1, 0, 1, 20, 200, "r2"_q })
		|| !db.appendEditRevision({ 0, 1, 0, 1, 30, 300, "r3"_q })
		|| !db.upsertHiddenParticipant({ 7, 1, 100, "u1"_q })
		|| !db.upsertHiddenParticipant({ 7, 2, 200, "u2"_q })
		|| !db.upsertHiddenParticipant({ 7, 3, 300, "u3"_q })) {
		return u"seed failed"_q;
	}

	const auto evictedOlder = db.evictArchivedMessagesOlderThan(1000);
	const auto evictedRevs = db.evictEditRevisionsToLimit(1);
	const auto delMsgRevs = db.deleteEditRevisionsForMessage(1, 1);
	const auto remainingRevs = db.listEditRevisions(1, 1);
	const auto beforeHp = db.listHiddenParticipants({
		.channelId = 7,
		.beforeLastSeenAt = 250,
		.limit = 10,
	});

	auto failingCipher = std::make_shared<BlockPayloadCipher>(
		[](const void *, void *, uint32, const void *) { return false; },
		[](const void *, void *, uint32, const void *) { return false; });
	auto failDb = LocalDatabase();
	if (const auto s = failDb.open(
			tempDir.filePath(u"fail_cipher.db"_q),
			failingCipher); !s) {
		return u"open failDb failed: "_q + s.message;
	}
	const auto encFail = failDb.upsertArchivedMessage({ 1, 0, 1, 1, 1, "a"_q });

	return FirstFailure({
		ExpectTrue("closed find NotOpen", closedFind.status.error == DbError::NotOpen),
		ExpectTrue("closed upsert NotOpen", closedUpsert.error == DbError::NotOpen),
		ExpectTrue("invalid open InvalidArgument", invalidOpen.error == DbError::InvalidArgument),
		ExpectTrue("invalid remove InvalidArgument", invalidRemove.error == DbError::InvalidArgument),
		ExpectTrue("evict archived older than deleted 1", evictedOlder.ok() && evictedOlder.value == 1),
		ExpectTrue("evict revisions to limit deleted 2", evictedRevs.ok() && evictedRevs.value == 2),
		ExpectTrue("delete revisions for message ok", delMsgRevs.ok()),
		ExpectTrue("0 revisions remain", remainingRevs.ok() && remainingRevs.value.empty()),
		ExpectTrue(
			"beforeLastSeenAt returns u2 then u1",
			beforeHp.ok()
				&& beforeHp.value.size() == 2
				&& beforeHp.value[0].userId == 2
				&& beforeHp.value[1].userId == 1),
		ExpectTrue("failing cipher returns EncryptionFailed", encFail.error == DbError::EncryptionFailed),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{
			"cipher.round-trip-and-authenticity",
			CheckCipherRoundTripAndAuthenticity,
		},
		{
			"db.open-wal-and-migrations",
			CheckOpenWalAndMigrations,
		},
		{
			"archive.messages-crud-pagination-eviction",
			CheckArchivedMessagesCrudPaginationAndEviction,
		},
		{
			"archive.edit-revisions-crud-pagination-eviction",
			CheckEditRevisionsCrudPaginationAndEviction,
		},
		{
			"ghost.watermarks-and-privacy-rules-crud",
			CheckGhostModeMetadataCrud,
		},
		{
			"hidden-participants.crud-pagination-lru",
			CheckHiddenParticipantsCrudPaginationAndLru,
		},
		{
			"security.no-plaintext-on-disk-db-and-wal",
			CheckNoPlaintextOnDiskDbAndWal,
		},
		{
			"security.unique-ciphertexts-wrong-key-and-tamper",
			CheckUniqueCiphertextsWrongKeyAndTamper,
		},
		{
			"lifecycle.remove-files-and-domain-cleanup",
			CheckRemoveFilesAndDomainCleanup,
		},
		{
			"db.edge-cases-and-error-handling",
			CheckEdgeCasesAndErrorHandling,
		},
	};
}

} // namespace

int main() {
	return Test::NamedChecks::Run(Checks());
}
