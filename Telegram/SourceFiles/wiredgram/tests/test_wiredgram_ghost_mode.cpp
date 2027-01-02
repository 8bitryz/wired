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
using WiredGram::GhostScheduleContext;
using WiredGram::GhostScope;
using WiredGram::GhostToggle;
using WiredGram::GhostVector;
using WiredGram::GhostWorkflowConfig;
using WiredGram::LocalDatabase;
using WiredGram::PayloadCipher;
using WiredGram::SendSilentMode;
using WiredGram::Settings;
using WiredGram::StoryOpenAction;
using WiredGram::StoryPromptChoice;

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

[[nodiscard]] QString CheckSendReadOnActionAndReadUntilHere() {
	auto settings = Settings();
	auto policy = GhostModePolicy(settings, 1001);

	const auto peerA = uint64(0x0000'0000'0000'5001ULL);
	const auto peerB = uint64(0x0002'0000'0000'5002ULL);
	const auto peerAlwaysSend = uint64(0x0000'0000'0000'5003ULL);

	const auto defaultOn = policy.sendReadOnAction();
	const auto noTriggerWhenGhostOff = !policy.triggerReadOnAction(peerA)
		&& !policy.hasReadOnce(peerA);
	const auto readUntilHiddenWhenOff = !policy.canShowReadUntilHere(peerA);

	policy.setToggle(GhostToggle::SuppressReadMessages, true);
	const auto readUntilVisibleWhenOn = policy.canShowReadUntilHere(peerA);

	const auto triggeredHistory = policy.triggerReadOnAction(peerA)
		&& policy.hasReadOnce(peerA);
	const auto historyConsumedOnce = !policy.shouldSuppressReadHistory(peerA, true)
		&& !policy.hasReadOnce(peerA)
		&& policy.shouldSuppressReadHistory(peerA, true);

	const auto triggeredDiscussion = policy.triggerReadOnAction(peerB)
		&& !policy.shouldSuppressReadDiscussion(peerB, true)
		&& policy.shouldSuppressReadDiscussion(peerB, true);

	const auto triggeredSublist = policy.triggerReadOnAction(peerB)
		&& !policy.shouldSuppressReadSavedSublist(peerB, true)
		&& policy.shouldSuppressReadSavedSublist(peerB, true);

	policy.setChatReadRule(peerAlwaysSend, ChatPrivacyRule::AlwaysSend);
	const auto alwaysSendSkipsTokenAndHidesMenu = !policy.canShowReadUntilHere(
			peerAlwaysSend)
		&& !policy.triggerReadOnAction(peerAlwaysSend)
		&& !policy.hasReadOnce(peerAlwaysSend);

	policy.setSendReadOnAction(false);
	const auto disabledBlocksTrigger = !policy.triggerReadOnAction(peerA)
		&& !policy.hasReadOnce(peerA);

	policy.allowReadOnce(peerA);
	const auto explicitReadUntilStillWorks = !policy.shouldSuppressReadHistory(
			peerA,
			true)
		&& policy.shouldSuppressReadHistory(peerA, true);

	return FirstFailure({
		ExpectTrue("sendReadOnAction defaults ON", defaultOn),
		ExpectTrue("inactive Ghost Mode does not arm token", noTriggerWhenGhostOff),
		ExpectTrue("Read Until Here hidden when read suppression off", readUntilHiddenWhenOff),
		ExpectTrue("Read Until Here visible when read suppression on", readUntilVisibleWhenOn),
		ExpectTrue("triggerReadOnAction arms one-shot token", triggeredHistory),
		ExpectTrue("history passthrough consumes once", historyConsumedOnce),
		ExpectTrue("discussion passthrough consumes once", triggeredDiscussion),
		ExpectTrue("saved sublist passthrough consumes once", triggeredSublist),
		ExpectTrue(
			"AlwaysSend peer hides Read Until Here and leaves no stale token",
			alwaysSendSkipsTokenAndHidesMenu),
		ExpectTrue(
			"sendReadOnAction OFF prevents action passthrough",
			disabledBlocksTrigger),
		ExpectTrue(
			"explicit Read Until Here passthrough still works when sendReadOnAction OFF",
			explicitReadUntilStillWorks),
	});
}

[[nodiscard]] QString CheckPerChatPrecedenceAndEncryptedPersistence() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto jsonPath = tempDir.filePath(u"wiredgram_settings.json"_q);
	const auto dbPath = tempDir.filePath(u"user_data/wiredgram.db"_q);
	const auto cipher = MakeTestCipher("per-chat-privacy-key-9876543210"_q);

	const auto peerHide = uint64(0x0000'0000'0000'7771ULL);
	const auto peerSend = uint64(0x0000'0000'0000'7772ULL);

	auto settings = Settings(jsonPath, 0);
	{
		auto db = LocalDatabase();
		if (const auto s = db.open(dbPath, cipher); !s) {
			return u"db open failed: "_q + s.message;
		}
		auto policy = GhostModePolicy(settings, 1001, &db);
		auto lifetime = rpl::lifetime();
		auto changedPeers = std::vector<uint64>();
		policy.chatPrivacyOverridesChanges() | rpl::on_next([&](uint64 id) {
			changedPeers.push_back(id);
		}, lifetime);

		policy.setChatPrivacyOverrides(
			peerHide,
			ChatPrivacyOverrides{ .keepDeletedLocally = true },
			1700001000);
		const auto s1 = policy.setChatReadRule(
			peerHide,
			ChatPrivacyRule::AlwaysHide,
			1700001001);
		const auto s2 = policy.setChatTypingRule(
			peerHide,
			ChatPrivacyRule::AlwaysHide,
			1700001002);
		const auto keptDeletedFlag = policy.chatPrivacyOverrides(
			peerHide).keepDeletedLocally;

		const auto hideOverridesGlobalOff = policy.shouldSuppressReadHistory(
				peerHide)
			&& policy.shouldSuppressTyping(peerHide)
			&& policy.canShowReadUntilHere(peerHide);

		policy.setScope(GhostScope::PerAccount);
		policy.setMasterEnabled(true);
		const auto s3 = policy.setChatReadRule(
			peerSend,
			ChatPrivacyRule::AlwaysSend,
			1700001003);
		const auto s4 = policy.setChatTypingRule(
			peerSend,
			ChatPrivacyRule::AlwaysSend,
			1700001004);
		const auto sendOverridesPerAccountOn = !policy.shouldSuppressReadHistory(
				peerSend)
			&& !policy.shouldSuppressTyping(peerSend)
			&& !policy.canShowReadUntilHere(peerSend);

		const auto savedJson = settings.save();
		db.close();

		if (!s1 || !s2 || !s3 || !s4 || !savedJson
			|| !keptDeletedFlag
			|| !hideOverridesGlobalOff
			|| !sendOverridesPerAccountOn
			|| changedPeers.size() < 4) {
			return u"per-chat precedence or save check failed"_q;
		}
	}

	auto dbBytes = QByteArray();
	auto jsonBytes = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(dbPath, dbBytes, &readError)
		|| !WiredGram::ReadFileBytes(jsonPath, jsonBytes, &readError)) {
		return u"failed reading persisted files: "_q + readError;
	}
	const auto dbHasNoPlaintextRules = !dbBytes.contains("AlwaysHide")
		&& !dbBytes.contains("keepDeletedLocally")
		&& !dbBytes.contains("\"hide\"")
		&& !dbBytes.contains("\"send\"");
	const auto jsonHasNoPeerRules = !jsonBytes.contains("7771")
		&& !jsonBytes.contains("7772")
		&& !jsonBytes.contains("keepDeletedLocally");

	auto reloadedSettings = Settings(jsonPath, 0);
	const auto loaded = reloadedSettings.load();
	auto db = LocalDatabase();
	if (const auto s = db.open(dbPath, cipher); !s) {
		return u"db reopen failed: "_q + s.message;
	}
	auto restarted = GhostModePolicy(reloadedSettings, 1001, &db);
	const auto reloadedHide = restarted.chatPrivacyOverrides(peerHide);
	const auto reloadedSend = restarted.chatPrivacyOverrides(peerSend);

	return FirstFailure({
		ExpectTrue("SQLite file has no plaintext privacy rules", dbHasNoPlaintextRules),
		ExpectTrue("JSON settings file stores no peer IDs or per-chat rules", jsonHasNoPeerRules),
		ExpectTrue("JSON settings reloaded cleanly", loaded.ok()),
		ExpectTrue(
			"AlwaysHide + keepDeletedLocally survived restart",
			reloadedHide.read == ChatPrivacyRule::AlwaysHide
				&& reloadedHide.typing == ChatPrivacyRule::AlwaysHide
				&& reloadedHide.keepDeletedLocally),
		ExpectTrue(
			"AlwaysSend survived restart",
			reloadedSend.read == ChatPrivacyRule::AlwaysSend
				&& reloadedSend.typing == ChatPrivacyRule::AlwaysSend),
	});
}

[[nodiscard]] QString CheckGhostSchedulingDelayAndExclusions() {
	auto settings = Settings();
	auto policy = GhostModePolicy(settings, 1001);
	const auto nowUnix = int64(1700000000);

	const auto defaultOff = !policy.ghostScheduling();
	const auto skippedWhenDisabled = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{},
		0).apply;

	policy.setGhostScheduling(true);
	const auto skippedWhenGhostInactive = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{},
		0).apply;

	policy.setToggle(GhostToggle::SuppressOnlineStatus, true);

	auto normalRangeOk = true;
	auto proxyRangeOk = true;
	for (auto r = uint32(0); r < 8; ++r) {
		const auto normal = policy.evaluateGhostSchedule(
			nowUnix,
			GhostScheduleContext{ .usingProxy = false },
			r);
		const auto expectedNormal = 12 + int(r);
		if (!normal.apply
			|| normal.delaySeconds != expectedNormal
			|| normal.scheduledDate != nowUnix + expectedNormal) {
			normalRangeOk = false;
		}
		const auto proxied = policy.evaluateGhostSchedule(
			nowUnix,
			GhostScheduleContext{ .usingProxy = true },
			r);
		const auto expectedProxy = GhostModePolicy::ComputeGhostScheduleDelaySeconds(
			r,
			true);
		if (!proxied.apply
			|| proxied.delaySeconds != expectedProxy
			|| proxied.delaySeconds < 14
			|| proxied.delaySeconds > 23
			|| proxied.scheduledDate != nowUnix + expectedProxy) {
			proxyRangeOk = false;
		}
	}

	const auto skipsWelcome = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isWelcomeTemplate = true },
		3).apply;
	const auto skipsEphemeral = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isEphemeralCommand = true },
		3).apply;
	const auto skipsAlreadyScheduled = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .alreadyScheduled = true },
		3).apply;
	const auto skipsShortcut = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isShortcutMessage = true },
		3).apply;
	const auto skipsReplaceMedia = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isReplacingMedia = true },
		3).apply;
	const auto skipsTtl = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .hasTtlMedia = true },
		3).apply;
	const auto skipsPaid = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isPaidMessage = true },
		3).apply;
	const auto skipsSuggested = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isSuggestedPost = true },
		3).apply;
	const auto skipsCommandOnly = !policy.evaluateGhostSchedule(
		nowUnix,
		GhostScheduleContext{ .isCommandOnly = true },
		3).apply;

	return FirstFailure({
		ExpectTrue("ghostScheduling defaults OFF", defaultOff),
		ExpectTrue("skipped when ghostScheduling OFF", skippedWhenDisabled),
		ExpectTrue("skipped when Ghost Mode inactive", skippedWhenGhostInactive),
		ExpectTrue("normal delay spans exact 12-19s range", normalRangeOk),
		ExpectTrue("proxy delay applies 1.2x scaling (14-23s)", proxyRangeOk),
		ExpectTrue("skips welcome templates", skipsWelcome),
		ExpectTrue("skips ephemeral commands", skipsEphemeral),
		ExpectTrue("skips already-scheduled messages", skipsAlreadyScheduled),
		ExpectTrue("skips shortcut messages", skipsShortcut),
		ExpectTrue("skips media edits", skipsReplaceMedia),
		ExpectTrue("skips TTL media", skipsTtl),
		ExpectTrue("skips paid messages", skipsPaid),
		ExpectTrue("skips suggested posts", skipsSuggested),
		ExpectTrue("skips command-only bot starts", skipsCommandOnly),
	});
}

