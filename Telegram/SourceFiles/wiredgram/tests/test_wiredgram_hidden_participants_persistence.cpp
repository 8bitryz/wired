/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_hidden_participants_persistence.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <rpl/lifetime.h>

#include <array>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::BlockPayloadCipher;
using WiredGram::DeserializeHiddenParticipantPayload;
using WiredGram::HiddenParticipantChange;
using WiredGram::HiddenParticipantChannelScope;
using WiredGram::HiddenParticipantEntry;
using WiredGram::HiddenParticipantHydrationDecision;
using WiredGram::HiddenParticipantLiveUser;
using WiredGram::HiddenParticipantObservation;
using WiredGram::HiddenParticipantProfile;
using WiredGram::HiddenParticipantRecord;
using WiredGram::HiddenParticipantsStore;
using WiredGram::HiddenParticipantSource;
using WiredGram::HiddenParticipantUserHydrator;
using WiredGram::HiddenParticipantUserLoadState;
using WiredGram::HydrateAllHiddenParticipants;
using WiredGram::IsValidHiddenParticipantAccessHash;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;
using WiredGram::SerializeHiddenParticipantPayload;
using WiredGram::Settings;
using WiredGram::SqlHiddenParticipantsPersistence;

constexpr auto kChannelA = uint64(70001);
constexpr auto kChannelB = uint64(70002);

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

[[nodiscard]] HiddenParticipantChannelScope HiddenScope(
		uint64 channelId = kChannelA) {
	return {
		.channelId = channelId,
		.isMegagroup = true,
		.canViewMembers = false,
	};
}

[[nodiscard]] HiddenParticipantObservation MakeObservation(
		uint64 channelId,
		uint64 userId,
		int64 seenAt,
		uint64 accessHash,
		QString firstName,
		QString lastName,
		QString username,
		HiddenParticipantSource source = HiddenParticipantSource::MessageAuthor) {
	return {
		.scope = HiddenScope(channelId),
		.userId = userId,
		.source = source,
		.seenAt = seenAt,
		.profile = {
			.accessHash = accessHash,
			.firstName = std::move(firstName),
			.lastName = std::move(lastName),
			.username = std::move(username),
		},
	};
}

[[nodiscard]] QByteArray ReadDatabaseRawBytes(const QString &dbPath) {
	auto combined = QByteArray();
	const auto paths = std::array<QString, 2>{
		dbPath,
		dbPath + u"-wal"_q,
	};
	for (const auto &path : paths) {
		auto file = QFile(path);
		if (file.exists() && file.open(QIODevice::ReadOnly)) {
			combined.append(file.readAll());
		}
	}
	return combined;
}

[[nodiscard]] QByteArray Uint64BytesLe(uint64 value) {
	auto out = QByteArray(8, Qt::Uninitialized);
	for (auto i = 0; i < 8; ++i) {
		out[i] = char((value >> (i * 8)) & 0xFF);
	}
	return out;
}

[[nodiscard]] QByteArray Uint64BytesBe(uint64 value) {
	auto out = QByteArray(8, Qt::Uninitialized);
	for (auto i = 0; i < 8; ++i) {
		out[7 - i] = char((value >> (i * 8)) & 0xFF);
	}
	return out;
}

class FakeUserHydrator final : public HiddenParticipantUserHydrator {
public:
	struct Record {
		HiddenParticipantUserLoadState state
			= HiddenParticipantUserLoadState::NotLoaded;
		HiddenParticipantProfile profile;
		int hydrateCalls = 0;
	};

	void seedUser(
			uint64 userId,
			HiddenParticipantUserLoadState state,
			HiddenParticipantProfile profile) {
		_users[userId] = Record{
			.state = state,
			.profile = std::move(profile),
		};
	}

	void applyServerFullUpdate(
			uint64 userId,
			HiddenParticipantProfile profile) {
		auto &record = _users[userId];
		record.state = HiddenParticipantUserLoadState::FullyLoaded;
		record.profile = std::move(profile);
	}

