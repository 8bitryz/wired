/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_deleted_archive.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QCryptographicHash>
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
using WiredGram::ArchivedMessageRecord;
using WiredGram::ArchiveRecordFlag;
using WiredGram::ArchiveText;
using WiredGram::ArchiveTextEntity;
using WiredGram::BlockPayloadCipher;
using WiredGram::BufferedMessage;
using WiredGram::DbError;
using WiredGram::DeletedMessageArchive;
using WiredGram::DeletedReplyQuoteRequest;
using WiredGram::GhostModePolicy;
using WiredGram::LocalDatabase;
using WiredGram::OwnDeletionAction;
using WiredGram::PayloadCipher;
using WiredGram::RawMessageBuffer;
using WiredGram::ResurrectionKind;
using WiredGram::Settings;

constexpr auto kAccount = Settings::AccountId(1001);
constexpr auto kPeer = uint64(777);
constexpr auto kOtherPeer = uint64(888);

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

[[nodiscard]] BufferedMessage MakeMessage(
		uint64 peerId,
		int64 msgId,
		const QString &text = QString(),
		ArchivedMediaKind mediaKind = ArchivedMediaKind::None) {
	auto result = BufferedMessage();
	result.meta.peerId = peerId;
	result.meta.msgId = msgId;
	result.meta.fromId = 55;
	result.meta.authorName = u"Alice"_q;
	result.meta.sentAt = 1000 + msgId;
	result.meta.mediaKind = mediaKind;
	result.formattedText.text = text;
	if (!text.isEmpty()) {
		result.formattedText.entities.push_back({ 1, 0, int32(text.size()) });
	}
	return result;
}

[[nodiscard]] ArchivedDeletedMessage MakeArchived(
		int64 msgId,
		const QString &text,
		const QByteArray &rawMtp = QByteArray()) {
	auto result = ArchivedDeletedMessage();
	result.meta.peerId = kPeer;
	result.meta.msgId = msgId;
	result.meta.sentAt = 1000 + msgId;
	result.deletedAt = 5000;
	result.formattedText.text = text;
	result.rawMtp = rawMtp;
	return result;
}

struct OpenArchive {
	QTemporaryDir dir;
	Settings settings;
	LocalDatabase database;
	QString path;

	[[nodiscard]] bool open(const QByteArray &key) {
		if (!dir.isValid()) {
			return false;
		}
		path = dir.filePath(u"wiredgram.db"_q);
		return database.open(path, MakeTestCipher(key)).ok();
	}
};

[[nodiscard]] QString CheckLruBufferEviction() {
	auto defaultBuffer = RawMessageBuffer();
	auto settings = Settings();
	auto archive = DeletedMessageArchive(settings, kAccount);

	auto small = RawMessageBuffer(3);
	for (auto id = int64(1); id <= 3; ++id) {
		small.put(MakeMessage(kPeer, id, u"m"_q + QString::number(id)));
	}
	const auto touched = small.find(kPeer, 1) != nullptr;
	small.put(MakeMessage(kPeer, 4, u"m4"_q));
	const auto evictedOldestUntouched = small.find(kPeer, 2) == nullptr;
	const auto keptTouched = small.find(kPeer, 1) != nullptr;
	small.put(MakeMessage(kPeer, 4, u"m4 replaced"_q));
	const auto replacedInPlace = (small.size() == 3)
		&& small.find(kPeer, 4)
		&& (small.find(kPeer, 4)->formattedText.text == u"m4 replaced"_q);

	auto bounded = RawMessageBuffer(DeletedMessageArchive::kDefaultBufferCapacity);
	for (auto id = int64(1); id <= 50001; ++id) {
		bounded.put(MakeMessage(kPeer, id, u"x"_q));
	}
	const auto fullAtLimit = (bounded.size() == 50000)
		&& !bounded.find(kPeer, 1)
		&& bounded.find(kPeer, 2)
		&& bounded.find(kPeer, 50001);

	auto multi = RawMessageBuffer(10);
	multi.put(MakeMessage(kPeer, 1, u"a"_q));
	multi.put(MakeMessage(kPeer, 2, u"b"_q));
	multi.put(MakeMessage(kOtherPeer, 1, u"c"_q));
	const auto taken = multi.take(kPeer, 1);
	const auto erasedOne = multi.erase(kOtherPeer, 1);
	const auto erasedPeer = multi.eraseForPeer(kPeer);
	const auto invalidIgnored = [&] {
		auto buffer = RawMessageBuffer(4);
		buffer.put(MakeMessage(0, 5, u"zero peer"_q));
		buffer.put(MakeMessage(kPeer, 0, u"zero id"_q));
		return buffer.empty();
	}();

	return FirstFailure({
		ExpectTrue(
			"default raw buffer capacity is 50000",
			defaultBuffer.capacity() == 50000),
		ExpectTrue("touch finds entry", touched),
		ExpectTrue("least recently used entry evicted", evictedOldestUntouched),
		ExpectTrue("recently touched entry survives", keptTouched),
		ExpectTrue("put of existing key replaces in place", replacedInPlace),
		ExpectTrue("50,000 entry LRU limit enforced", fullAtLimit),
		ExpectTrue(
			"take returns the entry",
			taken && taken->formattedText.text == u"a"_q),
		ExpectTrue("erase removes one entry", erasedOne),
		ExpectTrue("eraseForPeer removes peer entries", erasedPeer == 1),
		ExpectTrue("buffer is empty after removals", multi.empty()),
		ExpectTrue("invalid keys are ignored", invalidIgnored),
		ExpectTrue(
			"capture is off by default",
			!archive.saveDeletedMessages()
				&& !archive.includeChannels()
				&& archive.fadeDeletedMessages()
				&& archive.deletedMark() == u"deleted"_q
				&& !archive.captureMessage(MakeMessage(kPeer, 9, u"t"_q))),
	});
}

