/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_hidden_participants.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QTemporaryDir>

#include <rpl/lifetime.h>

#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::HiddenParticipantChange;
using WiredGram::HiddenParticipantChannelScope;
using WiredGram::HiddenParticipantEntry;
using WiredGram::HiddenParticipantObservation;
using WiredGram::HiddenParticipantsPersistence;
using WiredGram::HiddenParticipantsStore;
using WiredGram::HiddenParticipantSenderKind;
using WiredGram::HiddenParticipantSource;
using WiredGram::Settings;

constexpr auto kChannel = uint64(1001);
constexpr auto kOtherChannel = uint64(1002);

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] HiddenParticipantChannelScope HiddenScope(
		uint64 channelId = kChannel) {
	return {
		.channelId = channelId,
		.isMegagroup = true,
		.canViewMembers = false,
	};
}

[[nodiscard]] HiddenParticipantObservation Observation(
		uint64 userId,
		HiddenParticipantSource source = HiddenParticipantSource::MessageAuthor,
		int64 seenAt = 100,
		uint64 channelId = kChannel) {
	auto result = HiddenParticipantObservation();
	result.scope = HiddenScope(channelId);
	result.userId = userId;
	result.source = source;
	result.seenAt = seenAt;
	result.profile = {
		.accessHash = userId * 7,
		.firstName = u"User"_q + QString::number(userId),
		.lastName = u"Last"_q,
		.username = u"user"_q + QString::number(userId),
	};
	return result;
}

struct Fixture {
	QTemporaryDir dir;
	Settings settings;

	Fixture()
	: settings(dir.filePath(u"tdata/wiredgram_settings.json"_q)) {
		settings.load();
	}
};

class RecordingPersistence final : public HiddenParticipantsPersistence {
public:
	void onUpsert(const HiddenParticipantEntry &entry) override {
		upserts.push_back(entry);
	}
	void onRemove(uint64 channelId, uint64 userId) override {
		removes.emplace_back(channelId, userId);
	}
	void onPurgeChannel(uint64 channelId) override {
		purges.push_back(channelId);
	}
	void onClearAll() override {
		++clears;
	}

	std::vector<HiddenParticipantEntry> upserts;
	std::vector<std::pair<uint64, uint64>> removes;
	std::vector<uint64> purges;
	int clears = 0;

};

[[nodiscard]] QString CheckFiveZeroRpcSources() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);

	const auto sources = std::vector<std::pair<uint64, HiddenParticipantSource>>{
		{ 11, HiddenParticipantSource::MessageAuthor },
		{ 12, HiddenParticipantSource::HistorySweep },
		{ 13, HiddenParticipantSource::ServiceAction },
		{ 14, HiddenParticipantSource::ReplyHeader },
		{ 15, HiddenParticipantSource::SelfMembership },
		{ 16, HiddenParticipantSource::RecentReaction },
	};
	for (const auto &[userId, source] : sources) {
		if (!store.observe(Observation(userId, source))) {
			return u"source rejected for user "_q + QString::number(userId);
		}
	}
	if (store.count(kChannel) != int(sources.size())) {
		return u"expected one entry per source"_q;
	}
	for (const auto &[userId, source] : sources) {
		const auto found = store.find(kChannel, userId);
		if (!found || found->lastSource != source) {
			return u"source not recorded for user "_q
				+ QString::number(userId);
		}
		if (found->profile.accessHash != userId * 7
			|| found->profile.username
				!= u"user"_q + QString::number(userId)) {
			return u"profile snapshot lost for user "_q
				+ QString::number(userId);
		}
	}
	return QString();
}

