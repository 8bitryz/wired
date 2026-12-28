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

#include <rpl/producer.h>

#include <array>
#include <optional>

namespace WiredGram {

inline constexpr auto kRegistrationDateCalibrationCount = size_t(155);
inline constexpr auto kRegistrationDateSettingKey
	= QStringView(u"showRegistrationDate");
inline constexpr auto kRegistrationDateDefaultEnabled = true;

enum class RegistrationDateKind {
	Exact,
	Approximate,
	EarlierThan,
	LaterThan,
};

struct RegistrationDateAnchor {
	uint64 userId = 0;
	int64 unixTime = 0;
};

struct RegistrationMonthYear {
	int year = 0;
	int month = 0;

	[[nodiscard]] bool valid() const {
		return (year > 2012 && year < 2100 && month >= 1 && month <= 12);
	}
	friend inline bool operator==(
		RegistrationMonthYear,
		RegistrationMonthYear) = default;
};

struct RegistrationDateEstimate {
	RegistrationDateKind kind = RegistrationDateKind::Approximate;
	int year = 0;
	int month = 0;

	[[nodiscard]] bool valid() const {
		return (year > 2012 && year < 2100 && month >= 1 && month <= 12);
	}
	friend inline bool operator==(
		RegistrationDateEstimate,
		RegistrationDateEstimate) = default;
};

struct RegistrationPeerScope {
	enum class PeerKind {
		User,
		Chat,
		Megagroup,
		Channel,
	};

	PeerKind peerKind = PeerKind::User;
	uint64 bareUserId = 0;
	bool isBot = false;
	bool isSelf = false;
	bool isDeleted = false;
	bool isServiceUser = false;
	bool isNotificationsUser = false;
	bool isSupport = false;
	bool isRepliesChat = false;
	bool isVerifyCodes = false;
	bool isSavedHiddenAuthor = false;
};

using RegistrationMonthYearFormatter = QString(*)(int month, int year);

[[nodiscard]] auto RegistrationDateCalibrationTable()
-> const std::array<RegistrationDateAnchor, kRegistrationDateCalibrationCount>&;

[[nodiscard]] bool IsKnownTelegramServiceUserId(uint64 bareUserId);
[[nodiscard]] bool IsRegistrationDateEligible(
	const RegistrationPeerScope &scope);

[[nodiscard]] std::optional<RegistrationMonthYear> ParseServerRegistrationMonth(
	QStringView text);

[[nodiscard]] auto EstimateRegistrationDateFromUserId(
	uint64 bareUserId,
	int64 nowUnixTime = 0)
-> std::optional<RegistrationDateEstimate>;

[[nodiscard]] auto ResolveRegistrationDate(
	const RegistrationPeerScope &scope,
	std::optional<RegistrationMonthYear> serverRegistration,
	int64 nowUnixTime = 0)
-> std::optional<RegistrationDateEstimate>;

[[nodiscard]] auto ResolveRegistrationDate(
	const RegistrationPeerScope &scope,
	QStringView serverRegistrationMonth,
	int64 nowUnixTime = 0)
-> std::optional<RegistrationDateEstimate>;

[[nodiscard]] QString FormatEnglishMonthYear(int month, int year);
[[nodiscard]] QString FormatRegistrationDate(
	const RegistrationDateEstimate &estimate,
	RegistrationMonthYearFormatter monthYearFormatter = nullptr);

[[nodiscard]] bool RegistrationDateEstimateEnabled(
	const Settings &settings = Settings::Global());
bool SetRegistrationDateEstimateEnabled(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] rpl::producer<bool> RegistrationDateEstimateEnabledValue(
	const Settings &settings = Settings::Global());

} // namespace WiredGram