[[nodiscard]] QString CheckCaptureGatingAndChannels() {
	auto settings = Settings();
	auto archive = DeletedMessageArchive(settings, kAccount);

	const auto offCaptured = archive.captureMessage(
		MakeMessage(kPeer, 1, u"t"_q));
	archive.setSaveDeletedMessages(true);
	const auto onCaptured = archive.captureMessage(
		MakeMessage(kPeer, 1, u"t"_q));
	const auto channelBlocked = !archive.captureMessage(
		MakeMessage(kPeer, 2, u"c"_q),
		true);
	archive.setIncludeChannels(true);
	const auto channelAllowed = archive.captureMessage(
		MakeMessage(kPeer, 2, u"c"_q),
		true);
	const auto emptyRejected = !archive.captureMessage(
		MakeMessage(kPeer, 3));
	const auto sizeWhileOn = archive.buffer().size();
	archive.setSaveDeletedMessages(false);

	auto reloaded = DeletedMessageArchive(settings, kAccount);
	return FirstFailure({
		ExpectTrue("capture rejected while OFF", !offCaptured),
		ExpectTrue("capture accepted when ON", onCaptured),
		ExpectTrue("channel blocked without Include Channels", channelBlocked),
		ExpectTrue("channel allowed with Include Channels", channelAllowed),
		ExpectTrue("contentless message rejected", emptyRejected),
		ExpectTrue("buffered both captures", sizeWhileOn == 2),
		ExpectTrue(
			"turning archive OFF drops raw buffer",
			archive.buffer().empty()),
		ExpectTrue(
			"toggles persist in settings",
			!reloaded.saveDeletedMessages() && reloaded.includeChannels()),
	});
}