[[nodiscard]] QString CheckExclusions() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);

	auto channelSender = Observation(21);
	channelSender.senderKind = HiddenParticipantSenderKind::ChannelOrGroup;
	auto guestSender = Observation(22);
	guestSender.senderKind = HiddenParticipantSenderKind::Guest;
	auto unknownSender = Observation(23);
	unknownSender.senderKind = HiddenParticipantSenderKind::Unknown;
	auto crossChatForward = Observation(24);
	crossChatForward.isCrossChatForward = true;
	auto externalReply = Observation(25, HiddenParticipantSource::ReplyHeader);
	externalReply.isExternalReply = true;
	auto notMegagroup = Observation(26);
	notMegagroup.scope.isMegagroup = false;
	auto visibleMembers = Observation(27);
	visibleMembers.scope.canViewMembers = true;
	auto noChannel = Observation(28);
	noChannel.scope.channelId = 0;
	auto noUser = Observation(0);

	const auto rejected = std::vector<HiddenParticipantObservation>{
		channelSender,
		guestSender,
		unknownSender,
		crossChatForward,
		externalReply,
		notMegagroup,
		visibleMembers,
		noChannel,
		noUser,
	};
	for (const auto &observation : rejected) {
		if (store.observe(observation)) {
			return u"excluded observation accepted for user "_q
				+ QString::number(observation.userId);
		}
	}
	return FirstFailure({
		ExpectTrue("nothing stored", store.count(kChannel) == 0),
		ExpectTrue(
			"regular user still accepted",
			store.observe(Observation(29))),
		ExpectTrue(
			"eligibility helper agrees",
			WiredGram::IsHiddenParticipantObservationEligible(Observation(29))
				&& !WiredGram::IsHiddenParticipantObservationEligible(
					guestSender)),
		ExpectTrue(
			"channel eligibility helper",
			WiredGram::IsHiddenParticipantsChannelEligible(HiddenScope())
				&& !WiredGram::IsHiddenParticipantsChannelEligible(
					visibleMembers.scope)),
	});
}

[[nodiscard]] QString CheckDeduplicationAndMerge() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);
	auto changes = std::vector<HiddenParticipantChange>();
	auto lifetime = rpl::lifetime();
	store.changes() | rpl::on_next([&](const HiddenParticipantChange &change) {
		changes.push_back(change);
	}, lifetime);

	store.observe(Observation(31, HiddenParticipantSource::MessageAuthor, 100));
	store.observe(Observation(31, HiddenParticipantSource::ReplyHeader, 200));
	store.observe(Observation(31, HiddenParticipantSource::RecentReaction, 50));
	store.observe(Observation(32, HiddenParticipantSource::ServiceAction, 150));
	store.observe(Observation(33, HiddenParticipantSource::SelfMembership, 10));

	const auto merged = store.mergeForChannel(kChannel, { 32, 99, 99, 0 });
	const auto expectedIds = std::vector<uint64>{ 32, 99, 31, 33 };
	const auto entry = store.find(kChannel, 31);
	return FirstFailure({
		ExpectTrue("three distinct entries", store.count(kChannel) == 3),
		ExpectTrue(
			"one upsert event per new user",
			changes.size() == 3
				&& changes[0].userId == 31
				&& changes[1].userId == 32
				&& changes[2].userId == 33),
		ExpectTrue(
			"freshest observation wins",
			entry
				&& entry->lastSeenAt == 200
				&& entry->lastSource == HiddenParticipantSource::ReplyHeader),
		ExpectTrue(
			"admins first, deduped, discovered after",
			merged.userIds == expectedIds),
		ExpectTrue("discovered count excludes admins", merged.discoveredCount == 2),
		ExpectTrue(
			"entries ordered by recency",
			store.entries(kChannel).size() == 3
				&& store.entries(kChannel)[0].userId == 31
				&& store.entries(kChannel)[1].userId == 32
				&& store.entries(kChannel)[2].userId == 33),
	});
}