	[[nodiscard]] HiddenParticipantLiveUser inspectUser(
			uint64 userId) const override {
		const auto it = _users.find(userId);
		if (it == _users.end()) {
			return { .state = HiddenParticipantUserLoadState::NotLoaded };
		}
		return {
			.state = it->second.state,
			.profile = it->second.profile,
		};
	}

	void hydrateMinimalUser(
			uint64 userId,
			const HiddenParticipantProfile &profile) override {
		++totalHydrateCalls;
		auto &record = _users[userId];
		if (record.state != HiddenParticipantUserLoadState::NotLoaded) {
			++illegalLiveOverwrites;
			return;
		}
		record.state = HiddenParticipantUserLoadState::MinimalLoaded;
		record.profile = profile;
		++record.hydrateCalls;
	}

	[[nodiscard]] const Record *find(uint64 userId) const {
		const auto it = _users.find(userId);
		return (it != _users.end()) ? &it->second : nullptr;
	}

	int totalHydrateCalls = 0;
	int illegalLiveOverwrites = 0;

private:
	std::unordered_map<uint64, Record> _users;

};

[[nodiscard]] QString CheckPayloadCodecAndAccessHashValidation() {
	const auto entry = HiddenParticipantEntry{
		.channelId = kChannelA,
		.userId = 424242,
		.lastSeenAt = 1700001234,
		.lastSource = HiddenParticipantSource::RecentReaction,
		.profile = {
			.accessHash = 0x1122334455667788ULL,
			.firstName = u"Mélanie"_q,
			.lastName = u"Иванова"_q,
			.username = u"melanie_dev"_q,
		},
	};
	const auto encoded = SerializeHiddenParticipantPayload(entry);
	const auto decoded = DeserializeHiddenParticipantPayload(
		entry.channelId,
		entry.userId,
		entry.lastSeenAt,
		encoded);

	auto badMagic = encoded;
	badMagic[0] = 'X';
	auto badVersion = encoded;
	badVersion[4] = char(99);
	auto truncated = encoded.left(encoded.size() - 3);
	auto trailing = encoded + QByteArray("extra");

	return FirstFailure({
		ExpectTrue("roundtrip matches", decoded && (*decoded == entry)),
		ExpectTrue(
			"rejects zero access hash",
			!IsValidHiddenParticipantAccessHash(0)),
		ExpectTrue(
			"rejects inaccessible sentinel hash",
			!IsValidHiddenParticipantAccessHash(
				WiredGram::kHiddenParticipantInaccessibleAccessHash)),
		ExpectTrue(
			"accepts valid non-zero access hash",
			IsValidHiddenParticipantAccessHash(0x1122334455667788ULL)),
		ExpectTrue(
			"rejects wrong magic",
			!DeserializeHiddenParticipantPayload(
				kChannelA,
				1,
				10,
				badMagic).has_value()),
		ExpectTrue(
			"rejects wrong version",
			!DeserializeHiddenParticipantPayload(
				kChannelA,
				1,
				10,
				badVersion).has_value()),
		ExpectTrue(
			"rejects truncated payload",
			!DeserializeHiddenParticipantPayload(
				kChannelA,
				1,
				10,
				truncated).has_value()),
		ExpectTrue(
			"rejects trailing garbage",
			!DeserializeHiddenParticipantPayload(
				kChannelA,
				1,
				10,
				trailing).has_value()),
		ExpectTrue(
			"rejects zero channel or user id",
			!DeserializeHiddenParticipantPayload(0, 1, 10, encoded).has_value()
				&& !DeserializeHiddenParticipantPayload(
					kChannelA,
					0,
					10,
					encoded).has_value()),
	});
}

