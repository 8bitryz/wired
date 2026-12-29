/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_hidden_participants.h"

#include <QtCore/QJsonObject>

#include <rpl/distinct_until_changed.h>
#include <rpl/filter.h>
#include <rpl/map.h>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace WiredGram {
namespace {

bool MergeProfile(
		HiddenParticipantProfile &target,
		const HiddenParticipantProfile &incoming,
		bool allowOverwriteNames) {
	auto changed = false;
	if (incoming.accessHash != 0 && incoming.accessHash != target.accessHash) {
		target.accessHash = incoming.accessHash;
		changed = true;
	}
	if (!incoming.firstName.isEmpty()
		&& (target.firstName.isEmpty() || allowOverwriteNames)
		&& incoming.firstName != target.firstName) {
		target.firstName = incoming.firstName;
		changed = true;
	}
	if (!incoming.lastName.isEmpty()
		&& (target.lastName.isEmpty() || allowOverwriteNames)
		&& incoming.lastName != target.lastName) {
		target.lastName = incoming.lastName;
		changed = true;
	}
	if (!incoming.username.isEmpty()
		&& (target.username.isEmpty() || allowOverwriteNames)
		&& incoming.username != target.username) {
		target.username = incoming.username;
		changed = true;
	}
	return changed;
}

[[nodiscard]] QString NormalizeSearchText(QStringView text) {
	const auto decomposed = text.toString().normalized(
		QString::NormalizationForm_D);
	auto result = QString();
	result.reserve(decomposed.size());
	for (const auto ch : decomposed) {
		if (ch.category() != QChar::Mark_NonSpacing) {
			result.append(ch);
		}
	}
	return result.toLower();
}

[[nodiscard]] bool IsWordSeparator(QChar ch) {
	return ch.isSpace()
		|| ch.isPunct()
		|| (ch == u'+')
		|| (ch == u'<')
		|| (ch == u'>')
		|| (ch.unicode() == 0);
}

[[nodiscard]] std::vector<QString> SplitSearchWords(
		QStringView normalizedText) {
	auto words = std::vector<QString>();
	auto start = qsizetype(-1);
	for (auto i = qsizetype(0); i != normalizedText.size(); ++i) {
		if (IsWordSeparator(normalizedText[i])) {
			if (start >= 0) {
				words.push_back(
					normalizedText.mid(start, i - start).toString());
				start = -1;
			}
		} else if (start < 0) {
			start = i;
		}
	}
	if (start >= 0) {
		words.push_back(normalizedText.mid(start).toString());
	}
	return words;
}

[[nodiscard]] QString NormalizedUsername(const QString &username) {
	auto trimmed = username.trimmed();
	if (trimmed.startsWith(u'@')) {
		trimmed = trimmed.mid(1);
	}
	return NormalizeSearchText(trimmed);
}

} // namespace

bool HiddenParticipantsEnabled(const Settings &settings) {
	return settings.boolValue(
		Settings::Section::General,
		kHiddenParticipantsSettingKey,
		kHiddenParticipantsDefaultEnabled);
}

bool SetHiddenParticipantsEnabled(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::General,
		kHiddenParticipantsSettingKey.toString(),
		enabled);
}

rpl::producer<bool> HiddenParticipantsEnabledValue(const Settings &settings) {
	return settings.sectionValue(
		Settings::Section::General
	) | rpl::map([](const QJsonObject &section) {
		const auto value = section.value(kHiddenParticipantsSettingKey);
		return value.isBool()
			? value.toBool()
			: kHiddenParticipantsDefaultEnabled;
	}) | rpl::distinct_until_changed();
}

bool IsHiddenParticipantsChannelEligible(
		const HiddenParticipantChannelScope &scope) {
	return (scope.channelId != 0)
		&& scope.isMegagroup
		&& !scope.canViewMembers;
}

