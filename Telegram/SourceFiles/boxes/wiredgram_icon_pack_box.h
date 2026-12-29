/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_icon_pack_preview.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>

#include <memory>

namespace Ui {
class Show;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace WiredGram::IconPacks {

void ShowIconPackErrorBox(
	std::shared_ptr<Ui::Show> show,
	IconPackErrorCode errorCode);

void ShowInstallIconPackBox(
	std::shared_ptr<Ui::Show> show,
	Window::SessionController *controller,
	PreparedIconPackInstall prepared,
	Fn<void(const IconPackInstallResult &)> onInstalled = nullptr);

void ShowPreviewIconPackBox(
	std::shared_ptr<Ui::Show> show,
	Window::SessionController *controller,
	const IconPackArchive &archive);

void OpenIconPackFromFile(
	std::shared_ptr<Ui::Show> show,
	Window::SessionController *controller,
	const QString &filePath,
	Fn<void(const IconPackInstallResult &)> onInstalled = nullptr);

void OpenIconPackFromBytes(
	std::shared_ptr<Ui::Show> show,
	Window::SessionController *controller,
	QByteArray archiveBytes,
	Fn<void(const IconPackInstallResult &)> onInstalled = nullptr);

} // namespace WiredGram::IconPacks
