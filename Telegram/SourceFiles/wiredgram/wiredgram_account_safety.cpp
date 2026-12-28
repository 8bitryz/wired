/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_account_safety.h"

#include "base/basic_types.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>

#include <algorithm>
#include <limits>

namespace WiredGram {
namespace {

constexpr auto kAccountDirectoryNameLength = 16;

[[nodiscard]] bool IsAsciiHexDigit(QChar ch) {
	const auto code = ch.unicode();
	return (code >= u'0' && code <= u'9')
		|| (code >= u'a' && code <= u'f')
		|| (code >= u'A' && code <= u'F');
}

} // namespace

bool ReorderInterval::contains(int index) const {
	if (length <= 0 || index < from) {
		return false;
	}
	if (from > std::numeric_limits<int>::max() - length) {
		return true;
	}
	return (index < from + length);
}

bool IsAccountStorageDirectoryName(QStringView name) {
	if (name.size() != kAccountDirectoryNameLength) {
		return false;
	}
	for (const auto ch : name) {
		if (!IsAsciiHexDigit(ch)) {
			return false;
		}
	}
	return true;
}

std::vector<QString> DiscoverAccountWidgetStorageFolders(
		const QString &dataDir) {
	if (dataDir.isEmpty()) {
		return {};
	}
	const auto rootInfo = QFileInfo(dataDir);
	if (!rootInfo.exists() || !rootInfo.isDir()) {
		return {};
	}
	auto base = dataDir;
	if (!base.endsWith(QChar('/')) && !base.endsWith(QChar('\\'))) {
		base.append(QChar('/'));
	}
	const auto entries = QDir(dataDir).entryInfoList(
		QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks,
		QDir::Name);
	auto result = std::vector<QString>();
	result.reserve(entries.size());
	for (const auto &entry : entries) {
		if (entry.isSymLink() || !entry.isDir()) {
			continue;
		}
		const auto name = entry.fileName();
		if (!IsAccountStorageDirectoryName(name)) {
			continue;
		}
		const auto tgwPath = base + name + u"/tgw"_q;
		const auto tgwInfo = QFileInfo(tgwPath);
		if (tgwInfo.isSymLink() || !tgwInfo.exists() || !tgwInfo.isDir()) {
			continue;
		}
		result.push_back(tgwPath + QChar('/'));
	}
	return result;
}

bool EraseAccountWidgetStorageFolders(const QString &dataDir) {
	auto ok = true;
	for (const auto &folder : DiscoverAccountWidgetStorageFolders(dataDir)) {
		if (!QDir(folder).removeRecursively()) {
			ok = false;
		}
	}
	return ok;
}

auto ComputeLockedAccountPinnedInterval(
		int accountLimit,
		int rowCount)
-> std::optional<ReorderInterval> {
	if (rowCount <= 0) {
		return std::nullopt;
	}
	const auto from = std::max(0, accountLimit);
	if (from >= rowCount) {
		return std::nullopt;
	}
	return ReorderInterval{
		.from = from,
		.length = rowCount - from,
	};
}

} // namespace WiredGram
