/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_registration_date.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimeZone>

#include <rpl/lifetime.h>

#include <array>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::EstimateRegistrationDateFromUserId;
using WiredGram::FormatRegistrationDate;
using WiredGram::IsRegistrationDateEligible;
using WiredGram::ParseServerRegistrationMonth;
using WiredGram::RegistrationDateCalibrationTable;
using WiredGram::RegistrationDateEstimate;
using WiredGram::RegistrationDateEstimateEnabled;
using WiredGram::RegistrationDateEstimateEnabledValue;
using WiredGram::RegistrationDateKind;
using WiredGram::RegistrationMonthYear;
using WiredGram::RegistrationPeerScope;
using WiredGram::ResolveRegistrationDate;
using WiredGram::SetRegistrationDateEstimateEnabled;
using WiredGram::Settings;

constexpr auto kNowDec2026 = int64(1798416000LL); // 2026-12-28 00:00:00 UTC
constexpr auto kNowMay2026 = int64(1778803200LL); // 2026-05-15 00:00:00 UTC

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString CustomMonthFormatter(int month, int year) {
	return QString::number(year)
		+ u'-'
		+ QString::number(month).rightJustified(2, u'0');
}

[[nodiscard]] QString CheckCalibrationTableMonotonicity() {
	const auto &table = RegistrationDateCalibrationTable();
	if (table.size() != WiredGram::kRegistrationDateCalibrationCount
		|| table.size() != 155) {
		return u"calibration table must have exactly 155 points"_q;
	}
	if (table.front().userId != 25ULL
		|| table.front().unixTime != 1383873634LL) {
		return u"unexpected first calibration anchor"_q;
	}
	if (table.back().userId != 8975598483ULL
		|| table.back().unixTime != 1792108800LL) {
		return u"unexpected last calibration anchor"_q;
	}

	auto prevMonthKey = 0;
	for (auto i = size_t(0); i < table.size(); ++i) {
		if (i > 0) {
			if (table[i].userId <= table[i - 1].userId) {
				return u"non-monotonic userId at index "_q
					+ QString::number(i);
			}
			if (table[i].unixTime <= table[i - 1].unixTime) {
				return u"non-monotonic unixTime at index "_q
					+ QString::number(i);
			}
		}
		const auto expectedDate = QDateTime::fromSecsSinceEpoch(
			table[i].unixTime,
			QTimeZone::utc()).date();
		const auto estimated = EstimateRegistrationDateFromUserId(
			table[i].userId,
			kNowDec2026);
		if (!estimated
			|| estimated->kind != RegistrationDateKind::Approximate
			|| estimated->year != expectedDate.year()
			|| estimated->month != expectedDate.month()) {
			return u"anchor lookup mismatch at index "_q + QString::number(i);
		}
		const auto monthKey = estimated->year * 100 + estimated->month;
		if (monthKey < prevMonthKey) {
			return u"estimated month moved backwards at index "_q
				+ QString::number(i);
		}
		prevMonthKey = monthKey;
	}
	return QString();
}