[[nodiscard]] QString CheckEncryptedRoundTripAndZeroPlaintext() {
	auto env = OpenArchive();
	const auto key = QByteArray("account-local-key-for-archive-0123");
	if (!env.open(key)) {
		return u"failed to open encrypted database"_q;
	}
	const auto marker = u"SECRET_DELETED_BODY_MARKER_424242"_q;
	const auto authorMarker = u"SECRET_AUTHOR_MARKER_171717"_q;
	const auto rawMarker = QByteArray("SECRET_RAW_MTP_MARKER_868686");

	auto archive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	archive.setSaveDeletedMessages(true);

	auto message = MakeMessage(kPeer, 11, marker);
	message.meta.authorName = authorMarker;
	message.meta.topicId = 5;
	message.meta.groupedId = 99;
	message.formattedText.entities.push_back({ 7, 2, 4, u"https://x.test"_q });
	message.rawMtp = rawMarker;
	if (!archive.captureMessage(message)) {
		return u"capture failed"_q;
	}
	const auto archived = archive.archiveOnDeletion(kPeer, 11, 9000);

	auto openDb = QByteArray();
	auto openWal = QByteArray();
	const auto walPath = env.path + u"-wal"_q;
	const auto readOpenDb = WiredGram::ReadFileBytes(env.path, openDb);
	const auto walExists = QFileInfo::exists(walPath);
	const auto readOpenWal = !walExists
		|| WiredGram::ReadFileBytes(walPath, openWal);

	const auto found = archive.findArchivedMessage(kPeer, 11);
	const auto flagsOk = found.ok()
		&& (found.value.flags & uint32(ArchiveRecordFlag::HasRawMtp));

	env.database.close();
	auto closedDb = QByteArray();
	const auto readClosed = WiredGram::ReadFileBytes(env.path, closedDb);

	auto reopened = LocalDatabase();
	auto samePasscodeKey = reopened.open(env.path, MakeTestCipher(key)).ok();
	auto reopenedArchive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&reopened);
	const auto afterRestart = reopenedArchive.findArchivedMessage(kPeer, 11);
	reopened.close();

	auto wrongKey = LocalDatabase();
	auto wrongKeyOpened = wrongKey.open(
		env.path,
		MakeTestCipher("a-completely-different-key-9999")).ok();
	auto wrongKeyArchive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&wrongKey);
	const auto wrongKeyRead = wrongKeyArchive.findArchivedMessage(kPeer, 11);
	wrongKey.close();

	const auto plainMarkers = std::array<QByteArray, 3>{
		marker.toUtf8(),
		authorMarker.toUtf8(),
		rawMarker,
	};
	auto noPlaintext = true;
	for (const auto &needle : plainMarkers) {
		noPlaintext = noPlaintext
			&& !openDb.contains(needle)
			&& !openWal.contains(needle)
			&& !closedDb.contains(needle);
	}

	return FirstFailure({
		ExpectTrue("archive on deletion succeeded", archived.ok()),
		ExpectTrue("raw buffer entry consumed", archive.buffer().empty()),
		ExpectTrue("db readable while open", readOpenDb && readOpenWal),
		ExpectTrue("closed db readable", readClosed && !closedDb.isEmpty()),
		ExpectTrue("zero plaintext in db and wal", noPlaintext),
		ExpectTrue(
			"round trip text",
			found.ok() && found.value.formattedText.text == marker),
		ExpectTrue(
			"round trip entities",
			found.ok()
				&& found.value.formattedText.entities.size() == 2
				&& found.value.formattedText.entities[1]
					== ArchiveTextEntity{ 7, 2, 4, u"https://x.test"_q }),
		ExpectTrue(
			"round trip metadata",
			found.ok()
				&& found.value.meta.authorName == authorMarker
				&& found.value.meta.fromId == 55
				&& found.value.meta.topicId == 5
				&& found.value.meta.groupedId == 99
				&& found.value.meta.sentAt == 1011
				&& found.value.deletedAt == 9000),
		ExpectTrue(
			"round trip raw mtp and flags",
			found.ok() && found.value.rawMtp == rawMarker && flagsOk),
		ExpectTrue(
			"same key reads back after restart without re-encryption",
			samePasscodeKey
				&& afterRestart.ok()
				&& afterRestart.value.formattedText.text == marker),
		ExpectTrue(
			"wrong key does not yield a payload",
			!wrongKeyOpened || !wrongKeyRead.ok()),
	});
}

