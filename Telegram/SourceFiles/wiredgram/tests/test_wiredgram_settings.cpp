/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_settings.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>

#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::Settings;
using Section = Settings::Section;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString CheckGeneralPreferences() {
	using namespace WiredGram;
	auto &settings = Settings::Global();
	auto values = std::vector<bool>();
	auto lifetime = rpl::lifetime();
	kShowPeerId.value() | rpl::on_next([&](bool enabled) {
		values.push_back(enabled);
	}, lifetime);
	const auto defaults = kShowPeerId.enabled()
		&& kBotApiId.enabled()
		&& kInstantNotifications.enabled()
		&& kMaterialSounds.enabled()
		&& !kProfileDc.enabled()
		&& !kRoundSeek.enabled()
		&& !kBulkDelete.enabled()
		&& !kGameePhotos.enabled()
		&& !kLargeOnline.enabled()
		&& !kAndroidWebview.enabled();
	settings.setBool(Section::General, kShowPeerId.key.toString(), false);
	settings.setBool(Section::General, kProfileDc.key.toString(), true);
	const auto overridden = !kShowPeerId.enabled() && kProfileDc.enabled();
	settings.resetToDefaults();
	return FirstFailure({
		ExpectTrue("general preference defaults", defaults),
		ExpectTrue("explicit values take precedence", overridden),
		ExpectTrue(
			"unrelated changes are filtered out",
			values == std::vector<bool>({ true, false, true })),
	});
}

[[nodiscard]] QString CheckMissingFileLoadsDefaults() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto defaultPath = Settings::DefaultPath(tempDir.path());
	const auto expectedPath = QDir(tempDir.path()).filePath(
		u"tdata/wiredgram_settings.json"_q);

	auto settings = Settings(defaultPath);
	const auto result = settings.load();

	return FirstFailure({
		ExpectTrue("default path targets tdata", defaultPath == expectedPath),
		ExpectTrue(
			"empty working dir returns empty path",
			Settings::DefaultPath(QString()).isEmpty()),
		ExpectTrue(
			"missing file reports NotFound",
			result.status == Settings::LoadStatus::NotFound),
		ExpectTrue("missing file is ok", result.ok()),
		ExpectTrue("not loaded from disk", !result.loadedFromDisk()),
		ExpectTrue("schema version is 1", result.schemaVersion == 1),
		ExpectTrue(
			"settings schema version is 1",
			settings.schemaVersion() == 1),
		ExpectTrue("not dirty after missing load", !settings.isDirty()),
		ExpectTrue(
			"bool fallback returned",
			settings.boolValue(Section::Ghost, u"enabled"_q, true)),
		ExpectTrue(
			"int fallback returned",
			settings.intValue(Section::Archive, u"retentionDays"_q, 30) == 30),
		ExpectTrue(
			"string fallback returned",
			settings.stringValue(Section::MaterialYou, u"seed"_q, u"#2e7d32"_q)
				== u"#2e7d32"_q),
	});
}