[[nodiscard]] QString CheckCiphertextAtRestPasscodeSurvivalAndResetWipe() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto tdataDir = dir.filePath(u"tdata"_q);
	const auto accountDir = tdataDir + u"/user_data"_q;
	QDir().mkpath(accountDir);
	const auto dbPath = accountDir + u"/wiredgram.db"_q;
	const auto localKey = QByteArray("account-local-key-persisted-0123456789");
	const auto wrongKey = QByteArray("completely-different-wrong-key-987654");

	auto settings = Settings(tdataDir + u"/wiredgram_settings.json"_q);
	settings.load();

	const auto secretAccessHash = uint64(0x9876543210FEDCBAULL);
	const auto secretFirst = u"ConfidentialAlice"_q;
	const auto secretLast = u"SecretSurname"_q;
	const auto secretUsername = u"top_secret_handle"_q;

	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, MakeTestCipher(localKey)); !s) {
			return u"open db failed: "_q + s.message;
		}
		auto persistence = SqlHiddenParticipantsPersistence(&db);
		auto store = HiddenParticipantsStore(settings);
		store.setPersistence(&persistence);
		store.observe(MakeObservation(
			kChannelA,
			555001,
			1700010000,
			secretAccessHash,
			secretFirst,
			secretLast,
			secretUsername,
			HiddenParticipantSource::ReplyHeader));
		db.close();
	}

	const auto rawDisk = ReadDatabaseRawBytes(dbPath);
	const auto accessHashDecimal = QByteArray::number(
		qulonglong(secretAccessHash));

	auto reopened = LocalDatabase();
	if (const auto s = reopened.open(dbPath, MakeTestCipher(localKey)); !s) {
		return u"reopen with same localKey failed: "_q + s.message;
	}
	const auto reloadedPersistence = SqlHiddenParticipantsPersistence(&reopened);
	const auto loaded = reloadedPersistence.loadChannel(kChannelA);
	reopened.close();

	auto wrongDb = LocalDatabase();
	if (const auto s = wrongDb.open(dbPath, MakeTestCipher(wrongKey)); !s) {
		return u"open with wrong key failed: "_q + s.message;
	}
	const auto wrongRaw = wrongDb.listHiddenParticipants({
		.channelId = kChannelA,
		.limit = 10,
	});
	wrongDb.close();

	const auto removeStatus = LocalDatabase::RemoveDomainDatabases(
		tdataDir,
		u"data"_q);
	const auto filesGone = !QFileInfo::exists(dbPath)
		&& !QFileInfo::exists(dbPath + u"-wal"_q)
		&& !QFileInfo::exists(dbPath + u"-shm"_q);

	return FirstFailure({
		ExpectTrue("raw db non-empty", !rawDisk.isEmpty()),
		ExpectTrue(
			"firstName not plaintext on disk",
			!rawDisk.contains(secretFirst.toUtf8())),
		ExpectTrue(
			"lastName not plaintext on disk",
			!rawDisk.contains(secretLast.toUtf8())),
		ExpectTrue(
			"username not plaintext on disk",
			!rawDisk.contains(secretUsername.toUtf8())),
		ExpectTrue(
			"accessHash LE bytes not plaintext on disk",
			!rawDisk.contains(Uint64BytesLe(secretAccessHash))),
		ExpectTrue(
			"accessHash BE bytes not plaintext on disk",
			!rawDisk.contains(Uint64BytesBe(secretAccessHash))),
		ExpectTrue(
			"accessHash decimal not plaintext on disk",
			!rawDisk.contains(accessHashDecimal)),
		ExpectTrue(
			"same localKey reloads snapshot without re-encryption",
			loaded.size() == 1
				&& loaded[0].userId == 555001
				&& loaded[0].lastSeenAt == 1700010000
				&& loaded[0].lastSource == HiddenParticipantSource::ReplyHeader
				&& loaded[0].profile.accessHash == secretAccessHash
				&& loaded[0].profile.firstName == secretFirst
				&& loaded[0].profile.lastName == secretLast
				&& loaded[0].profile.username == secretUsername),
		ExpectTrue(
			"wrong key rejects decryption",
			!wrongRaw.ok()
				&& wrongRaw.status.error == WiredGram::DbError::DecryptionFailed),
		ExpectTrue(
			"domain reset removes database files",
			removeStatus.ok() && filesGone),
	});
}

