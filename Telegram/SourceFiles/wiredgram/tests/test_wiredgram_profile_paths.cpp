/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_profile_paths.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::PlatformKind;
using WiredGram::WorkingDirRequest;

[[nodiscard]] QString ExpectEqual(
		const char *label,
		const QString &actual,
		const QString &expected) {
	return (actual == expected)
		? QString()
		: u"%1: expected '%2', got '%3'"_q.arg(
			QString::fromUtf8(label),
			expected,
			actual);
}

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString CheckPlatformDataDirectoryNaming() {
	const auto linuxBase = u"/home/alice/.local/share"_q;
	const auto windowsBase = u"C:/Users/Alice/AppData/Roaming"_q;
	const auto macBase = u"/Users/Alice/Library/Application Support"_q;

	const auto linuxPath = WiredGram::PlatformAppDataPath(
		PlatformKind::Linux,
		linuxBase);
	const auto windowsPath = WiredGram::PlatformAppDataPath(
		PlatformKind::Windows,
		windowsBase);
	const auto macPath = WiredGram::PlatformAppDataPath(
		PlatformKind::MacOS,
		macBase);
	const auto emptyPath = WiredGram::PlatformAppDataPath(
		PlatformKind::Linux,
		QString());

	return FirstFailure({
		ExpectEqual(
			"linux app data path",
			linuxPath,
			u"/home/alice/.local/share/WiredGram/"_q),
		ExpectEqual(
			"windows app data path",
			windowsPath,
			u"C:/Users/Alice/AppData/Roaming/WiredGram/"_q),
		ExpectEqual(
			"macos app data path",
			macPath,
			u"/Users/Alice/Library/Application Support/WiredGram/"_q),
		ExpectEqual(
			"tdata subdir path",
			WiredGram::DataDirPath(linuxPath),
			u"/home/alice/.local/share/WiredGram/tdata/"_q),
		ExpectTrue("empty base returns empty", emptyPath.isEmpty()),
	});
}

[[nodiscard]] QString CheckIgnoresLegacyTelegramDirectories() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto home = tempDir.path();
	const auto xdgData = tempDir.filePath(u".local/share"_q);
	const auto exeDir = tempDir.filePath(u"bin"_q);

	const auto legacyLinuxSettings = home + u"/.TelegramDesktop/tdata/settings0"_q;
	if (!QDir().mkpath(home + u"/.TelegramDesktop/tdata"_q)
		|| !QDir().mkpath(xdgData + u"/TelegramDesktop/tdata"_q)
		|| !QDir().mkpath(xdgData + u"/Telegram Desktop/tdata"_q)
		|| !QDir().mkpath(xdgData + u"/Telegram Win (Unofficial)/tdata"_q)
		|| !QDir().mkpath(exeDir)) {
		return u"failed to create legacy Telegram fixture directories"_q;
	}
	auto settingsFile = QFile(legacyLinuxSettings);
	if (!settingsFile.open(QIODevice::WriteOnly)) {
		return u"failed to create legacy settings0 file"_q;
	}
	settingsFile.write("legacy");
	settingsFile.close();

	const auto resolved = WiredGram::ResolveWorkingDir(WorkingDirRequest{
		.platform = PlatformKind::Linux,
		.exeDir = exeDir,
		.platformDataBaseDir = xdgData,
	});
	const auto expected = QDir::cleanPath(xdgData) + u"/WiredGram/"_q;

	return FirstFailure({
		ExpectEqual("resolves to WiredGram data dir", resolved, expected),
		ExpectTrue(
			"does not use ~/.TelegramDesktop",
			!resolved.contains(u".TelegramDesktop"_q)),
		ExpectTrue(
			"does not use TelegramDesktop",
			!resolved.contains(u"Telegram"_q)),
	});
}