[[nodiscard]] QString CheckTypedRoundTripAndSchemaLayout() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"tdata/wiredgram_settings.json"_q);

	{
		auto settings = Settings(path);
		settings.setBool(Section::MaterialYou, u"enabled"_q, true);
		settings.setString(Section::MaterialYou, u"seedColor"_q, u"#4caf50"_q);
		settings.setDouble(Section::MaterialYou, u"contrast"_q, 1.25);
		settings.setBool(Section::Ghost, u"hideReadReceipts"_q, true);
		settings.setInt(Section::Archive, u"maxRevisions"_q, 50);
		settings.setBool(Section::LocalPremium, u"hideSponsored"_q, true);
		settings.setBool(Section::General, u"showRegistrationDate"_q, true);
		settings.setStringList(
			Section::IconPacks,
			u"activeStack"_q,
			{ u"solar"_q, u"custom-pack"_q });

		auto error = QString();
		if (!settings.flush(&error)) {
			return u"flush failed: "_q + error;
		}
	}

	auto rawBytes = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(path, rawBytes, &readError)) {
		return u"ReadFileBytes failed: "_q + readError;
	}
	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(rawBytes, &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return u"saved file is not valid JSON object"_q;
	}
	const auto root = doc.object();

	auto reloaded = Settings(path);
	const auto loaded = reloaded.load();

	return FirstFailure({
		ExpectTrue("root version is 1", root.value(u"version"_q).toInt() == 1),
		ExpectTrue("materialYou block exists", root.value(u"materialYou"_q).isObject()),
		ExpectTrue("ghost block exists", root.value(u"ghost"_q).isObject()),
		ExpectTrue("archive block exists", root.value(u"archive"_q).isObject()),
		ExpectTrue("localPremium block exists", root.value(u"localPremium"_q).isObject()),
		ExpectTrue("general block exists", root.value(u"general"_q).isObject()),
		ExpectTrue("iconPacks block exists", root.value(u"iconPacks"_q).isObject()),
		ExpectTrue(
			"accounts omitted when unused",
			!root.contains(u"accounts"_q)),
		ExpectTrue("reload status Ok", loaded.status == Settings::LoadStatus::Ok),
		ExpectTrue("reload loadedFromDisk", loaded.loadedFromDisk()),
		ExpectTrue(
			"materialYou.enabled persisted",
			reloaded.boolValue(Section::MaterialYou, u"enabled"_q, false)),
		ExpectTrue(
			"materialYou.seedColor persisted",
			reloaded.stringValue(Section::MaterialYou, u"seedColor"_q)
				== u"#4caf50"_q),
		ExpectTrue(
			"materialYou.contrast persisted",
			reloaded.doubleValue(Section::MaterialYou, u"contrast"_q) == 1.25),
		ExpectTrue(
			"ghost.hideReadReceipts persisted",
			reloaded.boolValue(Section::Ghost, u"hideReadReceipts"_q, false)),
		ExpectTrue(
			"archive.maxRevisions persisted",
			reloaded.intValue(Section::Archive, u"maxRevisions"_q) == 50),
		ExpectTrue(
			"localPremium.hideSponsored persisted",
			reloaded.boolValue(Section::LocalPremium, u"hideSponsored"_q)),
		ExpectTrue(
			"general.showRegistrationDate persisted",
			reloaded.boolValue(Section::General, u"showRegistrationDate"_q)),
		ExpectTrue(
			"iconPacks.activeStack persisted",
			reloaded.stringListValue(Section::IconPacks, u"activeStack"_q)
				== QStringList({ u"solar"_q, u"custom-pack"_q })),
		ExpectTrue(
			"type mismatch falls back safely",
			reloaded.intValue(Section::MaterialYou, u"seedColor"_q, 77) == 77),
		ExpectTrue(
			"non-integral number falls back for int",
			reloaded.intValue(Section::MaterialYou, u"contrast"_q, 99) == 99),
	});
}

