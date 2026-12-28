/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_profile_paths.h"

#include "base/basic_types.h"

#include <QtCore/QDir>

namespace WiredGram {

QString NormalizeDirPath(const QString &path) {
	if (path.isEmpty()) {
		return QString();
	}
	auto cleaned = QDir::cleanPath(QDir::fromNativeSeparators(path));
	if (!cleaned.endsWith(QChar('/'))) {
		cleaned.append(QChar('/'));
	}
	return cleaned;
}

QString PortableFolderPath(const QString &exeDir) {
	const auto normalized = NormalizeDirPath(exeDir);
	return normalized.isEmpty()
		? QString()
		: normalized + kPortableFolderName + QChar('/');
}

QString PlatformAppDataPath(
		PlatformKind platform,
		const QString &baseDir) {
	const auto normalized = NormalizeDirPath(baseDir);
	if (normalized.isEmpty()) {
		return QString();
	}
	switch (platform) {
	case PlatformKind::Linux:
	case PlatformKind::Windows:
	case PlatformKind::MacOS:
		return normalized + kAppDisplayName + QChar('/');
	}
	return QString();
}

QString DataDirPath(const QString &workingDir) {
	const auto normalized = NormalizeDirPath(workingDir);
	return normalized.isEmpty()
		? QString()
		: normalized + u"tdata/"_q;
}

QString ResolveWorkingDir(const WorkingDirRequest &request) {
	if (!request.customWorkingDir.isEmpty()) {
		return NormalizeDirPath(request.customWorkingDir);
	}
	const auto portable = PortableFolderPath(request.exeDir);
	if (!portable.isEmpty()
		&& (request.forceAlphaPortable || QDir(portable).exists())) {
		return portable;
	}
	if (request.preferExeDir && request.exeDirWritable) {
		const auto normalizedExe = NormalizeDirPath(request.exeDir);
		if (!normalizedExe.isEmpty()) {
			return normalizedExe;
		}
	}
	return PlatformAppDataPath(request.platform, request.platformDataBaseDir);
}

QString LinuxDesktopFileName(
		const QByteArray &instanceHash,
		bool updaterDisabled) {
	if (!updaterDisabled && !instanceHash.isEmpty()) {
		return QString(kReverseDnsId)
			+ u"._"_q
			+ QString::fromLatin1(instanceHash);
	}
	return QString(kReverseDnsId);
}

} // namespace WiredGram