[[nodiscard]] QString CheckSendWithoutSoundModesAndOverrides() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto jsonPath = tempDir.filePath(u"wiredgram_settings.json"_q);
	auto settings = Settings(jsonPath, 0);
	auto policy = GhostModePolicy(settings, 1001);

	const auto defaultNever = (policy.sendWithoutSound() == SendSilentMode::Never)
		&& !policy.shouldSendSilentByDefault(false)
		&& !policy.effectiveSendSilent(std::nullopt, false)
		&& policy.effectiveSendSilent(true, false);

	policy.setSendWithoutSound(SendSilentMode::InGhostMode);
	const auto inGhostOffIsNotSilent = !policy.shouldSendSilentByDefault(false)
		&& !policy.effectiveSendSilent(std::nullopt, false);

	policy.setToggle(GhostToggle::SuppressTyping, true);
	const auto inGhostOnIsSilent = policy.shouldSendSilentByDefault(false)
		&& policy.effectiveSendSilent(std::nullopt, false)
		&& !policy.effectiveSendSilent(false, false);

	policy.setMasterEnabled(false);
	policy.setSendWithoutSound(SendSilentMode::Always);
	const auto alwaysIsSilentEvenWhenGhostOff = policy.shouldSendSilentByDefault(false)
		&& policy.effectiveSendSilent(std::nullopt, false)
		&& !policy.effectiveSendSilent(false, false);

	const auto globalFallbackHonored = policy.setSendWithoutSound(
			SendSilentMode::Never)
		&& policy.shouldSendSilentByDefault(true)
		&& !policy.effectiveSendSilent(false, true);

	policy.setSendWithoutSound(SendSilentMode::InGhostMode);
	const auto saved = settings.save();
	auto reloaded = Settings(jsonPath, 0);
	const auto loaded = reloaded.load();
	auto reloadedPolicy = GhostModePolicy(reloaded, 1001);

	return FirstFailure({
		ExpectTrue("default mode is Never", defaultNever),
		ExpectTrue("InGhostMode is not silent while Ghost Mode off", inGhostOffIsNotSilent),
		ExpectTrue(
			"InGhostMode sends silently when active and respects explicit Send with Sound",
			inGhostOnIsSilent),
		ExpectTrue(
			"Always sends silently even when Ghost Mode off and respects Send with Sound",
			alwaysIsSilentEvenWhenGhostOff),
		ExpectTrue("upstream sendSilentByDefault still honored", globalFallbackHonored),
		ExpectTrue("settings saved and reloaded", saved && loaded.ok()),
		ExpectTrue(
			"SendSilentMode persists across reload",
			reloadedPolicy.sendWithoutSound() == SendSilentMode::InGhostMode),
	});
}