[[nodiscard]] QString CheckPiecewiseLinearInterpolation() {
	const auto zeroEstimate = EstimateRegistrationDateFromUserId(
		0,
		kNowDec2026);
	const auto exactMidAnchor = EstimateRegistrationDateFromUserId(
		7000000000ULL,
		kNowDec2026);
	const auto jump2021Mid = EstimateRegistrationDateFromUserId(
		3548153514ULL,
		kNowDec2026);
	const auto spring2024Mid = EstimateRegistrationDateFromUserId(
		7040250656ULL,
		kNowDec2026);
	const auto steep2026Mid = EstimateRegistrationDateFromUserId(
		8598338607ULL,
		kNowDec2026);

	const auto samples = std::array<uint64, 10>{
		10ULL,
		25ULL,
		100000000ULL,
		1000000000ULL,
		2078711279ULL,
		3548153514ULL,
		5017595749ULL,
		7000000000ULL,
		8598338607ULL,
		8975598483ULL,
	};
	auto prevKey = 0;
	auto monotonicSamples = true;
	for (const auto id : samples) {
		const auto est = EstimateRegistrationDateFromUserId(id, kNowDec2026);
		if (!est || !est->valid()) {
			monotonicSamples = false;
			break;
		}
		const auto key = est->year * 100 + est->month;
		if (key < prevKey) {
			monotonicSamples = false;
			break;
		}
		prevKey = key;
	}

	return FirstFailure({
		ExpectTrue("zero userId returns nullopt", !zeroEstimate.has_value()),
		ExpectTrue(
			"7B anchor is ~March 2024",
			exactMidAnchor
				&& exactMidAnchor->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*exactMidAnchor)
					== u"~March 2024"_q),
		ExpectTrue(
			"2021 jump midpoint interpolates monotonically to ~October 2021",
			jump2021Mid
				&& jump2021Mid->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*jump2021Mid)
					== u"~October 2021"_q),
		ExpectTrue(
			"Apr-Jun 2024 midpoint interpolates to ~May 2024",
			spring2024Mid
				&& spring2024Mid->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*spring2024Mid) == u"~May 2024"_q),
		ExpectTrue(
			"Nov 2025-Jun 2026 midpoint interpolates to ~March 2026",
			steep2026Mid
				&& steep2026Mid->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*steep2026Mid) == u"~March 2026"_q),
		ExpectTrue(
			"sample IDs across 2013-2026 are non-decreasing",
			monotonicSamples),
	});
}

[[nodiscard]] QString CheckBoundaryFormatting() {
	const auto belowMin1 = EstimateRegistrationDateFromUserId(1ULL, kNowDec2026);
	const auto belowMin24 = EstimateRegistrationDateFromUserId(
		24ULL,
		kNowDec2026);
	const auto atMin = EstimateRegistrationDateFromUserId(25ULL, kNowDec2026);
	const auto atMax = EstimateRegistrationDateFromUserId(
		8975598483ULL,
		kNowDec2026);
	const auto aboveMax1 = EstimateRegistrationDateFromUserId(
		8975598484ULL,
		kNowDec2026);
	const auto aboveMaxHigh = EstimateRegistrationDateFromUserId(
		9900000000ULL,
		kNowDec2026);

	const auto exact = RegistrationDateEstimate{
		.kind = RegistrationDateKind::Exact,
		.year = 2024,
		.month = 3,
	};

	return FirstFailure({
		ExpectTrue(
			"ID 1 is EarlierThan < November 2013",
			belowMin1
				&& belowMin1->kind == RegistrationDateKind::EarlierThan
				&& FormatRegistrationDate(*belowMin1)
					== u"< November 2013"_q),
		ExpectTrue(
			"ID 24 is EarlierThan < November 2013",
			belowMin24
				&& belowMin24->kind == RegistrationDateKind::EarlierThan
				&& FormatRegistrationDate(*belowMin24)
					== u"< November 2013"_q),
		ExpectTrue(
			"ID 25 is Approximate ~November 2013",
			atMin
				&& atMin->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*atMin) == u"~November 2013"_q),
		ExpectTrue(
			"ID 8975598483 is Approximate ~October 2026",
			atMax
				&& atMax->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*atMax) == u"~October 2026"_q),
		ExpectTrue(
			"ID 8975598484 is LaterThan > October 2026",
			aboveMax1
				&& aboveMax1->kind == RegistrationDateKind::LaterThan
				&& FormatRegistrationDate(*aboveMax1) == u"> October 2026"_q),
		ExpectTrue(
			"ID 9.9B is LaterThan > October 2026",
			aboveMaxHigh
				&& aboveMaxHigh->kind == RegistrationDateKind::LaterThan
				&& FormatRegistrationDate(*aboveMaxHigh)
					== u"> October 2026"_q),
		ExpectTrue(
			"Exact has no prefix",
			FormatRegistrationDate(exact) == u"March 2024"_q),
		ExpectTrue(
			"custom formatter Exact",
			FormatRegistrationDate(exact, &CustomMonthFormatter)
				== u"2024-03"_q),
		ExpectTrue(
			"custom formatter Approximate",
			atMax
				&& FormatRegistrationDate(*atMax, &CustomMonthFormatter)
					== u"~2026-10"_q),
		ExpectTrue(
			"custom formatter EarlierThan",
			belowMin1
				&& FormatRegistrationDate(*belowMin1, &CustomMonthFormatter)
					== u"< 2013-11"_q),
		ExpectTrue(
			"custom formatter LaterThan",
			aboveMax1
				&& FormatRegistrationDate(*aboveMax1, &CustomMonthFormatter)
					== u"> 2026-10"_q),
	});
}