[[nodiscard]] QString CheckPerGroup2000LruCapAndChannelIsolation() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto settings = Settings(dir.filePath(u"settings.json"_q));
	settings.load();
	auto db = LocalDatabase();
	if (const auto s = db.open(
			dir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("lru-2000-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}
	auto persistence = SqlHiddenParticipantsPersistence(&db);
	auto store = HiddenParticipantsStore(settings);
	store.setPersistence(&persistence);

	for (auto i = 1; i <= 2050; ++i) {
		store.observe(MakeObservation(
			kChannelA,
			uint64(i),
			int64(1000 + i),
			uint64(0x100000 + i),
			u"User"_q + QString::number(i),
			u"Member"_q,
			u"user"_q + QString::number(i)));
		if (i == 500) {
			store.observe(MakeObservation(
				kChannelA,
				1,
				5000,
				uint64(0x100001),
				u"User1"_q,
				u"Promoted"_q,
				u"user1"_q));
		}
	}
	for (auto j = 1; j <= 5; ++j) {
		store.observe(MakeObservation(
			kChannelB,
			uint64(9000 + j),
			int64(2000 + j),
			uint64(0x900000 + j),
			u"Other"_q + QString::number(j),
			QString(),
			u"other"_q + QString::number(j)));
	}
	store.observe(MakeObservation(
		kChannelA,
		999999,
		500,
		uint64(0x999999),
		u"Ancient"_q,
		QString(),
		u"ancient"_q));

	const auto countA = persistence.persistedCount(kChannelA);
	const auto countB = persistence.persistedCount(kChannelB);
	const auto loadedA = persistence.loadChannel(kChannelA);
	const auto hasPromoted1 = db.findHiddenParticipant(kChannelA, 1).ok();
	const auto evicted2 = !db.findHiddenParticipant(kChannelA, 2).ok();
	const auto evicted51 = !db.findHiddenParticipant(kChannelA, 51).ok();
	const auto kept52 = db.findHiddenParticipant(kChannelA, 52).ok();
	const auto kept2050 = db.findHiddenParticipant(kChannelA, 2050).ok();
	const auto evictedAncient = !db.findHiddenParticipant(
		kChannelA,
		999999).ok();

	return FirstFailure({
		ExpectTrue("channel A capped at 2000 in SQLite", countA == 2000),
		ExpectTrue("channel B isolated with 5 rows", countB == 5),
		ExpectTrue(
			"loadChannel returns 2000 rows sorted by last_seen_at DESC",
			loadedA.size() == 2000
				&& loadedA.front().userId == 1
				&& loadedA.front().lastSeenAt == 5000
				&& loadedA[1].userId == 2050
				&& loadedA.back().userId == 52),
		ExpectTrue("promoted user 1 retained", hasPromoted1),
		ExpectTrue("oldest user 2 evicted", evicted2),
		ExpectTrue("50th oldest user 51 evicted", evicted51),
		ExpectTrue("52nd user retained at boundary", kept52),
		ExpectTrue("newest user 2050 retained", kept2050),
		ExpectTrue(
			"stale observation older than LRU floor evicted immediately",
			evictedAncient),
	});
}

[[nodiscard]] QString CheckImmediateEvictionAndLeftGroupPurge() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto dbPath = dir.filePath(u"wiredgram.db"_q);
	const auto key = QByteArray("evict-purge-key");
	auto settings = Settings(dir.filePath(u"settings.json"_q));
	settings.load();

	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, MakeTestCipher(key)); !s) {
			return u"open failed: "_q + s.message;
		}
		auto persistence = SqlHiddenParticipantsPersistence(&db);
		auto store = HiddenParticipantsStore(settings);
		store.setPersistence(&persistence);

		store.observe(MakeObservation(
			kChannelA,
			101,
			100,
			0xA101,
			u"Alice"_q,
			QString(),
			u"alice"_q));
		store.observe(MakeObservation(
			kChannelA,
			102,
			110,
			0xA102,
			u"Bob"_q,
			QString(),
			u"bob"_q));
		store.observe(MakeObservation(
			kChannelB,
			201,
			120,
			0xB201,
			u"Carol"_q,
			QString(),
			u"carol"_q));

		store.evictParticipant(kChannelA, 101, 130);
		if (persistence.persistedCount(kChannelA) != 1
			|| db.findHiddenParticipant(kChannelA, 101).ok()
			|| !db.findHiddenParticipant(kChannelA, 102).ok()) {
			return u"leave/kick eviction did not delete persisted row immediately"_q;
		}

		store.purgeChannel(kChannelA);
		if (persistence.persistedCount(kChannelA) != 0
			|| persistence.persistedCount(kChannelB) != 1) {
			return u"channel purge did not delete channel rows immediately"_q;
		}
	}

	auto reopened = LocalDatabase();
	if (const auto s = reopened.open(dbPath, MakeTestCipher(key)); !s) {
		return u"reopen failed: "_q + s.message;
	}
	auto persistence = SqlHiddenParticipantsPersistence(&reopened);
	auto store = HiddenParticipantsStore(settings);
	auto hydrator = FakeUserHydrator();
	HydrateAllHiddenParticipants(persistence, store, hydrator);

	return FirstFailure({
		ExpectTrue("channel A empty after cold restart", store.count(kChannelA) == 0),
		ExpectTrue(
			"channel B preserved after cold restart",
			store.count(kChannelB) == 1 && store.contains(kChannelB, 201)),
	});
}

