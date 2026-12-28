/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_registration_date.h"

#include <QtCore/QDateTime>
#include <QtCore/QTimeZone>

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>

#include <algorithm>
#include <cmath>

namespace WiredGram {
namespace {

constexpr auto kCalibrationTable
	= std::array<RegistrationDateAnchor, kRegistrationDateCalibrationCount>{ {
		{ 25ULL, 1383873634LL },
		{ 3941874ULL, 1388448000LL },
		{ 6256671ULL, 1389230743LL },
		{ 11538510ULL, 1391104800LL },
		{ 11538514ULL, 1391212800LL },
		{ 15835240ULL, 1392832800LL },
		{ 23646070ULL, 1393351200LL },
		{ 38015510ULL, 1393632000LL },
		{ 44634660ULL, 1396720800LL },
		{ 44634663ULL, 1398751134LL },
		{ 46145305ULL, 1400112000LL },
		{ 54845230ULL, 1403287200LL },
		{ 54845238ULL, 1409623100LL },
		{ 63263518ULL, 1414368000LL },
		{ 72776425ULL, 1426969600LL },
		{ 103151531ULL, 1433002389LL },
		{ 109393468ULL, 1434293556LL },
		{ 112594714ULL, 1438356836LL },
		{ 124872440ULL, 1439803800LL },
		{ 125828524ULL, 1442621544LL },
		{ 133909600ULL, 1444158000LL },
		{ 139646974ULL, 1444273680LL },
		{ 143445120ULL, 1448910000LL },
		{ 148670295ULL, 1450442743LL },
		{ 171295414ULL, 1455763620LL },
		{ 181783990ULL, 1459048280LL },
		{ 222021230ULL, 1465326000LL },
		{ 225034350ULL, 1466190000LL },
		{ 267103082ULL, 1472677200LL },
		{ 278941742ULL, 1473304260LL },
		{ 281973858ULL, 1475301600LL },
		{ 285253070ULL, 1476783000LL },
		{ 294851030ULL, 1479547800LL },
		{ 297621220ULL, 1481828400LL },
		{ 310042805ULL, 1486624520LL },
		{ 337808429ULL, 1487635200LL },
		{ 339965214ULL, 1488462748LL },
		{ 369669040ULL, 1490814000LL },
		{ 369669043ULL, 1490918400LL },
		{ 399597034ULL, 1496257200LL },
		{ 400169470ULL, 1501441200LL },
		{ 409518943ULL, 1504845000LL },
		{ 484976017ULL, 1516084200LL },
		{ 501535268ULL, 1518638400LL },
		{ 554990133ULL, 1521187200LL },
		{ 573604341ULL, 1523822400LL },
		{ 601341900ULL, 1530727714LL },
		{ 655730151ULL, 1537472400LL },
		{ 660511546ULL, 1542181050LL },
		{ 707751101ULL, 1542304800LL },
		{ 717887953ULL, 1544569200LL },
		{ 774723749ULL, 1546096720LL },
		{ 805158066ULL, 1560225600LL },
		{ 871177218ULL, 1561951200LL },
		{ 920778234ULL, 1566046582LL },
		{ 928636984ULL, 1574600483LL },
		{ 1020178246ULL, 1576957200LL },
		{ 1040151903ULL, 1577817000LL },
		{ 1047436723ULL, 1579132800LL },
		{ 1054883348ULL, 1581355336LL },
		{ 1130489378ULL, 1583002800LL },
		{ 1145856008ULL, 1586342040LL },
		{ 1170070589ULL, 1588284000LL },
		{ 1227964864ULL, 1592650800LL },
		{ 1334421204ULL, 1597360114LL },
		{ 1355237859ULL, 1597536000LL },
		{ 1382531194ULL, 1600188120LL },
		{ 1383895297ULL, 1601492400LL },
		{ 1384783988ULL, 1602806400LL },
		{ 1415571066ULL, 1604817900LL },
		{ 1432107681ULL, 1607419800LL },
		{ 1485680298ULL, 1608757200LL },
		{ 1514538817ULL, 1609441200LL },
		{ 1530835010ULL, 1613424269LL },
		{ 1692464211ULL, 1615402500LL },
		{ 1719536397ULL, 1618527500LL },
		{ 1788462219ULL, 1622458800LL },
		{ 1807942741ULL, 1623394481LL },
		{ 1938921569ULL, 1626933294LL },
		{ 1972424006ULL, 1631669400LL },
		{ 1974255900ULL, 1632133790LL },
		{ 2078711279ULL, 1632453028LL },
		{ 5017595749ULL, 1638309600LL },
		{ 5022636255ULL, 1638921600LL },
		{ 5035057026ULL, 1640352847LL },
		{ 5045293264ULL, 1642032000LL },
		{ 5047148663ULL, 1644214800LL },
		{ 5106451106ULL, 1645050600LL },
		{ 5124771193ULL, 1645488000LL },
		{ 5144324763ULL, 1646006400LL },
		{ 5153900870ULL, 1647474418LL },
		{ 5244529493ULL, 1648070198LL },
		{ 5297354132ULL, 1648760400LL },
		{ 5304951856ULL, 1651840954LL },
		{ 5340744210ULL, 1655108894LL },
		{ 5402540458ULL, 1656615600LL },
		{ 5409444610ULL, 1657520976LL },
		{ 5442755368ULL, 1658534400LL },
		{ 5451256696ULL, 1659359794LL },
		{ 5513192189ULL, 1659626400LL },
		{ 5515826405ULL, 1659785880LL },
		{ 5537251684ULL, 1660014200LL },
		{ 5558980075ULL, 1661410165LL },
		{ 5601951167ULL, 1663487260LL },
		{ 5627539474ULL, 1664251183LL },
		{ 5731896020ULL, 1666171461LL },
		{ 5738347976ULL, 1667458776LL },
		{ 5795660441ULL, 1667692800LL },
		{ 5802242180ULL, 1671821040LL },
		{ 5802659303ULL, 1674050189LL },
		{ 5869015726ULL, 1674259200LL },
		{ 5869978651ULL, 1675348920LL },
		{ 5891297818ULL, 1677003626LL },
		{ 5982648124ULL, 1679972788LL },
		{ 5994561143ULL, 1681955599LL },
		{ 6058560984ULL, 1683960986LL },
		{ 6279839148ULL, 1688257360LL },
		{ 6306077724ULL, 1689872560LL },
		{ 6364973680ULL, 1693449233LL },
		{ 6401027363ULL, 1695238926LL },
		{ 6451891234ULL, 1696378491LL },
		{ 6536173556ULL, 1702430229LL },
		{ 6651640269ULL, 1704425047LL },
		{ 6872061796ULL, 1706360705LL },
		{ 7000000000ULL, 1711889200LL },
		{ 7002435197ULL, 1712119200LL },
		{ 7078066115ULL, 1717503429LL },
		{ 7191651807ULL, 1720927350LL },
		{ 7243375923ULL, 1721260800LL },
		{ 7255466649ULL, 1723727100LL },
		{ 7342300216ULL, 1724385927LL },
		{ 7450316621ULL, 1726743600LL },
		{ 7490725809ULL, 1729065600LL },
		{ 7509628470ULL, 1731225000LL },
		{ 7537361651ULL, 1733837200LL },
		{ 7708562823ULL, 1735944525LL },
		{ 7817256746ULL, 1738419840LL },
		{ 7834356221ULL, 1741233600LL },
		{ 7899152800ULL, 1743520875LL },
		{ 8096580061ULL, 1745598708LL },
		{ 8179125032ULL, 1752019200LL },
		{ 8200159552ULL, 1757362950LL },
		{ 8379482677ULL, 1759605750LL },
		{ 8384648263ULL, 1760136960LL },
		{ 8480708838ULL, 1762300800LL },
		{ 8541347308ULL, 1763028000LL },
		{ 8587904527ULL, 1764543600LL },
		{ 8608772687ULL, 1781568000LL },
		{ 8619075604ULL, 1782533560LL },
		{ 8662290370ULL, 1784985152LL },
		{ 8695922065ULL, 1785314402LL },
		{ 8706747990ULL, 1785406152LL },
		{ 8890167640ULL, 1788264844LL },
		{ 8938841362ULL, 1790276790LL },
		{ 8975598483ULL, 1792108800LL },
	} };

[[nodiscard]] consteval bool IsStrictlyMonotonic() {
	for (auto i = size_t(1); i < kCalibrationTable.size(); ++i) {
		if (kCalibrationTable[i].userId <= kCalibrationTable[i - 1].userId
			|| kCalibrationTable[i].unixTime
				<= kCalibrationTable[i - 1].unixTime) {
			return false;
		}
	}
	return true;
}

static_assert(kCalibrationTable.size() == kRegistrationDateCalibrationCount);
static_assert(IsStrictlyMonotonic());

[[nodiscard]] bool IsAsciiDigit(QChar ch) {
	return (ch >= u'0') && (ch <= u'9');
}

[[nodiscard]] RegistrationMonthYear MonthYearFromUnixTime(int64 unixTime) {
	const auto date = QDateTime::fromSecsSinceEpoch(
		unixTime,
		QTimeZone::utc()).date();
	return {
		.year = date.year(),
		.month = date.month(),
	};
}

} // namespace

auto RegistrationDateCalibrationTable()
-> const std::array<RegistrationDateAnchor, kRegistrationDateCalibrationCount>& {
	return kCalibrationTable;
}

bool IsKnownTelegramServiceUserId(uint64 bareUserId) {
	return (bareUserId == 777000ULL)
		|| (bareUserId == 333000ULL)
		|| (bareUserId == 42777ULL)
		|| (bareUserId == 489000ULL)
		|| (bareUserId == 2666000ULL)
		|| (bareUserId == 1271266957ULL)
		|| (bareUserId == 708513ULL);
}

bool IsRegistrationDateEligible(const RegistrationPeerScope &scope) {
	if (scope.peerKind != RegistrationPeerScope::PeerKind::User
		|| scope.bareUserId == 0) {
		return false;
	}
	if (scope.isBot
		|| scope.isServiceUser
		|| scope.isNotificationsUser
		|| scope.isSupport
		|| scope.isRepliesChat
		|| scope.isVerifyCodes
		|| scope.isSavedHiddenAuthor
		|| IsKnownTelegramServiceUserId(scope.bareUserId)) {
		return false;
	}
	return true;
}

std::optional<RegistrationMonthYear> ParseServerRegistrationMonth(
		QStringView text) {
	if (text.size() != 7 || text[2] != u'.') {
		return std::nullopt;
	}
	for (const auto index : { 0, 1, 3, 4, 5, 6 }) {
		if (!IsAsciiDigit(text[index])) {
			return std::nullopt;
		}
	}
	const auto month = text.mid(0, 2).toInt();
	const auto year = text.mid(3, 4).toInt();
	const auto parsed = RegistrationMonthYear{
		.year = year,
		.month = month,
	};
	return parsed.valid()
		? std::optional<RegistrationMonthYear>(parsed)
		: std::nullopt;
}

auto EstimateRegistrationDateFromUserId(
		uint64 bareUserId,
		int64 nowUnixTime)
-> std::optional<RegistrationDateEstimate> {
	if (bareUserId == 0) {
		return std::nullopt;
	}
	const auto &first = kCalibrationTable.front();
	const auto &last = kCalibrationTable.back();
	const auto canClamp = (nowUnixTime >= first.unixTime);

	if (bareUserId < first.userId) {
		const auto my = MonthYearFromUnixTime(first.unixTime);
		return RegistrationDateEstimate{
			.kind = RegistrationDateKind::EarlierThan,
			.year = my.year,
			.month = my.month,
		};
	}
	if (bareUserId > last.userId) {
		if (canClamp && nowUnixTime < last.unixTime) {
			const auto my = MonthYearFromUnixTime(nowUnixTime);
			return RegistrationDateEstimate{
				.kind = RegistrationDateKind::Approximate,
				.year = my.year,
				.month = my.month,
			};
		}
		const auto my = MonthYearFromUnixTime(last.unixTime);
		return RegistrationDateEstimate{
			.kind = RegistrationDateKind::LaterThan,
			.year = my.year,
			.month = my.month,
		};
	}

	const auto it = std::lower_bound(
		kCalibrationTable.begin(),
		kCalibrationTable.end(),
		bareUserId,
		[](const RegistrationDateAnchor &anchor, uint64 id) {
			return anchor.userId < id;
		});

	auto estimatedTime = int64(0);
	if (it->userId == bareUserId) {
		estimatedTime = it->unixTime;
	} else {
		const auto &lo = *(it - 1);
		const auto &hi = *it;
		const auto ratio = double(bareUserId - lo.userId)
			/ double(hi.userId - lo.userId);
		estimatedTime = lo.unixTime + static_cast<int64>(std::llround(
			ratio * double(hi.unixTime - lo.unixTime)));
	}
	if (canClamp && estimatedTime > nowUnixTime) {
		estimatedTime = nowUnixTime;
	}
	const auto my = MonthYearFromUnixTime(estimatedTime);
	return RegistrationDateEstimate{
		.kind = RegistrationDateKind::Approximate,
		.year = my.year,
		.month = my.month,
	};
}

auto ResolveRegistrationDate(
		const RegistrationPeerScope &scope,
		std::optional<RegistrationMonthYear> serverRegistration,
		int64 nowUnixTime)
-> std::optional<RegistrationDateEstimate> {
	if (!IsRegistrationDateEligible(scope)) {
		return std::nullopt;
	}
	if (serverRegistration && serverRegistration->valid()) {
		return RegistrationDateEstimate{
			.kind = RegistrationDateKind::Exact,
			.year = serverRegistration->year,
			.month = serverRegistration->month,
		};
	}
	return EstimateRegistrationDateFromUserId(scope.bareUserId, nowUnixTime);
}

auto ResolveRegistrationDate(
		const RegistrationPeerScope &scope,
		QStringView serverRegistrationMonth,
		int64 nowUnixTime)
-> std::optional<RegistrationDateEstimate> {
	return ResolveRegistrationDate(
		scope,
		ParseServerRegistrationMonth(serverRegistrationMonth),
		nowUnixTime);
}

QString FormatEnglishMonthYear(int month, int year) {
	static constexpr auto kMonths = std::array<QStringView, 12>{
		u"January",
		u"February",
		u"March",
		u"April",
		u"May",
		u"June",
		u"July",
		u"August",
		u"September",
		u"October",
		u"November",
		u"December",
	};
	if (month < 1 || month > 12 || year <= 0) {
		return QString();
	}
	return kMonths[size_t(month - 1)].toString()
		+ u' '
		+ QString::number(year);
}

QString FormatRegistrationDate(
		const RegistrationDateEstimate &estimate,
		RegistrationMonthYearFormatter monthYearFormatter) {
	if (!estimate.valid()) {
		return QString();
	}
	const auto monthYear = monthYearFormatter
		? monthYearFormatter(estimate.month, estimate.year)
		: FormatEnglishMonthYear(estimate.month, estimate.year);
	if (monthYear.isEmpty()) {
		return QString();
	}
	switch (estimate.kind) {
	case RegistrationDateKind::Exact:
		return monthYear;
	case RegistrationDateKind::Approximate:
		return u"~"_q + monthYear;
	case RegistrationDateKind::EarlierThan:
		return u"< "_q + monthYear;
	case RegistrationDateKind::LaterThan:
		return u"> "_q + monthYear;
	}
	return monthYear;
}

bool RegistrationDateEstimateEnabled(const Settings &settings) {
	return settings.boolValue(
		Settings::Section::General,
		kRegistrationDateSettingKey,
		kRegistrationDateDefaultEnabled);
}

bool SetRegistrationDateEstimateEnabled(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::General,
		kRegistrationDateSettingKey.toString(),
		enabled);
}

rpl::producer<bool> RegistrationDateEstimateEnabledValue(
		const Settings &settings) {
	return settings.sectionValue(
		Settings::Section::General
	) | rpl::map([](const QJsonObject &section) {
		const auto value = section.value(kRegistrationDateSettingKey);
		return value.isBool()
			? value.toBool()
			: kRegistrationDateDefaultEnabled;
	}) | rpl::distinct_until_changed();
}

} // namespace WiredGram