[[nodiscard]] QString CheckFutureMonthClamping() {
	const auto clampedInRange = EstimateRegistrationDateFromUserId(
		8890167640ULL,
		kNowMay2026);
	const auto clampedAboveMax = EstimateRegistrationDateFromUserId(
		9500000000ULL,
		kNowMay2026);
	const auto pastUnclamped = EstimateRegistrationDateFromUserId(
		7000000000ULL,
		kNowMay2026);
	const auto unsetClock = EstimateRegistrationDateFromUserId(
		8975598484ULL,
		0);
	const auto brokenClock = EstimateRegistrationDateFromUserId(
		7000000000ULL,
		1000);

	return FirstFailure({
		ExpectTrue(
			"in-range future anchor clamps to current month",
			clampedInRange
				&& clampedInRange->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*clampedInRange) == u"~May 2026"_q),
		ExpectTrue(
			"above-max ID clamps to current month when now < Oct 2026",
			clampedAboveMax
				&& clampedAboveMax->kind == RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*clampedAboveMax) == u"~May 2026"_q),
		ExpectTrue(
			"past ID is not altered by future clamping",
			pastUnclamped
				&& FormatRegistrationDate(*pastUnclamped)
					== u"~March 2024"_q),
		ExpectTrue(
			"unset clock (0) leaves above-max as > October 2026",
			unsetClock
				&& unsetClock->kind == RegistrationDateKind::LaterThan
				&& FormatRegistrationDate(*unsetClock) == u"> October 2026"_q),
		ExpectTrue(
			"broken pre-2013 clock does not corrupt estimate",
			brokenClock
				&& FormatRegistrationDate(*brokenClock) == u"~March 2024"_q),
	});
}

[[nodiscard]] QString CheckServerMonthParsingAndPrecedence() {
	const auto validMarch = ParseServerRegistrationMonth(u"03.2024");
	const auto validMin = ParseServerRegistrationMonth(u"01.2013");
	const auto validMax = ParseServerRegistrationMonth(u"12.2099");

	const auto invalidInputs = std::array<QStringView, 13>{
		u"",
		u"3.2024",
		u"03/2024",
		u"03-2024",
		u"00.2024",
		u"13.2024",
		u"03.2012",
		u"03.2100",
		u"+3.2024",
		u" 3.2024",
		u"03.20240",
		u"ab.cdef",
		u"03.+202",
	};
	auto allInvalidRejected = true;
	for (const auto input : invalidInputs) {
		if (ParseServerRegistrationMonth(input).has_value()) {
			allInvalidRejected = false;
			break;
		}
	}

	const auto regularScope = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 7000000000ULL,
	};
	const auto serverPreferred = ResolveRegistrationDate(
		regularScope,
		u"08.2021",
		kNowDec2026);
	const auto fallbackOnInvalidServer = ResolveRegistrationDate(
		regularScope,
		u"invalid",
		kNowDec2026);
	const auto botScope = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 7000000000ULL,
		.isBot = true,
	};
	const auto botSuppressedEvenWithServer = ResolveRegistrationDate(
		botScope,
		u"08.2021",
		kNowDec2026);

	return FirstFailure({
		ExpectTrue(
			"03.2024 parses to 2024/3",
			validMarch == RegistrationMonthYear{ 2024, 3 }),
		ExpectTrue(
			"01.2013 parses to 2013/1",
			validMin == RegistrationMonthYear{ 2013, 1 }),
		ExpectTrue(
			"12.2099 parses to 2099/12",
			validMax == RegistrationMonthYear{ 2099, 12 }),
		ExpectTrue("all malformed server strings rejected", allInvalidRejected),
		ExpectTrue(
			"server registration_month takes precedence with no ~ prefix",
			serverPreferred
				&& serverPreferred->kind == RegistrationDateKind::Exact
				&& FormatRegistrationDate(*serverPreferred)
					== u"August 2021"_q),
		ExpectTrue(
			"malformed server string falls back to offline estimate",
			fallbackOnInvalidServer
				&& fallbackOnInvalidServer->kind
					== RegistrationDateKind::Approximate
				&& FormatRegistrationDate(*fallbackOnInvalidServer)
					== u"~March 2024"_q),
		ExpectTrue(
			"ineligible peer stays hidden even if server month provided",
			!botSuppressedEvenWithServer.has_value()),
	});
}

