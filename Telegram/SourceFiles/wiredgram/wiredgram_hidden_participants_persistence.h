/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_hidden_participants.h"
#include "wiredgram/wiredgram_local_database.h"

#include <QtCore/QByteArray>

#include <optional>
#include <vector>

namespace WiredGram {

inline constexpr auto kHiddenParticipantInaccessibleAccessHash
	= uint64(0xFFFFFFFFFFFFFFFFULL);

[[nodiscard]] inline bool IsValidHiddenParticipantAccessHash(
		uint64 accessHash) {
	return (accessHash != 0)
		&& (accessHash != kHiddenParticipantInaccessibleAccessHash);
}

[[nodiscard]] QByteArray SerializeHiddenParticipantPayload(
	const HiddenParticipantEntry &entry);

[[nodiscard]] auto DeserializeHiddenParticipantPayload(
		uint64 channelId,
		uint64 userId,
		int64 lastSeenAt,
		const QByteArray &payload)
-> std::optional<HiddenParticipantEntry>;

enum class HiddenParticipantUserLoadState : uint8 {
	NotLoaded,
	MinimalLoaded,
	FullyLoaded,
};

struct HiddenParticipantLiveUser {
	HiddenParticipantUserLoadState state
		= HiddenParticipantUserLoadState::NotLoaded;
	HiddenParticipantProfile profile;
};

enum class HiddenParticipantHydrationDecision : uint8 {
	ReusedLiveUser,
	HydratedMinimalUser,
	SkippedMissingAccessHash,
};

struct HiddenParticipantsHydrationStats {
	int channelsHydrated = 0;
	int reusedLiveUsers = 0;
	int hydratedMinimalUsers = 0;
	int skippedMissingAccessHash = 0;
};

class HiddenParticipantUserHydrator {
public:
	virtual ~HiddenParticipantUserHydrator() = default;

	[[nodiscard]] virtual HiddenParticipantLiveUser inspectUser(
		uint64 userId) const = 0;
	virtual void hydrateMinimalUser(
		uint64 userId,
		const HiddenParticipantProfile &profile) = 0;

};

class SqlHiddenParticipantsPersistence final
	: public HiddenParticipantsPersistence {
public:
	explicit SqlHiddenParticipantsPersistence(
		LocalDatabase *database,
		int maxEntriesPerChannel = kHiddenParticipantsMaxPerChannel);

	void onUpsert(const HiddenParticipantEntry &entry) override;
	void onRemove(uint64 channelId, uint64 userId) override;
	void onPurgeChannel(uint64 channelId) override;
	void onClearAll() override;

	[[nodiscard]] std::vector<uint64> loadChannelIds() const;
	[[nodiscard]] std::vector<HiddenParticipantEntry> loadChannel(
		uint64 channelId) const;
	[[nodiscard]] int64 persistedCount(
		std::optional<uint64> channelId = std::nullopt) const;
	[[nodiscard]] int maxEntriesPerChannel() const;

private:
	LocalDatabase *_database = nullptr;
	int _maxEntriesPerChannel = kHiddenParticipantsMaxPerChannel;

};

[[nodiscard]] auto HydrateHiddenParticipantEntry(
		HiddenParticipantEntry &entry,
		HiddenParticipantUserHydrator &hydrator)
-> HiddenParticipantHydrationDecision;

HiddenParticipantsHydrationStats HydrateHiddenParticipantsChannel(
	uint64 channelId,
	const SqlHiddenParticipantsPersistence &persistence,
	HiddenParticipantsStore &store,
	HiddenParticipantUserHydrator &hydrator);

HiddenParticipantsHydrationStats HydrateAllHiddenParticipants(
	const SqlHiddenParticipantsPersistence &persistence,
	HiddenParticipantsStore &store,
	HiddenParticipantUserHydrator &hydrator);

} // namespace WiredGram
