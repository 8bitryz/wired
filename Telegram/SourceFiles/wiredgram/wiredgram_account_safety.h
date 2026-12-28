/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>
#include <QtCore/QStringView>

#include <optional>
#include <vector>

namespace WiredGram {

struct ReorderInterval {
	int from = 0;
	int length = 0;

	[[nodiscard]] bool contains(int index) const;

	friend inline bool operator==(
		ReorderInterval,
		ReorderInterval) = default;
};

[[nodiscard]] bool IsAccountStorageDirectoryName(QStringView name);

[[nodiscard]] std::vector<QString> DiscoverAccountWidgetStorageFolders(
	const QString &dataDir);

[[nodiscard]] bool EraseAccountWidgetStorageFolders(const QString &dataDir);

[[nodiscard]] auto ComputeLockedAccountPinnedInterval(
	int accountLimit,
	int rowCount)
-> std::optional<ReorderInterval>;

} // namespace WiredGram