[[nodiscard]] QString CheckMediaOnlyPreservation() {
	auto env = OpenArchive();
	if (!env.open(QByteArray("media-only-key"))) {
		return u"failed to open encrypted database"_q;
	}
	auto archive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	archive.setSaveDeletedMessages(true);

	auto photo = MakeMessage(kPeer, 21, QString(), ArchivedMediaKind::Photo);
	auto voice = MakeMessage(kPeer, 22, QString(), ArchivedMediaKind::Voice);
	voice.meta.mediaSummary = u"0:07"_q;
	auto empty = MakeMessage(kPeer, 23);
	const auto capturedPhoto = archive.captureMessage(photo);
	const auto capturedVoice = archive.captureMessage(voice);
	const auto capturedEmpty = archive.captureMessage(empty);
	const auto photoStatus = archive.archiveOnDeletion(kPeer, 21, 100);
	const auto voiceStatus = archive.archiveOnDeletion(kPeer, 22, 101);
	const auto emptyStatus = archive.archiveOnDeletion(
		kPeer,
		23,
		102,
		empty);
	const auto missingStatus = archive.archiveOnDeletion(kPeer, 24, 103);

	const auto foundPhoto = archive.findArchivedMessage(kPeer, 21);
	const auto foundVoice = archive.findArchivedMessage(kPeer, 22);
	const auto photoText = foundPhoto.ok()
		? DeletedMessageArchive::BuildFallbackDisplayText(foundPhoto.value)
		: ArchiveText();
	const auto voiceText = foundVoice.ok()
		? DeletedMessageArchive::BuildFallbackDisplayText(foundVoice.value)
		: ArchiveText();
	const auto count = archive.countArchivedMessages(kPeer);

	return FirstFailure({
		ExpectTrue("media-only photo captured", capturedPhoto),
		ExpectTrue("media-only voice captured", capturedVoice),
		ExpectTrue("contentless message not captured", !capturedEmpty),
		ExpectTrue("photo archived", photoStatus.ok()),
		ExpectTrue("voice archived", voiceStatus.ok()),
		ExpectTrue(
			"contentless message is refused",
			emptyStatus.error == DbError::InvalidArgument),
		ExpectTrue(
			"unknown message is reported missing",
			missingStatus.error == DbError::NotFound),
		ExpectTrue(
			"photo kind survives with empty text",
			foundPhoto.ok()
				&& foundPhoto.value.meta.mediaKind == ArchivedMediaKind::Photo
				&& foundPhoto.value.formattedText.text.isEmpty()
				&& foundPhoto.value.rawMtp.isEmpty()
				&& (foundPhoto.value.flags
					& uint32(ArchiveRecordFlag::FallbackOnly))),
		ExpectTrue(
			"voice summary survives",
			foundVoice.ok()
				&& foundVoice.value.meta.mediaSummary == u"0:07"_q),
		ExpectTrue("photo placeholder text", photoText.text == u"[Photo]"_q),
		ExpectTrue("voice placeholder text", voiceText.text == u"[0:07]"_q),
		ExpectTrue("only media-only rows stored", count.ok() && count.value == 2),
	});
}