[[nodiscard]] QString CheckPerAccountOverridesRoundTrip() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"wiredgram_settings.json"_q);
	constexpr auto kUserA = Settings::AccountId(123456789ULL);
	constexpr auto kUserB = Settings::AccountId(9007199254740991ULL);

	{
		auto settings = Settings(path);
		settings.setBool(Section::Ghost, u"hideTyping"_q, true);
		settings.setInt(Section::Archive, u"retentionDays"_q, 30);

		const auto zeroRejected = !settings.setAccountBool(
			0,
			Section::Ghost,
			u"hideTyping"_q,
			false);
		if (!zeroRejected) {
			return u"zero AccountId should be rejected"_q;
		}

		settings.setAccountBool(kUserA, Section::Ghost, u"hideTyping"_q, false);
		settings.setAccountInt(kUserA, Section::Archive, u"retentionDays"_q, 7);
		settings.setAccountString(
			kUserB,
			Section::MaterialYou,
			u"seedColor"_q,
			u"#1976d2"_q);
		settings.setAccountStringList(
			kUserB,
			Section::IconPacks,
			u"activeStack"_q,
			{ u"minimal"_q });

		auto error = QString();
		if (!settings.flush(&error)) {
			return u"flush failed: "_q + error;
		}
	}

	auto rawBytes = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(path, rawBytes, &readError)) {
		return u"ReadFileBytes failed: "_q + readError;
	}
	const auto root = QJsonDocument::fromJson(rawBytes).object();
	const auto accountsJson = root.value(u"accounts"_q).toObject();

	auto reloaded = Settings(path);
	const auto loaded = reloaded.load();
	if (!loaded.loadedFromDisk()) {
		return u"reload failed: "_q + loaded.error;
	}

	const auto userAOverride = reloaded.accountBoolOverride(
		kUserA,
		Section::Ghost,
		u"hideTyping"_q);
	const auto userBOverride = reloaded.accountBoolOverride(
		kUserB,
		Section::Ghost,
		u"hideTyping"_q);
	const auto loadedIds = reloaded.accountIds();
	const auto hasOverridesA = reloaded.hasAccountOverrides(kUserA);
	const auto userARetention = reloaded.effectiveInt(
		kUserA,
		Section::Archive,
		u"retentionDays"_q,
		1);
	const auto userBRetention = reloaded.effectiveInt(
		kUserB,
		Section::Archive,
		u"retentionDays"_q,
		1);
	const auto userBSeedColor = reloaded.effectiveString(
		kUserB,
		Section::MaterialYou,
		u"seedColor"_q);
	const auto userBIconStack = reloaded.effectiveStringList(
		kUserB,
		Section::IconPacks,
		u"activeStack"_q);

	const auto clearedOne = reloaded.clearAccountOverride(
		kUserA,
		Section::Ghost,
		u"hideTyping"_q);
	const auto effectiveAfterClearOne = reloaded.effectiveBool(
		kUserA,
		Section::Ghost,
		u"hideTyping"_q,
		false);

	const auto clearedA = reloaded.clearAccountOverrides(kUserA);
	const auto clearedB = reloaded.clearAccountOverrides(kUserB);
	auto error = QString();
	if (!reloaded.flush(&error)) {
		return u"flush after clear failed: "_q + error;
	}
	const auto rootAfterClear = reloaded.toJsonObject();

	return FirstFailure({
		ExpectTrue(
			"AccountKey formats bare id",
			Settings::AccountKey(kUserA) == u"123456789"_q),
		ExpectTrue(
			"ParseAccountKey rejects zero and non-canonical",
			!Settings::ParseAccountKey(u"0"_q).has_value()
				&& !Settings::ParseAccountKey(u"0123"_q).has_value()
				&& !Settings::ParseAccountKey(u"abc"_q).has_value()
				&& Settings::ParseAccountKey(u"123456789"_q) == kUserA),
		ExpectTrue(
			"accounts object keyed by bare UserId string",
			accountsJson.contains(u"123456789"_q)
				&& accountsJson.contains(u"9007199254740991"_q)),
		ExpectTrue(
			"accountIds returns sorted bare ids",
			loadedIds == std::vector<Settings::AccountId>({ kUserA, kUserB })),
		ExpectTrue("hasAccountOverrides true for userA", hasOverridesA),
		ExpectTrue(
			"userA bool override loaded as false",
			userAOverride.has_value() && !(*userAOverride)),
		ExpectTrue("userB bool override absent", !userBOverride.has_value()),
		ExpectTrue(
			"userA effective retentionDays uses override",
			userARetention == 7),
		ExpectTrue(
			"userB effective retentionDays inherits app-wide",
			userBRetention == 30),
		ExpectTrue(
			"userB string override loaded",
			userBSeedColor == u"#1976d2"_q),
		ExpectTrue(
			"userB stringList override loaded",
			userBIconStack == QStringList({ u"minimal"_q })),
		ExpectTrue("clearAccountOverride returned true", clearedOne),
		ExpectTrue(
			"clearing single override falls back to app-wide true",
			effectiveAfterClearOne),
		ExpectTrue("clearAccountOverrides A returned true", clearedA),
		ExpectTrue("clearAccountOverrides B returned true", clearedB),
		ExpectTrue(
			"hasAccountOverrides false after clear",
			!reloaded.hasAccountOverrides(kUserA)),
		ExpectTrue(
			"accounts block omitted once all overrides cleared",
			!rootAfterClear.contains(u"accounts"_q)),
	});
}