bool IsHiddenParticipantObservationEligible(
		const HiddenParticipantObservation &observation) {
	return IsHiddenParticipantsChannelEligible(observation.scope)
		&& (observation.userId != 0)
		&& (observation.senderKind == HiddenParticipantSenderKind::User)
		&& !observation.isCrossChatForward
		&& !observation.isExternalReply;
}

HiddenParticipantMergeResult MergeHiddenParticipants(
		const std::vector<uint64> &adminUserIds,
		const std::vector<HiddenParticipantEntry> &discovered,
		bool enabled) {
	auto result = HiddenParticipantMergeResult();
	auto seen = std::unordered_set<uint64>();
	seen.reserve(adminUserIds.size() + (enabled ? discovered.size() : 0));
	result.userIds.reserve(
		adminUserIds.size() + (enabled ? discovered.size() : 0));

	for (const auto adminId : adminUserIds) {
		if (adminId != 0 && seen.insert(adminId).second) {
			result.userIds.push_back(adminId);
		}
	}
	if (!enabled) {
		return result;
	}
	for (const auto &entry : discovered) {
		if (entry.userId != 0 && seen.insert(entry.userId).second) {
			result.userIds.push_back(entry.userId);
			++result.discoveredCount;
		}
	}
	return result;
}

bool MatchesHiddenParticipantQuery(
		const HiddenParticipantProfile &profile,
		const QString &query) {
	const auto trimmed = query.trimmed();
	if (trimmed.isEmpty()) {
		return false;
	}
	const auto username = NormalizedUsername(profile.username);
	if (trimmed.startsWith(u'@')) {
		const auto normalizedHandle = NormalizeSearchText(trimmed.mid(1));
		if (normalizedHandle.isEmpty() || username.isEmpty()) {
			return false;
		}
		return username.startsWith(normalizedHandle);
	}

	const auto normalizedFull = NormalizeSearchText(trimmed);
	if (normalizedFull.isEmpty()) {
		return false;
	}
	if (!username.isEmpty() && username.startsWith(normalizedFull)) {
		return true;
	}

	const auto queryWords = SplitSearchWords(normalizedFull);
	if (queryWords.empty()) {
		return false;
	}

	auto nameWords = SplitSearchWords(NormalizeSearchText(profile.firstName));
	auto lastNameWords = SplitSearchWords(
		NormalizeSearchText(profile.lastName));
	nameWords.insert(
		nameWords.end(),
		std::make_move_iterator(lastNameWords.begin()),
		std::make_move_iterator(lastNameWords.end()));

	for (const auto &queryWord : queryWords) {
		auto matched = !username.isEmpty() && username.startsWith(queryWord);
		if (!matched) {
			for (const auto &nameWord : nameWords) {
				if (nameWord.startsWith(queryWord)) {
					matched = true;
					break;
				}
			}
		}
		if (!matched) {
			return false;
		}
	}
	return true;
}

std::vector<HiddenParticipantEntry> SearchHiddenParticipants(
		const std::vector<HiddenParticipantEntry> &discovered,
		const QString &query,
		const std::vector<uint64> &excludeUserIds,
		bool enabled) {
	if (!enabled || discovered.empty() || query.trimmed().isEmpty()) {
		return {};
	}
	auto seen = std::unordered_set<uint64>();
	seen.reserve(excludeUserIds.size() + discovered.size());
	for (const auto id : excludeUserIds) {
		if (id != 0) {
			seen.insert(id);
		}
	}
	auto result = std::vector<HiddenParticipantEntry>();
	for (const auto &entry : discovered) {
		if (entry.userId == 0 || seen.contains(entry.userId)) {
			continue;
		}
		if (MatchesHiddenParticipantQuery(entry.profile, query)) {
			seen.insert(entry.userId);
			result.push_back(entry);
		}
	}
	return result;
}

HiddenParticipantsStore::HiddenParticipantsStore(
	Settings &settings,
	int maxEntriesPerChannel)
: _settings(settings)
, _maxEntriesPerChannel(std::max(1, maxEntriesPerChannel)) {
}

