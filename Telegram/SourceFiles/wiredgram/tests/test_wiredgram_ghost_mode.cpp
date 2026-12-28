/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_ghost_mode.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QFileInfo>
#include <QtCore/QTemporaryDir>

#include <rpl/lifetime.h>

#include <array>
#include <memory>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::BlockPayloadCipher;
using WiredGram::ChatPrivacyOverrides;
using WiredGram::ChatPrivacyRule;
using WiredGram::ContentsReadContext;
using WiredGram::GhostModePolicy;
using WiredGram::GhostModeState;
using WiredGram::GhostOfflineScheduler;
using WiredGram::GhostScope;
using WiredGram::GhostToggle;
using WiredGram::GhostVector;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;
using WiredGram::Settings;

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

[[nodiscard]] QString CheckFreshInstallDefaultsAllOff() {
	auto settings = Settings();
	auto policy = GhostModePolicy(settings, 1001);

	const auto allVectors = std::array{
		GhostVector::ReadHistory,
		GhostVector::ReadDiscussion,
		GhostVector::ReadSavedSublist,
		GhostVector::ReadMessageContents,
		GhostVector::ChannelViewsIncrement,
		GhostVector::ReadDwellMetrics,
		GhostVector::StoryReadWatermark,
		GhostVector::StoryViewIncrement,
		GhostVector::TypingIndicator,
		GhostVector::ActivityIndicator,
		GhostVector::InteractiveEmojiTap,
		GhostVector::StreamedDraftTyping,
		GhostVector::OnlinePresenceHeartbeat,
	};
	auto anySuppressed = false;
	for (const auto vector : allVectors) {
		if (policy.shouldSuppress(vector, 42)) {
			anySuppressed = true;
		}
	}
	auto anyToggleOn = false;
	auto anyLocked = false;
	for (const auto toggle : GhostModePolicy::AllToggles()) {
		anyToggleOn = anyToggleOn || policy.toggle(toggle);
		anyLocked = anyLocked || policy.isLocked(toggle);
	}

	return FirstFailure({
		ExpectTrue("default scope is Global", policy.scope() == GhostScope::Global),
		ExpectTrue("default isActive is false", !policy.isActive()),
		ExpectTrue("all 5 sub-toggles default OFF", !anyToggleOn),
		ExpectTrue("all 5 locks default OFF", !anyLocked),
		ExpectTrue("none of the 13 vectors suppressed", !anySuppressed),
		ExpectTrue(
			"channel views increment allowed by default",
			policy.shouldIncrementChannelViews(42)),
		ExpectTrue(
			"online presence allowed by default",
			policy.effectiveOnlineStatus(true)),
		ExpectTrue(
			"offline presence stays false",
			!policy.effectiveOnlineStatus(false)),
		ExpectTrue("forceOffline default OFF", !policy.shouldForceOffline()),
		ExpectTrue(
			"offline polling default OFF",
			!policy.shouldPollOfflineUpdates()),
	});
}

