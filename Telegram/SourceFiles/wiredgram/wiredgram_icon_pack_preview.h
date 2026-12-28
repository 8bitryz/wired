/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "wiredgram/wiredgram_icon_pack_archive.h"
#include "wiredgram/wiredgram_icon_pack_manager.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QStringView>
#include <QtGui/QColor>
#include <QtGui/QImage>

#include <optional>
#include <vector>

namespace WiredGram::IconPacks {

inline constexpr auto kDefaultPreviewGridCount = 12;
inline constexpr auto kDefaultPreviewIconPx = 24;

enum class ChatDocumentAction {
	Native,
	StockDownload,
	OpenInstallDialog,
	Ignore,
};

struct AuthorSegment {
	QString text;
	QString username;

	[[nodiscard]] bool isMention() const {
		return !username.isEmpty();
	}
};

struct PreviewIconSample {
	QString desktopKey;
	QImage whiteAlphaMask;
};

struct PreparedIconPackInstall {
	IconPackErrorCode errorCode = IconPackErrorCode::None;
	QString error;
	bool isUpdate = false;
	QString existingVersion;
	QByteArray validatedArchiveBytes;
	std::optional<IconPackArchive> archive;

	[[nodiscard]] bool ok() const {
		return (errorCode == IconPackErrorCode::None)
			&& archive.has_value()
			&& !validatedArchiveBytes.isEmpty();
	}
};

[[nodiscard]] bool IsIconPackDocumentName(
	QStringView documentFileName,
	QStringView localFilePath = {});

[[nodiscard]] ChatDocumentAction DecideChatDocumentAction(
	QStringView documentFileName,
	QStringView localFilePath,
	bool hasCachedBytes,
	bool canDownload);

[[nodiscard]] std::vector<AuthorSegment> ParseAuthorSegments(
	QStringView author);

[[nodiscard]] std::vector<QString> SelectPreviewDesktopKeys(
	const IconPackArchive &archive,
	int maxCount = kDefaultPreviewGridCount);

[[nodiscard]] QImage RenderPreviewIconMask(
	const QByteArray &assetBytes,
	int targetPx = kDefaultPreviewIconPx,
	int devicePixelRatio = 1);

[[nodiscard]] QImage TintPreviewIconMask(
	const QImage &whiteAlphaMask,
	QColor color);

[[nodiscard]] std::vector<PreviewIconSample> RenderPreviewGridMasks(
	const IconPackArchive &archive,
	int maxCount = kDefaultPreviewGridCount,
	int targetPx = kDefaultPreviewIconPx,
	int devicePixelRatio = 1);

[[nodiscard]] PreparedIconPackInstall PrepareIconPackInstallFromBytes(
	const IconPackManager &manager,
	QByteArray archiveBytes);

[[nodiscard]] PreparedIconPackInstall PrepareIconPackInstallFromFile(
	const IconPackManager &manager,
	const QString &filePath);

} // namespace WiredGram::IconPacks