[[nodiscard]] QString CheckInlineMergeOrderingAndFallback() {
	const auto decodable = QByteArray("DECODABLE");
	const auto canDecode = Fn<bool(QByteArrayView)>([=](QByteArrayView bytes) {
		return bytes == QByteArrayView(decodable);
	});

	auto mediaOnly = MakeArchived(25, QString());
	mediaOnly.meta.mediaKind = ArchivedMediaKind::Photo;
	auto unusable = MakeArchived(27, QString());

	const auto merged = DeletedMessageArchive::MergeInlineSlice(
		{ 50, 10, 30, 30, -4 },
		{
			MakeArchived(40, u"raw"_q, decodable),
			MakeArchived(20, u"obsolete raw"_q, QByteArray("OLD-SCHEMA")),
			MakeArchived(30, u"already on server"_q, decodable),
			mediaOnly,
			unusable,
			MakeArchived(20, u"duplicate"_q),
			MakeArchived(60, u"tail"_q),
		},
		canDecode);

	const auto kindOf = [&](int64 id) {
		for (const auto &entry : merged.resurrected) {
			if (entry.message.meta.msgId == id) {
				return entry.kind;
			}
		}
		return ResurrectionKind::Skipped;
	};
	auto resurrectedIds = std::vector<int64>();
	for (const auto &entry : merged.resurrected) {
		resurrectedIds.push_back(entry.message.meta.msgId);
	}

	auto emptyServer = DeletedMessageArchive::MergeInlineSlice(
		{},
		{ MakeArchived(7, u"only"_q), MakeArchived(3, u"first"_q) },
		nullptr);

	auto env = OpenArchive();
	if (!env.open(QByteArray("merge-key"))) {
		return u"failed to open encrypted database"_q;
	}
	auto archive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	archive.setSaveDeletedMessages(true);
	for (const auto id : { int64(90), int64(30), int64(70), int64(50) }) {
		archive.captureMessage(MakeMessage(kPeer, id, u"d"_q));
		archive.archiveOnDeletion(kPeer, id, 1);
	}
	archive.captureMessage(MakeMessage(kOtherPeer, 60, u"other"_q));
	archive.archiveOnDeletion(kOtherPeer, 60, 1);
	const auto ascending = archive.listArchivedMessages(kPeer);
	const auto ranged = archive.listArchivedMessages(
		kPeer,
		std::nullopt,
		50,
		70);
	const auto descending = archive.listArchivedMessages(
		kPeer,
		std::nullopt,
		std::nullopt,
		std::nullopt,
		2,
		false);
	auto ascendingIds = std::vector<int64>();
	for (const auto &entry : ascending.value) {
		ascendingIds.push_back(entry.meta.msgId);
	}
	auto rangedIds = std::vector<int64>();
	for (const auto &entry : ranged.value) {
		rangedIds.push_back(entry.meta.msgId);
	}

	return FirstFailure({
		ExpectTrue(
			"merged ids are in message id order",
			merged.mergedIds
				== std::vector<int64>{ 10, 20, 25, 30, 40, 50, 60 }),
		ExpectTrue(
			"stale unread trackers purged for resurrected ids only",
			merged.staleUnreadPurgeIds
				== std::vector<int64>{ 20, 25, 27, 40, 60 }),
		ExpectTrue(
			"resurrected entries are ordered",
			resurrectedIds == std::vector<int64>{ 20, 25, 27, 40, 60 }),
		ExpectTrue(
			"decodable raw payload resurrects as raw",
			kindOf(40) == ResurrectionKind::RawMtp),
		ExpectTrue(
			"obsolete raw payload falls back to text",
			kindOf(20) == ResurrectionKind::FallbackText),
		ExpectTrue(
			"media-only entry falls back to placeholder",
			kindOf(25) == ResurrectionKind::FallbackText),
		ExpectTrue(
			"entry with nothing to show is skipped",
			kindOf(27) == ResurrectionKind::Skipped),
		ExpectTrue(
			"server ids win over archived duplicates",
			kindOf(30) == ResurrectionKind::Skipped),
		ExpectTrue(
			"archive-only slice is merged without decoder",
			emptyServer.mergedIds == std::vector<int64>{ 3, 7 }),
		ExpectTrue(
			"database list is ascending by message id",
			ascending.ok()
				&& ascendingIds == std::vector<int64>{ 30, 50, 70, 90 }),
		ExpectTrue(
			"database list honours inclusive range",
			ranged.ok() && rangedIds == std::vector<int64>{ 50, 70 }),
		ExpectTrue(
			"database list supports descending limit",
			descending.ok()
				&& descending.value.size() == 2
				&& descending.value[0].meta.msgId == 90),
	});
}