[[nodiscard]] QString CheckMasterToggleLockPreservationAndReactivity() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto jsonPath = tempDir.filePath(u"wiredgram_settings.json"_q);
	auto settings = Settings(jsonPath, 0);
	auto policy = GhostModePolicy(settings, 1001);

	auto lifetime = rpl::lifetime();
	auto activeEvents = std::vector<bool>();
	auto typingEvents = std::vector<bool>();
	policy.activeValue() | rpl::on_next([&](bool value) {
		activeEvents.push_back(value);
	}, lifetime);
	policy.toggleValue(GhostToggle::SuppressTyping) | rpl::on_next([&](bool value) {
		typingEvents.push_back(value);
	}, lifetime);

	const auto initialActiveOk = (activeEvents == std::vector<bool>{ false });

	policy.setMasterEnabled(true);
	const auto allOnAfterMaster = policy.isActive()
		&& policy.toggle(GhostToggle::SuppressReadMessages)
		&& policy.toggle(GhostToggle::SuppressReadStories)
		&& policy.toggle(GhostToggle::SuppressOnlineStatus)
		&& policy.toggle(GhostToggle::SuppressTyping)
		&& policy.toggle(GhostToggle::ForceOffline);

	policy.setLocked(GhostToggle::SuppressTyping, true);
	policy.setToggle(GhostToggle::ForceOffline, false);
	policy.setLocked(GhostToggle::ForceOffline, true);

	policy.setMasterEnabled(false);
	const auto lockedPreservedOnDisable = policy.isActive()
		&& !policy.toggle(GhostToggle::SuppressReadMessages)
		&& !policy.toggle(GhostToggle::SuppressReadStories)
		&& !policy.toggle(GhostToggle::SuppressOnlineStatus)
		&& policy.toggle(GhostToggle::SuppressTyping)
		&& !policy.toggle(GhostToggle::ForceOffline);

	policy.setMasterEnabled(true);
	const auto lockedFalsePreservedOnEnable = policy.isActive()
		&& policy.toggle(GhostToggle::SuppressReadMessages)
		&& policy.toggle(GhostToggle::SuppressReadStories)
		&& policy.toggle(GhostToggle::SuppressOnlineStatus)
		&& policy.toggle(GhostToggle::SuppressTyping)
		&& !policy.toggle(GhostToggle::ForceOffline);

	policy.setLocked(GhostToggle::SuppressTyping, false);
	policy.setMasterEnabled(false);
	const auto inactiveWhenUnlockedCleared = !policy.isActive()
		&& !policy.toggle(GhostToggle::SuppressTyping)
		&& !policy.toggle(GhostToggle::ForceOffline)
		&& policy.isLocked(GhostToggle::ForceOffline);

	policy.setToggle(GhostToggle::SuppressReadMessages, true);
	policy.setLocked(GhostToggle::SuppressReadMessages, true);
	auto saveError = QString();
	const auto saved = settings.save(&saveError);

	auto reloadedSettings = Settings(jsonPath, 0);
	const auto loadResult = reloadedSettings.load();
	auto reloadedPolicy = GhostModePolicy(reloadedSettings, 1001);

	return FirstFailure({
		ExpectTrue("initial reactive active emission false", initialActiveOk),
		ExpectTrue("master ON enables all 5 unlocked toggles", allOnAfterMaster),
		ExpectTrue("master OFF preserves locked toggles", lockedPreservedOnDisable),
		ExpectTrue(
			"master ON preserves locked-OFF toggle",
			lockedFalsePreservedOnEnable),
		ExpectTrue(
			"master OFF deactivates once locked-ON is unlocked",
			inactiveWhenUnlockedCleared),
		ExpectTrue(
			"activeValue emitted transitions",
			activeEvents == std::vector<bool>({ false, true, false, true })),
		ExpectTrue(
			"typing toggle emitted transitions",
			typingEvents == std::vector<bool>({ false, true, false })),
		ExpectTrue("settings saved to JSON", saved),
		ExpectTrue("reloaded JSON ok", loadResult.ok()),
		ExpectTrue(
			"reloaded state matches saved state",
			reloadedPolicy.state() == policy.state()),
	});
}