[[nodiscard]] QString CheckLeaveAndKickEviction() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);
	auto persistence = RecordingPersistence();
	store.setPersistence(&persistence);
	auto changes = std::vector<HiddenParticipantChange>();
	auto lifetime = rpl::lifetime();
	store.channelChanges(
		kChannel
	) | rpl::on_next([&](const HiddenParticipantChange &change) {
		changes.push_back(change);
	}, lifetime);

	store.observe(Observation(41, HiddenParticipantSource::MessageAuthor, 100));
	store.observe(Observation(42, HiddenParticipantSource::MessageAuthor, 100));
	changes.clear();

	const auto evicted = store.evictParticipant(kChannel, 41, 150);
	const auto evictedMissing = store.evictParticipant(kChannel, 777, 150);
	const auto staleRejected = !store.observe(
		Observation(41, HiddenParticipantSource::HistorySweep, 120));
	const auto equalRejected = !store.observe(
		Observation(41, HiddenParticipantSource::HistorySweep, 150));
	const auto stillGone = !store.contains(kChannel, 41);
	const auto rejoined = store.observe(
		Observation(41, HiddenParticipantSource::ServiceAction, 300));

	const auto keepsFresher = !store.evictParticipant(kChannel, 42, 50)
		&& store.contains(kChannel, 42);

	return FirstFailure({
		ExpectTrue("evicted existing user", evicted),
		ExpectTrue("evicting unknown user reports false", !evictedMissing),
		ExpectTrue("stale observation after leave ignored", staleRejected),
		ExpectTrue("same-second observation after leave ignored", equalRejected),
		ExpectTrue("user stays evicted", stillGone),
		ExpectTrue(
			"later observation re-adds a rejoined user",
			rejoined && store.contains(kChannel, 41)),
		ExpectTrue(
			"older leave does not remove fresher activity",
			keepsFresher),
		ExpectTrue(
			"removed event fired for the live list",
			changes.size() == 2
				&& changes[0].kind == HiddenParticipantChange::Kind::Removed
				&& changes[0].userId == 41
				&& changes[1].kind == HiddenParticipantChange::Kind::Upserted),
		ExpectTrue(
			"persistence told to remove the user",
			!persistence.removes.empty()
				&& persistence.removes.front()
					== std::pair<uint64, uint64>(kChannel, 41)),
	});
}

[[nodiscard]] QString CheckLeavingGroupPurge() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);
	auto persistence = RecordingPersistence();
	store.setPersistence(&persistence);
	auto changes = std::vector<HiddenParticipantChange>();
	auto lifetime = rpl::lifetime();
	store.changes() | rpl::on_next([&](const HiddenParticipantChange &change) {
		changes.push_back(change);
	}, lifetime);

	store.observe(Observation(51));
	store.observe(Observation(52));
	store.observe(Observation(
		53,
		HiddenParticipantSource::MessageAuthor,
		100,
		kOtherChannel));
	changes.clear();

	const auto purged = store.purgeChannel(kChannel);
	const auto purgedCount = store.count(kChannel);
	const auto purgedAgain = store.purgeChannel(kChannel);
	const auto afterPurge = store.observe(Observation(51));
	const auto purgedEmptied = (purgedCount == 0);

	const auto channelEmptied = (store.count(kChannel) == 1);
	const auto otherKept = (store.count(kOtherChannel) == 1);
	store.clearAll();
	return FirstFailure({
		ExpectTrue("purge reports removal", purged),
		ExpectTrue("second purge is a no-op", !purgedAgain),
		ExpectTrue(
			"purged channel emptied",
			purgedEmptied),
		ExpectTrue(
			"re-observed channel and other channel kept",
			channelEmptied && otherKept),
		ExpectTrue(
			"purge event fired once for the channel",
			!changes.empty()
				&& changes.front().kind
					== HiddenParticipantChange::Kind::ChannelPurged
				&& changes.front().channelId == kChannel),
		ExpectTrue(
			"persistence purged only the left channel",
			!persistence.purges.empty()
				&& persistence.purges.front() == kChannel),
		ExpectTrue("observe works again after purge", afterPurge),
		ExpectTrue(
			"clearAll wipes everything and tells persistence",
			store.count(kChannel) == 0 && persistence.clears == 1),
	});
}

