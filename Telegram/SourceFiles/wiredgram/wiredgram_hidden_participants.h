/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QString>
#include <QtCore/QStringView>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace WiredGram {

inline constexpr auto kHiddenParticipantsSettingKey
	= QStringView(u"hiddenParticipantsEnabled");
inline constexpr auto kHiddenParticipantsDefaultEnabled = true;
inline constexpr auto kHiddenParticipantsMaxPerChannel = 2000;

enum class HiddenParticipantSource : uint8 {
	MessageAuthor,
	HistorySweep,
	ServiceAction,
	ReplyHeader,
	SelfMembership,
	RecentReaction,
};

enum class HiddenParticipantSenderKind : uint8 {
	User,
	ChannelOrGroup,
	Guest,
	Unknown,
};

struct HiddenParticipantChannelScope {
	uint64 channelId = 0;
	bool isMegagroup = false;
	bool canViewMembers = false;
};

struct HiddenParticipantProfile {
	uint64 accessHash = 0;
	QString firstName;
	QString lastName;
	QString username;

	[[nodiscard]] bool empty() const {
		return (accessHash == 0)
			&& firstName.isEmpty()
			&& lastName.isEmpty()
			&& username.isEmpty();
	}
	friend inline bool operator==(
		const HiddenParticipantProfile &,
		const HiddenParticipantProfile &) = default;
};

struct HiddenParticipantObservation {
	HiddenParticipantChannelScope scope;
	uint64 userId = 0;
	HiddenParticipantSenderKind senderKind = HiddenParticipantSenderKind::User;
	HiddenParticipantSource source = HiddenParticipantSource::MessageAuthor;
	int64 seenAt = 0;
	bool isCrossChatForward = false;
	bool isExternalReply = false;
	HiddenParticipantProfile profile;
};

struct HiddenParticipantEntry {
	uint64 channelId = 0;
	uint64 userId = 0;
	int64 lastSeenAt = 0;
	HiddenParticipantSource lastSource = HiddenParticipantSource::MessageAuthor;
	HiddenParticipantProfile profile;

	friend inline bool operator==(
		const HiddenParticipantEntry &,
		const HiddenParticipantEntry &) = default;
};

struct HiddenParticipantChange {
	enum class Kind : uint8 {
		Upserted,
		Removed,
		ChannelPurged,
		ClearedAll,
	};

	Kind kind = Kind::Upserted;
	uint64 channelId = 0;
	uint64 userId = 0;

	friend inline bool operator==(
		const HiddenParticipantChange &,
		const HiddenParticipantChange &) = default;
};

struct HiddenParticipantMergeResult {
	std::vector<uint64> userIds;
	int discoveredCount = 0;

	friend inline bool operator==(
		const HiddenParticipantMergeResult &,
		const HiddenParticipantMergeResult &) = default;
};

class HiddenParticipantsPersistence {
public:
	virtual ~HiddenParticipantsPersistence() = default;

	virtual void onUpsert(const HiddenParticipantEntry &entry) = 0;
	virtual void onRemove(uint64 channelId, uint64 userId) = 0;
	virtual void onPurgeChannel(uint64 channelId) = 0;
	virtual void onClearAll() = 0;

};

[[nodiscard]] bool HiddenParticipantsEnabled(
	const Settings &settings = Settings::Global());
bool SetHiddenParticipantsEnabled(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] rpl::producer<bool> HiddenParticipantsEnabledValue(
	const Settings &settings = Settings::Global());

[[nodiscard]] bool IsHiddenParticipantsChannelEligible(
	const HiddenParticipantChannelScope &scope);
[[nodiscard]] bool IsHiddenParticipantObservationEligible(
	const HiddenParticipantObservation &observation);

[[nodiscard]] HiddenParticipantMergeResult MergeHiddenParticipants(
	const std::vector<uint64> &adminUserIds,
	const std::vector<HiddenParticipantEntry> &discovered,
	bool enabled);

[[nodiscard]] bool MatchesHiddenParticipantQuery(
	const HiddenParticipantProfile &profile,
	const QString &query);

[[nodiscard]] std::vector<HiddenParticipantEntry> SearchHiddenParticipants(
	const std::vector<HiddenParticipantEntry> &discovered,
	const QString &query,
	const std::vector<uint64> &excludeUserIds,
	bool enabled);

class HiddenParticipantsStore final {
public:
	explicit HiddenParticipantsStore(
		Settings &settings = Settings::Global(),
		int maxEntriesPerChannel = kHiddenParticipantsMaxPerChannel);
	HiddenParticipantsStore(const HiddenParticipantsStore &) = delete;
	HiddenParticipantsStore &operator=(
		const HiddenParticipantsStore &) = delete;

	[[nodiscard]] bool enabled() const;
	[[nodiscard]] rpl::producer<bool> enabledValue() const;
	[[nodiscard]] int maxEntriesPerChannel() const;

	void setPersistence(HiddenParticipantsPersistence *persistence);
	[[nodiscard]] HiddenParticipantsPersistence *persistence() const;

	void hydrateChannel(
		uint64 channelId,
		std::vector<HiddenParticipantEntry> entries);
	[[nodiscard]] bool isChannelHydrated(uint64 channelId) const;

	bool observe(const HiddenParticipantObservation &observation);
	bool evictParticipant(
		uint64 channelId,
		uint64 userId,
		int64 evictedAt = 0);
	bool purgeChannel(uint64 channelId);
	void clearAll();

	[[nodiscard]] bool contains(uint64 channelId, uint64 userId) const;
	[[nodiscard]] std::optional<HiddenParticipantEntry> find(
		uint64 channelId,
		uint64 userId) const;
	[[nodiscard]] int count(uint64 channelId) const;
	[[nodiscard]] std::vector<HiddenParticipantEntry> entries(
		uint64 channelId) const;

	[[nodiscard]] HiddenParticipantMergeResult mergeForChannel(
		uint64 channelId,
		const std::vector<uint64> &adminUserIds) const;
	[[nodiscard]] std::vector<HiddenParticipantEntry> searchForChannel(
		uint64 channelId,
		const QString &query,
		const std::vector<uint64> &excludeUserIds = {}) const;

	[[nodiscard]] rpl::producer<HiddenParticipantChange> changes() const;
	[[nodiscard]] rpl::producer<HiddenParticipantChange> channelChanges(
		uint64 channelId) const;

private:
	struct StoredEntry {
		HiddenParticipantEntry entry;
		uint64 touchOrder = 0;
	};
	struct ChannelBucket {
		std::unordered_map<uint64, StoredEntry> byUser;
		uint64 nextTouch = 1;
	};

	void trimChannelLocked(ChannelBucket &bucket);

	Settings &_settings;
	int _maxEntriesPerChannel = kHiddenParticipantsMaxPerChannel;
	HiddenParticipantsPersistence *_persistence = nullptr;
	std::unordered_map<uint64, ChannelBucket> _channels;
	std::unordered_map<uint64, std::unordered_map<uint64, int64>> _evictedAt;
	std::unordered_set<uint64> _hydratedChannels;
	rpl::event_stream<HiddenParticipantChange> _changes;

};

} // namespace WiredGram
