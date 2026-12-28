/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_ghost_mode.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace WiredGram {
namespace {

constexpr auto kSublistTagBit = uint64(1) << 63;
constexpr auto kDatabasePageLimit = 500;

[[nodiscard]] QString UseAccountScopeKey() {
	return u"useAccountScope"_q;
}

[[nodiscard]] QString ReadTillKey() {
	return u"readTill"_q;
}

[[nodiscard]] QString ReadRuleKey() {
	return u"read"_q;
}

[[nodiscard]] QString TypingRuleKey() {
	return u"typing"_q;
}

[[nodiscard]] QString KeepDeletedLocallyKey() {
	return u"keepDeletedLocally"_q;
}

[[nodiscard]] bool ReadBoolField(
		const QJsonObject &object,
		QStringView key,
		bool fallback = false) {
	const auto val = object.value(key);
	return val.isBool() ? val.toBool() : fallback;
}

[[nodiscard]] std::optional<int64> ReadInt64Field(
		const QJsonObject &object,
		QStringView key) {
	const auto val = object.value(key);
	if (val.isString()) {
		auto ok = false;
		const auto parsed = val.toString().toLongLong(&ok, 10);
		return ok ? std::optional<int64>(parsed) : std::nullopt;
	}
	if (!val.isDouble()) {
		return std::nullopt;
	}
	const auto number = val.toDouble();
	if (!std::isfinite(number)
		|| std::trunc(number) != number
		|| number < -9007199254740991.0
		|| number > 9007199254740991.0) {
		return std::nullopt;
	}
	return static_cast<int64>(number);
}

[[nodiscard]] QString ChatRuleToString(ChatPrivacyRule rule) {
	switch (rule) {
	case ChatPrivacyRule::Default: return u"default"_q;
	case ChatPrivacyRule::AlwaysHide: return u"hide"_q;
	case ChatPrivacyRule::AlwaysSend: return u"send"_q;
	}
	return u"default"_q;
}

[[nodiscard]] std::optional<ChatPrivacyRule> ParseChatRule(
		const QJsonValue &val) {
	if (!val.isString()) {
		return std::nullopt;
	}
	const auto text = val.toString();
	if (text == u"default"_q) {
		return ChatPrivacyRule::Default;
	} else if (text == u"hide"_q) {
		return ChatPrivacyRule::AlwaysHide;
	} else if (text == u"send"_q) {
		return ChatPrivacyRule::AlwaysSend;
	}
	return std::nullopt;
}

[[nodiscard]] GhostModeState ParseState(const QJsonObject &object) {
	auto result = GhostModeState();
	for (const auto which : GhostModePolicy::AllToggles()) {
		result.setToggle(
			which,
			ReadBoolField(object, GhostModePolicy::ToggleKey(which)));
		result.setLocked(
			which,
			ReadBoolField(object, GhostModePolicy::ToggleLockedKey(which)));
	}
	return result;
}

void WriteStateFields(QJsonObject &target, const GhostModeState &state) {
	for (const auto which : GhostModePolicy::AllToggles()) {
		target.insert(GhostModePolicy::ToggleKey(which), state.toggle(which));
		target.insert(
			GhostModePolicy::ToggleLockedKey(which),
			state.isLocked(which));
	}
}

[[nodiscard]] int64 MinPositiveDelay(int64 current, int64 candidate) {
	if (candidate <= 0) {
		return current;
	}
	if (current <= 0) {
		return candidate;
	}
	return std::min(current, candidate);
}

} // namespace

bool GhostModeState::toggle(GhostToggle which) const {
	switch (which) {
	case GhostToggle::SuppressReadMessages: return suppressReadMessages;
	case GhostToggle::SuppressReadStories: return suppressReadStories;
	case GhostToggle::SuppressOnlineStatus: return suppressOnlineStatus;
	case GhostToggle::SuppressTyping: return suppressTyping;
	case GhostToggle::ForceOffline: return forceOffline;
	}
	return false;
}

void GhostModeState::setToggle(GhostToggle which, bool enabled) {
	switch (which) {
	case GhostToggle::SuppressReadMessages:
		suppressReadMessages = enabled;
		break;
	case GhostToggle::SuppressReadStories:
		suppressReadStories = enabled;
		break;
	case GhostToggle::SuppressOnlineStatus:
		suppressOnlineStatus = enabled;
		break;
	case GhostToggle::SuppressTyping:
		suppressTyping = enabled;
		break;
	case GhostToggle::ForceOffline:
		forceOffline = enabled;
		break;
	}
}

bool GhostModeState::isLocked(GhostToggle which) const {
	switch (which) {
	case GhostToggle::SuppressReadMessages: return suppressReadMessagesLocked;
	case GhostToggle::SuppressReadStories: return suppressReadStoriesLocked;
	case GhostToggle::SuppressOnlineStatus: return suppressOnlineStatusLocked;
	case GhostToggle::SuppressTyping: return suppressTypingLocked;
	case GhostToggle::ForceOffline: return forceOfflineLocked;
	}
	return false;
}

void GhostModeState::setLocked(GhostToggle which, bool locked) {
	switch (which) {
	case GhostToggle::SuppressReadMessages:
		suppressReadMessagesLocked = locked;
		break;
	case GhostToggle::SuppressReadStories:
		suppressReadStoriesLocked = locked;
		break;
	case GhostToggle::SuppressOnlineStatus:
		suppressOnlineStatusLocked = locked;
		break;
	case GhostToggle::SuppressTyping:
		suppressTypingLocked = locked;
		break;
	case GhostToggle::ForceOffline:
		forceOfflineLocked = locked;
		break;
	}
}

void GhostOfflineScheduler::reset() {
	_dirty = false;
	_hasSentOffline = false;
	_hasPollAnchor = false;
	_lastOfflineSentAtMs = 0;
	_pendingDebouncedAtMs = 0;
	_followUpAtMs = 0;
	_lastDifferencePollAtMs = 0;
}

bool GhostOfflineScheduler::onOnlineActivityTriggered(
		int64 nowMs,
		bool forceOfflineEnabled) {
	if (!forceOfflineEnabled) {
		return false;
	}
	_dirty = true;
	_followUpAtMs = nowMs + kFollowUpDelayMs;
	if (!_hasSentOffline || (nowMs - _lastOfflineSentAtMs) >= kDebounceMs) {
		_hasSentOffline = true;
		_lastOfflineSentAtMs = nowMs;
		_pendingDebouncedAtMs = 0;
		return true;
	}
	if (_pendingDebouncedAtMs == 0) {
		_pendingDebouncedAtMs = _lastOfflineSentAtMs + kDebounceMs;
	}
	return false;
}

OfflineSchedulerTick GhostOfflineScheduler::tick(
		int64 nowMs,
		bool forceOfflineEnabled,
		bool offlinePollingEnabled,
		bool serverReportsOnline,
		bool windowActive,
		bool ptsInited,
		bool requestingDifference) {
	auto result = OfflineSchedulerTick();

	if (forceOfflineEnabled) {
		if (serverReportsOnline) {
			_dirty = true;
		}
		const auto debouncedDue = (_pendingDebouncedAtMs > 0)
			&& (nowMs >= _pendingDebouncedAtMs);
		const auto followUpDue = (_followUpAtMs > 0)
			&& (nowMs >= _followUpAtMs);
		const auto reconcileDue = (_dirty || serverReportsOnline)
			&& (!_hasSentOffline
				|| (nowMs - _lastOfflineSentAtMs) >= kReconcileIntervalMs);

		if (debouncedDue || followUpDue || reconcileDue) {
			result.sendOfflineNow = true;
			_hasSentOffline = true;
			_lastOfflineSentAtMs = nowMs;
			if (debouncedDue) {
				_pendingDebouncedAtMs = 0;
			}
			if (followUpDue) {
				_followUpAtMs = 0;
				_dirty = false;
			} else if (reconcileDue && _followUpAtMs == 0) {
				_dirty = false;
			}
		}

		if (_pendingDebouncedAtMs > nowMs) {
			result.nextWakeDelayMs = MinPositiveDelay(
				result.nextWakeDelayMs,
				_pendingDebouncedAtMs - nowMs);
		}
		if (_followUpAtMs > nowMs) {
			result.nextWakeDelayMs = MinPositiveDelay(
				result.nextWakeDelayMs,
				_followUpAtMs - nowMs);
		}
		result.nextWakeDelayMs = MinPositiveDelay(
			result.nextWakeDelayMs,
			kReconcileIntervalMs);
	} else {
		_dirty = false;
		_pendingDebouncedAtMs = 0;
		_followUpAtMs = 0;
	}

	if (offlinePollingEnabled) {
		const auto intervalMs = windowActive
			? kPollActiveIntervalMs
			: kPollBackgroundIntervalMs;
		if (!_hasPollAnchor) {
			_hasPollAnchor = true;
			_lastDifferencePollAtMs = nowMs;
		}
		const auto elapsed = nowMs - _lastDifferencePollAtMs;
		if (elapsed >= intervalMs) {
			if (ptsInited && !requestingDifference) {
				result.pollDifferenceNow = true;
				_lastDifferencePollAtMs = nowMs;
				result.nextWakeDelayMs = MinPositiveDelay(
					result.nextWakeDelayMs,
					intervalMs);
			} else {
				result.nextWakeDelayMs = MinPositiveDelay(
					result.nextWakeDelayMs,
					kReconcileIntervalMs);
			}
		} else {
			result.nextWakeDelayMs = MinPositiveDelay(
				result.nextWakeDelayMs,
				intervalMs - elapsed);
		}
	} else {
		_hasPollAnchor = false;
		_lastDifferencePollAtMs = 0;
	}

	return result;
}

void GhostOfflineScheduler::noteDifferenceActivity(int64 nowMs) {
	if (_hasPollAnchor) {
		_lastDifferencePollAtMs = nowMs;
	}
}

bool GhostOfflineScheduler::isDirty() const {
	return _dirty;
}

int64 GhostModePolicy::TopicKey(int64 topicRootId) {
	return (topicRootId > 0) ? topicRootId : kDialogTopicId;
}

int64 GhostModePolicy::SublistKey(uint64 sublistPeerId) {
	return (sublistPeerId != 0)
		? static_cast<int64>(sublistPeerId | kSublistTagBit)
		: kDialogTopicId;
}

auto GhostModePolicy::AllToggles()
-> std::array<GhostToggle, GhostModePolicy::kToggleCount> {
	return {
		GhostToggle::SuppressReadMessages,
		GhostToggle::SuppressReadStories,
		GhostToggle::SuppressOnlineStatus,
		GhostToggle::SuppressTyping,
		GhostToggle::ForceOffline,
	};
}

QString GhostModePolicy::ToggleKey(GhostToggle which) {
	switch (which) {
	case GhostToggle::SuppressReadMessages: return u"suppressReadMessages"_q;
	case GhostToggle::SuppressReadStories: return u"suppressReadStories"_q;
	case GhostToggle::SuppressOnlineStatus: return u"suppressOnlineStatus"_q;
	case GhostToggle::SuppressTyping: return u"suppressTyping"_q;
	case GhostToggle::ForceOffline: return u"forceOffline"_q;
	}
	return u"suppressReadMessages"_q;
}

QString GhostModePolicy::ToggleLockedKey(GhostToggle which) {
	return ToggleKey(which) + u"Locked"_q;
}

QByteArray GhostModePolicy::SerializeWatermarkPayload(int64 readTillMsgId) {
	auto object = QJsonObject();
	object.insert(ReadTillKey(), QString::number(readTillMsgId));
	return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::optional<int64> GhostModePolicy::DeserializeWatermarkPayload(
		QByteArrayView bytes) {
	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(
		QByteArray::fromRawData(bytes.data(), bytes.size()),
		&parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return std::nullopt;
	}
	const auto parsed = ReadInt64Field(doc.object(), ReadTillKey());
	if (!parsed || *parsed <= 0) {
		return std::nullopt;
	}
	return parsed;
}

QByteArray GhostModePolicy::SerializeChatPrivacyOverrides(
		const ChatPrivacyOverrides &overrides) {
	auto object = QJsonObject();
	object.insert(ReadRuleKey(), ChatRuleToString(overrides.read));
	object.insert(TypingRuleKey(), ChatRuleToString(overrides.typing));
	object.insert(KeepDeletedLocallyKey(), overrides.keepDeletedLocally);
	return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

auto GhostModePolicy::DeserializeChatPrivacyOverrides(QByteArrayView bytes)
-> std::optional<ChatPrivacyOverrides> {
	auto parseError = QJsonParseError();
	const auto doc = QJsonDocument::fromJson(
		QByteArray::fromRawData(bytes.data(), bytes.size()),
		&parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		return std::nullopt;
	}
	const auto object = doc.object();
	const auto read = ParseChatRule(object.value(ReadRuleKey()));
	const auto typing = ParseChatRule(object.value(TypingRuleKey()));
	if (!read || !typing) {
		return std::nullopt;
	}
	return ChatPrivacyOverrides{
		.read = *read,
		.typing = *typing,
		.keepDeletedLocally = ReadBoolField(
			object,
			KeepDeletedLocallyKey()),
	};
}

GhostModePolicy::GhostModePolicy(
	Settings &settings,
	Settings::AccountId accountId,
	LocalDatabase *database)
: _settings(settings)
, _accountId(accountId)
, _database(database)
, _scope(computeScope())
, _state(computeState(_scope.current())) {
	_settings.changes() | rpl::on_next([=] {
		refreshFromSettings();
	}, _lifetime);
	if (_database && _database->isOpen()) {
		reloadFromDatabase();
	}
}

Settings::AccountId GhostModePolicy::accountId() const {
	return _accountId;
}

void GhostModePolicy::setDatabase(LocalDatabase *database) {
	if (_database == database) {
		return;
	}
	_database = database;
	_watermarks.clear();
	_chatRules.clear();
	if (_database && _database->isOpen()) {
		reloadFromDatabase();
	}
}

LocalDatabase *GhostModePolicy::database() const {
	return _database;
}

void GhostModePolicy::reloadFromDatabase() {
	_watermarks.clear();
	_chatRules.clear();
	if (!_database || !_database->isOpen()) {
		return;
	}
	auto offset = 0;
	while (true) {
		const auto page = _database->listGhostReadWatermarks(
			kDatabasePageLimit,
			offset);
		if (!page || page.value.empty()) {
			break;
		}
		for (const auto &record : page.value) {
			if (const auto parsed = DeserializeWatermarkPayload(
					record.payload)) {
				_watermarks[{ record.peerId, record.topicId }] = *parsed;
			}
		}
		if (int(page.value.size()) < kDatabasePageLimit) {
			break;
		}
		offset += int(page.value.size());
	}

	offset = 0;
	while (true) {
		const auto page = _database->listChatPrivacyRules(
			kDatabasePageLimit,
			offset);
		if (!page || page.value.empty()) {
			break;
		}
		for (const auto &record : page.value) {
			if (const auto parsed = DeserializeChatPrivacyOverrides(
					record.payload)) {
				if (!parsed->isDefault()) {
					_chatRules[record.peerId] = *parsed;
				}
			}
		}
		if (int(page.value.size()) < kDatabasePageLimit) {
			break;
		}
		offset += int(page.value.size());
	}
}

void GhostModePolicy::clearLocalState() {
	_database = nullptr;
	_watermarks.clear();
	_chatRules.clear();
	_readOncePeers.clear();
}

GhostScope GhostModePolicy::computeScope() const {
	if (_accountId == 0) {
		return GhostScope::Global;
	}
	const auto useAccount = _settings.accountBoolOverride(
		_accountId,
		Settings::Section::Ghost,
		UseAccountScopeKey()).value_or(false);
	return useAccount ? GhostScope::PerAccount : GhostScope::Global;
}

QJsonObject GhostModePolicy::readScopeObject(GhostScope activeScope) const {
	if (activeScope == GhostScope::PerAccount && _accountId != 0) {
		return _settings.accountSectionObject(
			_accountId,
			Settings::Section::Ghost);
	}
	return _settings.sectionObject(Settings::Section::Ghost);
}

GhostModeState GhostModePolicy::computeState(GhostScope activeScope) const {
	return ParseState(readScopeObject(activeScope));
}

bool GhostModePolicy::writeStateToScope(
		GhostScope activeScope,
		const GhostModeState &next) {
	if (activeScope == GhostScope::PerAccount && _accountId != 0) {
		auto object = _settings.accountSectionObject(
			_accountId,
			Settings::Section::Ghost);
		object.insert(UseAccountScopeKey(), true);
		WriteStateFields(object, next);
		const auto changed = _settings.setAccountSectionObject(
			_accountId,
			Settings::Section::Ghost,
			object);
		refreshFromSettings();
		return changed;
	}
	auto object = _settings.sectionObject(Settings::Section::Ghost);
	WriteStateFields(object, next);
	const auto changed = _settings.setSectionObject(
		Settings::Section::Ghost,
		object);
	refreshFromSettings();
	return changed;
}

void GhostModePolicy::refreshFromSettings() {
	const auto nextScope = computeScope();
	const auto nextState = computeState(nextScope);
	_scope = nextScope;
	_state = nextState;
}

GhostScope GhostModePolicy::scope() const {
	return _scope.current();
}

rpl::producer<GhostScope> GhostModePolicy::scopeValue() const {
	return _scope.value();
}

bool GhostModePolicy::setScope(GhostScope scope) {
	if (_accountId == 0) {
		return false;
	}
	const auto currentScope = _scope.current();
	if (currentScope == scope) {
		return false;
	}
	auto accountObj = _settings.accountSectionObject(
		_accountId,
		Settings::Section::Ghost);
	if (scope == GhostScope::PerAccount) {
		auto hasAnyToggle = false;
		for (const auto which : AllToggles()) {
			if (accountObj.contains(ToggleKey(which))
				|| accountObj.contains(ToggleLockedKey(which))) {
				hasAnyToggle = true;
				break;
			}
		}
		if (!hasAnyToggle) {
			WriteStateFields(accountObj, computeState(GhostScope::Global));
		}
		accountObj.insert(UseAccountScopeKey(), true);
		const auto changed = _settings.setAccountSectionObject(
			_accountId,
			Settings::Section::Ghost,
			accountObj);
		refreshFromSettings();
		return changed;
	}
	accountObj.insert(UseAccountScopeKey(), false);
	const auto changed = _settings.setAccountSectionObject(
		_accountId,
		Settings::Section::Ghost,
		accountObj);
	refreshFromSettings();
	return changed;
}

GhostModeState GhostModePolicy::state() const {
	return _state.current();
}

rpl::producer<GhostModeState> GhostModePolicy::stateValue() const {
	return _state.value();
}

bool GhostModePolicy::isActive() const {
	return _state.current().isActive();
}

rpl::producer<bool> GhostModePolicy::activeValue() const {
	return _state.value() | rpl::map([](const GhostModeState &s) {
		return s.isActive();
	}) | rpl::distinct_until_changed();
}

bool GhostModePolicy::toggle(GhostToggle which) const {
	return _state.current().toggle(which);
}

rpl::producer<bool> GhostModePolicy::toggleValue(GhostToggle which) const {
	return _state.value() | rpl::map([which](const GhostModeState &s) {
		return s.toggle(which);
	}) | rpl::distinct_until_changed();
}

bool GhostModePolicy::isLocked(GhostToggle which) const {
	return _state.current().isLocked(which);
}

rpl::producer<bool> GhostModePolicy::lockedValue(GhostToggle which) const {
	return _state.value() | rpl::map([which](const GhostModeState &s) {
		return s.isLocked(which);
	}) | rpl::distinct_until_changed();
}

bool GhostModePolicy::setMasterEnabled(bool enabled) {
	auto next = _state.current();
	for (const auto which : AllToggles()) {
		if (!next.isLocked(which)) {
			next.setToggle(which, enabled);
		}
	}
	if (next == _state.current()) {
		return false;
	}
	return writeStateToScope(_scope.current(), next);
}

bool GhostModePolicy::setToggle(GhostToggle which, bool enabled) {
	auto next = _state.current();
	if (next.toggle(which) == enabled) {
		return false;
	}
	next.setToggle(which, enabled);
	return writeStateToScope(_scope.current(), next);
}

bool GhostModePolicy::setLocked(GhostToggle which, bool locked) {
	auto next = _state.current();
	if (next.isLocked(which) == locked) {
		return false;
	}
	next.setLocked(which, locked);
	return writeStateToScope(_scope.current(), next);
}

bool GhostModePolicy::setState(const GhostModeState &next) {
	if (next == _state.current()) {
		return false;
	}
	return writeStateToScope(_scope.current(), next);
}

ChatPrivacyOverrides GhostModePolicy::chatPrivacyOverrides(
		uint64 peerId) const {
	if (peerId == 0) {
		return {};
	}
	const auto it = _chatRules.find(peerId);
	if (it != _chatRules.end()) {
		return it->second;
	}
	if (_database && _database->isOpen()) {
		const auto found = _database->findChatPrivacyRule(peerId);
		if (found) {
			if (const auto parsed = DeserializeChatPrivacyOverrides(
					found.value.payload)) {
				return *parsed;
			}
		}
	}
	return {};
}

DbStatus GhostModePolicy::setChatPrivacyOverrides(
		uint64 peerId,
		const ChatPrivacyOverrides &overrides,
		int64 updatedAt) {
	if (peerId == 0) {
		return { DbError::InvalidArgument, u"Peer ID must be non-zero"_q };
	}
	if (overrides.isDefault()) {
		return clearChatPrivacyOverrides(peerId);
	}
	if (_database && _database->isOpen()) {
		const auto status = _database->upsertChatPrivacyRule({
			.peerId = peerId,
			.updatedAt = updatedAt,
			.payload = SerializeChatPrivacyOverrides(overrides),
		});
		if (!status) {
			return status;
		}
	}
	_chatRules[peerId] = overrides;
	return {};
}

DbStatus GhostModePolicy::clearChatPrivacyOverrides(uint64 peerId) {
	if (peerId == 0) {
		return { DbError::InvalidArgument, u"Peer ID must be non-zero"_q };
	}
	if (_database && _database->isOpen()) {
		const auto status = _database->deleteChatPrivacyRule(peerId);
		if (!status) {
			return status;
		}
	}
	_chatRules.erase(peerId);
	return {};
}

void GhostModePolicy::allowReadOnce(uint64 peerId) {
	if (peerId != 0) {
		_readOncePeers.insert(peerId);
	}
}

bool GhostModePolicy::hasReadOnce(uint64 peerId) const {
	return (peerId != 0) && _readOncePeers.contains(peerId);
}

bool GhostModePolicy::consumeReadOnce(uint64 peerId) {
	return (peerId != 0) && (_readOncePeers.erase(peerId) > 0);
}

void GhostModePolicy::clearReadOnce(uint64 peerId) {
	if (peerId != 0) {
		_readOncePeers.erase(peerId);
	}
}

bool GhostModePolicy::applyChatRule(
		ChatPrivacyRule rule,
		bool defaultSuppress) const {
	switch (rule) {
	case ChatPrivacyRule::Default: return defaultSuppress;
	case ChatPrivacyRule::AlwaysHide: return true;
	case ChatPrivacyRule::AlwaysSend: return false;
	}
	return defaultSuppress;
}

bool GhostModePolicy::shouldSuppress(
		GhostVector vector,
		uint64 peerId) const {
	const auto &current = _state.current();
	const auto overrides = (peerId != 0)
		? chatPrivacyOverrides(peerId)
		: ChatPrivacyOverrides();
	switch (vector) {
	case GhostVector::ReadHistory:
	case GhostVector::ReadDiscussion:
	case GhostVector::ReadSavedSublist:
	case GhostVector::ReadMessageContents:
	case GhostVector::ChannelViewsIncrement:
	case GhostVector::ReadDwellMetrics:
		return applyChatRule(overrides.read, current.suppressReadMessages);
	case GhostVector::StoryReadWatermark:
	case GhostVector::StoryViewIncrement:
		return current.suppressReadStories;
	case GhostVector::TypingIndicator:
	case GhostVector::ActivityIndicator:
	case GhostVector::InteractiveEmojiTap:
	case GhostVector::StreamedDraftTyping:
		return applyChatRule(overrides.typing, current.suppressTyping);
	case GhostVector::OnlinePresenceHeartbeat:
		return current.suppressOnlineStatus;
	}
	return false;
}

bool GhostModePolicy::shouldSuppressReadWithPassthrough(
		GhostVector vector,
		uint64 peerId,
		bool consumePassthrough) {
	if (!shouldSuppress(vector, peerId)) {
		if (consumePassthrough) {
			clearReadOnce(peerId);
		}
		return false;
	}
	if (consumePassthrough && consumeReadOnce(peerId)) {
		return false;
	}
	return true;
}

bool GhostModePolicy::shouldSuppressReadHistory(
		uint64 peerId,
		bool consumePassthrough) {
	return shouldSuppressReadWithPassthrough(
		GhostVector::ReadHistory,
		peerId,
		consumePassthrough);
}

bool GhostModePolicy::shouldSuppressReadDiscussion(
		uint64 peerId,
		bool consumePassthrough) {
	return shouldSuppressReadWithPassthrough(
		GhostVector::ReadDiscussion,
		peerId,
		consumePassthrough);
}

bool GhostModePolicy::shouldSuppressReadSavedSublist(
		uint64 peerId,
		bool consumePassthrough) {
	return shouldSuppressReadWithPassthrough(
		GhostVector::ReadSavedSublist,
		peerId,
		consumePassthrough);
}

bool GhostModePolicy::shouldSuppressMessageContentsRead(
		uint64 peerId,
		const ContentsReadContext &context) const {
	if (!shouldSuppress(GhostVector::ReadMessageContents, peerId)) {
		return false;
	}
	if (context.hasUnreadMedia) {
		return true;
	}
	return !(context.hasUnreadMention
		|| context.hasUnreadReaction
		|| context.hasUnreadPollVote);
}

bool GhostModePolicy::shouldIncrementChannelViews(uint64 peerId) const {
	return !shouldSuppress(GhostVector::ChannelViewsIncrement, peerId);
}

bool GhostModePolicy::shouldSuppressReadMetrics(uint64 peerId) const {
	return shouldSuppress(GhostVector::ReadDwellMetrics, peerId);
}

bool GhostModePolicy::shouldSuppressStoryRead() const {
	return shouldSuppress(GhostVector::StoryReadWatermark);
}

bool GhostModePolicy::shouldSuppressStoryViewIncrement() const {
	return shouldSuppress(GhostVector::StoryViewIncrement);
}

bool GhostModePolicy::shouldSuppressTyping(uint64 peerId) const {
	return shouldSuppress(GhostVector::TypingIndicator, peerId);
}

bool GhostModePolicy::shouldSuppressActivity(uint64 peerId) const {
	return shouldSuppress(GhostVector::ActivityIndicator, peerId);
}

bool GhostModePolicy::shouldSuppressInteractiveEmoji(uint64 peerId) const {
	return shouldSuppress(GhostVector::InteractiveEmojiTap, peerId);
}

bool GhostModePolicy::shouldSuppressStreamedDraft(uint64 peerId) const {
	return shouldSuppress(GhostVector::StreamedDraftTyping, peerId);
}

bool GhostModePolicy::effectiveOnlineStatus(bool requestedOnline) const {
	return requestedOnline
		&& !shouldSuppress(GhostVector::OnlinePresenceHeartbeat);
}

bool GhostModePolicy::shouldForceOffline() const {
	return _state.current().forceOffline;
}

bool GhostModePolicy::shouldPollOfflineUpdates() const {
	const auto &current = _state.current();
	return current.suppressOnlineStatus || current.forceOffline;
}

DbStatus GhostModePolicy::recordReadWatermark(
		uint64 peerId,
		int64 topicId,
		int64 readTillMsgId,
		int64 updatedAt) {
	if (peerId == 0 || readTillMsgId <= 0) {
		return {
			DbError::InvalidArgument,
			u"Peer ID and readTillMsgId must be positive"_q,
		};
	}
	const auto key = WatermarkKey{ peerId, topicId };
	if (const auto existing = readWatermark(peerId, topicId)) {
		if (*existing >= readTillMsgId) {
			return {};
		}
	}
	if (_database && _database->isOpen()) {
		const auto status = _database->upsertGhostReadWatermark({
			.peerId = peerId,
			.topicId = topicId,
			.updatedAt = updatedAt,
			.payload = SerializeWatermarkPayload(readTillMsgId),
		});
		if (!status) {
			return status;
		}
	}
	_watermarks[key] = readTillMsgId;
	return {};
}

std::optional<int64> GhostModePolicy::readWatermark(
		uint64 peerId,
		int64 topicId) const {
	if (peerId == 0) {
		return std::nullopt;
	}
	const auto key = WatermarkKey{ peerId, topicId };
	const auto it = _watermarks.find(key);
	if (it != _watermarks.end()) {
		return it->second;
	}
	if (_database && _database->isOpen()) {
		const auto found = _database->findGhostReadWatermark(peerId, topicId);
		if (found) {
			return DeserializeWatermarkPayload(found.value.payload);
		}
	}
	return std::nullopt;
}

int64 GhostModePolicy::effectiveReadTill(
		uint64 peerId,
		int64 topicId,
		int64 serverReadTillMsgId) const {
	const auto local = readWatermark(peerId, topicId).value_or(0);
	return std::max(serverReadTillMsgId, local);
}

int64 GhostModePolicy::reconcileReadWatermark(
		uint64 peerId,
		int64 topicId,
		int64 serverReadTillMsgId) {
	const auto local = readWatermark(peerId, topicId);
	if (!local) {
		return serverReadTillMsgId;
	}
	if (serverReadTillMsgId >= *local) {
		clearReadWatermark(peerId, topicId);
		return serverReadTillMsgId;
	}
	return *local;
}

DbStatus GhostModePolicy::clearReadWatermark(uint64 peerId, int64 topicId) {
	if (peerId == 0) {
		return { DbError::InvalidArgument, u"Peer ID must be non-zero"_q };
	}
	if (_database && _database->isOpen()) {
		const auto status = _database->deleteGhostReadWatermark(
			peerId,
			topicId);
		if (!status) {
			return status;
		}
	}
	_watermarks.erase({ peerId, topicId });
	return {};
}

DbStatus GhostModePolicy::clearReadWatermarksForPeer(uint64 peerId) {
	if (peerId == 0) {
		return { DbError::InvalidArgument, u"Peer ID must be non-zero"_q };
	}
	if (_database && _database->isOpen()) {
		const auto status = _database->deleteGhostReadWatermarksForPeer(peerId);
		if (!status) {
			return status;
		}
	}
	for (auto it = _watermarks.begin(); it != _watermarks.end();) {
		if (it->first.first == peerId) {
			it = _watermarks.erase(it);
		} else {
			++it;
		}
	}
	return {};
}

DbStatus GhostModePolicy::wipeReadWatermarks() {
	if (_database && _database->isOpen()) {
		while (true) {
			const auto page = _database->listGhostReadWatermarks(
				kDatabasePageLimit,
				0);
			if (!page) {
				return page.status;
			}
			if (page.value.empty()) {
				break;
			}
			for (const auto &record : page.value) {
				const auto status = _database->deleteGhostReadWatermark(
					record.peerId,
					record.topicId);
				if (!status) {
					return status;
				}
			}
		}
	}
	_watermarks.clear();
	return {};
}

} // namespace WiredGram