[[nodiscard]] QString CheckLruCapAndHydration() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings, 3);
	for (auto i = uint64(1); i <= 5; ++i) {
		store.observe(Observation(
			60 + i,
			HiddenParticipantSource::MessageAuthor,
			int64(i * 10)));
	}
	const auto kept = store.entries(kChannel);

	auto restored = HiddenParticipantsStore(fixture.settings);
	auto persisted = std::vector<HiddenParticipantEntry>();
	persisted.push_back({
		.channelId = 0,
		.userId = 71,
		.lastSeenAt = 10,
		.lastSource = HiddenParticipantSource::MessageAuthor,
		.profile = { .accessHash = 5, .firstName = u"Old"_q },
	});
	persisted.push_back({ .userId = 0, .lastSeenAt = 10 });
	restored.hydrateChannel(kChannel, std::move(persisted));
	return FirstFailure({
		ExpectTrue("cap enforced", store.count(kChannel) == 3),
		ExpectTrue(
			"least recently seen entries evicted first",
			kept.size() == 3
				&& kept[0].userId == 65
				&& kept[1].userId == 64
				&& kept[2].userId == 63),
		ExpectTrue(
			"default cap is 2000",
			restored.maxEntriesPerChannel() == 2000),
		ExpectTrue(
			"hydration restores valid rows only",
			restored.isChannelHydrated(kChannel)
				&& restored.count(kChannel) == 1
				&& restored.find(kChannel, 71)
				&& restored.find(kChannel, 71)->channelId == kChannel),
	});
}

[[nodiscard]] QString CheckTogglePausesCollection() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);
	auto seenToggle = std::vector<bool>();
	auto lifetime = rpl::lifetime();
	store.enabledValue() | rpl::on_next([&](bool enabled) {
		seenToggle.push_back(enabled);
	}, lifetime);

	const auto defaultEnabled = store.enabled()
		&& WiredGram::HiddenParticipantsEnabled(fixture.settings);
	store.observe(Observation(81));

	const auto changedOff = WiredGram::SetHiddenParticipantsEnabled(
		false,
		fixture.settings);
	const auto pausedObserve = store.observe(Observation(82));
	const auto pausedMerge = store.mergeForChannel(kChannel, { 5 });

	const auto changedOn = WiredGram::SetHiddenParticipantsEnabled(
		true,
		fixture.settings);
	const auto resumedObserve = store.observe(Observation(83));
	const auto resumedMerge = store.mergeForChannel(kChannel, { 5 });

	const auto admins = std::vector<uint64>{ 5 };
	return FirstFailure({
		ExpectTrue("enabled by default", defaultEnabled),
		ExpectTrue("toggle off changed", changedOff),
		ExpectTrue("collection paused while disabled", !pausedObserve),
		ExpectTrue(
			"stock admin-only merge while disabled",
			pausedMerge.userIds == admins && pausedMerge.discoveredCount == 0),
		ExpectTrue("toggle on changed", changedOn),
		ExpectTrue("collection resumes", resumedObserve),
		ExpectTrue(
			"discovered members return after re-enable",
			resumedMerge.userIds == std::vector<uint64>({ 5, 83, 81 })
				&& resumedMerge.discoveredCount == 2),
		ExpectTrue(
			"reactive value streamed on/off/on",
			seenToggle == std::vector<bool>({ true, false, true })),
		ExpectTrue(
			"merge helper ignores discovered when disabled",
			WiredGram::MergeHiddenParticipants(
				admins,
				store.entries(kChannel),
				false).userIds == admins),
	});
}