[[nodiscard]] QString CheckCorruptPayloadFallback() {
	auto env = OpenArchive();
	if (!env.open(QByteArray("corrupt-key"))) {
		return u"failed to open encrypted database"_q;
	}
	auto archive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);

	auto good = MakeArchived(10, u"readable"_q);
	good.meta.authorName = u"Bob"_q;
	const auto goodPayload = DeletedMessageArchive::SerializeArchivedPayload(
		good);
	auto truncated = goodPayload.left(goodPayload.size() - 3);
	auto wrongMagic = goodPayload;
	wrongMagic[0] = 'X';
	auto wrongVersion = goodPayload;
	wrongVersion[4] = char(99);
	auto hugeString = goodPayload.left(5 + 8 + 8 + 4 + 3);
	hugeString.append(QByteArray::fromHex("ffffff7f"));

	const auto parse = [&](const QByteArray &bytes) {
		return DeletedMessageArchive::DeserializeArchivedPayload(
			bytes,
			kPeer,
			0,
			10,
			1010,
			5000);
	};

	const auto insertStatus = std::array{
		env.database.upsertArchivedMessage(
			ArchivedMessageRecord{ kPeer, 0, 10, 1010, 5000, goodPayload }),
		env.database.upsertArchivedMessage(
			ArchivedMessageRecord{ kPeer, 0, 11, 1011, 5000, truncated }),
		env.database.upsertArchivedMessage(ArchivedMessageRecord{
			kPeer,
			0,
			12,
			1012,
			5000,
			QByteArray("not an archive payload at all"),
		}),
	};
	auto allInserted = true;
	for (const auto &status : insertStatus) {
		allInserted = allInserted && status.ok();
	}

	const auto corrupt = archive.findArchivedMessage(kPeer, 11);
	const auto readable = archive.findArchivedMessage(kPeer, 10);
	const auto listed = archive.listArchivedMessages(kPeer);

	auto fromListed = std::vector<ArchivedDeletedMessage>();
	for (const auto &entry : listed.value) {
		fromListed.push_back(entry);
	}
	const auto merged = DeletedMessageArchive::MergeInlineSlice(
		{ 9, 13 },
		fromListed,
		nullptr);

	return FirstFailure({
		ExpectTrue("rows inserted", allInserted),
		ExpectTrue("valid payload parses", parse(goodPayload).has_value()),
		ExpectTrue("empty payload rejected", !parse(QByteArray()).has_value()),
		ExpectTrue("truncated payload rejected", !parse(truncated).has_value()),
		ExpectTrue("wrong magic rejected", !parse(wrongMagic).has_value()),
		ExpectTrue(
			"unsupported version rejected",
			!parse(wrongVersion).has_value()),
		ExpectTrue(
			"oversized string length rejected",
			!parse(hugeString).has_value()),
		ExpectTrue(
			"corrupt row reports an error instead of crashing",
			!corrupt.ok() && corrupt.status.error == DbError::InvalidArgument),
		ExpectTrue(
			"readable row is unaffected",
			readable.ok() && readable.value.formattedText.text == u"readable"_q),
		ExpectTrue(
			"listing skips unreadable payloads",
			listed.ok()
				&& listed.value.size() == 1
				&& listed.value[0].meta.msgId == 10),
		ExpectTrue(
			"merge still resurrects the readable row",
			merged.mergedIds == std::vector<int64>{ 9, 10, 13 }),
		ExpectTrue(
			"undecodable raw payload shows text fallback",
			[&] {
				auto withRaw = good;
				withRaw.rawMtp = QByteArray("obsolete");
				const auto result = DeletedMessageArchive::MergeInlineSlice(
					{},
					{ withRaw },
					[](QByteArrayView) { return false; });
				return result.resurrected.size() == 1
					&& result.resurrected[0].kind
						== ResurrectionKind::FallbackText
					&& result.resurrected[0].fallbackText.text
						== u"readable"_q;
			}()),
	});
}

[[nodiscard]] QString CheckKeepLocallyRules() {
	auto env = OpenArchive();
	if (!env.open(QByteArray("keep-locally-key"))) {
		return u"failed to open encrypted database"_q;
	}

	auto standalone = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	const auto offByDefault = !standalone.keepDeletedLocally(kPeer);
	const auto setStatus = standalone.setKeepDeletedLocally(kPeer, true, 10);
	const auto onNow = standalone.keepDeletedLocally(kPeer);
	const auto otherUntouched = !standalone.keepDeletedLocally(kOtherPeer);

	auto restarted = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	const auto persisted = restarted.keepDeletedLocally(kPeer);
	const auto clearStatus = restarted.setKeepDeletedLocally(kPeer, false, 11);
	auto afterClear = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	const auto cleared = !afterClear.keepDeletedLocally(kPeer);

	auto policy = GhostModePolicy(env.settings, kAccount, &env.database);
	auto viaPolicy = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database,
		&policy);
	viaPolicy.setKeepDeletedLocally(kOtherPeer, true, 12);
	auto policyRestart = GhostModePolicy(
		env.settings,
		kAccount,
		&env.database);
	auto viaPolicyRestart = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database,
		&policyRestart);
	const auto policyPersisted = viaPolicyRestart.keepDeletedLocally(
		kOtherPeer);

	auto keeper = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	const auto notArchivedWhileOff = keeper.archiveOnDeletion(
		kPeer,
		1,
		50,
		MakeMessage(kPeer, 1, u"mine"_q));
	const auto zeroRows = keeper.countArchivedMessages(kPeer);
	const auto forced = keeper.archiveOnDeletion(
		kPeer,
		1,
		50,
		MakeMessage(kPeer, 1, u"mine"_q),
		false,
		true);
	const auto forcedRow = keeper.findArchivedMessage(kPeer, 1);

	using Action = OwnDeletionAction;
	return FirstFailure({
		ExpectTrue("keep locally defaults OFF", offByDefault),
		ExpectTrue("keep locally can be set", setStatus.ok() && onNow),
		ExpectTrue("keep locally is per peer", otherUntouched),
		ExpectTrue("keep locally survives restart", persisted),
		ExpectTrue("keep locally can be cleared", clearStatus.ok() && cleared),
		ExpectTrue(
			"keep locally shares the privacy policy store",
			policyPersisted),
		ExpectTrue(
			"own deletion follows upstream by default",
			DeletedMessageArchive::EvaluateDeletionAction(false, false)
				== Action::UpstreamDelete),
		ExpectTrue(
			"keep locally revokes and retains",
			DeletedMessageArchive::EvaluateDeletionAction(false, true)
				== Action::RevokeAndKeepLocally),
		ExpectTrue(
			"already deleted item is erased permanently",
			DeletedMessageArchive::EvaluateDeletionAction(true, false)
				== Action::ErasePermanentlyLocally
				&& DeletedMessageArchive::EvaluateDeletionAction(true, true)
					== Action::ErasePermanentlyLocally),
		ExpectTrue(
			"nothing archived while archive is OFF",
			notArchivedWhileOff.ok()
				&& zeroRows.ok()
				&& zeroRows.value == 0),
		ExpectTrue(
			"forced keep locally archives even with archive OFF",
			forced.ok()
				&& forcedRow.ok()
				&& (forcedRow.value.flags
					& uint32(ArchiveRecordFlag::KeepLocally))
				&& forcedRow.value.formattedText.text == u"mine"_q),
	});
}