[[nodiscard]] QString CheckGlobalVsPerAccountScopeSwitching() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto jsonPath = tempDir.filePath(u"wiredgram_settings.json"_q);
	auto settings = Settings(jsonPath, 0);

	auto accountA = GhostModePolicy(settings, 1001);
	auto accountB = GhostModePolicy(settings, 2002);

	auto lifetime = rpl::lifetime();
	auto accountBActive = std::vector<bool>();
	auto accountBScopes = std::vector<GhostScope>();
	accountB.activeValue() | rpl::on_next([&](bool value) {
		accountBActive.push_back(value);
	}, lifetime);
	accountB.scopeValue() | rpl::on_next([&](GhostScope value) {
		accountBScopes.push_back(value);
	}, lifetime);

	accountA.setToggle(GhostToggle::SuppressReadMessages, true);
	const auto globalSyncWorked = accountB.isActive()
		&& accountB.toggle(GhostToggle::SuppressReadMessages);

	accountB.setScope(GhostScope::PerAccount);
	const auto seededFromGlobal = (accountB.scope() == GhostScope::PerAccount)
		&& accountB.toggle(GhostToggle::SuppressReadMessages)
		&& (accountA.scope() == GhostScope::Global);

	accountB.setToggle(GhostToggle::SuppressReadMessages, false);
	accountB.setToggle(GhostToggle::SuppressTyping, true);
	accountA.setToggle(GhostToggle::SuppressOnlineStatus, true);

	const auto isolatedAccounts = accountA.toggle(GhostToggle::SuppressReadMessages)
		&& accountA.toggle(GhostToggle::SuppressOnlineStatus)
		&& !accountA.toggle(GhostToggle::SuppressTyping)
		&& !accountB.toggle(GhostToggle::SuppressReadMessages)
		&& !accountB.toggle(GhostToggle::SuppressOnlineStatus)
		&& accountB.toggle(GhostToggle::SuppressTyping);

	const auto saved = settings.save();
	auto reloadedSettings = Settings(jsonPath, 0);
	const auto loaded = reloadedSettings.load();
	auto reloadedA = GhostModePolicy(reloadedSettings, 1001);
	auto reloadedB = GhostModePolicy(reloadedSettings, 2002);

	const auto reloadMatched = (reloadedA.scope() == GhostScope::Global)
		&& (reloadedB.scope() == GhostScope::PerAccount)
		&& (reloadedA.state() == accountA.state())
		&& (reloadedB.state() == accountB.state());

	accountB.setScope(GhostScope::Global);
	const auto backToGlobal = (accountB.scope() == GhostScope::Global)
		&& (accountB.state() == accountA.state());

	return FirstFailure({
		ExpectTrue("global toggle propagates live across accounts", globalSyncWorked),
		ExpectTrue("switching to PerAccount seeds from global", seededFromGlobal),
		ExpectTrue("PerAccount isolates from Global changes", isolatedAccounts),
		ExpectTrue("settings save succeeded", saved),
		ExpectTrue("settings reload succeeded", loaded.ok()),
		ExpectTrue("reloaded scopes and states match", reloadMatched),
		ExpectTrue("switching back to Global syncs live", backToGlobal),
		ExpectTrue(
			"scopeValue emitted Global -> PerAccount -> Global",
			accountBScopes == std::vector<GhostScope>({
				GhostScope::Global,
				GhostScope::PerAccount,
				GhostScope::Global,
			})),
		ExpectTrue(
			"accountB activeValue stayed reactive",
			!accountBActive.empty() && accountBActive.front() == false),
	});
}