[[nodiscard]] QString CheckPeerEligibilityRules() {
	const auto regular = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
	};
	const auto selfUser = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
		.isSelf = true,
	};
	const auto deletedUser = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
		.isDeleted = true,
	};
	const auto zeroId = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 0ULL,
	};
	const auto bot = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
		.isBot = true,
	};
	const auto serviceFlag = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
		.isServiceUser = true,
	};
	const auto notificationsFlag = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
		.isNotificationsUser = true,
	};
	const auto supportFlag = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 123456789ULL,
		.isSupport = true,
	};
	const auto telegram777000 = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 777000ULL,
	};
	const auto telegram42777 = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 42777ULL,
	};
	const auto telegram333000 = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 333000ULL,
	};
	const auto telegram489000 = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 489000ULL,
	};
	const auto repliesProd = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::User,
		.bareUserId = 1271266957ULL,
	};
	const auto group = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::Chat,
		.bareUserId = 123456789ULL,
	};
	const auto megagroup = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::Megagroup,
		.bareUserId = 123456789ULL,
	};
	const auto channel = RegistrationPeerScope{
		.peerKind = RegistrationPeerScope::PeerKind::Channel,
		.bareUserId = 123456789ULL,
	};

	return FirstFailure({
		ExpectTrue("regular user eligible", IsRegistrationDateEligible(regular)),
		ExpectTrue("self user eligible", IsRegistrationDateEligible(selfUser)),
		ExpectTrue(
			"deleted user eligible",
			IsRegistrationDateEligible(deletedUser)),
		ExpectTrue("zero userId excluded", !IsRegistrationDateEligible(zeroId)),
		ExpectTrue("bot excluded", !IsRegistrationDateEligible(bot)),
		ExpectTrue(
			"isServiceUser excluded",
			!IsRegistrationDateEligible(serviceFlag)),
		ExpectTrue(
			"isNotificationsUser excluded",
			!IsRegistrationDateEligible(notificationsFlag)),
		ExpectTrue(
			"isSupport excluded",
			!IsRegistrationDateEligible(supportFlag)),
		ExpectTrue(
			"777000 excluded",
			!IsRegistrationDateEligible(telegram777000)),
		ExpectTrue(
			"42777 excluded",
			!IsRegistrationDateEligible(telegram42777)),
		ExpectTrue(
			"333000 excluded",
			!IsRegistrationDateEligible(telegram333000)),
		ExpectTrue(
			"489000 excluded",
			!IsRegistrationDateEligible(telegram489000)),
		ExpectTrue(
			"1271266957 replies excluded",
			!IsRegistrationDateEligible(repliesProd)),
		ExpectTrue("group excluded", !IsRegistrationDateEligible(group)),
		ExpectTrue("megagroup excluded", !IsRegistrationDateEligible(megagroup)),
		ExpectTrue("channel excluded", !IsRegistrationDateEligible(channel)),
	});
}

