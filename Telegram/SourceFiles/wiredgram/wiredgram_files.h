/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>

namespace WiredGram {

[[nodiscard]] bool WriteFileAtomic(
	const QString &path,
	QByteArrayView bytes,
	QString *error = nullptr);

[[nodiscard]] bool ReadFileBytes(
	const QString &path,
	QByteArray &out,
	QString *error = nullptr);

} // namespace WiredGram