bool HiddenParticipantsStore::enabled() const {
	return HiddenParticipantsEnabled(_settings);
}

rpl::producer<bool> HiddenParticipantsStore::enabledValue() const {
	return HiddenParticipantsEnabledValue(_settings);
}

int HiddenParticipantsStore::maxEntriesPerChannel() const {
	return _maxEntriesPerChannel;
}

void HiddenParticipantsStore::setPersistence(
		HiddenParticipantsPersistence *persistence) {
	_persistence = persistence;
}

HiddenParticipantsPersistence *HiddenParticipantsStore::persistence() const {
	return _persistence;
}

void HiddenParticipantsStore::hydrateChannel(
		uint64 channelId,
		std::vector<HiddenParticipantEntry> entries) {
	if (channelId == 0) {
		return;
	}
	auto &bucket = _channels[channelId];
	const auto evictedChannelIt = _evictedAt.find(channelId);
	for (auto &incoming : entries) {
		if (incoming.userId == 0) {
			continue;
		}
		incoming.channelId = channelId;
		if (evictedChannelIt != _evictedAt.end()) {
			const auto evictedIt = evictedChannelIt->second.find(
				incoming.userId);
			if (evictedIt != evictedChannelIt->second.end()
				&& evictedIt->second > 0
				&& incoming.lastSeenAt <= evictedIt->second) {
				continue;
			}
		}
		const auto existingIt = bucket.byUser.find(incoming.userId);
		if (existingIt == bucket.byUser.end()) {
			bucket.byUser.emplace(
				incoming.userId,
				StoredEntry{
					.entry = std::move(incoming),
					.touchOrder = bucket.nextTouch++,
				});
		} else {
			auto &stored = existingIt->second;
			const auto incomingNewer
				= (incoming.lastSeenAt > stored.entry.lastSeenAt);
			if (incomingNewer) {
				stored.entry.lastSeenAt = incoming.lastSeenAt;
				stored.entry.lastSource = incoming.lastSource;
			}
			MergeProfile(
				stored.entry.profile,
				incoming.profile,
				incomingNewer);
		}
	}
	trimChannelLocked(bucket);
	if (bucket.byUser.empty()) {
		_channels.erase(channelId);
	}
	_hydratedChannels.insert(channelId);
}

bool HiddenParticipantsStore::isChannelHydrated(uint64 channelId) const {
	return _hydratedChannels.contains(channelId);
}

bool HiddenParticipantsStore::observe(
		const HiddenParticipantObservation &observation) {
	if (!enabled() || !IsHiddenParticipantObservationEligible(observation)) {
		return false;
	}
	const auto channelId = observation.scope.channelId;
	const auto userId = observation.userId;

	const auto evictedChannelIt = _evictedAt.find(channelId);
	if (evictedChannelIt != _evictedAt.end()) {
		const auto evictedIt = evictedChannelIt->second.find(userId);
		if (evictedIt != evictedChannelIt->second.end()
			&& evictedIt->second > 0) {
			if (observation.seenAt <= evictedIt->second) {
				return false;
			}
			evictedChannelIt->second.erase(evictedIt);
			if (evictedChannelIt->second.empty()) {
				_evictedAt.erase(evictedChannelIt);
			}
		}
	}

	auto &bucket = _channels[channelId];
	const auto existingIt = bucket.byUser.find(userId);
	auto isNew = false;
	auto persistUpdate = false;
	const HiddenParticipantEntry *persistedEntry = nullptr;

	if (existingIt == bucket.byUser.end()) {
		isNew = true;
		persistUpdate = true;
		const auto inserted = bucket.byUser.emplace(
			userId,
			StoredEntry{
				.entry = HiddenParticipantEntry{
					.channelId = channelId,
					.userId = userId,
					.lastSeenAt = observation.seenAt,
					.lastSource = observation.source,
					.profile = observation.profile,
				},
				.touchOrder = bucket.nextTouch++,
			});
		persistedEntry = &inserted.first->second.entry;
	} else {
		auto &stored = existingIt->second;
		const auto isFresherOrEqual
			= (observation.seenAt >= stored.entry.lastSeenAt);
		if (observation.seenAt > stored.entry.lastSeenAt) {
			stored.entry.lastSeenAt = observation.seenAt;
			stored.entry.lastSource = observation.source;
			persistUpdate = true;
		}
		if (isFresherOrEqual) {
			stored.touchOrder = bucket.nextTouch++;
		}
		if (MergeProfile(
				stored.entry.profile,
				observation.profile,
				isFresherOrEqual)) {
			persistUpdate = true;
		}
		persistedEntry = &stored.entry;
	}

	if (persistUpdate && _persistence && persistedEntry) {
		_persistence->onUpsert(*persistedEntry);
	}
	trimChannelLocked(bucket);

	if (isNew && bucket.byUser.contains(userId)) {
		_changes.fire({
			.kind = HiddenParticipantChange::Kind::Upserted,
			.channelId = channelId,
			.userId = userId,
		});
	}
	return true;
}

