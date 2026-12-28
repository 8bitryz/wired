/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_edit_history.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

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
using WiredGram::ArchivePeerKind;
using WiredGram::ArchiveText;
using WiredGram::ArchiveTextEntity;
using WiredGram::BlockPayloadCipher;
using WiredGram::DbError;
using WiredGram::DeletedMessageArchive;
using WiredGram::EditCaptureInput;
using WiredGram::EditCaptureOutcome;
using WiredGram::EditedMarkStyle;
using WiredGram::EditHistoryArchive;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;
using WiredGram::SavedEditRevision;
using WiredGram::Settings;

constexpr auto kAccount = Settings::AccountId(2002);
constexpr auto kPeer = uint64(5001);
constexpr auto kChannelPeer = uint64(6002);
constexpr auto kTopicId = int64(42);
constexpr auto kBaseTime = int64(1'700'000'000);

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

struct OpenArchive {
	QTemporaryDir dir;
	Settings settings;
	LocalDatabase database;
	QString path;

	[[nodiscard]] bool open(const QByteArray &key) {
		if (!dir.isValid()) {
			return false;
		}
		settings.setPath(dir.filePath(u"wiredgram_settings.json"_q));
		path = dir.filePath(u"wiredgram.db"_q);
		return database.open(path, MakeTestCipher(key)).ok();
	}
};

[[nodiscard]] EditCaptureInput MakeEdit(
		uint64 peerId,
		int64 msgId,
		const QString &previousText,
		const QString &nextText,
		int64 previousEditDate,
		int64 capturedAt,
		bool outgoing = false,
		bool isBroadcastChannel = false) {
	auto input = EditCaptureInput();
	input.meta.peerId = peerId;
	input.meta.msgId = msgId;
	input.meta.fromId = outgoing ? kAccount : uint64(99);
	input.meta.authorName = outgoing ? u"Me"_q : u"Bob"_q;
	input.meta.outgoing = outgoing;
	input.previousText.text = previousText;
	input.nextText.text = nextText;
	input.previousEditDate = previousEditDate;
	input.capturedAt = capturedAt;
	input.isBroadcastChannel = isBroadcastChannel;
	return input;
}

[[nodiscard]] QByteArray ReadAllDatabaseBytes(const QString &dbPath) {
	auto combined = QByteArray();
	for (const auto &suffix : { QString(), u"-wal"_q, u"-shm"_q }) {
		auto file = QFile(dbPath + suffix);
		if (file.open(QIODevice::ReadOnly)) {
			combined.append(file.readAll());
		}
	}
	return combined;
}

[[nodiscard]] QString CheckOptInDefaultsAndSharedSettings() {
	auto env = OpenArchive();
	if (!env.open("edit-defaults-key")) {
		return u"failed to open test database"_q;
	}
	auto deletedArchive = DeletedMessageArchive(
		env.settings,
		kAccount,
		&env.database);
	auto editHistory = EditHistoryArchive(
		env.settings,
		kAccount,
		&env.database);

	const auto defaultOff = !editHistory.saveEditHistory()
		&& !editHistory.includeChannels()
		&& (editHistory.editedMarkStyle() == EditedMarkStyle::Text)
		&& (editHistory.editedMark() == EditHistoryArchive::DefaultEditedMark())
		&& (editHistory.retentionDays() == 0)
		&& !editHistory.shouldCapturePeer(ArchivePeerKind::User)
		&& !editHistory.shouldCapturePeer(ArchivePeerKind::BroadcastChannel);

	const auto blockedWhileOff = editHistory.captureEdit(
		MakeEdit(kPeer, 10, u"first"_q, u"second"_q, kBaseTime, kBaseTime + 5));
	const auto countWhileOff = editHistory.countRevisions();

	auto markNotifications = 0;
	auto lifetime = rpl::lifetime();
	editHistory.markConfigChanges() | rpl::on_next([&] {
		++markNotifications;
	}, lifetime);

	editHistory.setSaveEditHistory(true);
	deletedArchive.setIncludeChannels(true);
	deletedArchive.setRetentionDays(90);
	editHistory.setEditedMarkStyle(EditedMarkStyle::Icon);
	editHistory.setEditedMark(u"edited*"_q);
	const auto savedJson = env.settings.save();

	auto reloadedSettings = Settings(env.settings.path());
	const auto loadedJson = reloadedSettings.load();
	auto reloaded = EditHistoryArchive(
		reloadedSettings,
		kAccount,
		&env.database);

	return FirstFailure({
		ExpectTrue("defaults start opt-in OFF", defaultOff),
		ExpectTrue(
			"capture returns Disabled while OFF",
			blockedWhileOff.outcome == EditCaptureOutcome::Disabled),
		ExpectTrue(
			"zero revisions written while OFF",
			countWhileOff && countWhileOff.value == 0),
		ExpectTrue(
			"includeChannels shared with DeletedMessageArchive",
			editHistory.includeChannels()),
		ExpectTrue(
			"retentionDays shared with DeletedMessageArchive",
			editHistory.retentionDays() == 90),
		ExpectTrue("markConfigChanges fired", markNotifications >= 2),
		ExpectTrue("settings saved to JSON", savedJson),
		ExpectTrue("settings reloaded from JSON", loadedJson.ok()),
		ExpectTrue("reloaded saveEditHistory", reloaded.saveEditHistory()),
		ExpectTrue("reloaded includeChannels", reloaded.includeChannels()),
		ExpectTrue(
			"reloaded editedMarkStyle is Icon",
			reloaded.editedMarkStyle() == EditedMarkStyle::Icon),
		ExpectTrue(
			"reloaded editedMark persisted",
			reloaded.editedMark() == u"edited*"_q),
		ExpectTrue(
			"reloaded retentionDays persisted",
			reloaded.retentionDays() == 90),
	});
}

[[nodiscard]] QString CheckIncomingOwnCaptureAndChronology() {
	auto env = OpenArchive();
	if (!env.open("edit-capture-key")) {
		return u"failed to open test database"_q;
	}
	auto archive = EditHistoryArchive(env.settings, kAccount, &env.database);
	archive.setSaveEditHistory(true);

	auto revEvents = std::vector<std::pair<uint64, int64>>();
	auto lifetime = rpl::lifetime();
	archive.revisionsChanged() | rpl::on_next([&](auto key) {
		revEvents.push_back(key);
	}, lifetime);

	auto firstIncoming = MakeEdit(
		kPeer,
		101,
		u"Initial text"_q,
		u"Edited once"_q,
		kBaseTime,
		kBaseTime + 30,
		false);
	firstIncoming.meta.topicId = kTopicId;
	const auto r1 = archive.captureEdit(firstIncoming);

	auto secondIncoming = MakeEdit(
		kPeer,
		101,
		u"Edited once"_q,
		u"Edited twice"_q,
		kBaseTime + 30,
		kBaseTime + 90,
		false);
	secondIncoming.meta.topicId = kTopicId;
	const auto r2 = archive.captureEdit(secondIncoming);

	const auto ownEdit = archive.captureEdit(MakeEdit(
		kPeer,
		102,
		u"My draft"_q,
		u"My fixed draft"_q,
		kBaseTime + 100,
		kBaseTime + 120,
		true));

	const auto has101BeforeRestart = archive.hasRevisions(kPeer, 101);
	const auto has102BeforeRestart = archive.hasRevisions(kPeer, 102);
	const auto has103BeforeRestart = archive.hasRevisions(kPeer, 103);

	auto reopened = EditHistoryArchive(env.settings, kAccount, &env.database);
	const auto has101AfterRestart = reopened.hasRevisions(kPeer, 101);
	const auto has102AfterRestart = reopened.hasRevisions(kPeer, 102);
	const auto has103AfterRestart = reopened.hasRevisions(kPeer, 103);

	const auto listed = reopened.listRevisions(kPeer, 101);
	const auto ownListed = reopened.listRevisions(kPeer, 102);

	return FirstFailure({
		ExpectTrue("first incoming edit captured", r1.saved() && r1.revisionId > 0),
		ExpectTrue("second incoming edit captured", r2.saved() && r2.revisionId > r1.revisionId),
		ExpectTrue("own outgoing edit captured", ownEdit.saved()),
		ExpectTrue("revisionsChanged fired three times", revEvents.size() == 3),
		ExpectTrue("hasRevisions true for edited incoming", has101BeforeRestart),
		ExpectTrue("hasRevisions true for edited own", has102BeforeRestart),
		ExpectTrue("hasRevisions false for untouched msg", !has103BeforeRestart),
		ExpectTrue("hasRevisions survives restart (101)", has101AfterRestart),
		ExpectTrue("hasRevisions survives restart (102)", has102AfterRestart),
		ExpectTrue("hasRevisions remains false after restart (103)", !has103AfterRestart),
		ExpectTrue("two revisions listed for 101", listed && listed.value.size() == 2),
		ExpectTrue(
			"chronological order oldest first",
			listed
				&& listed.value[0].formattedText.text == u"Initial text"_q
				&& listed.value[0].editDate == kBaseTime
				&& listed.value[0].capturedAt == kBaseTime + 30
				&& listed.value[0].meta.topicId == kTopicId
				&& listed.value[1].formattedText.text == u"Edited once"_q
				&& listed.value[1].editDate == kBaseTime + 30
				&& listed.value[1].capturedAt == kBaseTime + 90),
		ExpectTrue(
			"own outgoing metadata preserved",
			ownListed
				&& ownListed.value.size() == 1
				&& ownListed.value[0].meta.outgoing
				&& ownListed.value[0].meta.authorName == u"Me"_q
				&& ownListed.value[0].formattedText.text == u"My draft"_q),
	});
}

[[nodiscard]] QString CheckFormattingRoundTripAndRichEntities() {
	auto env = OpenArchive();
	if (!env.open("edit-entities-key")) {
		return u"failed to open test database"_q;
	}
	auto archive = EditHistoryArchive(env.settings, kAccount, &env.database);
	archive.setSaveEditHistory(true);

	auto rich = ArchiveText{
		.text = u"Bold italic code https://wiredgram.example quote \U0001F512"_q,
		.entities = {
			ArchiveTextEntity{ .type = 1, .offset = 0, .length = 4 },
			ArchiveTextEntity{ .type = 2, .offset = 5, .length = 6 },
			ArchiveTextEntity{ .type = 3, .offset = 12, .length = 4, .data = u"cpp"_q },
			ArchiveTextEntity{ .type = 4, .offset = 17, .length = 25, .data = u"https://wiredgram.example/secret"_q },
			ArchiveTextEntity{ .type = 5, .offset = 43, .length = 5, .data = u"5368324170671202286"_q },
		},
	};
	auto nextSameTextNewFormatting = ArchiveText{
		.text = rich.text,
		.entities = {
			ArchiveTextEntity{ .type = 2, .offset = 0, .length = 4 },
		},
	};

	auto input = MakeEdit(kPeer, 201, QString(), QString(), kBaseTime, kBaseTime + 10);
	input.previousText = rich;
	input.nextText = nextSameTextNewFormatting;
	const auto formattingOnly = archive.captureEdit(input);

	const auto listed = archive.listRevisions(kPeer, 201);
	const auto exactMatch = listed
		&& listed.value.size() == 1
		&& (listed.value[0].formattedText == rich);

	const auto corrupt = EditHistoryArchive::DeserializeRevisionPayload(
		QByteArray("not-a-valid-payload"),
		1,
		kPeer,
		0,
		201,
		kBaseTime,
		kBaseTime + 10);

	return FirstFailure({
		ExpectTrue("formatting-only edit captured", formattingOnly.saved()),
		ExpectTrue("entities and unicode round-trip exactly", exactMatch),
		ExpectTrue("corrupt payload safely returns nullopt", !corrupt.has_value()),
	});
}

[[nodiscard]] QString CheckSilentDuplicateAndPrivacyExclusions() {
	auto env = OpenArchive();
	if (!env.open("edit-exclusions-key")) {
		return u"failed to open test database"_q;
	}
	auto archive = EditHistoryArchive(env.settings, kAccount, &env.database);
	archive.setSaveEditHistory(true);

	const auto channelOff = archive.captureEdit(MakeEdit(
		kChannelPeer,
		301,
		u"Channel post v1"_q,
		u"Channel post v2"_q,
		kBaseTime,
		kBaseTime + 10,
		false,
		true));

	auto silent = MakeEdit(kPeer, 302, u"Silent v1"_q, u"Silent v2"_q, kBaseTime, kBaseTime + 10);
	silent.isEditHide = true;
	const auto silentRes = archive.captureEdit(silent);

	const auto emptyPrev = archive.captureEdit(MakeEdit(
		kPeer,
		303,
		u"   "_q,
		u"Added caption"_q,
		kBaseTime,
		kBaseTime + 10));

	const auto clearedCaption = archive.captureEdit(MakeEdit(
		kPeer,
		304,
		u"Removed caption"_q,
		QString(),
		kBaseTime,
		kBaseTime + 10));

	const auto unchanged = archive.captureEdit(MakeEdit(
		kPeer,
		305,
		u"Same text"_q,
		u"Same text"_q,
		kBaseTime,
		kBaseTime + 10));

	auto ttl = MakeEdit(kPeer, 306, u"View once caption"_q, u"Edited"_q, kBaseTime, kBaseTime + 10);
	ttl.isTtlCoveredMedia = true;
	const auto ttlRes = archive.captureEdit(ttl);

	auto service = MakeEdit(kPeer, 307, u"Service"_q, u"Service 2"_q, kBaseTime, kBaseTime + 10);
	service.isServiceMessage = true;
	const auto serviceRes = archive.captureEdit(service);

	auto placeholder = MakeEdit(kPeer, 308, u"Old"_q, u"Uploading"_q, kBaseTime, kBaseTime + 10);
	placeholder.isLocalPlaceholder = true;
	const auto placeholderRes = archive.captureEdit(placeholder);

	const auto firstA = archive.captureEdit(MakeEdit(
		kPeer,
		309,
		u"Version A"_q,
		u"Version B"_q,
		kBaseTime,
		kBaseTime + 10));
	const auto dupA = archive.captureEdit(MakeEdit(
		kPeer,
		309,
		u"Version A"_q,
		u"Version B"_q,
		kBaseTime,
		kBaseTime + 11));
	const auto secondB = archive.captureEdit(MakeEdit(
		kPeer,
		309,
		u"Version B"_q,
		u"Version A"_q,
		kBaseTime + 10,
		kBaseTime + 20));
	const auto revertedA = archive.captureEdit(MakeEdit(
		kPeer,
		309,
		u"Version A"_q,
		u"Version C"_q,
		kBaseTime + 20,
		kBaseTime + 30));
	const auto history309 = archive.listRevisions(kPeer, 309);

	archive.setIncludeChannels(true);
	const auto channelOn = archive.captureEdit(MakeEdit(
		kChannelPeer,
		301,
		u"Channel post v1"_q,
		u"Channel post v2"_q,
		kBaseTime,
		kBaseTime + 40,
		false,
		true));

	return FirstFailure({
		ExpectTrue(
			"broadcast channel excluded when includeChannels is OFF",
			channelOff.outcome == EditCaptureOutcome::ExcludedChannel),
		ExpectTrue(
			"silent edit_hide ignored",
			silentRes.outcome == EditCaptureOutcome::IgnoredSilentEdit),
		ExpectTrue(
			"empty/whitespace previous text ignored",
			emptyPrev.outcome == EditCaptureOutcome::IgnoredEmptyText),
		ExpectTrue(
			"clearing non-empty caption captures prior text",
			clearedCaption.saved()),
		ExpectTrue(
			"unchanged text+entities ignored",
			unchanged.outcome == EditCaptureOutcome::IgnoredUnchanged),
		ExpectTrue(
			"TTL view-once media excluded",
			ttlRes.outcome == EditCaptureOutcome::ExcludedPrivacy),
		ExpectTrue(
			"service message excluded",
			serviceRes.outcome == EditCaptureOutcome::ExcludedPrivacy),
		ExpectTrue(
			"local placeholder excluded",
			placeholderRes.outcome == EditCaptureOutcome::ExcludedPrivacy),
		ExpectTrue("initial A -> B saved", firstA.saved()),
		ExpectTrue(
			"consecutive duplicate A ignored",
			dupA.outcome == EditCaptureOutcome::IgnoredDuplicate),
		ExpectTrue("B -> A transition saved", secondB.saved()),
		ExpectTrue("revert A -> C transition saved", revertedA.saved()),
		ExpectTrue(
			"A -> B -> A -> C retains 3 transitions",
			history309
				&& history309.value.size() == 3
				&& history309.value[0].formattedText.text == u"Version A"_q
				&& history309.value[1].formattedText.text == u"Version B"_q
				&& history309.value[2].formattedText.text == u"Version A"_q),
		ExpectTrue(
			"broadcast channel captured once includeChannels is ON",
			channelOn.saved() && archive.hasRevisions(kChannelPeer, 301)),
	});
}

[[nodiscard]] QString CheckDiskConfidentialityAndWipe() {
	auto env = OpenArchive();
	if (!env.open("confidential-local-key-1")) {
		return u"failed to open test database"_q;
	}
	auto archive = EditHistoryArchive(env.settings, kAccount, &env.database);
	archive.setSaveEditHistory(true);

	const auto secretBody = u"TOP_SECRET_EDIT_REVISION_PLAINTEXT_98765"_q;
	const auto secretUrl = u"https://private.wiredgram.invalid/token/xyzzy"_q;
	const auto secretAuthor = u"ConfidentialAuthorAlias42"_q;

	auto input = MakeEdit(kPeer, 401, secretBody, u"Public text"_q, kBaseTime, kBaseTime + 15);
	input.meta.authorName = secretAuthor;
	input.previousText.entities.push_back(ArchiveTextEntity{
		.type = 4,
		.offset = 0,
		.length = 10,
		.data = secretUrl,
	});
	const auto captured = archive.captureEdit(input);

	const auto rawDisk = ReadAllDatabaseBytes(env.path);
	const auto noBodyOnDisk = !rawDisk.contains(secretBody.toUtf8());
	const auto noUrlOnDisk = !rawDisk.contains(secretUrl.toUtf8());
	const auto noAuthorOnDisk = !rawDisk.contains(secretAuthor.toUtf8());

	env.database.close();

	auto wrongKeyDb = LocalDatabase();
	const auto openedWrong = wrongKeyDb.open(
		env.path,
		MakeTestCipher("wrong-local-key-2"));
	const auto wrongKeyRead = wrongKeyDb.listEditRevisions(kPeer, 401);
	wrongKeyDb.close();

	const auto removed = LocalDatabase::RemoveFiles(env.path);
	const auto dbGone = !QFileInfo::exists(env.path)
		&& !QFileInfo::exists(env.path + u"-wal"_q)
		&& !QFileInfo::exists(env.path + u"-shm"_q);

	return FirstFailure({
		ExpectTrue("confidential edit saved", captured.saved()),
		ExpectTrue("raw database files non-empty", !rawDisk.isEmpty()),
		ExpectTrue("zero revision body plaintext on disk", noBodyOnDisk),
		ExpectTrue("zero entity URL plaintext on disk", noUrlOnDisk),
		ExpectTrue("zero author name plaintext on disk", noAuthorOnDisk),
		ExpectTrue("wrong key opens sqlite container", openedWrong.ok()),
		ExpectTrue(
			"wrong key fails decryption",
			!wrongKeyRead && wrongKeyRead.status.error == DbError::DecryptionFailed),
		ExpectTrue("logout/reset wipe succeeds", removed.ok()),
		ExpectTrue("all database files deleted on wipe", dbGone),
	});
}

[[nodiscard]] QString CheckRetentionPruningCleanupAndSearch() {
	auto env = OpenArchive();
	if (!env.open("edit-retention-key")) {
		return u"failed to open test database"_q;
	}
	auto archive = EditHistoryArchive(env.settings, kAccount, &env.database);
	archive.setSaveEditHistory(true);

	const auto day = EditHistoryArchive::kSecondsPerDay;
	const auto now = kBaseTime + 100 * day;

	const auto oldSaved = archive.captureEdit(MakeEdit(
		kPeer,
		501,
		u"Ancient beta revision"_q,
		u"Current"_q,
		now - 45 * day,
		now - 40 * day));
	const auto recentSaved = archive.captureEdit(MakeEdit(
		kPeer,
		501,
		u"Recent gamma revision"_q,
		u"Current 2"_q,
		now - 10 * day,
		now - 5 * day));
	const auto otherMsgSaved = archive.captureEdit(MakeEdit(
		kPeer,
		502,
		u"Another message revision"_q,
		u"Updated"_q,
		now - 2 * day,
		now - day));

	const auto foreverPruned = archive.pruneExpired(now);
	const auto foreverCount = archive.listRevisions(kPeer, 501, now);

	archive.setRetentionDays(30);
	const auto filteredBeforePrune = archive.listRevisions(kPeer, 501, now);
	const auto expiredHiddenInHas = [&] {
		const auto expiredOnly = archive.captureEdit(MakeEdit(
			kPeer,
			503,
			u"Stale single revision"_q,
			u"Now"_q,
			now - 60 * day,
			now - 50 * day));
		return expiredOnly.saved() && !archive.hasRevisions(kPeer, 503, now);
	}();

	const auto pruned30 = archive.pruneExpired(now);
	const auto afterPrune501 = archive.listRevisions(kPeer, 501, now);
	const auto has503AfterPrune = archive.hasRevisions(kPeer, 503, now);

	const auto queryHits = EditHistoryArchive::FilterRevisionsByQuery(
		foreverCount.value,
		u"GAMMA"_q);

	const auto deletedOne = archive.deleteRevisionsForMessage(kPeer, 501);
	const auto has501AfterDelete = archive.hasRevisions(kPeer, 501, now);
	const auto has502Still = archive.hasRevisions(kPeer, 502, now);

	const auto deletedPeer = archive.deleteRevisionsForPeer(kPeer);
	const auto countAfterPeerClear = archive.countRevisions(kPeer);

	return FirstFailure({
		ExpectTrue("seeded revisions saved", oldSaved.saved() && recentSaved.saved() && otherMsgSaved.saved()),
		ExpectTrue("Forever retention prunes nothing", foreverPruned && foreverPruned.value == 0),
		ExpectTrue("Forever lists both revisions", foreverCount && foreverCount.value.size() == 2),
		ExpectTrue(
			"30-day retention filters expired on read",
			filteredBeforePrune
				&& filteredBeforePrune.value.size() == 1
				&& filteredBeforePrune.value[0].formattedText.text == u"Recent gamma revision"_q),
		ExpectTrue("expired-only message hidden from hasRevisions", expiredHiddenInHas),
		ExpectTrue("30-day prune deletes 2 expired rows", pruned30 && pruned30.value == 2),
		ExpectTrue(
			"recent revision survives 30-day prune",
			afterPrune501 && afterPrune501.value.size() == 1),
		ExpectTrue("pruned 503 hasRevisions is false", !has503AfterPrune),
		ExpectTrue(
			"case-insensitive viewer search matches gamma",
			queryHits.size() == 1
				&& queryHits[0].formattedText.text == u"Recent gamma revision"_q),
		ExpectTrue("deleteRevisionsForMessage succeeds", deletedOne.ok()),
		ExpectTrue("deleted message 501 has no revisions", !has501AfterDelete),
		ExpectTrue("sibling message 502 retained", has502Still),
		ExpectTrue("deleteRevisionsForPeer succeeds", deletedPeer.ok()),
		ExpectTrue(
			"peer revision count is zero after peer delete",
			countAfterPeerClear && countAfterPeerClear.value == 0),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		Check{ "opt_in_defaults_and_shared_settings", CheckOptInDefaultsAndSharedSettings },
		Check{ "incoming_own_capture_and_chronology", CheckIncomingOwnCaptureAndChronology },
		Check{ "formatting_round_trip_and_rich_entities", CheckFormattingRoundTripAndRichEntities },
		Check{ "silent_duplicate_and_privacy_exclusions", CheckSilentDuplicateAndPrivacyExclusions },
		Check{ "disk_confidentiality_and_wipe", CheckDiskConfidentialityAndWipe },
		Check{ "retention_pruning_cleanup_and_search", CheckRetentionPruningCleanupAndSearch },
	});
}