[[nodiscard]] QString CheckUnknownKeysPreservedAcrossReadModifyWrite() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"wiredgram_settings.json"_q);
	const auto seedJson = QByteArray(R"({
		"version": 2,
		"futureFlag": true,
		"futureModule": {
			"alpha": [1, 2],
			"beta": "keep"
		},
		"ghost": {
			"hideTyping": true,
			"futureGhostRule": {
				"channels": [10, 20]
			}
		},
		"accounts": {
			"42": {
				"ghost": {
					"hideTyping": false,
					"futureAccountGhost": "yes"
				},
				"futureAccountFeature": {
					"level": 3
				}
			},
			"_futureAccountMeta": {
				"tag": "v2"
			}
		}
	})");

	auto writeError = QString();
	if (!WiredGram::WriteFileAtomic(path, seedJson, &writeError)) {
		return u"seed write failed: "_q + writeError;
	}

	auto settings = Settings(path);
	const auto loaded = settings.load();
	if (!loaded.loadedFromDisk()) {
		return u"load failed: "_q + loaded.error;
	}

	settings.setBool(Section::Ghost, u"hideOnline"_q, true);
	settings.updateSectionObject(
		Section::MaterialYou,
		QJsonObject{ { u"enabled"_q, true } });
	settings.setAccountBool(42, Section::Ghost, u"hideReadReceipts"_q, true);

	auto flushError = QString();
	if (!settings.flush(&flushError)) {
		return u"flush failed: "_q + flushError;
	}

	auto rawBytes = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(path, rawBytes, &readError)) {
		return u"read back failed: "_q + readError;
	}
	const auto root = QJsonDocument::fromJson(rawBytes).object();
	const auto ghost = root.value(u"ghost"_q).toObject();
	const auto futureModule = root.value(u"futureModule"_q).toObject();
	const auto accounts = root.value(u"accounts"_q).toObject();
	const auto account42 = accounts.value(u"42"_q).toObject();
	const auto account42Ghost = account42.value(u"ghost"_q).toObject();

	return FirstFailure({
		ExpectTrue("loaded schemaVersion is 2", loaded.schemaVersion == 2),
		ExpectTrue("saved version preserved as 2", root.value(u"version"_q).toInt() == 2),
		ExpectTrue("futureFlag preserved", root.value(u"futureFlag"_q).toBool()),
		ExpectTrue(
			"futureModule.beta preserved",
			futureModule.value(u"beta"_q).toString() == u"keep"_q),
		ExpectTrue(
			"futureModule.alpha preserved",
			futureModule.value(u"alpha"_q).toArray().size() == 2),
		ExpectTrue("ghost.hideTyping preserved", ghost.value(u"hideTyping"_q).toBool()),
		ExpectTrue("ghost.hideOnline added", ghost.value(u"hideOnline"_q).toBool()),
		ExpectTrue(
			"ghost.futureGhostRule preserved",
			ghost.value(u"futureGhostRule"_q)
				.toObject()
				.value(u"channels"_q)
				.toArray()
				.size() == 2),
		ExpectTrue(
			"account42.ghost.hideTyping preserved",
			!account42Ghost.value(u"hideTyping"_q).toBool()),
		ExpectTrue(
			"account42.ghost.hideReadReceipts added",
			account42Ghost.value(u"hideReadReceipts"_q).toBool()),
		ExpectTrue(
			"account42.ghost.futureAccountGhost preserved",
			account42Ghost.value(u"futureAccountGhost"_q).toString() == u"yes"_q),
		ExpectTrue(
			"account42.futureAccountFeature preserved",
			account42.value(u"futureAccountFeature"_q)
				.toObject()
				.value(u"level"_q)
				.toInt() == 3),
		ExpectTrue(
			"accounts._futureAccountMeta preserved",
			accounts.value(u"_futureAccountMeta"_q)
				.toObject()
				.value(u"tag"_q)
				.toString() == u"v2"_q),
	});
}

