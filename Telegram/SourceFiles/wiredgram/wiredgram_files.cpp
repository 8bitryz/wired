/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_files.h"

#include "base/basic_types.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>

namespace WiredGram {

bool WriteFileAtomic(
		const QString &path,
		QByteArrayView bytes,
		QString *error) {
	if (error) {
		error->clear();
	}
	if (path.isEmpty()) {
		if (error) {
			*error = u"Empty file path"_q;
		}
		return false;
	}
	const auto parentDir = QFileInfo(path).dir();
	if (!parentDir.exists() && !parentDir.mkpath(u"."_q)) {
		if (error) {
			*error = u"Failed to create directory: "_q + parentDir.path();
		}
		return false;
	}
	auto file = QSaveFile(path);
	if (!file.open(QIODevice::WriteOnly)) {
		if (error) {
			*error = file.errorString();
		}
		return false;
	}
	if (!bytes.isEmpty()
		&& file.write(bytes.data(), bytes.size()) != bytes.size()) {
		const auto message = file.errorString();
		file.cancelWriting();
		if (error) {
			*error = message;
		}
		return false;
	}
	if (!file.commit()) {
		if (error) {
			*error = file.errorString();
		}
		return false;
	}
	return true;
}

bool ReadFileBytes(
		const QString &path,
		QByteArray &out,
		QString *error) {
	out.clear();
	if (error) {
		error->clear();
	}
	if (path.isEmpty()) {
		if (error) {
			*error = u"Empty file path"_q;
		}
		return false;
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		if (error) {
			*error = file.errorString();
		}
		return false;
	}
	auto loaded = file.readAll();
	if (file.error() != QFileDevice::NoError) {
		if (error) {
			*error = file.errorString();
		}
		return false;
	}
	out = std::move(loaded);
	return true;
}

} // namespace WiredGram