[[nodiscard]] QString CheckDeletedReplyBlockquote() {
	auto longBody = ArchiveText();
	longBody.text = QString(400, QChar('b'));
	longBody.entities.push_back({ 1, 0, 3 });
	longBody.entities.push_back({ 9, 390, 5 });

	const auto request = [&](ArchiveText target, bool deleted) {
		return DeletedReplyQuoteRequest{
			.targetIsDeleted = deleted,
			.authorName = u" Alice "_q,
			.targetText = std::move(target),
			.mediaSummary = u"Photo"_q,
			.outgoingText = { u"reply"_q, { { 2, 0, 5 } } },
			.boldEntityType = 100,
			.blockquoteEntityType = 200,
			.maxQuoteChars = 20,
			.fallbackAuthor = u"Someone"_q,
			.fallbackEmptyBody = u"Deleted message"_q,
		};
	};
	const auto live = DeletedMessageArchive::FormatDeletedReplyQuote(
		request({ u"hello"_q, {} }, false));
	const auto quoted = DeletedMessageArchive::FormatDeletedReplyQuote(
		request({ u"hello"_q, { { 1, 0, 5 } } }, true));
	const auto truncated = DeletedMessageArchive::FormatDeletedReplyQuote(
		request(longBody, true));
	const auto mediaOnly = DeletedMessageArchive::FormatDeletedReplyQuote(
		request({}, true));
	auto anonymous = request({ u"x"_q, {} }, true);
	anonymous.authorName = QString();
	const auto fallbackAuthor = DeletedMessageArchive::FormatDeletedReplyQuote(
		anonymous);

	return FirstFailure({
		ExpectTrue(
			"live reply target is left alone",
			!live.stripServerReplyTarget
				&& live.resultText.text == u"reply"_q),
		ExpectTrue(
			"deleted reply target is stripped",
			quoted.stripServerReplyTarget),
		ExpectTrue(
			"blockquote carries author and body before the reply",
			quoted.resultText.text == u"Alice\nhello\nreply"_q),
		ExpectTrue(
			"blockquote covers author and body, author is bold",
			quoted.resultText.entities.size() >= 4
				&& quoted.resultText.entities[0]
					== ArchiveTextEntity{ 200, 0, 11 }
				&& quoted.resultText.entities[1]
					== ArchiveTextEntity{ 100, 0, 5 }),
		ExpectTrue(
			"body and reply entities are shifted",
			quoted.resultText.entities[2]
					== ArchiveTextEntity{ 1, 6, 5 }
				&& quoted.resultText.entities[3]
					== ArchiveTextEntity{ 2, 12, 5 }),
		ExpectTrue(
			"long quotes are truncated with entities clipped",
			truncated.resultText.text
					== u"Alice\n"_q + QString(19, QChar('b'))
						+ QChar(0x2026) + u"\nreply"_q
				&& truncated.resultText.entities.size() == 4),
		ExpectTrue(
			"media-only target quotes its summary",
			mediaOnly.resultText.text == u"Alice\nPhoto\nreply"_q),
		ExpectTrue(
			"missing author uses the fallback",
			fallbackAuthor.resultText.text.startsWith(u"Someone\nx"_q)),
		ExpectTrue(
			"service hint appends the deleted mark once",
			DeletedMessageArchive::FormatServiceDeletedHint(
					u"Bob joined"_q,
					u"deleted"_q)
				== u"Bob joined (deleted)"_q
				&& DeletedMessageArchive::FormatServiceDeletedHint(
						u"Bob joined (deleted)"_q,
						u"deleted"_q)
					== u"Bob joined (deleted)"_q
				&& DeletedMessageArchive::FormatServiceDeletedHint(
						u"Bob joined"_q,
						u"  "_q)
					== u"Bob joined"_q),
	});
}