[[nodiscard]] QString CheckStoryViewPromptStateMachineAndQuickControls() {
	auto settings = Settings();
	auto policy = GhostModePolicy(settings, 1001);

	auto lifetime = rpl::lifetime();
	auto headerEvents = std::vector<bool>();
	auto drawerEvents = std::vector<bool>();
	policy.headerIndicatorVisibleValue() | rpl::on_next([&](bool v) {
		headerEvents.push_back(v);
	}, lifetime);
	policy.drawerReadButtonsVisibleValue() | rpl::on_next([&](bool v) {
		drawerEvents.push_back(v);
	}, lifetime);

	const auto freshControlsOk = !policy.confirmStoryView()
		&& policy.showHeaderIndicator()
		&& !policy.shouldShowHeaderIndicator()
		&& policy.showDrawerReadButtons()
		&& (policy.evaluateStoryOpen(false) == StoryOpenAction::OpenDirectly);

	policy.setConfirmStoryView(true);
	const auto selfStorySkipsPrompt = (policy.evaluateStoryOpen(true)
		== StoryOpenAction::OpenDirectly);
	const auto otherStoryPromptsWhenOff = (policy.evaluateStoryOpen(false)
		== StoryOpenAction::PromptConfirm);

	const auto cancelDoesNotOpenOrChange = !policy.applyStoryPromptChoice(
			StoryPromptChoice::Cancel)
		&& !policy.isActive()
		&& !policy.hasTemporaryStoryGhost();

	const auto openNormallyLeavesOff = policy.applyStoryPromptChoice(
			StoryPromptChoice::OpenNormally)
		&& !policy.isActive()
		&& !policy.hasTemporaryStoryGhost();

	// Lock story suppression OFF to ensure temporary story ghost still protects story views
	// and restores the exact prior state (including lock flags) on close.
	policy.setLocked(GhostToggle::SuppressReadStories, true);
	policy.setLocked(GhostToggle::ForceOffline, true);
	const auto priorState = policy.state();

	const auto enabledTemporarily = policy.applyStoryPromptChoice(
			StoryPromptChoice::EnableGhostTemporarily)
		&& policy.isActive()
		&& policy.shouldSuppressStoryRead()
		&& policy.shouldSuppressStoryViewIncrement()
		&& !policy.toggle(GhostToggle::ForceOffline)
		&& policy.hasTemporaryStoryGhost()
		&& policy.shouldShowHeaderIndicator()
		&& (policy.evaluateStoryOpen(false) == StoryOpenAction::OpenDirectly);

	const auto restoredOnClose = policy.onStoryViewerClosed()
		&& !policy.hasTemporaryStoryGhost()
		&& (policy.state() == priorState)
		&& !policy.isActive()
		&& !policy.shouldShowHeaderIndicator();

	const auto secondCloseIsNoop = !policy.onStoryViewerClosed();

	// Partial prior state (only typing ON, story suppression OFF) restores back to partial state.
	policy.setLocked(GhostToggle::SuppressReadStories, false);
	policy.setToggle(GhostToggle::SuppressTyping, true);
	const auto partialPrior = policy.state();
	const auto partialPrompts = (policy.evaluateStoryOpen(false)
		== StoryOpenAction::PromptConfirm);
	const auto partialTempEnable = policy.applyStoryPromptChoice(
			StoryPromptChoice::EnableGhostTemporarily)
		&& policy.shouldSuppressStoryRead();
	const auto partialRestored = policy.onStoryViewerClosed()
		&& (policy.state() == partialPrior)
		&& policy.toggle(GhostToggle::SuppressTyping)
		&& !policy.shouldSuppressStoryRead();

	// Header indicator toggle & drawer LRead/SRead toggle reactivity.
	policy.setShowHeaderIndicator(false);
	const auto indicatorHiddenWhenDisabled = policy.isActive()
		&& !policy.shouldShowHeaderIndicator();
	policy.setShowDrawerReadButtons(false);
	policy.setShowDrawerReadButtons(true);
	const auto drawerVisibleAfterEnable = policy.showDrawerReadButtons();

	return FirstFailure({
		ExpectTrue("fresh quick-control and story-prompt defaults", freshControlsOk),
		ExpectTrue("own story opens directly without prompt", selfStorySkipsPrompt),
		ExpectTrue("other story prompts when opt-in ON and Ghost OFF", otherStoryPromptsWhenOff),
		ExpectTrue("Cancel aborts open without changing state", cancelDoesNotOpenOrChange),
		ExpectTrue("OpenNormally opens without enabling Ghost Mode", openNormallyLeavesOff),
		ExpectTrue(
			"EnableGhostTemporarily suppresses stories even when locked and shows indicator",
			enabledTemporarily),
		ExpectTrue("closing story viewer restores exact prior state", restoredOnClose),
		ExpectTrue("second onStoryViewerClosed is safe no-op", secondCloseIsNoop),
		ExpectTrue("partial Ghost Mode without story suppression prompts", partialPrompts),
		ExpectTrue("partial Ghost Mode temporarily suppresses stories", partialTempEnable),
		ExpectTrue("partial Ghost Mode restores cleanly on close", partialRestored),
		ExpectTrue(
			"disabling header indicator hides it while Ghost Mode stays active",
			indicatorHiddenWhenDisabled),
		ExpectTrue("enabling drawer read buttons updates reactively", drawerVisibleAfterEnable),
		ExpectTrue(
			"headerIndicatorVisibleValue emitted false -> true -> false -> true -> false",
			headerEvents == std::vector<bool>({ false, true, false, true, false })),
		ExpectTrue(
			"drawerReadButtonsVisibleValue emitted true -> false -> true",
			drawerEvents == std::vector<bool>({ true, false, true })),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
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
		Check{
			"send_read_on_action_and_read_until_here",
			CheckSendReadOnActionAndReadUntilHere,
		},
		Check{
			"per_chat_precedence_and_encrypted_persistence",
			CheckPerChatPrecedenceAndEncryptedPersistence,
		},
		Check{
			"ghost_scheduling_delay_and_exclusions",
			CheckGhostSchedulingDelayAndExclusions,
		},
		Check{
			"send_without_sound_modes_and_overrides",
			CheckSendWithoutSoundModesAndOverrides,
		},
		Check{
			"story_view_prompt_state_machine_and_quick_controls",
			CheckStoryViewPromptStateMachineAndQuickControls,
		},
	});
}