bool HiddenParticipantsStore::evictParticipant(
		uint64 channelId,
		uint64 userId,
		int64 evictedAt) {
	if (channelId == 0 || userId == 0) {
		return false;
	}
	auto removed = false;
	auto existingLastSeenAt = int64(0);
	const auto channelIt = _channels.find(channelId);
	if (channelIt != _channels.end()) {
		auto &byUser = channelIt->second.byUser;
		const auto userIt = byUser.find(userId);
		if (userIt != byUser.end()) {
			existingLastSeenAt = userIt->second.entry.lastSeenAt;
			if (evictedAt > 0 && existingLastSeenAt > evictedAt) {
				return false;
			}
			byUser.erase(userIt);
			removed = true;
			if (byUser.empty()) {
				_channels.erase(channelIt);
			}
		}
	}
	const auto effectiveEvictedAt = (evictedAt > 0)
		? evictedAt
		: existingLastSeenAt;
	if (effectiveEvictedAt > 0) {
		auto &tombstone = _evictedAt[channelId][userId];
		tombstone = std::max(tombstone, effectiveEvictedAt);
	}
	if (_persistence) {
		_persistence->onRemove(channelId, userId);
	}
	if (removed) {
		_changes.fire({
			.kind = HiddenParticipantChange::Kind::Removed,
			.channelId = channelId,
			.userId = userId,
		});
	}
	return removed;
}

bool HiddenParticipantsStore::purgeChannel(uint64 channelId) {
	if (channelId == 0) {
		return false;
	}
	const auto removed = (_channels.erase(channelId) > 0);
	_evictedAt.erase(channelId);
	_hydratedChannels.erase(channelId);
	if (_persistence) {
		_persistence->onPurgeChannel(channelId);
	}
	if (removed) {
		_changes.fire({
			.kind = HiddenParticipantChange::Kind::ChannelPurged,
			.channelId = channelId,
			.userId = 0,
		});
	}
	return removed;
}

void HiddenParticipantsStore::clearAll() {
	_channels.clear();
	_evictedAt.clear();
	_hydratedChannels.clear();
	if (_persistence) {
		_persistence->onClearAll();
	}
	_changes.fire({
		.kind = HiddenParticipantChange::Kind::ClearedAll,
		.channelId = 0,
		.userId = 0,
	});
}

bool HiddenParticipantsStore::contains(uint64 channelId, uint64 userId) const {
	const auto channelIt = _channels.find(channelId);
	return (channelIt != _channels.end())
		&& channelIt->second.byUser.contains(userId);
}

std::optional<HiddenParticipantEntry> HiddenParticipantsStore::find(
		uint64 channelId,
		uint64 userId) const {
	const auto channelIt = _channels.find(channelId);
	if (channelIt != _channels.end()) {
		const auto &byUser = channelIt->second.byUser;
		const auto userIt = byUser.find(userId);
		if (userIt != byUser.end()) {
			return userIt->second.entry;
		}
	}
	return std::nullopt;
}