[[nodiscard]] QString CheckColdStartHydrationRules() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto settings = Settings(dir.filePath(u"settings.json"_q));
	settings.load();
	auto db = LocalDatabase();
	if (const auto s = db.open(
			dir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("hydration-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}
	auto persistence = SqlHiddenParticipantsPersistence(&db);

	{
		auto writer = HiddenParticipantsStore(settings);
		writer.setPersistence(&persistence);
		writer.observe(MakeObservation(
			kChannelA,
			1,
			100,
			0x1111,
			u"StaleFull"_q,
			u"Cached"_q,
			u"stale_full"_q));
		writer.observe(MakeObservation(
			kChannelA,
			2,
			110,
			0x2222,
			u"StaleMinimal"_q,
			QString(),
			u"stale_min"_q));
		writer.observe(MakeObservation(
			kChannelA,
			3,
			120,
			0x3333,
			u"FilledMinimal"_q,
			u"FromCache"_q,
			u"filled_min"_q));
		writer.observe(MakeObservation(
			kChannelA,
			4,
			130,
			0,
			u"ZeroHash"_q,
			QString(),
			u"zero_hash"_q));
		writer.observe(MakeObservation(
			kChannelA,
			5,
			140,
			WiredGram::kHiddenParticipantInaccessibleAccessHash,
			u"InaccessibleHash"_q,
			QString(),
			u"inaccessible"_q));
		writer.observe(MakeObservation(
			kChannelA,
			6,
			150,
			0x6666,
			u"ColdStartUser"_q,
			u"Hydrated"_q,
			u"cold_user"_q));
	}

	auto hydrator = FakeUserHydrator();
	hydrator.seedUser(1, HiddenParticipantUserLoadState::FullyLoaded, {
		.accessHash = 0x9999,
		.firstName = u"FreshServer"_q,
		.lastName = u"Live"_q,
		.username = u"fresh_live"_q,
	});
	hydrator.seedUser(2, HiddenParticipantUserLoadState::MinimalLoaded, {
		.accessHash = 0x2222,
		.firstName = u"ExistingMinimal"_q,
		.lastName = QString(),
		.username = u"existing_min"_q,
	});
	hydrator.seedUser(3, HiddenParticipantUserLoadState::MinimalLoaded, {
		.accessHash = 0x3333,
		.firstName = u"MinimalClearedHandle"_q,
		.lastName = QString(),
		.username = QString(),
	});

	auto coldStore = HiddenParticipantsStore(settings);
	coldStore.setPersistence(&persistence);
	const auto stats = HydrateAllHiddenParticipants(
		persistence,
		coldStore,
		hydrator);
	const auto secondStats = HydrateAllHiddenParticipants(
		persistence,
		coldStore,
		hydrator);

	const auto *u1 = hydrator.find(1);
	const auto *u2 = hydrator.find(2);
	const auto *u3 = hydrator.find(3);
	const auto *u4 = hydrator.find(4);
	const auto *u5 = hydrator.find(5);
	const auto *u6 = hydrator.find(6);

	const auto liveSearch = coldStore.searchForChannel(kChannelA, u"fresh_live"_q);
	const auto clearedHandleSearch = coldStore.searchForChannel(
		kChannelA,
		u"filled_min"_q);
	const auto coldSearch = coldStore.searchForChannel(kChannelA, u"cold_user"_q);
	const auto merged = coldStore.mergeForChannel(kChannelA, { 900 });

	hydrator.applyServerFullUpdate(6, {
		.accessHash = 0x6666,
		.firstName = u"ServerUpdated"_q,
		.lastName = u"Fresh"_q,
		.username = u"server_fresh"_q,
	});
	const auto *u6AfterServer = hydrator.find(6);

	return FirstFailure({
		ExpectTrue("hydrated 1 channel", stats.channelsHydrated == 1),
		ExpectTrue("reused 3 live users (U1 full + U2 minimal + U3 minimal cleared)", stats.reusedLiveUsers == 3),
		ExpectTrue("hydrated 1 minimal user (U6 new)", stats.hydratedMinimalUsers == 1),
		ExpectTrue("skipped 2 invalid access hashes (U4 zero + U5 sentinel)", stats.skippedMissingAccessHash == 2),
		ExpectTrue("zero illegal live-user overwrites", hydrator.illegalLiveOverwrites == 0),
		ExpectTrue(
			"U1 fully-loaded live user untouched",
			u1 && u1->state == HiddenParticipantUserLoadState::FullyLoaded
				&& u1->hydrateCalls == 0
				&& u1->profile.firstName == u"FreshServer"_q
				&& u1->profile.username == u"fresh_live"_q),
		ExpectTrue(
			"U2 existing minimal user untouched",
			u2 && u2->state == HiddenParticipantUserLoadState::MinimalLoaded
				&& u2->hydrateCalls == 0
				&& u2->profile.firstName == u"ExistingMinimal"_q
				&& u2->profile.username == u"existing_min"_q),
		ExpectTrue(
			"U3 minimal user with cleared username reused without mutation",
			u3 && u3->state == HiddenParticipantUserLoadState::MinimalLoaded
				&& u3->hydrateCalls == 0
				&& u3->profile.accessHash == 0x3333
				&& u3->profile.firstName == u"MinimalClearedHandle"_q
				&& u3->profile.username.isEmpty()
				&& coldStore.contains(kChannelA, 3)),
		ExpectTrue(
			"U3 stale cached username not re-introduced into store",
			clearedHandleSearch.empty()),
		ExpectTrue("U4 zero-hash never constructed", u4 == nullptr && !coldStore.contains(kChannelA, 4)),
		ExpectTrue("U5 inaccessible-hash never constructed", u5 == nullptr && !coldStore.contains(kChannelA, 5)),
		ExpectTrue(
			"U6 hydrated strictly as MinimalLoaded",
			u6 && u6->hydrateCalls == 1
				&& coldStore.contains(kChannelA, 6)),
		ExpectTrue(
			"fresher server update replaces minimal record cleanly",
			u6AfterServer
				&& u6AfterServer->state == HiddenParticipantUserLoadState::FullyLoaded
				&& u6AfterServer->profile.firstName == u"ServerUpdated"_q),
		ExpectTrue(
			"live user searchable by fresh live handle",
			liveSearch.size() == 1 && liveSearch[0].userId == 1),
		ExpectTrue(
			"hydrated cold-start user searchable by cached handle",
			coldSearch.size() == 1 && coldSearch[0].userId == 6),
		ExpectTrue(
			"merged list contains admin plus 4 hydrated/live participants",
			merged.discoveredCount == 4 && merged.userIds.size() == 5),
		ExpectTrue(
			"second hydration pass is idempotent",
			secondStats.channelsHydrated == 0
				&& hydrator.totalHydrateCalls == 1),
	});
}

[[nodiscard]] QString CheckToggleOffPreservesPersistedRowsAcrossRestart() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto dbPath = dir.filePath(u"wiredgram.db"_q);
	const auto settingsPath = dir.filePath(u"settings.json"_q);
	const auto key = QByteArray("toggle-retention-key");

	{
		auto settings = Settings(settingsPath);
		settings.load();
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, MakeTestCipher(key)); !s) {
			return u"open failed: "_q + s.message;
		}
		auto persistence = SqlHiddenParticipantsPersistence(&db);
		auto store = HiddenParticipantsStore(settings);
		store.setPersistence(&persistence);

		store.observe(MakeObservation(
			kChannelA,
			301,
			500,
			0x301,
			u"RetainedOne"_q,
			QString(),
			u"retained_one"_q));
		store.observe(MakeObservation(
			kChannelA,
			302,
			510,
			0x302,
			u"RetainedTwo"_q,
			QString(),
			u"retained_two"_q));

		WiredGram::SetHiddenParticipantsEnabled(false, settings);
		const auto ignoredWhileOff = !store.observe(MakeObservation(
			kChannelA,
			303,
			520,
			0x303,
			u"IgnoredWhileOff"_q,
			QString(),
			u"ignored_off"_q));
		const auto emptyMergeWhileOff = store.mergeForChannel(kChannelA, { 1 });
		const auto emptySearchWhileOff = store.searchForChannel(
			kChannelA,
			u"retained"_q);
		if (!ignoredWhileOff
			|| emptyMergeWhileOff.discoveredCount != 0
			|| !emptySearchWhileOff.empty()
			|| persistence.persistedCount(kChannelA) != 2) {
			return u"toggle off failed to pause collection or preserve persisted rows"_q;
		}
	}

	auto restartedSettings = Settings(settingsPath);
	restartedSettings.load();
	auto restartedDb = LocalDatabase();
	if (const auto s = restartedDb.open(dbPath, MakeTestCipher(key)); !s) {
		return u"reopen failed: "_q + s.message;
	}
	auto persistence = SqlHiddenParticipantsPersistence(&restartedDb);
	auto store = HiddenParticipantsStore(restartedSettings);
	store.setPersistence(&persistence);
	auto hydrator = FakeUserHydrator();

	const auto stillDisabledOnRestart = !store.enabled();
	const auto rowsPreservedOnRestart = (persistence.persistedCount(kChannelA) == 2);

	WiredGram::SetHiddenParticipantsEnabled(true, restartedSettings);
	const auto stats = HydrateAllHiddenParticipants(
		persistence,
		store,
		hydrator);
	const auto merged = store.mergeForChannel(kChannelA, { 1 });
	const auto search = store.searchForChannel(kChannelA, u"retained"_q);

	return FirstFailure({
		ExpectTrue("toggle stays off across restart", stillDisabledOnRestart),
		ExpectTrue("persisted rows survive restart while off", rowsPreservedOnRestart),
		ExpectTrue(
			"re-enabling hydrates preserved rows",
			stats.channelsHydrated == 1 && stats.hydratedMinimalUsers == 2),
		ExpectTrue("both rows visible in merge after re-enable", merged.discoveredCount == 2),
		ExpectTrue("both rows searchable after re-enable", search.size() == 2),
	});
}