[[nodiscard]] QString CheckAll13VectorsOverridesAndPassthrough() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto dbPath = tempDir.filePath(u"user_data/wiredgram.db"_q);
	const auto cipher = MakeTestCipher("ghost-vectors-key-0123456789"_q);

	auto db = LocalDatabase();
	if (const auto status = db.open(dbPath, cipher); !status) {
		return u"db open failed: "_q + status.message;
	}

	auto settings = Settings();
	auto policy = GhostModePolicy(settings, 1001, &db);

	const auto peerDm = uint64(0x0000'0000'0000'0123ULL);
	const auto peerChannel = uint64(0x0002'0000'0000'0456ULL);
	const auto peerAlwaysSend = uint64(0x0000'0000'0000'0789ULL);
	const auto peerAlwaysHide = uint64(0x0000'0000'0000'0999ULL);

	policy.setToggle(GhostToggle::SuppressReadMessages, true);
	const auto readVectorsSuppressed = policy.shouldSuppressReadHistory(peerDm)
		&& policy.shouldSuppressReadDiscussion(peerChannel)
		&& policy.shouldSuppressReadSavedSublist(peerChannel)
		&& !policy.shouldIncrementChannelViews(peerChannel)
		&& policy.shouldSuppressReadMetrics(peerChannel)
		&& !policy.shouldSuppressStoryRead()
		&& !policy.shouldSuppressTyping(peerDm)
		&& policy.effectiveOnlineStatus(true);

	const auto mediaSuppressed = policy.shouldSuppressMessageContentsRead(
		peerDm,
		ContentsReadContext{ .hasUnreadMedia = true });
	const auto mediaWithMentionStillSuppressed = policy
		.shouldSuppressMessageContentsRead(
			peerDm,
			ContentsReadContext{
				.hasUnreadMedia = true,
				.hasUnreadMention = true,
				.hasUnreadReaction = true,
			});
	const auto nonMediaMentionAllowed = !policy.shouldSuppressMessageContentsRead(
		peerDm,
		ContentsReadContext{ .hasUnreadMention = true });
	const auto nonMediaReactionAllowed = !policy.shouldSuppressMessageContentsRead(
		peerDm,
		ContentsReadContext{ .hasUnreadReaction = true });
	const auto nonMediaPollVoteAllowed = !policy.shouldSuppressMessageContentsRead(
		peerDm,
		ContentsReadContext{ .hasUnreadPollVote = true });
	const auto emptyContextSuppressed = policy.shouldSuppressMessageContentsRead(
		peerDm,
		ContentsReadContext{});

	policy.allowReadOnce(peerDm);
	const auto hasToken = policy.hasReadOnce(peerDm);
	const auto passthroughAllowed = !policy.shouldSuppressReadHistory(peerDm, true);
	const auto tokenConsumed = !policy.hasReadOnce(peerDm)
		&& policy.shouldSuppressReadHistory(peerDm, true);

	policy.setToggle(GhostToggle::SuppressReadStories, true);
	const auto storyVectorsSuppressed = policy.shouldSuppressStoryRead()
		&& policy.shouldSuppressStoryViewIncrement();

	policy.setToggle(GhostToggle::SuppressTyping, true);
	const auto typingVectorsSuppressed = policy.shouldSuppressTyping(peerDm)
		&& policy.shouldSuppressActivity(peerDm)
		&& policy.shouldSuppressInteractiveEmoji(peerDm)
		&& policy.shouldSuppressStreamedDraft(peerDm);

	policy.setToggle(GhostToggle::SuppressOnlineStatus, true);
	const auto onlineSuppressed = !policy.effectiveOnlineStatus(true)
		&& policy.shouldPollOfflineUpdates();

	const auto saveSendRule = policy.setChatPrivacyOverrides(
		peerAlwaysSend,
		ChatPrivacyOverrides{
			.read = ChatPrivacyRule::AlwaysSend,
			.typing = ChatPrivacyRule::AlwaysSend,
		},
		1700000001);
	const auto alwaysSendOverridesGlobalOn = !policy.shouldSuppressReadHistory(
			peerAlwaysSend)
		&& policy.shouldIncrementChannelViews(peerAlwaysSend)
		&& !policy.shouldSuppressReadMetrics(peerAlwaysSend)
		&& !policy.shouldSuppressTyping(peerAlwaysSend)
		&& !policy.shouldSuppressActivity(peerAlwaysSend)
		&& !policy.shouldSuppressInteractiveEmoji(peerAlwaysSend)
		&& !policy.shouldSuppressStreamedDraft(peerAlwaysSend);

	policy.setMasterEnabled(false);
	const auto saveHideRule = policy.setChatPrivacyOverrides(
		peerAlwaysHide,
		ChatPrivacyOverrides{
			.read = ChatPrivacyRule::AlwaysHide,
			.typing = ChatPrivacyRule::AlwaysHide,
		},
		1700000002);
	const auto alwaysHideOverridesGlobalOff = policy.shouldSuppressReadHistory(
			peerAlwaysHide)
		&& !policy.shouldIncrementChannelViews(peerAlwaysHide)
		&& policy.shouldSuppressReadMetrics(peerAlwaysHide)
		&& policy.shouldSuppressTyping(peerAlwaysHide)
		&& policy.shouldSuppressActivity(peerAlwaysHide)
		&& policy.shouldSuppressInteractiveEmoji(peerAlwaysHide)
		&& policy.shouldSuppressStreamedDraft(peerAlwaysHide);

	auto restartedPolicy = GhostModePolicy(settings, 1001, &db);
	const auto rulesSurvivedReload = (restartedPolicy.chatPrivacyOverrides(
			peerAlwaysSend).read == ChatPrivacyRule::AlwaysSend)
		&& (restartedPolicy.chatPrivacyOverrides(
			peerAlwaysHide).typing == ChatPrivacyRule::AlwaysHide);

	return FirstFailure({
		ExpectTrue(
			"vectors 1-6 respond to SuppressReadMessages",
			readVectorsSuppressed),
		ExpectTrue("vector 4 suppresses media contents-read", mediaSuppressed),
		ExpectTrue(
			"vector 4 suppresses media even when mention/reaction set",
			mediaWithMentionStillSuppressed),
		ExpectTrue(
			"vector 4 clears non-media unread mention badge",
			nonMediaMentionAllowed),
		ExpectTrue(
			"vector 4 clears non-media unread reaction badge",
			nonMediaReactionAllowed),
		ExpectTrue(
			"vector 4 clears non-media unread poll vote badge",
			nonMediaPollVoteAllowed),
		ExpectTrue(
			"vector 4 suppresses empty context when read suppression ON",
			emptyContextSuppressed),
		ExpectTrue("one-shot token present after allowReadOnce", hasToken),
		ExpectTrue("one-shot token allows single read", passthroughAllowed),
		ExpectTrue("one-shot token consumed after use", tokenConsumed),
		ExpectTrue("vectors 7-8 suppress story reads/views", storyVectorsSuppressed),
		ExpectTrue(
			"vectors 9-12 suppress typing/activity/emoji/streamed-draft",
			typingVectorsSuppressed),
		ExpectTrue(
			"vector 13 suppresses online presence & enables offline polling",
			onlineSuppressed),
		ExpectTrue("AlwaysSend rule persisted", saveSendRule.ok()),
		ExpectTrue(
			"AlwaysSend overrides Ghost Mode ON",
			alwaysSendOverridesGlobalOn),
		ExpectTrue("AlwaysHide rule persisted", saveHideRule.ok()),
		ExpectTrue(
			"AlwaysHide overrides Ghost Mode OFF",
			alwaysHideOverridesGlobalOff),
		ExpectTrue("per-chat rules survive reload from encrypted DB", rulesSurvivedReload),
	});
}

[[nodiscard]] QString CheckEncryptedReadWatermarksPersistenceAndWipe() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto dbPath = tempDir.filePath(u"user_data/wiredgram.db"_q);
	const auto cipher = MakeTestCipher("watermark-local-key-abcdef012345"_q);

	const auto peerDm = uint64(0x0000'0000'0000'1001ULL);
	const auto peerForum = uint64(0x0002'0000'0000'2002ULL);
	const auto sublistPeer = uint64(0x0000'0000'0000'3003ULL);
	const auto topicKey = GhostModePolicy::TopicKey(42);
	const auto sublistKey = GhostModePolicy::SublistKey(sublistPeer);

	auto settings = Settings();
	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, cipher); !s) {
			return u"db open failed: "_q + s.message;
		}
		auto policy = GhostModePolicy(settings, 1001, &db);

		const auto s1 = policy.recordReadWatermark(
			peerDm,
			GhostModePolicy::kDialogTopicId,
			987654321,
			1700000010);
		const auto s2 = policy.recordReadWatermark(
			peerDm,
			GhostModePolicy::kDialogTopicId,
			500,
			1700000011);
		const auto s3 = policy.recordReadWatermark(
			peerForum,
			topicKey,
			123456,
			1700000012);
		const auto s4 = policy.recordReadWatermark(
			peerForum,
			sublistKey,
			654321,
			1700000013);
		if (!s1 || !s2 || !s3 || !s4) {
			return u"recording watermarks failed"_q;
		}
		const auto noRegression = (policy.readWatermark(
			peerDm,
			GhostModePolicy::kDialogTopicId) == 987654321);
		const auto distinctKeys = (topicKey != sublistKey)
			&& (topicKey > 0)
			&& (sublistKey < 0)
			&& (policy.readWatermark(peerForum, topicKey) == 123456)
			&& (policy.readWatermark(peerForum, sublistKey) == 654321);
		if (!noRegression || !distinctKeys) {
			return u"watermark monotonic/distinct check failed"_q;
		}
		db.close();
	}

	auto rawBytes = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(dbPath, rawBytes, &readError)) {
		return u"failed to inspect db file: "_q + readError;
	}
	const auto noPlaintextWatermark = !rawBytes.contains("987654321")
		&& !rawBytes.contains("readTill");

	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, cipher); !s) {
			return u"db reopen failed: "_q + s.message;
		}
		auto restarted = GhostModePolicy(settings, 1001, &db);

		const auto dmReapplied = (restarted.reconcileReadWatermark(
			peerDm,
			GhostModePolicy::kDialogTopicId,
			100) == 987654321);
		const auto topicReapplied = (restarted.reconcileReadWatermark(
			peerForum,
			topicKey,
			1000) == 123456);
		const auto sublistReapplied = (restarted.reconcileReadWatermark(
			peerForum,
			sublistKey,
			2000) == 654321);

		const auto serverCaughtUp = (restarted.reconcileReadWatermark(
			peerForum,
			topicKey,
			200000) == 200000)
			&& !restarted.readWatermark(peerForum, topicKey).has_value();

		const auto wiped = restarted.wipeReadWatermarks();
		const auto allClearedAfterWipe = !restarted.readWatermark(
				peerDm,
				GhostModePolicy::kDialogTopicId).has_value()
			&& !restarted.readWatermark(peerForum, sublistKey).has_value();

		restarted.clearLocalState();
		db.close();
		const auto removed = LocalDatabase::RemoveFiles(dbPath);
		const auto dbGone = !QFileInfo::exists(dbPath);

		return FirstFailure({
			ExpectTrue("no plaintext watermark in DB file", noPlaintextWatermark),
			ExpectTrue("DM watermark survives restart and reapplies", dmReapplied),
			ExpectTrue(
				"topic watermark survives restart and reapplies",
				topicReapplied),
			ExpectTrue(
				"sublist watermark survives restart and reapplies",
				sublistReapplied),
			ExpectTrue(
				"watermark pruned once server read_inbox_max_id catches up",
				serverCaughtUp),
			ExpectTrue("wipeReadWatermarks succeeds", wiped.ok()),
			ExpectTrue("all watermarks cleared after wipe", allClearedAfterWipe),
			ExpectTrue("RemoveFiles succeeds on logout/reset", removed.ok()),
			ExpectTrue("database file deleted on logout/reset", dbGone),
		});
	}
}