[[nodiscard]] QString CheckSettingsToggleRoundTripAndReactivity() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"tdata/wiredgram_settings.json"_q);

	auto observed = std::vector<bool>();
	auto lifetime = rpl::lifetime();
	{
		auto settings = Settings(path);
		const auto loadMissing = settings.load();
		if (!loadMissing.ok()) {
			return u"initial load failed"_q;
		}
		if (!RegistrationDateEstimateEnabled(settings)) {
			return u"expected default enabled to be true"_q;
		}

		RegistrationDateEstimateEnabledValue(
			settings
		) | rpl::on_next([&](bool enabled) {
			observed.push_back(enabled);
		}, lifetime);

		const auto changedToFalse = SetRegistrationDateEstimateEnabled(
			false,
			settings);
		const auto redundantFalse = SetRegistrationDateEstimateEnabled(
			false,
			settings);
		if (!changedToFalse || redundantFalse) {
			return u"unexpected change result when setting false"_q;
		}
		if (RegistrationDateEstimateEnabled(settings)) {
			return u"expected enabled to be false after toggle off"_q;
		}

		auto error = QString();
		if (!settings.flush(&error)) {
			return u"flush failed: "_q + error;
		}
	}
	lifetime.destroy();

	auto reloaded = Settings(path);
	const auto loadSaved = reloaded.load();
	if (!loadSaved.loadedFromDisk()) {
		return u"reload from disk failed: "_q + loadSaved.error;
	}
	const auto persistedFalse = !RegistrationDateEstimateEnabled(reloaded);

	auto reloadObserved = std::vector<bool>();
	auto reloadLifetime = rpl::lifetime();
	RegistrationDateEstimateEnabledValue(
		reloaded
	) | rpl::on_next([&](bool enabled) {
		reloadObserved.push_back(enabled);
	}, reloadLifetime);

	SetRegistrationDateEstimateEnabled(true, reloaded);
	const auto toggledBackTrue = RegistrationDateEstimateEnabled(reloaded);

	// Corrupted non-bool value falls back safely to default true.
	reloaded.setString(
		Settings::Section::General,
		WiredGram::kRegistrationDateSettingKey.toString(),
		u"corrupted"_q);
	const auto corruptedFallbackTrue
		= RegistrationDateEstimateEnabled(reloaded);

	reloaded.setBool(
		Settings::Section::General,
		WiredGram::kRegistrationDateSettingKey.toString(),
		false);
	reloaded.resetToDefaults();
	const auto resetRestoresTrue = RegistrationDateEstimateEnabled(reloaded);
	reloadLifetime.destroy();

	return FirstFailure({
		ExpectTrue(
			"initial subscription emitted [true, false]",
			observed == std::vector<bool>({ true, false })),
		ExpectTrue("false persisted across reload", persistedFalse),
		ExpectTrue("toggled back to true", toggledBackTrue),
		ExpectTrue(
			"corrupted non-bool value falls back to default true",
			corruptedFallbackTrue),
		ExpectTrue("resetToDefaults restores true", resetRestoresTrue),
		ExpectTrue(
			"reload stream observed [false, true, false, true]",
			reloadObserved == std::vector<bool>({ false, true, false, true })),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		{ "calibration_table_monotonicity", &CheckCalibrationTableMonotonicity },
		{
			"piecewise_linear_interpolation",
			&CheckPiecewiseLinearInterpolation,
		},
		{ "boundary_formatting", &CheckBoundaryFormatting },
		{ "future_month_clamping", &CheckFutureMonthClamping },
		{
			"server_month_parsing_and_precedence",
			&CheckServerMonthParsingAndPrecedence,
		},
		{ "peer_eligibility_rules", &CheckPeerEligibilityRules },
		{
			"settings_toggle_round_trip_and_reactivity",
			&CheckSettingsToggleRoundTripAndReactivity,
		},
	});
}