[[nodiscard]] QString CheckClearCacheWipesMemoryAndDisk() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto dbPath = dir.filePath(u"wiredgram.db"_q);
	const auto key = QByteArray("clear-cache-key");
	auto settings = Settings(dir.filePath(u"settings.json"_q));
	settings.load();

	auto clearedEvents = 0;
	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, MakeTestCipher(key)); !s) {
			return u"open failed: "_q + s.message;
		}
		auto persistence = SqlHiddenParticipantsPersistence(&db);
		auto store = HiddenParticipantsStore(settings);
		store.setPersistence(&persistence);

		auto lifetime = rpl::lifetime();
		store.changes() | rpl::on_next([&](const HiddenParticipantChange &c) {
			if (c.kind == HiddenParticipantChange::Kind::ClearedAll) {
				++clearedEvents;
			}
		}, lifetime);

		store.observe(MakeObservation(
			kChannelA,
			401,
			100,
			0x401,
			u"Alpha"_q,
			QString(),
			u"alpha"_q));
		store.observe(MakeObservation(
			kChannelB,
			402,
			200,
			0x402,
			u"Beta"_q,
			QString(),
			u"beta"_q));

		store.clearAll();

		if (store.count(kChannelA) != 0
			|| store.count(kChannelB) != 0
			|| persistence.persistedCount() != 0
			|| !persistence.loadChannelIds().empty()) {
			return u"clearAll did not wipe both memory and SQLite"_q;
		}
	}

	auto reopened = LocalDatabase();
	if (const auto s = reopened.open(dbPath, MakeTestCipher(key)); !s) {
		return u"reopen failed: "_q + s.message;
	}
	auto persistence = SqlHiddenParticipantsPersistence(&reopened);
	auto store = HiddenParticipantsStore(settings);
	auto hydrator = FakeUserHydrator();
	const auto stats = HydrateAllHiddenParticipants(
		persistence,
		store,
		hydrator);

	return FirstFailure({
		ExpectTrue("ClearedAll event emitted", clearedEvents == 1),
		ExpectTrue("reopened DB has zero persisted rows", persistence.persistedCount() == 0),
		ExpectTrue(
			"cold start after clear hydrates nothing",
			stats.channelsHydrated == 0
				&& stats.hydratedMinimalUsers == 0
				&& store.count(kChannelA) == 0
				&& store.count(kChannelB) == 0),
	});
}