[[nodiscard]] QString CheckSearchNameWordsAndUsernames() {
	const auto picard = WiredGram::HiddenParticipantProfile{
		.accessHash = 1,
		.firstName = u"Jean-Luc"_q,
		.lastName = u"Picard"_q,
		.username = u"enterprise_cap"_q,
	};
	const auto oconnor = WiredGram::HiddenParticipantProfile{
		.accessHash = 2,
		.firstName = u"Sarah"_q,
		.lastName = u"O'Connor"_q,
		.username = QString(),
	};
	const auto elodie = WiredGram::HiddenParticipantProfile{
		.accessHash = 3,
		.firstName = u"\u00C9lodie"_q,
		.lastName = u"M\u00FCller"_q,
		.username = u"elodie_dev"_q,
	};
	const auto ivan = WiredGram::HiddenParticipantProfile{
		.accessHash = 4,
		.firstName = u"\u0418\u0432\u0430\u043D"_q,
		.lastName = u"\u041F\u0435\u0442\u0440\u043E\u0432"_q,
		.username = u"@ivan_p"_q,
	};

	using WiredGram::MatchesHiddenParticipantQuery;
	return FirstFailure({
		ExpectTrue(
			"first-name word prefix case-insensitive",
			MatchesHiddenParticipantQuery(picard, u"JEAN"_q)),
		ExpectTrue(
			"hyphen-split second word prefix",
			MatchesHiddenParticipantQuery(picard, u"luc"_q)),
		ExpectTrue(
			"last-name word prefix",
			MatchesHiddenParticipantQuery(picard, u"Pic"_q)),
		ExpectTrue(
			"multi-word query matches across name words",
			MatchesHiddenParticipantQuery(picard, u"jean pic"_q)
				&& MatchesHiddenParticipantQuery(picard, u"jean-l"_q)
				&& MatchesHiddenParticipantQuery(picard, u"luc ent"_q)),
		ExpectTrue(
			"multi-word query fails if any word misses",
			!MatchesHiddenParticipantQuery(picard, u"jean xyz"_q)),
		ExpectTrue(
			"apostrophe-split name word matches",
			MatchesHiddenParticipantQuery(oconnor, u"conn"_q)
				&& MatchesHiddenParticipantQuery(oconnor, u"o'c"_q)),
		ExpectTrue(
			"plain username prefix including underscore",
			MatchesHiddenParticipantQuery(picard, u"ent"_q)
				&& MatchesHiddenParticipantQuery(picard, u"ENTERPRISE_C"_q)),
		ExpectTrue(
			"@-prefixed username prefix matches case-insensitively",
			MatchesHiddenParticipantQuery(picard, u"@ENT"_q)
				&& MatchesHiddenParticipantQuery(picard, u"@enterprise_cap"_q)
				&& MatchesHiddenParticipantQuery(ivan, u"@ivan_p"_q)),
		ExpectTrue(
			"@-prefixed query only matches username, not name-only user",
			!MatchesHiddenParticipantQuery(picard, u"@jean"_q)
				&& !MatchesHiddenParticipantQuery(oconnor, u"@sarah"_q)
				&& !MatchesHiddenParticipantQuery(picard, u"@cap"_q)),
		ExpectTrue(
			"non-prefix substrings rejected",
			!MatchesHiddenParticipantQuery(picard, u"card"_q)
				&& !MatchesHiddenParticipantQuery(picard, u"cap"_q)
				&& !MatchesHiddenParticipantQuery(elodie, u"dev"_q)),
		ExpectTrue(
			"diacritic folding and Cyrillic case-insensitive prefix",
			MatchesHiddenParticipantQuery(elodie, u"elod"_q)
				&& MatchesHiddenParticipantQuery(elodie, u"mul"_q)
				&& MatchesHiddenParticipantQuery(elodie, u"\u00C9LO"_q)
				&& MatchesHiddenParticipantQuery(ivan, u"\u0438\u0432"_q)
				&& MatchesHiddenParticipantQuery(ivan, u"\u041F\u0415\u0422"_q)
				&& !MatchesHiddenParticipantQuery(ivan, u"\u0432\u0430\u043D"_q)),
		ExpectTrue(
			"empty, whitespace, @-only, combining-only, and punctuation-only rejected",
			!MatchesHiddenParticipantQuery(picard, QString())
				&& !MatchesHiddenParticipantQuery(picard, u"   "_q)
				&& !MatchesHiddenParticipantQuery(picard, u"@"_q)
				&& !MatchesHiddenParticipantQuery(picard, u"\u0301"_q)
				&& !MatchesHiddenParticipantQuery(picard, u"@\u0301"_q)
				&& !MatchesHiddenParticipantQuery(picard, u"---"_q)),
	});
}

