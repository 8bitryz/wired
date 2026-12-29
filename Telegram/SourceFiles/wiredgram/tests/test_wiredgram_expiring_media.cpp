/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_expiring_media.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <array>
#include <memory>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::BlockPayloadCipher;
using WiredGram::DbError;
using WiredGram::ExpiringMediaArchive;
using WiredGram::ExpiringMediaKind;
using WiredGram::ExpiringMediaLimits;
using WiredGram::ExpiringMediaMetadata;
using WiredGram::ExpiringStoreOutcome;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;
using WiredGram::Settings;

constexpr auto kAccount = Settings::AccountId(3003);
constexpr auto kPeerA = uint64(7001);
constexpr auto kPeerB = uint64(7002);
constexpr auto kTopicId = int64(17);
constexpr auto kBaseTime = int64(1'710'000'000);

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

struct TestEnv {
	QTemporaryDir dir;
	Settings settings;
	LocalDatabase database;
	QString dbPath;
	QString mediaDir;

	[[nodiscard]] bool open(const QByteArray &key) {
		if (!dir.isValid()) {
			return false;
		}
		settings.setPath(dir.filePath(u"wiredgram_settings.json"_q));
		dbPath = dir.filePath(u"user_data/wiredgram.db"_q);
		mediaDir = dir.filePath(
			u"user_data/"_q + ExpiringMediaArchive::StorageDirName());
		return database.open(dbPath, MakeTestCipher(key)).ok();
	}
};

[[nodiscard]] int CountBlobFiles(const QString &mediaDir) {
	const auto dir = QDir(mediaDir);
	if (!dir.exists()) {
		return 0;
	}
	return int(dir.entryList(
		{ u"*.wgt"_q },
		QDir::Files | QDir::NoDotAndDotDot).size());
}

[[nodiscard]] bool AnyFileContainsBytes(
		const QString &rootDir,
		const QByteArray &needle) {
	auto it = QDirIterator(
		rootDir,
		QDir::Files | QDir::Hidden,
		QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const auto path = it.next();
		if (path.toUtf8().contains(needle)) {
			return true;
		}
		auto file = QFile(path);
		if (file.open(QIODevice::ReadOnly)
			&& file.readAll().contains(needle)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] ExpiringMediaMetadata MakeMeta(
		uint64 peerId,
		int64 msgId,
		ExpiringMediaKind kind,
		int64 ttlSeconds,
		const QString &mimeType,
		const QString &fileName,
		bool expired = false) {
	return ExpiringMediaMetadata{
		.peerId = peerId,
		.topicId = kTopicId,
		.msgId = msgId,
		.mediaKind = kind,
		.ttlSeconds = ttlSeconds,
		.expired = expired,
		.mimeType = mimeType,
		.fileName = fileName,
		.rawMtpMedia = QByteArray("RAW-MTP-MEDIA-SENTINEL-"
			+ QByteArray::number(msgId)),
	};
}

[[nodiscard]] QString CheckOptInDefaultOffAndTogglePersistence() {
	auto env = TestEnv();
	if (!env.open("expiring-default-key")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);

	auto observedValues = std::vector<bool>();
	auto lifetime = rpl::lifetime();
	archive.saveExpiringMediaValue(
	) | rpl::on_next([&](bool value) {
		observedValues.push_back(value);
	}, lifetime);

	const auto defaultOff = !archive.saveExpiringMedia();
	const auto blocked = archive.storeMedia(
		MakeMeta(
			kPeerA,
			101,
			ExpiringMediaKind::Photo,
			ExpiringMediaArchive::kSingleViewTtlSeconds,
			u"image/jpeg"_q,
			u"view_once.jpg"_q),
		QByteArray("secret-view-once-photo"),
		kBaseTime);
	const auto zeroFilesWhileOff = (CountBlobFiles(env.mediaDir) == 0)
		&& !QFileInfo::exists(env.mediaDir);
	const auto zeroRowsWhileOff = (archive.count().value == 0);

	const auto setOk = archive.setSaveExpiringMedia(true);
	const auto saved = env.settings.save();
	auto reloadedSettings = Settings(env.settings.path());
	const auto loaded = reloadedSettings.load();
	auto reloadedArchive = ExpiringMediaArchive(
		reloadedSettings,
		kAccount,
		&env.database,
		env.mediaDir);

	return FirstFailure({
		ExpectTrue("opt-in default is OFF", defaultOff),
		ExpectTrue(
			"storeMedia blocked when OFF",
			blocked.outcome == ExpiringStoreOutcome::Disabled),
		ExpectTrue("no blob files written when OFF", zeroFilesWhileOff),
		ExpectTrue("no DB rows written when OFF", zeroRowsWhileOff),
		ExpectTrue("setSaveExpiringMedia succeeded", setOk),
		ExpectTrue("enabled state updated", archive.saveExpiringMedia()),
		ExpectTrue(
			"reactive stream emitted false then true",
			observedValues == std::vector<bool>({ false, true })),
		ExpectTrue("settings saved to disk", saved),
		ExpectTrue("settings reloaded cleanly", loaded.ok()),
		ExpectTrue(
			"reloaded archive remembers ON setting",
			reloadedArchive.saveExpiringMedia()),
	});
}

[[nodiscard]] QString CheckEncryptedRoundTripAndReload() {
	auto env = TestEnv();
	if (!env.open("expiring-roundtrip-key")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	archive.setSaveExpiringMedia(true);

	const auto photoBytes = QByteArray("VIEW-ONCE-PHOTO-PAYLOAD-1234567890");
	const auto videoBytes = QByteArray("TIMED-TTL-VIDEO-PAYLOAD-ABCDEFGHIJ");
	const auto storedPhoto = archive.storeMedia(
		MakeMeta(
			kPeerA,
			201,
			ExpiringMediaKind::Photo,
			ExpiringMediaArchive::kSingleViewTtlSeconds,
			u"image/jpeg"_q,
			u"secret_photo.jpg"_q),
		photoBytes,
		kBaseTime + 10);
	const auto storedVideo = archive.storeMedia(
		MakeMeta(
			kPeerA,
			202,
			ExpiringMediaKind::Video,
			15,
			u"video/mp4"_q,
			u"secret_video.mp4"_q),
		videoBytes,
		kBaseTime + 20);
	const auto markedPhoto = archive.markExpired(kPeerA, 201, kBaseTime + 30);

	// Storing metadata-only update must preserve existing encrypted blob.
	const auto metadataRefresh = archive.storeMedia(
		MakeMeta(
			kPeerA,
			201,
			ExpiringMediaKind::Photo,
			ExpiringMediaArchive::kSingleViewTtlSeconds,
			u"image/jpeg"_q,
			u"secret_photo.jpg"_q,
			true),
		QByteArrayView(),
		kBaseTime + 35);

	// Metadata-only expired auto-delete message (no media blob).
	auto textOnlyMeta = MakeMeta(
		kPeerA,
		203,
		ExpiringMediaKind::None,
		0,
		QString(),
		QString(),
		true);
	textOnlyMeta.rawMtpMedia.clear();
	const auto markedTextOnly = archive.markExpired(
		kPeerA,
		203,
		kBaseTime + 40,
		textOnlyMeta);

	env.database.close();
	if (!env.database.open(env.dbPath, MakeTestCipher("expiring-roundtrip-key"))) {
		return u"failed to reopen database"_q;
	}
	auto reopened = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);

	const auto readPhoto = reopened.readMedia(kPeerA, 201, kBaseTime + 50);
	const auto readVideo = reopened.readMedia(kPeerA, 202, kBaseTime + 55);
	const auto readTextOnly = reopened.readMedia(kPeerA, 203, kBaseTime + 60);

	return FirstFailure({
		ExpectTrue("photo stored", storedPhoto.ok()),
		ExpectTrue("video stored", storedVideo.ok()),
		ExpectTrue("photo marked expired", markedPhoto.ok()),
		ExpectTrue("metadata refresh succeeded", metadataRefresh.ok()),
		ExpectTrue("metadata-only expired stored", markedTextOnly.ok()),
		ExpectTrue("reopened has photo entry", reopened.hasEntry(kPeerA, 201)),
		ExpectTrue("reopened has photo blob", reopened.hasBlob(kPeerA, 201)),
		ExpectTrue("reopened photo is expired", reopened.isExpired(kPeerA, 201)),
		ExpectTrue("reopened video not expired", !reopened.isExpired(kPeerA, 202)),
		ExpectTrue(
			"reopened text-only expired without blob",
			reopened.hasEntry(kPeerA, 203)
				&& !reopened.hasBlob(kPeerA, 203)
				&& reopened.isExpired(kPeerA, 203)),
		ExpectTrue("read photo ok", readPhoto.ok()),
		ExpectTrue("photo bytes round-trip", readPhoto.mediaBytes == photoBytes),
		ExpectTrue(
			"photo metadata preserved",
			readPhoto.metadata.mediaKind == ExpiringMediaKind::Photo
				&& readPhoto.metadata.ttlSeconds
					== ExpiringMediaArchive::kSingleViewTtlSeconds
				&& readPhoto.metadata.expired
				&& readPhoto.metadata.expiredAt == kBaseTime + 30
				&& readPhoto.metadata.mimeType == u"image/jpeg"_q
				&& readPhoto.metadata.fileName == u"secret_photo.jpg"_q
				&& readPhoto.metadata.rawMtpMedia
					== QByteArray("RAW-MTP-MEDIA-SENTINEL-201")
				&& readPhoto.metadata.lastAccessedAt == kBaseTime + 50),
		ExpectTrue("read video ok", readVideo.ok()),
		ExpectTrue("video bytes round-trip", readVideo.mediaBytes == videoBytes),
		ExpectTrue("read text-only ok", readTextOnly.ok()),
		ExpectTrue("text-only bytes empty", readTextOnly.mediaBytes.isEmpty()),
		ExpectTrue("two encrypted blob files exist", CountBlobFiles(env.mediaDir) == 2),
		ExpectTrue(
			"totalBytes matches sum of media blobs",
			reopened.totalBytes().value
				== int64(photoBytes.size() + videoBytes.size())),
	});
}

[[nodiscard]] QString CheckDiskConfidentialityAndWrongKeyFailure() {
	auto env = TestEnv();
	if (!env.open("confidential-account-key-A")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	archive.setSaveExpiringMedia(true);

	const auto mediaSentinel = QByteArray("TOP-SECRET-TTL-MEDIA-BYTES-987654321");
	const auto fileNameSentinel = QByteArray("ultra_private_passport_scan.jpg");
	const auto mimeSentinel = QByteArray("image/x-wiredgram-secret-mime");
	const auto mtpSentinel = QByteArray("MTP-SECRET-DESCRIPTOR-XYZ");

	auto meta = ExpiringMediaMetadata{
		.peerId = kPeerA,
		.topicId = kTopicId,
		.msgId = 301,
		.mediaKind = ExpiringMediaKind::Photo,
		.ttlSeconds = 10,
		.mimeType = QString::fromLatin1(mimeSentinel),
		.fileName = QString::fromLatin1(fileNameSentinel),
		.rawMtpMedia = mtpSentinel,
	};
	const auto stored = archive.storeMedia(meta, mediaSentinel, kBaseTime);
	if (!stored) {
		return u"storeMedia failed: "_q + stored.errorMessage;
	}

	// Scan every file in the entire temporary account directory (DB, WAL, SHM, blobs).
	const auto accountDir = env.dir.filePath(u"user_data"_q);
	const auto leakMedia = AnyFileContainsBytes(accountDir, mediaSentinel);
	const auto leakFileName = AnyFileContainsBytes(accountDir, fileNameSentinel);
	const auto leakMime = AnyFileContainsBytes(accountDir, mimeSentinel);
	const auto leakMtp = AnyFileContainsBytes(accountDir, mtpSentinel);

	// Wrong key on both DB and blob cipher must fail cleanly.
	env.database.close();
	if (!env.database.open(env.dbPath, MakeTestCipher("wrong-account-key-B"))) {
		return u"failed to reopen database with wrong key"_q;
	}
	auto wrongKeyArchive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	const auto wrongMeta = wrongKeyArchive.findMetadata(kPeerA, 301);
	const auto wrongRead = wrongKeyArchive.readMedia(kPeerA, 301);

	// Correct DB key, wrong blob key must also fail cleanly.
	env.database.close();
	if (!env.database.open(env.dbPath, MakeTestCipher("confidential-account-key-A"))) {
		return u"failed to reopen database with right key"_q;
	}
	auto wrongBlobKeyArchive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir,
		MakeTestCipher("wrong-blob-key-C"));
	const auto wrongBlobRead = wrongBlobKeyArchive.readMedia(kPeerA, 301);

	// Tampering with ciphertext on disk must fail integrity check.
	const auto blobPath = QDir(env.mediaDir).filePath(
		stored.metadata.blobId + u".wgt"_q);
	auto blobFile = QFile(blobPath);
	if (!blobFile.open(QIODevice::ReadWrite)) {
		return u"failed to open encrypted blob for tamper test"_q;
	}
	auto cipherBytes = blobFile.readAll();
	cipherBytes[cipherBytes.size() - 1] ^= 0x55;
	blobFile.seek(0);
	blobFile.write(cipherBytes);
	blobFile.close();

	auto rightKeyArchive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	const auto tamperedRead = rightKeyArchive.readMedia(kPeerA, 301);

	return FirstFailure({
		ExpectTrue("zero media plaintext bytes on disk", !leakMedia),
		ExpectTrue("zero filename plaintext bytes on disk", !leakFileName),
		ExpectTrue("zero mime plaintext bytes on disk", !leakMime),
		ExpectTrue("zero MTP plaintext bytes on disk", !leakMtp),
		ExpectTrue(
			"wrong DB key fails metadata decrypt",
			wrongMeta.status.error == DbError::DecryptionFailed),
		ExpectTrue(
			"wrong DB key fails media read",
			wrongRead.status.error == DbError::DecryptionFailed),
		ExpectTrue(
			"wrong blob key fails media decrypt",
			wrongBlobRead.status.error == DbError::DecryptionFailed),
		ExpectTrue(
			"tampered ciphertext fails integrity check",
			tamperedRead.status.error == DbError::DecryptionFailed),
	});
}

[[nodiscard]] QString CheckPerFileCap50MiBRejection() {
	auto env = TestEnv();
	if (!env.open("per-file-cap-key")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	archive.setSaveExpiringMedia(true);

	const auto defaultLimits = archive.limits();
	const auto expected50MiB = int64(50) * 1024 * 1024;
	const auto expected500MiB = int64(500) * 1024 * 1024;

	// Store one small entry first to verify oversize rejection does not evict it.
	const auto smallStored = archive.storeMedia(
		MakeMeta(
			kPeerA,
			401,
			ExpiringMediaKind::Photo,
			30,
			u"image/jpeg"_q,
			u"small.jpg"_q),
		QByteArray(128, 'A'),
		kBaseTime);

	// Verify real 50 MiB + 1 byte rejection.
	const auto over50MiB = QByteArray(qsizetype(expected50MiB + 1), 'X');
	const auto rejectedReal = archive.storeMedia(
		MakeMeta(
			kPeerA,
			402,
			ExpiringMediaKind::Video,
			30,
			u"video/mp4"_q,
			u"oversize_real.mp4"_q),
		over50MiB,
		kBaseTime + 1);

	// Also test exact boundary (N accepted, N+1 rejected) via injected limit.
	archive.setLimits(ExpiringMediaLimits{
		.maxFileBytes = 512,
		.maxTotalBytes = 2048,
	});
	const auto exactCapAccepted = archive.storeMedia(
		MakeMeta(
			kPeerA,
			403,
			ExpiringMediaKind::Voice,
			10,
			u"audio/ogg"_q,
			u"exact.ogg"_q),
		QByteArray(512, 'B'),
		kBaseTime + 2);
	const auto overCapRejected = archive.storeMedia(
		MakeMeta(
			kPeerA,
			404,
			ExpiringMediaKind::Voice,
			10,
			u"audio/ogg"_q,
			u"over.ogg"_q),
		QByteArray(513, 'C'),
		kBaseTime + 3);

	return FirstFailure({
		ExpectTrue(
			"kMaxFileBytes is 50 MiB",
			ExpiringMediaArchive::kMaxFileBytes == expected50MiB
				&& defaultLimits.maxFileBytes == expected50MiB),
		ExpectTrue(
			"kMaxTotalBytes is 500 MiB",
			ExpiringMediaArchive::kMaxTotalBytes == expected500MiB
				&& defaultLimits.maxTotalBytes == expected500MiB),
		ExpectTrue("small baseline entry stored", smallStored.ok()),
		ExpectTrue(
			"50 MiB + 1 byte rejected as FileTooLarge",
			rejectedReal.outcome == ExpiringStoreOutcome::FileTooLarge),
		ExpectTrue(
			"oversize entry not indexed",
			!archive.hasEntry(kPeerA, 402)),
		ExpectTrue(
			"baseline entry survived oversize rejection",
			archive.hasEntry(kPeerA, 401)),
		ExpectTrue("exact boundary cap accepted", exactCapAccepted.ok()),
		ExpectTrue(
			"boundary + 1 rejected as FileTooLarge",
			overCapRejected.outcome == ExpiringStoreOutcome::FileTooLarge),
		ExpectTrue(
			"only two valid blobs exist on disk",
			CountBlobFiles(env.mediaDir) == 2),
	});
}

[[nodiscard]] QString CheckTotalCapLruEvictionOrder() {
	auto env = TestEnv();
	if (!env.open("lru-eviction-key")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir,
		nullptr,
		ExpiringMediaLimits{
			.maxFileBytes = 500,
			.maxTotalBytes = 1000,
		});
	archive.setSaveExpiringMedia(true);

	for (auto id = 1; id <= 65; ++id) {
		const auto stored = archive.storeMedia(
			MakeMeta(kPeerA, id, ExpiringMediaKind::None, 0, {}, {}),
			{},
			kBaseTime);
		if (!stored) {
			return u"failed to store pending metadata"_q;
		}
	}

	const auto a = archive.storeMedia(
		MakeMeta(kPeerA, 501, ExpiringMediaKind::Photo, 10, u"image/jpeg"_q, u"a.jpg"_q),
		QByteArray(400, 'A'),
		kBaseTime + 100);
	const auto b = archive.storeMedia(
		MakeMeta(kPeerA, 502, ExpiringMediaKind::Photo, 10, u"image/jpeg"_q, u"b.jpg"_q),
		QByteArray(400, 'B'),
		kBaseTime + 200);
	const auto c = archive.storeMedia(
		MakeMeta(kPeerA, 503, ExpiringMediaKind::Photo, 10, u"image/jpeg"_q, u"c.jpg"_q),
		QByteArray(200, 'C'),
		kBaseTime + 300);

	// Touch A so LRU order becomes: B (200) -> C (300) -> A (400).
	const auto readA = archive.readMedia(kPeerA, 501, kBaseTime + 400, true);

	// Insert D (400B, t=500): total 1400 > 1000 -> must evict B only (leaving A, C, D = 1000).
	const auto d = archive.storeMedia(
		MakeMeta(kPeerA, 504, ExpiringMediaKind::Photo, 10, u"image/jpeg"_q, u"d.jpg"_q),
		QByteArray(400, 'D'),
		kBaseTime + 500);
	const auto bBlobExistsAfterD = QFileInfo::exists(
		QDir(env.mediaDir).filePath(b.metadata.blobId + u".wgt"_q));

	// Insert E (450B, t=600): total 1450 > 1000 -> must evict C (300) then A (400), leaving D, E = 850.
	const auto e = archive.storeMedia(
		MakeMeta(kPeerA, 505, ExpiringMediaKind::Photo, 10, u"image/jpeg"_q, u"e.jpg"_q),
		QByteArray(450, 'E'),
		kBaseTime + 600);
	const auto cBlobExistsAfterE = QFileInfo::exists(
		QDir(env.mediaDir).filePath(c.metadata.blobId + u".wgt"_q));
	const auto aBlobExistsAfterE = QFileInfo::exists(
		QDir(env.mediaDir).filePath(a.metadata.blobId + u".wgt"_q));

	const auto expectedEvictedD = std::vector<std::pair<uint64, int64>>{
		{ kPeerA, 502 },
	};
	const auto expectedEvictedE = std::vector<std::pair<uint64, int64>>{
		{ kPeerA, 503 },
		{ kPeerA, 501 },
	};

	return FirstFailure({
		ExpectTrue("initial entries stored", a.ok() && b.ok() && c.ok()),
		ExpectTrue("touch read of A succeeded", readA.ok()),
		ExpectTrue("D stored", d.ok()),
		ExpectTrue("D evicted B first (LRU after touch)", d.evictedMessages == expectedEvictedD),
		ExpectTrue("B blob deleted from disk", !bBlobExistsAfterD),
		ExpectTrue("E stored", e.ok()),
		ExpectTrue("E evicted C then A in LRU order", e.evictedMessages == expectedEvictedE),
		ExpectTrue("C and A blobs deleted from disk", !cBlobExistsAfterE && !aBlobExistsAfterE),
		ExpectTrue("D and E remain indexed", archive.hasEntry(kPeerA, 504) && archive.hasEntry(kPeerA, 505)),
		ExpectTrue(
			"A, B, C no longer indexed",
			!archive.hasEntry(kPeerA, 501)
				&& !archive.hasEntry(kPeerA, 502)
				&& !archive.hasEntry(kPeerA, 503)),
		ExpectTrue("totalBytes is 850", archive.totalBytes().value == 850),
		ExpectTrue("exactly 2 blob files remain on disk", CountBlobFiles(env.mediaDir) == 2),
	});
}

[[nodiscard]] QString CheckManualBurnCleanup() {
	auto env = TestEnv();
	if (!env.open("manual-burn-key")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	archive.setSaveExpiringMedia(true);

	auto changedKeys = std::vector<std::pair<uint64, int64>>();
	auto lifetime = rpl::lifetime();
	archive.entriesChanged(
	) | rpl::on_next([&](const std::pair<uint64, int64> &key) {
		changedKeys.push_back(key);
	}, lifetime);

	const auto first = archive.storeMedia(
		MakeMeta(kPeerA, 601, ExpiringMediaKind::Photo, 5, u"image/jpeg"_q, u"burn1.jpg"_q, true),
		QByteArray(300, '1'),
		kBaseTime);
	const auto second = archive.storeMedia(
		MakeMeta(kPeerA, 602, ExpiringMediaKind::Video, 5, u"video/mp4"_q, u"burn2.mp4"_q, true),
		QByteArray(500, '2'),
		kBaseTime + 1);
	const auto otherPeer = archive.storeMedia(
		MakeMeta(kPeerB, 701, ExpiringMediaKind::Voice, 5, u"audio/ogg"_q, u"keep.ogg"_q, true),
		QByteArray(200, '3'),
		kBaseTime + 2);

	const auto firstPath = QDir(env.mediaDir).filePath(
		first.metadata.blobId + u".wgt"_q);
	const auto firstExisted = QFileInfo::exists(firstPath);

	changedKeys.clear();
	const auto backup = firstPath + u".saved"_q;
	if (!QFile::rename(firstPath, backup) || !QDir().mkdir(firstPath)) {
		return u"failed to simulate a blocked file removal"_q;
	}
	const auto blocked = archive.burnMessage(kPeerA, 601);
	if (blocked.error != DbError::IoError
		|| !archive.hasBlob(kPeerA, 601)
		|| !archive.findMetadata(kPeerA, 601)
		|| !changedKeys.empty()) {
		return u"failed burn lost metadata or announced success"_q;
	}
	if (!QDir().rmdir(firstPath) || !QFile::rename(backup, firstPath)) {
		return u"failed to restore the blob for retry"_q;
	}
	const auto burnOne = archive.burnMessage(kPeerA, 601);
	const auto firstGoneFromDisk = !QFileInfo::exists(firstPath);
	const auto firstGoneFromDb = (archive.findMetadata(kPeerA, 601).status.error
		== DbError::NotFound);

	const auto burnPeerStatus = archive.burnPeer(kPeerA);
	const auto secondPath = QDir(env.mediaDir).filePath(
		second.metadata.blobId + u".wgt"_q);
	const auto otherPath = QDir(env.mediaDir).filePath(
		otherPeer.metadata.blobId + u".wgt"_q);

	return FirstFailure({
		ExpectTrue("entries stored", first.ok() && second.ok() && otherPeer.ok()),
		ExpectTrue("first blob existed before burn", firstExisted),
		ExpectTrue("burnMessage succeeded", burnOne.ok()),
		ExpectTrue("burned blob deleted from disk", firstGoneFromDisk),
		ExpectTrue("burned metadata deleted from DB", firstGoneFromDb),
		ExpectTrue(
			"burned entry cleared from index",
			!archive.hasEntry(kPeerA, 601)
				&& !archive.hasBlob(kPeerA, 601)
				&& !archive.isExpired(kPeerA, 601)),
		ExpectTrue(
			"burnMessage fired change event",
			!changedKeys.empty()
				&& changedKeys.front() == std::pair<uint64, int64>(kPeerA, 601)),
		ExpectTrue("burnPeer succeeded", burnPeerStatus.ok()),
		ExpectTrue("peer A second blob removed", !QFileInfo::exists(secondPath)),
		ExpectTrue("peer B blob still exists", QFileInfo::exists(otherPath)),
		ExpectTrue("peer B entry intact", archive.hasEntry(kPeerB, 701)),
		ExpectTrue("totalBytes equals peer B size", archive.totalBytes().value == 200),
		ExpectTrue("1 blob remains on disk", CountBlobFiles(env.mediaDir) == 1),
	});
}

[[nodiscard]] QString CheckFullWipeOnResetAndDomainCleanup() {
	auto env = TestEnv();
	if (!env.open("wipe-reset-key")) {
		return u"failed to open test environment"_q;
	}

	auto archive = ExpiringMediaArchive(
		env.settings,
		kAccount,
		&env.database,
		env.mediaDir);
	archive.setSaveExpiringMedia(true);

	const auto stored1 = archive.storeMedia(
		MakeMeta(kPeerA, 801, ExpiringMediaKind::Photo, 10, u"image/jpeg"_q, u"w1.jpg"_q, true),
		QByteArray(256, 'W'),
		kBaseTime);
	const auto stored2 = archive.storeMedia(
		MakeMeta(kPeerB, 802, ExpiringMediaKind::VideoNote, 10, u"video/mp4"_q, u"w2.mp4"_q, true),
		QByteArray(512, 'Z'),
		kBaseTime + 1);
	const auto dirExistedBeforeWipe = QDir(env.mediaDir).exists();

	const auto wipeStatus = archive.wipeAll();
	const auto dirGoneAfterWipe = !QDir(env.mediaDir).exists();
	const auto dbEmptyAfterWipe = (archive.count().value == 0)
		&& (archive.totalBytes().value == 0);
	const auto indexEmptyAfterWipe = !archive.hasEntry(kPeerA, 801)
		&& !archive.hasEntry(kPeerB, 802);

	// Verify domain-wide reset removes primary + numbered account TTL dirs,
	// without touching unrelated domain folders.
	const auto tdataDir = env.dir.filePath(u"tdata"_q);
	const auto primaryDir = tdataDir
		+ u"/user_data/"_q
		+ ExpiringMediaArchive::StorageDirName();
	const auto secondDir = tdataDir
		+ u"/user_data#2/"_q
		+ ExpiringMediaArchive::StorageDirName();
	const auto unrelatedDir = tdataDir
		+ u"/user_other/"_q
		+ ExpiringMediaArchive::StorageDirName();
	for (const auto &dirPath : { primaryDir, secondDir, unrelatedDir }) {
		if (!QDir().mkpath(dirPath)) {
			return u"failed to create domain test dir"_q;
		}
		auto f = QFile(QDir(dirPath).filePath(u"deadbeef.wgt"_q));
		if (!f.open(QIODevice::WriteOnly)) {
			return u"failed to create domain test blob"_q;
		}
		f.write("encrypted-blob");
		f.close();
	}

	const auto domainWipe = ExpiringMediaArchive::RemoveDomainDirectories(
		tdataDir,
		u"data"_q);

	return FirstFailure({
		ExpectTrue("entries stored before wipe", stored1.ok() && stored2.ok()),
		ExpectTrue("media dir existed before wipe", dirExistedBeforeWipe),
		ExpectTrue("wipeAll succeeded", wipeStatus.ok()),
		ExpectTrue("media dir removed on wipeAll", dirGoneAfterWipe),
		ExpectTrue("DB rows cleared on wipeAll", dbEmptyAfterWipe),
		ExpectTrue("in-memory index cleared on wipeAll", indexEmptyAfterWipe),
		ExpectTrue("RemoveDomainDirectories succeeded", domainWipe.ok()),
		ExpectTrue("primary domain TTL dir removed", !QDir(primaryDir).exists()),
		ExpectTrue("secondary domain TTL dir removed", !QDir(secondDir).exists()),
		ExpectTrue("unrelated domain TTL dir untouched", QDir(unrelatedDir).exists()),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		{ "opt_in_default_off_and_toggle_persistence", CheckOptInDefaultOffAndTogglePersistence },
		{ "encrypted_round_trip_and_reload", CheckEncryptedRoundTripAndReload },
		{ "disk_confidentiality_and_wrong_key_failure", CheckDiskConfidentialityAndWrongKeyFailure },
		{ "per_file_cap_50_mib_rejection", CheckPerFileCap50MiBRejection },
		{ "total_cap_lru_eviction_order", CheckTotalCapLruEvictionOrder },
		{ "manual_burn_cleanup", CheckManualBurnCleanup },
		{ "full_wipe_on_reset_and_domain_cleanup", CheckFullWipeOnResetAndDomainCleanup },
	});
}