[[nodiscard]] QString CheckPortableFolderPrecedence() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto exeDir = tempDir.filePath(u"app"_q);
	const auto dataBase = tempDir.filePath(u"appdata"_q);
	const auto portableDir = exeDir + u"/WiredGramForcePortable"_q;
	if (!QDir().mkpath(portableDir) || !QDir().mkpath(dataBase)) {
		return u"failed to create portable fixture directories"_q;
	}

	const auto expectedPortable = QDir::cleanPath(portableDir) + '/';
	const auto resolved = WiredGram::ResolveWorkingDir(WorkingDirRequest{
		.platform = PlatformKind::Windows,
		.exeDir = exeDir,
		.platformDataBaseDir = dataBase,
		.preferExeDir = true,
		.exeDirWritable = true,
	});

	const auto nonExistentExe = tempDir.filePath(u"alpha_app"_q);
	const auto alphaResolved = WiredGram::ResolveWorkingDir(WorkingDirRequest{
		.platform = PlatformKind::Linux,
		.exeDir = nonExistentExe,
		.platformDataBaseDir = dataBase,
		.forceAlphaPortable = true,
	});
	const auto expectedAlpha = QDir::cleanPath(nonExistentExe)
		+ u"/WiredGramForcePortable/"_q;

	return FirstFailure({
		ExpectEqual(
			"PortableFolderPath formats WiredGramForcePortable",
			WiredGram::PortableFolderPath(exeDir),
			expectedPortable),
		ExpectEqual(
			"existing WiredGramForcePortable wins over exeDir and appData",
			resolved,
			expectedPortable),
		ExpectEqual(
			"forceAlphaPortable selects WiredGramForcePortable",
			alphaResolved,
			expectedAlpha),
	});
}

[[nodiscard]] QString CheckIgnoresLegacyPortableAndAlphaFolders() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto exeDir = tempDir.filePath(u"app"_q);
	const auto dataBase = tempDir.filePath(u"appdata"_q);
	const auto legacyPortable = exeDir + u"/TelegramForcePortable"_q;
	const auto legacyAlpha = exeDir + u"/TelegramAlpha_data"_q;
	const auto legacyBeta = exeDir + u"/TelegramBeta_data"_q;
	if (!QDir().mkpath(legacyPortable)
		|| !QDir().mkpath(legacyAlpha)
		|| !QDir().mkpath(legacyBeta)
		|| !QDir().mkpath(dataBase)) {
		return u"failed to create legacy portable fixtures"_q;
	}

	const auto resolved = WiredGram::ResolveWorkingDir(WorkingDirRequest{
		.platform = PlatformKind::MacOS,
		.exeDir = exeDir,
		.platformDataBaseDir = dataBase,
	});
	const auto expectedDefault = QDir::cleanPath(dataBase) + u"/WiredGram/"_q;

	return FirstFailure({
		ExpectEqual(
			"legacy portable/alpha folders ignored in favor of WiredGram data",
			resolved,
			expectedDefault),
		ExpectTrue(
			"TelegramForcePortable left untouched",
			QDir(legacyPortable).exists()),
		ExpectTrue(
			"TelegramAlpha_data left untouched",
			QDir(legacyAlpha).exists()),
		ExpectTrue(
			"TelegramBeta_data left untouched",
			QDir(legacyBeta).exists()),
		ExpectTrue(
			"WiredGramForcePortable not auto-created from legacy folders",
			!QDir(exeDir + u"/WiredGramForcePortable"_q).exists()),
	});
}

[[nodiscard]] QString CheckCustomWorkdirOverridesAll() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto exeDir = tempDir.filePath(u"app"_q);
	const auto dataBase = tempDir.filePath(u"appdata"_q);
	const auto customDir = tempDir.filePath(u"custom/profile"_q);
	if (!QDir().mkpath(exeDir + u"/WiredGramForcePortable"_q)
		|| !QDir().mkpath(dataBase)) {
		return u"failed to create workdir override fixtures"_q;
	}

	const auto resolved = WiredGram::ResolveWorkingDir(WorkingDirRequest{
		.platform = PlatformKind::Linux,
		.exeDir = exeDir,
		.platformDataBaseDir = dataBase,
		.customWorkingDir = customDir,
		.preferExeDir = true,
		.exeDirWritable = true,
		.forceAlphaPortable = true,
	});
	const auto expected = QDir::cleanPath(customDir) + '/';

	return ExpectEqual(
		"-workdir wins over portable, alpha, exeDir, and appData",
		resolved,
		expected);
}

