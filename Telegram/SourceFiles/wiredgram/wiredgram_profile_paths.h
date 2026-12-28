/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QLatin1StringView>
#include <QtCore/QString>

namespace WiredGram {

inline constexpr auto kAppDisplayName = QLatin1StringView("WiredGram");
inline constexpr auto kPortableFolderName
	= QLatin1StringView("WiredGramForcePortable");
inline constexpr auto kReverseDnsId
	= QLatin1StringView("io.github.batyka2001.wiredgram");
inline constexpr auto kWebKitSocketPrefix = QLatin1StringView("WG");
inline constexpr auto kWindowsUrlSchemeShortName
	= QLatin1StringView("wiredgram");

enum class PlatformKind {
	Linux,
	Windows,
	MacOS,
};

struct WorkingDirRequest {
	PlatformKind platform = PlatformKind::Linux;
	QString exeDir;
	QString platformDataBaseDir;
	QString customWorkingDir;
	bool preferExeDir = false;
	bool exeDirWritable = false;
	bool forceAlphaPortable = false;
};

[[nodiscard]] QString NormalizeDirPath(const QString &path);

[[nodiscard]] QString PortableFolderPath(const QString &exeDir);

[[nodiscard]] QString PlatformAppDataPath(
	PlatformKind platform,
	const QString &baseDir);

[[nodiscard]] QString DataDirPath(const QString &workingDir);

[[nodiscard]] QString ResolveWorkingDir(const WorkingDirRequest &request);

[[nodiscard]] QString LinuxDesktopFileName(
	const QByteArray &instanceHash,
	bool updaterDisabled);

} // namespace WiredGram