[[nodiscard]] QString CheckMalformedAndInvalidJsonFallback() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"wiredgram_settings.json"_q);
	const auto truncated = QByteArray("{\"version\": 1, \"ghost\": {\"hideTyping\": tr");
	auto error = QString();
	if (!WiredGram::WriteFileAtomic(path, truncated, &error)) {
		return u"failed to write truncated fixture: "_q + error;
	}

	auto settings = Settings(path);
	settings.setBool(Section::Ghost, u"hideTyping"_q, true);
	const auto truncatedRes = settings.load();

	auto diskAfterTruncated = QByteArray();
	if (!WiredGram::ReadFileBytes(path, diskAfterTruncated, &error)) {
		return u"failed to read truncated fixture back: "_q + error;
	}

	const auto arrayPath = tempDir.filePath(u"array.json"_q);
	if (!WiredGram::WriteFileAtomic(arrayPath, "[1, 2, 3]"_q, &error)) {
		return u"failed to write array fixture: "_q + error;
	}
	const auto arrayRes = settings.loadFrom(arrayPath);

	const auto badVerPath = tempDir.filePath(u"bad_ver.json"_q);
	if (!WiredGram::WriteFileAtomic(
			badVerPath,
			"{\"version\": \"nope\", \"ghost\": {\"hideTyping\": true}}"_q,
			&error)) {
		return u"failed to write bad version fixture: "_q + error;
	}
	const auto badVerRes = settings.loadFrom(badVerPath);

	const auto zeroVerPath = tempDir.filePath(u"zero_ver.json"_q);
	if (!WiredGram::WriteFileAtomic(zeroVerPath, "{\"version\": 0}"_q, &error)) {
		return u"failed to write zero version fixture: "_q + error;
	}
	const auto zeroVerRes = settings.loadFrom(zeroVerPath);

	const auto dirPath = tempDir.filePath(u"not_a_file"_q);
	if (!QDir().mkpath(dirPath)) {
		return u"failed to create directory fixture"_q;
	}
	const auto dirRes = settings.loadFrom(dirPath);

	settings.setPath(path);
	settings.setBool(Section::General, u"recovered"_q, true);
	if (!settings.flush(&error)) {
		return u"recovery flush failed: "_q + error;
	}
	auto recovered = Settings(path);
	const auto recoveredRes = recovered.load();

	return FirstFailure({
		ExpectTrue(
			"truncated JSON returns ParseError",
			truncatedRes.status == Settings::LoadStatus::ParseError),
		ExpectTrue("truncated JSON !ok", !truncatedRes.ok()),
		ExpectTrue("truncated JSON sets error", !truncatedRes.error.isEmpty()),
		ExpectTrue(
			"truncated JSON resets to defaults",
			!settings.boolValue(Section::Ghost, u"hideTyping"_q, false)),
		ExpectTrue("truncated JSON does not mark dirty", !settings.isDirty()),
		ExpectTrue(
			"truncated file untouched on disk until saved",
			diskAfterTruncated == truncated),
		ExpectTrue(
			"non-object root returns InvalidFormat",
			arrayRes.status == Settings::LoadStatus::InvalidFormat
				&& !arrayRes.ok()
				&& !arrayRes.error.isEmpty()),
		ExpectTrue(
			"string version returns InvalidFormat",
			badVerRes.status == Settings::LoadStatus::InvalidFormat
				&& !badVerRes.ok()
				&& !settings.boolValue(Section::Ghost, u"hideTyping"_q, false)),
		ExpectTrue(
			"zero version returns InvalidFormat",
			zeroVerRes.status == Settings::LoadStatus::InvalidFormat
				&& !zeroVerRes.ok()),
		ExpectTrue(
			"unreadable directory returns ReadError",
			dirRes.status == Settings::LoadStatus::ReadError
				&& !dirRes.ok()
				&& !dirRes.error.isEmpty()),
		ExpectTrue(
			"saving after fallback recovers cleanly",
			recoveredRes.status == Settings::LoadStatus::Ok
				&& recovered.boolValue(Section::General, u"recovered"_q, false)),
	});
}