int HiddenParticipantsStore::count(uint64 channelId) const {
	const auto channelIt = _channels.find(channelId);
	return (channelIt != _channels.end())
		? static_cast<int>(channelIt->second.byUser.size())
		: 0;
}

std::vector<HiddenParticipantEntry> HiddenParticipantsStore::entries(
		uint64 channelId) const {
	const auto channelIt = _channels.find(channelId);
	if (channelIt == _channels.end() || channelIt->second.byUser.empty()) {
		return {};
	}
	auto ordered = std::vector<const StoredEntry*>();
	ordered.reserve(channelIt->second.byUser.size());
	for (const auto &pair : channelIt->second.byUser) {
		ordered.push_back(&pair.second);
	}
	std::sort(
		ordered.begin(),
		ordered.end(),
		[](const StoredEntry *a, const StoredEntry *b) {
			if (a->entry.lastSeenAt != b->entry.lastSeenAt) {
				return a->entry.lastSeenAt > b->entry.lastSeenAt;
			}
			if (a->touchOrder != b->touchOrder) {
				return a->touchOrder > b->touchOrder;
			}
			return a->entry.userId < b->entry.userId;
		});
	auto result = std::vector<HiddenParticipantEntry>();
	result.reserve(ordered.size());
	for (const auto *stored : ordered) {
		result.push_back(stored->entry);
	}
	return result;
}

HiddenParticipantMergeResult HiddenParticipantsStore::mergeForChannel(
		uint64 channelId,
		const std::vector<uint64> &adminUserIds) const {
	return MergeHiddenParticipants(
		adminUserIds,
		entries(channelId),
		enabled());
}

auto HiddenParticipantsStore::searchForChannel(
		uint64 channelId,
		const QString &query,
		const std::vector<uint64> &excludeUserIds) const
-> std::vector<HiddenParticipantEntry> {
	if (!enabled()) {
		return {};
	}
	return SearchHiddenParticipants(
		entries(channelId),
		query,
		excludeUserIds,
		true);
}

auto HiddenParticipantsStore::changes() const
-> rpl::producer<HiddenParticipantChange> {
	return _changes.events();
}

auto HiddenParticipantsStore::channelChanges(uint64 channelId) const
-> rpl::producer<HiddenParticipantChange> {
	return _changes.events(
	) | rpl::filter([channelId](const HiddenParticipantChange &change) {
		return (change.channelId == channelId)
			|| (change.kind == HiddenParticipantChange::Kind::ClearedAll);
	});
}

void HiddenParticipantsStore::trimChannelLocked(ChannelBucket &bucket) {
	const auto limit = size_t(_maxEntriesPerChannel);
	if (bucket.byUser.size() <= limit) {
		return;
	}
	auto victims = std::vector<std::pair<uint64, const StoredEntry*>>();
	victims.reserve(bucket.byUser.size());
	for (const auto &[userId, stored] : bucket.byUser) {
		victims.emplace_back(userId, &stored);
	}
	const auto excess = bucket.byUser.size() - limit;
	std::nth_element(
		victims.begin(),
		victims.begin() + static_cast<std::ptrdiff_t>(excess),
		victims.end(),
		[](const auto &a, const auto &b) {
			if (a.second->entry.lastSeenAt != b.second->entry.lastSeenAt) {
				return a.second->entry.lastSeenAt < b.second->entry.lastSeenAt;
			}
			if (a.second->touchOrder != b.second->touchOrder) {
				return a.second->touchOrder < b.second->touchOrder;
			}
			return a.first > b.first;
		});
	auto idsToErase = std::vector<uint64>();
	idsToErase.reserve(excess);
	for (auto i = size_t(0); i < excess; ++i) {
		idsToErase.push_back(victims[i].first);
	}
	for (const auto id : idsToErase) {
		bucket.byUser.erase(id);
	}
}

} // namespace WiredGram