[[nodiscard]] QString CheckPermanentEraseAndWipe() {
	auto env = OpenArchive();
	if (!env.open(QByteArray("erase-key"))) {
		return u"failed to open encrypted database"_q;
	}
	auto archive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	archive.setSaveDeletedMessages(true);
	for (const auto id : { int64(1), int64(2), int64(3) }) {
		archive.captureMessage(MakeMessage(kPeer, id, u"keep me"_q));
		archive.archiveOnDeletion(kPeer, id, 10);
	}
	archive.captureMessage(MakeMessage(kOtherPeer, 1, u"other"_q));
	archive.archiveOnDeletion(kOtherPeer, 1, 10);
	archive.captureMessage(MakeMessage(kPeer, 4, u"still buffered"_q));

	const auto before = archive.countArchivedMessages();
	const auto erased = archive.permanentlyEraseMessage(kPeer, 2);
	const auto erasedBuffered = archive.permanentlyEraseMessage(kPeer, 4);
	const auto gone = archive.findArchivedMessage(kPeer, 2);
	const auto neighbour = archive.findArchivedMessage(kPeer, 3);
	const auto bufferedGone = !archive.buffer().find(kPeer, 4);
	const auto afterOne = archive.countArchivedMessages(kPeer);

	const auto peerErased = archive.deleteArchivedMessagesForPeer(kPeer);
	const auto afterPeer = archive.countArchivedMessages();
	const auto otherSurvives = archive.findArchivedMessage(kOtherPeer, 1);

	archive.clearLocalState();
	env.database.close();
	const auto removed = LocalDatabase::RemoveFiles(env.path);

	return FirstFailure({
		ExpectTrue("four rows before erase", before.ok() && before.value == 4),
		ExpectTrue("single message erase succeeds", erased.ok()),
		ExpectTrue("erasing a buffered entry succeeds", erasedBuffered.ok()),
		ExpectTrue(
			"erased message is gone for good",
			!gone.ok() && gone.status.error == DbError::NotFound),
		ExpectTrue("neighbour is untouched", neighbour.ok()),
		ExpectTrue("buffer entry dropped", bufferedGone),
		ExpectTrue(
			"count reflects single erase",
			afterOne.ok() && afterOne.value == 2),
		ExpectTrue("peer erase succeeds", peerErased.ok()),
		ExpectTrue(
			"peer erase leaves other peers",
			afterPeer.ok() && afterPeer.value == 1 && otherSurvives.ok()),
		ExpectTrue("logout wipe removes database files", removed.ok()),
		ExpectTrue(
			"no database files remain after wipe",
			!QFileInfo::exists(env.path)
				&& !QFileInfo::exists(env.path + u"-wal"_q)
				&& !QFileInfo::exists(env.path + u"-shm"_q)),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		Check{ "lru_buffer_eviction", CheckLruBufferEviction },
		Check{
			"capture_gating_and_channels",
			CheckCaptureGatingAndChannels,
		},
		Check{
			"encrypted_round_trip_and_zero_plaintext",
			CheckEncryptedRoundTripAndZeroPlaintext,
		},
		Check{ "media_only_preservation", CheckMediaOnlyPreservation },
		Check{
			"inline_merge_ordering_and_fallback",
			CheckInlineMergeOrderingAndFallback,
		},
		Check{ "corrupt_payload_fallback", CheckCorruptPayloadFallback },
		Check{ "keep_locally_rules", CheckKeepLocallyRules },
		Check{ "deleted_reply_blockquote", CheckDeletedReplyBlockquote },
		Check{ "permanent_erase_and_wipe", CheckPermanentEraseAndWipe },
	});
}