[[nodiscard]] QString CheckSearchDeduplicationOrderingAndToggle() {
	auto fixture = Fixture();
	auto store = HiddenParticipantsStore(fixture.settings);

	auto makeObs = [](
			uint64 userId,
			int64 seenAt,
			QString firstName,
			QString lastName,
			QString username,
			uint64 channelId = kChannel) {
		auto obs = Observation(
			userId,
			HiddenParticipantSource::MessageAuthor,
			seenAt,
			channelId);
		obs.profile.firstName = std::move(firstName);
		obs.profile.lastName = std::move(lastName);
		obs.profile.username = std::move(username);
		return obs;
	};

	store.observe(makeObs(101, 100, u"Alice"_q, u"Admin"_q, u"alice_admin"_q));
	store.observe(makeObs(102, 200, u"Alice"_q, u"Older"_q, u"alice_old"_q));
	store.observe(makeObs(103, 300, u"Bob"_q, u"Alice"_q, u"bob_handle"_q));
	store.observe(makeObs(104, 300, u"Charlie"_q, u"Stone"_q, u"alice_new"_q));
	store.observe(makeObs(
		105,
		400,
		u"Alice"_q,
		u"OtherGroup"_q,
		u"alice_other"_q,
		kOtherChannel));

	const auto plainMatches = store.searchForChannel(
		kChannel,
		u"ali"_q,
		{ 101, 999 });
	auto plainIds = std::vector<uint64>();
	for (const auto &entry : plainMatches) {
		plainIds.push_back(entry.userId);
	}

	const auto atMatches = store.searchForChannel(
		kChannel,
		u"@alice_"_q,
		{ 101 });
	auto atIds = std::vector<uint64>();
	for (const auto &entry : atMatches) {
		atIds.push_back(entry.userId);
	}

	auto dupInput = std::vector<HiddenParticipantEntry>{
		{
			.channelId = kChannel,
			.userId = 0,
			.profile = { .firstName = u"Alice"_q },
		},
		{
			.channelId = kChannel,
			.userId = 201,
			.profile = { .firstName = u"Alice"_q, .username = u"alice1"_q },
		},
		{
			.channelId = kChannel,
			.userId = 201,
			.profile = { .firstName = u"Alice"_q, .username = u"alice1"_q },
		},
		{
			.channelId = kChannel,
			.userId = 202,
			.profile = { .firstName = u"Alice"_q, .username = u"alice2"_q },
		},
	};
	const auto dedupDirect = WiredGram::SearchHiddenParticipants(
		dupInput,
		u"ali"_q,
		{ 202 },
		true);
	const auto disabledDirect = WiredGram::SearchHiddenParticipants(
		dupInput,
		u"ali"_q,
		{},
		false);

	WiredGram::SetHiddenParticipantsEnabled(false, fixture.settings);
	const auto whileDisabled = store.searchForChannel(kChannel, u"ali"_q);
	WiredGram::SetHiddenParticipantsEnabled(true, fixture.settings);
	const auto afterReenable = store.searchForChannel(
		kChannel,
		u"ali"_q,
		{ 101 });

	return FirstFailure({
		ExpectTrue(
			"plain search excludes admin, isolates channel, orders by recency",
			plainIds == std::vector<uint64>({ 104, 103, 102 })),
		ExpectTrue(
			"@-prefixed search excludes admin and non-matching usernames",
			atIds == std::vector<uint64>({ 104, 102 })),
		ExpectTrue(
			"direct search deduplicates duplicate entries and excluded ids",
			dedupDirect.size() == 1 && dedupDirect[0].userId == 201),
		ExpectTrue(
			"direct search returns empty when disabled",
			disabledDirect.empty()),
		ExpectTrue(
			"store search immediately returns empty when toggle disabled",
			whileDisabled.empty()),
		ExpectTrue(
			"store search restores results immediately after toggle re-enabled",
			afterReenable.size() == 3
				&& afterReenable[0].userId == 104
				&& afterReenable[1].userId == 103
				&& afterReenable[2].userId == 102),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		{ "five_zero_rpc_sources", &CheckFiveZeroRpcSources },
		{ "exclusions", &CheckExclusions },
		{ "deduplication_and_merge", &CheckDeduplicationAndMerge },
		{ "leave_and_kick_eviction", &CheckLeaveAndKickEviction },
		{ "leaving_group_purge", &CheckLeavingGroupPurge },
		{ "lru_cap_and_hydration", &CheckLruCapAndHydration },
		{ "toggle_pauses_collection", &CheckTogglePausesCollection },
		{ "search_name_words_and_usernames", &CheckSearchNameWordsAndUsernames },
		{
			"search_dedup_ordering_and_toggle",
			&CheckSearchDeduplicationOrderingAndToggle,
		},
	});
}