[[nodiscard]] QString CheckForceOfflineDebounceReconciliationAndPollingCadence() {
	auto scheduler = GhostOfflineScheduler();

	const auto disabledTrigger = scheduler.onOnlineActivityTriggered(1000, false);
	const auto disabledTick = scheduler.tick(
		1000,
		false,
		false,
		false,
		true,
		true,
		false);

	const auto immediateSend = scheduler.onOnlineActivityTriggered(1000, true);
	const auto burst1Debounced = !scheduler.onOnlineActivityTriggered(1200, true);
	const auto burst2Debounced = !scheduler.onOnlineActivityTriggered(1600, true);

	const auto beforeDebounce = scheduler.tick(
		1999,
		true,
		true,
		false,
		true,
		true,
		false);
	const auto atDebounce = scheduler.tick(
		2000,
		true,
		true,
		false,
		true,
		true,
		false);
	const auto beforeFollowUp = scheduler.tick(
		3099,
		true,
		true,
		false,
		true,
		true,
		false);
	const auto atFollowUp = scheduler.tick(
		3100,
		true,
		true,
		false,
		true,
		true,
		false);

	const auto beforeReconcile = scheduler.tick(
		6099,
		true,
		true,
		true,
		true,
		true,
		false);
	const auto atReconcile = scheduler.tick(
		6100,
		true,
		true,
		true,
		true,
		true,
		false);

	// Poll anchor was established on the first polling-enabled tick at t = 1999.
	const auto activeBefore10s = scheduler.tick(
		11998,
		false,
		true,
		false,
		true,
		true,
		false);
	const auto activeAt10s = scheduler.tick(
		11999,
		false,
		true,
		false,
		true,
		true,
		false);

	// Switch to background: 30s cadence starting from last poll at t = 11999.
	const auto bgAt10s = scheduler.tick(
		21999,
		false,
		true,
		false,
		false,
		true,
		false);
	const auto bgBefore30s = scheduler.tick(
		41998,
		false,
		true,
		false,
		false,
		true,
		false);
	const auto bgAt30sPtsNotInited = scheduler.tick(
		41999,
		false,
		true,
		false,
		false,
		false,
		false);
	const auto bgAt30sInFlight = scheduler.tick(
		41999,
		false,
		true,
		false,
		false,
		true,
		true);
	const auto bgAt30sReady = scheduler.tick(
		41999,
		false,
		true,
		false,
		false,
		true,
		false);

	scheduler.noteDifferenceActivity(45000);
	const auto afterManualDiffBefore10s = scheduler.tick(
		54999,
		false,
		true,
		false,
		true,
		true,
		false);
	const auto afterManualDiffAt10s = scheduler.tick(
		55000,
		false,
		true,
		false,
		true,
		true,
		false);

	return FirstFailure({
		ExpectTrue("disabled trigger does not send", !disabledTrigger),
		ExpectTrue(
			"disabled tick sends nothing and needs no timer",
			!disabledTick.sendOfflineNow
				&& !disabledTick.pollDifferenceNow
				&& disabledTick.nextWakeDelayMs == 0),
		ExpectTrue("first online activity sends offline immediately", immediateSend),
		ExpectTrue("burst trigger at +200ms debounced", burst1Debounced),
		ExpectTrue("burst trigger at +600ms debounced", burst2Debounced),
		ExpectTrue(
			"debounced send does not fire at +999ms",
			!beforeDebounce.sendOfflineNow),
		ExpectTrue(
			"debounced send fires at +1000ms",
			atDebounce.sendOfflineNow),
		ExpectTrue(
			"follow-up does not fire before +1500ms",
			!beforeFollowUp.sendOfflineNow),
		ExpectTrue(
			"follow-up fires at +1500ms after last trigger",
			atFollowUp.sendOfflineNow),
		ExpectTrue(
			"reconciliation waits 3000ms",
			!beforeReconcile.sendOfflineNow),
		ExpectTrue(
			"periodic reconciliation sends offline when server reports online",
			atReconcile.sendOfflineNow),
		ExpectTrue(
			"active polling does not fire before 10s",
			!activeBefore10s.pollDifferenceNow),
		ExpectTrue(
			"active polling fires at 10s",
			activeAt10s.pollDifferenceNow),
		ExpectTrue(
			"background polling does not fire at 10s",
			!bgAt10s.pollDifferenceNow),
		ExpectTrue(
			"background polling does not fire before 30s",
			!bgBefore30s.pollDifferenceNow),
		ExpectTrue(
			"polling skipped when PTS not initialized",
			!bgAt30sPtsNotInited.pollDifferenceNow),
		ExpectTrue(
			"polling skipped when getDifference already in flight",
			!bgAt30sInFlight.pollDifferenceNow),
		ExpectTrue(
			"background polling fires at 30s when ready",
			bgAt30sReady.pollDifferenceNow),
		ExpectTrue(
			"noteDifferenceActivity resets active 10s window",
			!afterManualDiffBefore10s.pollDifferenceNow
				&& afterManualDiffAt10s.pollDifferenceNow),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run("wiredgram_ghost_mode", {
		Check{ "fresh_install_defaults_all_off", CheckFreshInstallDefaultsAllOff },
		Check{
			"master_toggle_lock_preservation_and_reactivity",
			CheckMasterToggleLockPreservationAndReactivity,
		},
		Check{
			"global_vs_per_account_scope_switching",
			CheckGlobalVsPerAccountScopeSwitching,
		},
		Check{
			"all_13_vectors_overrides_and_passthrough",
			CheckAll13VectorsOverridesAndPassthrough,
		},
		Check{
			"encrypted_read_watermarks_persistence_and_wipe",
			CheckEncryptedReadWatermarksPersistenceAndWipe,
		},
		Check{
			"force_offline_debounce_reconciliation_and_polling_cadence",
			CheckForceOfflineDebounceReconciliationAndPollingCadence,
		},
	});
}
