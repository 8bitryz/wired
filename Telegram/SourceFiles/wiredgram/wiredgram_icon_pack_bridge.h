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
#include <span>
#include <string_view>
#include <vector>

namespace WiredGram::IconPacks {

struct ParsedLottieKey {
	QString name;
	std::optional<int> frame;
};

[[nodiscard]] QString NormalizeDesktopIconKey(QStringView key);
[[nodiscard]] QString NormalizeLottieKey(QStringView key);
[[nodiscard]] std::optional<ParsedLottieKey> ParseLottieMetadataKey(
	QStringView key);

[[nodiscard]] std::span<const std::string_view> AndroidKeysForDesktopKey(
	std::string_view desktopKey);
[[nodiscard]] std::vector<std::string_view> DesktopKeysForAndroidKey(
	std::string_view androidKey);
[[nodiscard]] std::vector<std::string_view> AllBridgedDesktopKeys();

[[nodiscard]] std::span<const std::string_view> AndroidLottieKeysForDesktopKey(
	std::string_view desktopLottieKey);
[[nodiscard]] std::vector<std::string_view> DesktopLottieKeysForAndroidKey(
	std::string_view androidLottieKey);

} // namespace WiredGram::IconPacks