[[nodiscard]] QString CheckDebouncedSaveFlushAndAtomicReplace() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"wiredgram_settings.json"_q);

	auto settings = Settings(path, 40);
	auto error = QString();
	if (!settings.flush(&error)) {
		return u"clean flush failed: "_q + error;
	}
	const auto cleanFlushDidNotCreateFile = !QFileInfo::exists(path);

	settings.setBool(Section::Ghost, u"hideTyping"_q, true);
	settings.setInt(Section::Archive, u"retentionDays"_q, 14);
	settings.setString(Section::MaterialYou, u"seedColor"_q, u"#00897b"_q);

	const auto dirtyBeforeTimer = settings.isDirty();
	const auto pendingBeforeTimer = settings.hasPendingSave();
	const auto notYetWrittenBeforeTimer = !QFileInfo::exists(path);

	auto elapsed = QElapsedTimer();
	elapsed.start();
	while (settings.hasPendingSave() && elapsed.elapsed() < 1500) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		QThread::msleep(10);
	}

	const auto cleanAfterTimer = !settings.isDirty() && !settings.hasPendingSave();
	const auto existsAfterTimer = QFileInfo::exists(path);

	auto checkDebounced = Settings(path);
	const auto debouncedLoaded = checkDebounced.load();

	settings.setSaveDelayMs(60000);
	settings.setInt(Section::Archive, u"retentionDays"_q, 90);
	const auto pendingLongDebounce = settings.hasPendingSave();

	auto beforeFlushCheck = Settings(path);
	beforeFlushCheck.load();
	const auto diskStillOldBeforeFlush =
		(beforeFlushCheck.intValue(Section::Archive, u"retentionDays"_q, 0) == 14);

	if (!settings.flush(&error)) {
		return u"sync flush failed: "_q + error;
	}
	const auto cleanAfterFlush = !settings.isDirty() && !settings.hasPendingSave();

	auto afterFlushCheck = Settings(path);
	afterFlushCheck.load();
	const auto diskUpdatedAfterFlush =
		(afterFlushCheck.intValue(Section::Archive, u"retentionDays"_q, 0) == 90);

	const auto dirEntries = QDir(tempDir.path()).entryList(
		QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);

	{
		auto scoped = Settings(path, 60000);
		scoped.load();
		scoped.setString(Section::General, u"writtenInDtor"_q, u"yes"_q);
	}
	auto afterDtorCheck = Settings(path);
	afterDtorCheck.load();

	return FirstFailure({
		ExpectTrue(
			"clean flush creates no file",
			cleanFlushDidNotCreateFile),
		ExpectTrue("dirty before debounce fires", dirtyBeforeTimer),
		ExpectTrue("pending save before debounce fires", pendingBeforeTimer),
		ExpectTrue(
			"file not written before debounce fires",
			notYetWrittenBeforeTimer),
		ExpectTrue("clean after debounce fires", cleanAfterTimer),
		ExpectTrue("file exists after debounce fires", existsAfterTimer),
		ExpectTrue(
			"debounced file contains all coalesced mutations",
			debouncedLoaded.loadedFromDisk()
				&& checkDebounced.boolValue(Section::Ghost, u"hideTyping"_q, false)
				&& checkDebounced.intValue(Section::Archive, u"retentionDays"_q, 0) == 14
				&& checkDebounced.stringValue(Section::MaterialYou, u"seedColor"_q)
					== u"#00897b"_q),
		ExpectTrue("long debounce is pending", pendingLongDebounce),
		ExpectTrue("disk still has old value before flush", diskStillOldBeforeFlush),
		ExpectTrue("clean after sync flush", cleanAfterFlush),
		ExpectTrue("disk immediately updated after sync flush", diskUpdatedAfterFlush),
		ExpectTrue(
			"atomic replace leaves only target file",
			dirEntries.size() == 1
				&& dirEntries.front() == u"wiredgram_settings.json"_q),
		ExpectTrue(
			"destructor flushes pending dirty write",
			afterDtorCheck.stringValue(Section::General, u"writtenInDtor"_q)
				== u"yes"_q),
	});
}