[[nodiscard]] QString CheckMalformedRowSkippedGracefully() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto db = LocalDatabase();
	if (const auto s = db.open(
			dir.filePath(u"wiredgram.db"_q),
			MakeTestCipher("corrupt-row-key"_q)); !s) {
		return u"open failed: "_q + s.message;
	}
	auto persistence = SqlHiddenParticipantsPersistence(&db);
	persistence.onUpsert({
		.channelId = kChannelA,
		.userId = 701,
		.lastSeenAt = 200,
		.lastSource = HiddenParticipantSource::MessageAuthor,
		.profile = {
			.accessHash = 0x701,
			.firstName = u"Valid"_q,
			.lastName = QString(),
			.username = u"valid_user"_q,
		},
	});
	if (const auto s = db.upsertHiddenParticipant({
			.channelId = kChannelA,
			.userId = 702,
			.lastSeenAt = 300,
			.payload = QByteArray("not-a-valid-wgh1-payload"),
		}); !s) {
		return u"failed to insert corrupt row: "_q + s.message;
	}

	const auto loaded = persistence.loadChannel(kChannelA);
	return FirstFailure({
		ExpectTrue("valid row returned and corrupt row skipped", loaded.size() == 1 && loaded[0].userId == 701),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		Check{
			"payload_codec_and_access_hash_validation",
			CheckPayloadCodecAndAccessHashValidation,
		},
		Check{
			"ciphertext_at_rest_passcode_survival_and_reset_wipe",
			CheckCiphertextAtRestPasscodeSurvivalAndResetWipe,
		},
		Check{
			"per_group_2000_lru_cap_and_channel_isolation",
			CheckPerGroup2000LruCapAndChannelIsolation,
		},
		Check{
			"immediate_eviction_and_left_group_purge",
			CheckImmediateEvictionAndLeftGroupPurge,
		},
		Check{
			"cold_start_hydration_rules",
			CheckColdStartHydrationRules,
		},
		Check{
			"toggle_off_preserves_persisted_rows_across_restart",
			CheckToggleOffPreservesPersistedRowsAcrossRestart,
		},
		Check{
			"clear_cache_wipes_memory_and_disk",
			CheckClearCacheWipesMemoryAndDisk,
		},
		Check{
			"malformed_row_skipped_gracefully",
			CheckMalformedRowSkippedGracefully,
		},
	});
}
