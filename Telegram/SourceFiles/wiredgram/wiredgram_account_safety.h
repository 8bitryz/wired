/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>
#include <QtCore/QStringView>

#include <algorithm>
#include <optional>
#include <vector>

class QDataStream;

namespace WiredGram {

inline constexpr auto kMaxAccounts = 100;
inline constexpr auto kPremiumMaxAccounts = 100;
inline constexpr auto kAccountSwitchShortcutCount = 6;

struct AccountLimitContext {
	int premiumAccounts = 0;
	int testModeAccounts = 0;
	bool localPremium = false;
};

enum class StoredAccountsReadStatus {
	Ok,
	InvalidCount,
	StreamError,
	NoValidSlots,
};

struct StoredAccountsReadResult {
	StoredAccountsReadStatus status = StoredAccountsReadStatus::StreamError;
	int declaredCount = 0;
	std::vector<int> slotIndices;
	std::optional<int> activeSlot;
};

struct ReorderInterval {
	int from = 0;
	int length = 0;

	[[nodiscard]] bool contains(int index) const;

	friend inline bool operator==(
		ReorderInterval,
		ReorderInterval) = default;
};

[[nodiscard]] constexpr int EffectiveMaxAccounts(
		AccountLimitContext context = {}) {
	return (context.premiumAccounts > 0
		|| context.testModeAccounts > 0
		|| context.localPremium)
		? kPremiumMaxAccounts
		: kMaxAccounts;
}

[[nodiscard]] constexpr bool ShouldShowPremiumMoreAccountsUpsell(
		int defaultLimit = kMaxAccounts,
		int premiumLimit = kPremiumMaxAccounts) {
	return (defaultLimit < premiumLimit);
}

[[nodiscard]] constexpr bool IsValidAccountCount(
		int count,
		int maxAccounts = kPremiumMaxAccounts) {
	return (maxAccounts > 0) && (count > 0) && (count <= maxAccounts);
}

[[nodiscard]] constexpr bool IsValidAccountSlotIndex(
		int index,
		int maxAccounts = kPremiumMaxAccounts) {
	return (maxAccounts > 0) && (index >= 0) && (index < maxAccounts);
}

[[nodiscard]] constexpr int AccountShortcutCountForAccounts(
		int accountsCount,
		int shortcutCount = kAccountSwitchShortcutCount) {
	return std::clamp(accountsCount, 0, std::max(0, shortcutCount));
}

[[nodiscard]] constexpr std::optional<int> ResolveAccountShortcutTarget(
		int shortcutIndex,
		int orderedAccountsCount,
		int shortcutCount = kAccountSwitchShortcutCount) {
	if (shortcutCount <= 0
		|| shortcutIndex < 0
		|| shortcutIndex >= shortcutCount
		|| shortcutIndex >= orderedAccountsCount) {
		return std::nullopt;
	}
	return shortcutIndex;
}

[[nodiscard]] constexpr int TrayAccountsMenuItemCount(
		int authenticatedAccountsCount) {
	return (authenticatedAccountsCount > 1)
		? authenticatedAccountsCount
		: 0;
}

[[nodiscard]] std::optional<int> FindNextAvailableAccountSlot(
	const std::vector<int> &usedSlots,
	int maxAccounts = kPremiumMaxAccounts);

void WriteStoredAccountsInfo(
	QDataStream &stream,
	const std::vector<int> &slotIndices,
	int activeSlot);

[[nodiscard]] StoredAccountsReadResult ReadStoredAccountsInfo(
	QDataStream &stream,
	int maxAccounts = kPremiumMaxAccounts);

[[nodiscard]] bool IsAccountStorageDirectoryName(QStringView name);

[[nodiscard]] std::vector<QString> DiscoverAccountWidgetStorageFolders(
	const QString &dataDir);

[[nodiscard]] bool EraseAccountWidgetStorageFolders(const QString &dataDir);

[[nodiscard]] auto ComputeLockedAccountPinnedInterval(
	int accountLimit,
	int rowCount)
-> std::optional<ReorderInterval>;

} // namespace WiredGram