[[nodiscard]] QString CheckExeDirWritableFallback() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto exeDir = tempDir.filePath(u"bin"_q);
	const auto dataBase = tempDir.filePath(u"appdata"_q);
	if (!QDir().mkpath(exeDir) || !QDir().mkpath(dataBase)) {
		return u"failed to create exeDir fallback fixtures"_q;
	}

	const auto writableResolved = WiredGram::ResolveWorkingDir(
		WorkingDirRequest{
			.platform = PlatformKind::Windows,
			.exeDir = exeDir,
			.platformDataBaseDir = dataBase,
			.preferExeDir = true,
			.exeDirWritable = true,
		});
	const auto readOnlyResolved = WiredGram::ResolveWorkingDir(
		WorkingDirRequest{
			.platform = PlatformKind::Windows,
			.exeDir = exeDir,
			.platformDataBaseDir = dataBase,
			.preferExeDir = true,
			.exeDirWritable = false,
		});

	return FirstFailure({
		ExpectEqual(
			"writable exeDir chosen when preferred without portable/-workdir",
			writableResolved,
			QDir::cleanPath(exeDir) + '/'),
		ExpectEqual(
			"non-writable exeDir falls back to WiredGram appData",
			readOnlyResolved,
			QDir::cleanPath(dataBase) + u"/WiredGram/"_q),
	});
}

[[nodiscard]] QString CheckLinuxDesktopFileNameAndIdentity() {
	const auto hash = QByteArray("0123456789abcdef");
	const auto disabledId = WiredGram::LinuxDesktopFileName(hash, true);
	const auto enabledId = WiredGram::LinuxDesktopFileName(hash, false);

	return FirstFailure({
		ExpectEqual(
			"updater-disabled Linux desktop ID",
			disabledId,
			u"io.github.batyka2001.wiredgram"_q),
		ExpectEqual(
			"updater-enabled Linux desktop ID includes instance hash",
			enabledId,
			u"io.github.batyka2001.wiredgram._0123456789abcdef"_q),
		ExpectTrue(
			"never uses org.telegram.desktop",
			!disabledId.contains(u"org.telegram.desktop"_q)
				&& !enabledId.contains(u"org.telegram.desktop"_q)),
		ExpectEqual(
			"app display name",
			QString(WiredGram::kAppDisplayName),
			u"WiredGram"_q),
		ExpectEqual(
			"portable folder name",
			QString(WiredGram::kPortableFolderName),
			u"WiredGramForcePortable"_q),
		ExpectEqual(
			"WebKitGTK socket prefix",
			QString(WiredGram::kWebKitSocketPrefix),
			u"WG"_q),
		ExpectEqual(
			"Windows URL scheme short name",
			QString(WiredGram::kWindowsUrlSchemeShortName),
			u"wiredgram"_q),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{
			"profile-paths.platform-data-dir-naming",
			CheckPlatformDataDirectoryNaming,
		},
		{
			"profile-paths.ignores-legacy-telegram-dirs",
			CheckIgnoresLegacyTelegramDirectories,
		},
		{
			"profile-paths.portable-folder-precedence",
			CheckPortableFolderPrecedence,
		},
		{
			"profile-paths.ignores-legacy-portable-and-alpha-folders",
			CheckIgnoresLegacyPortableAndAlphaFolders,
		},
		{
			"profile-paths.custom-workdir-overrides-all",
			CheckCustomWorkdirOverridesAll,
		},
		{
			"profile-paths.exe-dir-writable-fallback",
			CheckExeDirWritableFallback,
		},
		{
			"profile-paths.linux-desktop-id-and-identity",
			CheckLinuxDesktopFileNameAndIdentity,
		},
	};
}

} // namespace

int main() {
	return Test::NamedChecks::Run(Checks());
}