[[nodiscard]] QString CheckReactiveNotificationsAndNoOpSuppression() {
	auto temp = QTemporaryDir();
	if (!temp.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto path = Settings::DefaultPath(temp.path());
	auto settings = Settings(path, 50);
	auto lifetime = rpl::lifetime();

	auto sectionEmissions = 0;
	auto changeEmissions = 0;
	auto accountEmissions = 0;
	settings.sectionChanges(Section::MaterialYou) | rpl::on_next([&](const QJsonObject &) {
		++sectionEmissions;
	}, lifetime);
	settings.changes() | rpl::on_next([&] {
		++changeEmissions;
	}, lifetime);
	settings.accountsChanges() | rpl::on_next([&](const QJsonObject &) {
		++accountEmissions;
	}, lifetime);

	const auto firstSet = settings.setBool(Section::MaterialYou, u"enabled"_q, true);
	const auto repeatSet = settings.setBool(Section::MaterialYou, u"enabled"_q, true);
	const auto accountSet = settings.setAccountBool(
		42ULL,
		Section::Ghost,
		u"enabled"_q,
		true);
	const auto accountRepeat = settings.setAccountBool(
		42ULL,
		Section::Ghost,
		u"enabled"_q,
		true);
	const auto clearResult = settings.clearAccountOverrides(42ULL);

	return FirstFailure({
		ExpectTrue("first set returns true", firstSet),
		ExpectTrue("identical value returns false", !repeatSet),
		ExpectTrue("sectionChanges fires once", sectionEmissions == 1),
		ExpectTrue("account set returns true", accountSet),
		ExpectTrue("identical account set returns false", !accountRepeat),
		ExpectTrue("clearAccountOverrides returns true", clearResult),
		ExpectTrue("accountsChanges fires twice", accountEmissions == 2),
		ExpectTrue("changes fires for real mutations only", changeEmissions == 3),
		ExpectTrue(
			"global setting survives clearing account overrides",
			settings.boolValue(Section::MaterialYou, u"enabled"_q, false)),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{ "settings.general-preferences", CheckGeneralPreferences },
		{ "settings.missing-file-loads-defaults", CheckMissingFileLoadsDefaults },
		{
			"settings.typed-round-trip-and-schema-layout",
			CheckTypedRoundTripAndSchemaLayout,
		},
		{
			"settings.per-account-overrides-round-trip",
			CheckPerAccountOverridesRoundTrip,
		},
		{
			"settings.unknown-keys-preserved-across-rmw",
			CheckUnknownKeysPreservedAcrossReadModifyWrite,
		},
		{
			"settings.malformed-and-invalid-json-fallback",
			CheckMalformedAndInvalidJsonFallback,
		},
		{
			"settings.debounced-save-flush-and-atomic-replace",
			CheckDebouncedSaveFlushAndAtomicReplace,
		},
		{
			"settings.reactive-notifications-and-noop-suppression",
			CheckReactiveNotificationsAndNoOpSuppression,
		},
	};
}

} // namespace

int main(int argc, char **argv) {
	auto app = QCoreApplication(argc, argv);
	return Test::NamedChecks::Run(Checks());
}
