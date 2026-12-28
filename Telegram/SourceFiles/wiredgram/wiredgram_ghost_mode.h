/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_local_database.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <array>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace WiredGram {

enum class GhostScope : uint8 {
	Global,
	PerAccount,
};

enum class GhostToggle : uint8 {
	SuppressReadMessages,
	SuppressReadStories,
	SuppressOnlineStatus,
	SuppressTyping,
	ForceOffline,
};

enum class GhostVector : uint8 {
	ReadHistory,
	ReadDiscussion,
	ReadSavedSublist,
	ReadMessageContents,
	ChannelViewsIncrement,
	ReadDwellMetrics,
	StoryReadWatermark,
	StoryViewIncrement,
	TypingIndicator,
	ActivityIndicator,
	InteractiveEmojiTap,
	StreamedDraftTyping,
	OnlinePresenceHeartbeat,
};

enum class ChatPrivacyRule : uint8 {
	Default,
	AlwaysHide,
	AlwaysSend,
};

enum class SendSilentMode : uint8 {
	Never,
	InGhostMode,
	Always,
};

enum class StoryOpenAction : uint8 {
	OpenDirectly,
	PromptConfirm,
};

enum class StoryPromptChoice : uint8 {
	Cancel,
	OpenNormally,
	EnableGhostTemporarily,
};

struct GhostWorkflowConfig {
	bool sendReadOnAction = true;
	bool ghostScheduling = false;
	SendSilentMode sendWithoutSound = SendSilentMode::Never;
	bool confirmStoryView = false;
	bool showHeaderIndicator = true;
	bool showDrawerReadButtons = false;

	friend inline bool operator==(
		const GhostWorkflowConfig &,
		const GhostWorkflowConfig &) = default;
};

struct GhostScheduleContext {
	bool alreadyScheduled = false;
	bool isShortcutMessage = false;
	bool isWelcomeTemplate = false;
	bool isEphemeralCommand = false;
	bool isReplacingMedia = false;
	bool hasTtlMedia = false;
	bool isPaidMessage = false;
	bool isSuggestedPost = false;
	bool isCommandOnly = false;
	bool usingProxy = false;
};

struct GhostScheduleDecision {
	bool apply = false;
	int delaySeconds = 0;
	int64 scheduledDate = 0;

	friend inline bool operator==(
		const GhostScheduleDecision &,
		const GhostScheduleDecision &) = default;
};

struct ChatPrivacyOverrides {
	ChatPrivacyRule read = ChatPrivacyRule::Default;
	ChatPrivacyRule typing = ChatPrivacyRule::Default;
	bool keepDeletedLocally = false;

	[[nodiscard]] bool isDefault() const {
		return (read == ChatPrivacyRule::Default)
			&& (typing == ChatPrivacyRule::Default)
			&& !keepDeletedLocally;
	}

	friend inline bool operator==(
		const ChatPrivacyOverrides &,
		const ChatPrivacyOverrides &) = default;
};

struct ContentsReadContext {
	bool hasUnreadMedia = false;
	bool hasUnreadMention = false;
	bool hasUnreadReaction = false;
	bool hasUnreadPollVote = false;
};

struct GhostModeState {
	bool suppressReadMessages = false;
	bool suppressReadStories = false;
	bool suppressOnlineStatus = false;
	bool suppressTyping = false;
	bool forceOffline = false;

	bool suppressReadMessagesLocked = false;
	bool suppressReadStoriesLocked = false;
	bool suppressOnlineStatusLocked = false;
	bool suppressTypingLocked = false;
	bool forceOfflineLocked = false;

	[[nodiscard]] bool isActive() const {
		return suppressReadMessages
			|| suppressReadStories
			|| suppressOnlineStatus
			|| suppressTyping
			|| forceOffline;
	}

	[[nodiscard]] bool toggle(GhostToggle which) const;
	void setToggle(GhostToggle which, bool enabled);
	[[nodiscard]] bool isLocked(GhostToggle which) const;
	void setLocked(GhostToggle which, bool locked);

	friend inline bool operator==(
		const GhostModeState &,
		const GhostModeState &) = default;
};

struct OfflineSchedulerTick {
	bool sendOfflineNow = false;
	bool pollDifferenceNow = false;
	int64 nextWakeDelayMs = 0;
};

class GhostOfflineScheduler final {
public:
	static constexpr auto kDebounceMs = int64(1000);
	static constexpr auto kFollowUpDelayMs = int64(1500);
	static constexpr auto kReconcileIntervalMs = int64(3000);
	static constexpr auto kPollActiveIntervalMs = int64(10000);
	static constexpr auto kPollBackgroundIntervalMs = int64(30000);

	void reset();
	[[nodiscard]] bool onOnlineActivityTriggered(
		int64 nowMs,
		bool forceOfflineEnabled);
	[[nodiscard]] OfflineSchedulerTick tick(
		int64 nowMs,
		bool forceOfflineEnabled,
		bool offlinePollingEnabled,
		bool serverReportsOnline,
		bool windowActive,
		bool ptsInited,
		bool requestingDifference);
	void noteDifferenceActivity(int64 nowMs);
	[[nodiscard]] bool isDirty() const;

private:
	bool _dirty = false;
	bool _hasSentOffline = false;
	bool _hasPollAnchor = false;
	int64 _lastOfflineSentAtMs = 0;
	int64 _pendingDebouncedAtMs = 0;
	int64 _followUpAtMs = 0;
	int64 _lastDifferencePollAtMs = 0;

};

class GhostModePolicy final {
public:
	static constexpr auto kDialogTopicId = int64(0);
	static constexpr auto kToggleCount = size_t(5);
	static constexpr auto kGhostScheduleMinDelaySeconds = 12;
	static constexpr auto kGhostScheduleMaxDelaySeconds = 19;
	static constexpr auto kGhostScheduleProxyMultiplier = 1.2;

	[[nodiscard]] static int ComputeGhostScheduleDelaySeconds(
		uint32 randomValue,
		bool usingProxy);

	[[nodiscard]] static int64 TopicKey(int64 topicRootId);
	[[nodiscard]] static int64 SublistKey(uint64 sublistPeerId);
	[[nodiscard]] static std::array<GhostToggle, kToggleCount> AllToggles();
	[[nodiscard]] static QString ToggleKey(GhostToggle which);
	[[nodiscard]] static QString ToggleLockedKey(GhostToggle which);
	[[nodiscard]] static QByteArray SerializeWatermarkPayload(
		int64 readTillMsgId);
	[[nodiscard]] static std::optional<int64> DeserializeWatermarkPayload(
		QByteArrayView bytes);
	[[nodiscard]] static QByteArray SerializeChatPrivacyOverrides(
		const ChatPrivacyOverrides &overrides);
	[[nodiscard]] static auto DeserializeChatPrivacyOverrides(
		QByteArrayView bytes)
	-> std::optional<ChatPrivacyOverrides>;

	explicit GhostModePolicy(
		Settings &settings,
		Settings::AccountId accountId = 0,
		LocalDatabase *database = nullptr);
	GhostModePolicy(const GhostModePolicy &) = delete;
	GhostModePolicy &operator=(const GhostModePolicy &) = delete;

	[[nodiscard]] Settings::AccountId accountId() const;
	void setDatabase(LocalDatabase *database);
	[[nodiscard]] LocalDatabase *database() const;
	void reloadFromDatabase();
	void clearLocalState();

	[[nodiscard]] GhostScope scope() const;
	[[nodiscard]] rpl::producer<GhostScope> scopeValue() const;
	bool setScope(GhostScope scope);

	[[nodiscard]] GhostModeState state() const;
	[[nodiscard]] rpl::producer<GhostModeState> stateValue() const;
	[[nodiscard]] bool isActive() const;
	[[nodiscard]] rpl::producer<bool> activeValue() const;

	[[nodiscard]] bool toggle(GhostToggle which) const;
	[[nodiscard]] rpl::producer<bool> toggleValue(GhostToggle which) const;
	[[nodiscard]] bool isLocked(GhostToggle which) const;
	[[nodiscard]] rpl::producer<bool> lockedValue(GhostToggle which) const;

	bool setMasterEnabled(bool enabled);
	bool setToggle(GhostToggle which, bool enabled);
	bool setLocked(GhostToggle which, bool locked);
	bool setState(const GhostModeState &next);

	[[nodiscard]] GhostWorkflowConfig workflows() const;
	[[nodiscard]] rpl::producer<GhostWorkflowConfig> workflowsValue() const;
	bool setWorkflows(const GhostWorkflowConfig &next);

	[[nodiscard]] bool sendReadOnAction() const;
	bool setSendReadOnAction(bool enabled);
	[[nodiscard]] bool ghostScheduling() const;
	bool setGhostScheduling(bool enabled);
	[[nodiscard]] SendSilentMode sendWithoutSound() const;
	bool setSendWithoutSound(SendSilentMode mode);
	[[nodiscard]] bool confirmStoryView() const;
	bool setConfirmStoryView(bool enabled);
	[[nodiscard]] bool showHeaderIndicator() const;
	bool setShowHeaderIndicator(bool enabled);
	[[nodiscard]] bool showDrawerReadButtons() const;
	bool setShowDrawerReadButtons(bool enabled);

	[[nodiscard]] bool shouldShowHeaderIndicator() const;
	[[nodiscard]] rpl::producer<bool> headerIndicatorVisibleValue() const;
	[[nodiscard]] rpl::producer<bool> drawerReadButtonsVisibleValue() const;

	[[nodiscard]] ChatPrivacyOverrides chatPrivacyOverrides(
		uint64 peerId) const;
	DbStatus setChatPrivacyOverrides(
		uint64 peerId,
		const ChatPrivacyOverrides &overrides,
		int64 updatedAt = 0);
	DbStatus setChatReadRule(
		uint64 peerId,
		ChatPrivacyRule rule,
		int64 updatedAt = 0);
	DbStatus setChatTypingRule(
		uint64 peerId,
		ChatPrivacyRule rule,
		int64 updatedAt = 0);
	DbStatus clearChatPrivacyOverrides(uint64 peerId);
	[[nodiscard]] rpl::producer<uint64> chatPrivacyOverridesChanges() const;

	void allowReadOnce(uint64 peerId);
	[[nodiscard]] bool hasReadOnce(uint64 peerId) const;
	[[nodiscard]] bool consumeReadOnce(uint64 peerId);
	void clearReadOnce(uint64 peerId);
	bool triggerReadOnAction(uint64 peerId);
	[[nodiscard]] bool canShowReadUntilHere(uint64 peerId) const;

	[[nodiscard]] GhostScheduleDecision evaluateGhostSchedule(
		int64 nowUnix,
		const GhostScheduleContext &context,
		uint32 randomValue) const;

	[[nodiscard]] bool shouldSendSilentByDefault(
		bool globalSendSilentByDefault = false) const;
	[[nodiscard]] bool effectiveSendSilent(
		std::optional<bool> explicitSilent,
		bool globalSendSilentByDefault = false) const;

	[[nodiscard]] StoryOpenAction evaluateStoryOpen(
		bool isSelfStory = false) const;
	bool applyStoryPromptChoice(StoryPromptChoice choice);
	bool onStoryViewerClosed();
	[[nodiscard]] bool hasTemporaryStoryGhost() const;

	[[nodiscard]] bool shouldSuppress(
		GhostVector vector,
		uint64 peerId = 0) const;
	[[nodiscard]] bool shouldSuppressReadHistory(
		uint64 peerId,
		bool consumePassthrough = false);
	[[nodiscard]] bool shouldSuppressReadDiscussion(
		uint64 peerId,
		bool consumePassthrough = false);
	[[nodiscard]] bool shouldSuppressReadSavedSublist(
		uint64 peerId,
		bool consumePassthrough = false);
	[[nodiscard]] bool shouldSuppressMessageContentsRead(
		uint64 peerId,
		const ContentsReadContext &context) const;
	[[nodiscard]] bool shouldIncrementChannelViews(uint64 peerId) const;
	[[nodiscard]] bool shouldSuppressReadMetrics(uint64 peerId) const;
	[[nodiscard]] bool shouldSuppressStoryRead() const;
	[[nodiscard]] bool shouldSuppressStoryViewIncrement() const;
	[[nodiscard]] bool shouldSuppressTyping(uint64 peerId) const;
	[[nodiscard]] bool shouldSuppressActivity(uint64 peerId) const;
	[[nodiscard]] bool shouldSuppressInteractiveEmoji(uint64 peerId) const;
	[[nodiscard]] bool shouldSuppressStreamedDraft(uint64 peerId) const;
	[[nodiscard]] bool effectiveOnlineStatus(bool requestedOnline) const;
	[[nodiscard]] bool shouldForceOffline() const;
	[[nodiscard]] bool shouldPollOfflineUpdates() const;

	DbStatus recordReadWatermark(
		uint64 peerId,
		int64 topicId,
		int64 readTillMsgId,
		int64 updatedAt = 0);
	[[nodiscard]] std::optional<int64> readWatermark(
		uint64 peerId,
		int64 topicId = kDialogTopicId) const;
	[[nodiscard]] int64 effectiveReadTill(
		uint64 peerId,
		int64 topicId,
		int64 serverReadTillMsgId) const;
	[[nodiscard]] int64 reconcileReadWatermark(
		uint64 peerId,
		int64 topicId,
		int64 serverReadTillMsgId);
	DbStatus clearReadWatermark(
		uint64 peerId,
		int64 topicId = kDialogTopicId);
	DbStatus clearReadWatermarksForPeer(uint64 peerId);
	DbStatus wipeReadWatermarks();

private:
	using WatermarkKey = std::pair<uint64, int64>;

	[[nodiscard]] GhostScope computeScope() const;
	[[nodiscard]] GhostModeState computeState(GhostScope activeScope) const;
	[[nodiscard]] GhostWorkflowConfig computeWorkflows(
		GhostScope activeScope) const;
	[[nodiscard]] QJsonObject readScopeObject(GhostScope activeScope) const;
	bool writeStateToScope(
		GhostScope activeScope,
		const GhostModeState &next);
	bool writeWorkflowsToScope(
		GhostScope activeScope,
		const GhostWorkflowConfig &next);
	void refreshFromSettings();
	[[nodiscard]] bool shouldSuppressReadWithPassthrough(
		GhostVector vector,
		uint64 peerId,
		bool consumePassthrough);
	[[nodiscard]] bool applyChatRule(
		ChatPrivacyRule rule,
		bool defaultSuppress) const;

	Settings &_settings;
	const Settings::AccountId _accountId = 0;
	LocalDatabase *_database = nullptr;

	rpl::variable<GhostScope> _scope;
	rpl::variable<GhostModeState> _state;
	rpl::variable<GhostWorkflowConfig> _workflows;
	rpl::event_stream<uint64> _chatPrivacyOverridesChanges;
	std::map<WatermarkKey, int64> _watermarks;
	std::unordered_map<uint64, ChatPrivacyOverrides> _chatRules;
	std::unordered_set<uint64> _readOncePeers;
	std::optional<GhostModeState> _storyRestoreState;
	GhostScope _storyRestoreScope = GhostScope::Global;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram
