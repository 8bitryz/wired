/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#if !defined Q_OS_WIN && !defined Q_OS_MAC

#include "base/algorithm.h"
#include "base/integration.h"
#include "base/weak_ptr.h"

#include <gio/gio.hpp>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QFileSystemWatcher>
#include <QtCore/QObject>
#include <QtCore/QStandardPaths>

#include <rpl/event_stream.h>

#include <memory>
#include <string>

namespace WiredGram::MaterialYou {
namespace {

using namespace gi::repository;

constexpr auto kGnomeBackgroundSchema = "org.gnome.desktop.background";
constexpr auto kGnomePictureUriKey = "picture-uri";
constexpr auto kGnomePictureUriDarkKey = "picture-uri-dark";
constexpr auto kMaxKdeConfigBytes = qint64(2 * 1024 * 1024);

struct FileStamp {
	bool exists = false;
	int64 mtimeMs = 0;
	int64 size = 0;

	friend bool operator==(const FileStamp &, const FileStamp &) = default;
};

[[nodiscard]] FileStamp ReadFileStamp(const QString &path) {
	if (path.isEmpty()) {
		return {};
	}
	const auto info = QFileInfo(path);
	if (!info.exists() || !info.isFile()) {
		return {};
	}
	return {
		.exists = true,
		.mtimeMs = info.lastModified().toMSecsSinceEpoch(),
		.size = int64(info.size()),
	};
}

[[nodiscard]] QString KdePlasmaConfigPath() {
	const auto configRoot = QStandardPaths::writableLocation(
		QStandardPaths::GenericConfigLocation);
	if (configRoot.isEmpty()) {
		return QString();
	}
	return QDir(configRoot).filePath(
		u"plasma-org.kde.plasma.desktop-appletsrc"_q);
}

[[nodiscard]] std::optional<QString> ReadKdePlasmaWallpaper(
		const QString &configPath) {
	if (configPath.isEmpty()) {
		return std::nullopt;
	}
	auto file = QFile(configPath);
	if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
		return std::nullopt;
	}
	const auto bytes = file.read(kMaxKdeConfigBytes);
	if (bytes.isEmpty()) {
		return std::nullopt;
	}
	const auto content = QString::fromUtf8(bytes);
	return ParseKdePlasmaWallpaperConfig(content);
}

[[nodiscard]] bool PreferKdeDesktop() {
	const auto desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower();
	return desktop.contains(u"kde"_q) || desktop.contains(u"plasma"_q);
}

void Enqueue(FnMut<void()> update) {
	if (base::Integration::Exists()) {
		base::Integration::Instance().enterFromEventLoop(std::move(update));
	} else {
		update();
	}
}

class UnixDesktopWallpaperProvider final
	: public DesktopWallpaperProvider
	, public base::has_weak_ptr {
public:
	UnixDesktopWallpaperProvider();
	~UnixDesktopWallpaperProvider() override;

	[[nodiscard]] std::optional<QString> currentWallpaperPath(
		bool darkMode) const override;
	[[nodiscard]] rpl::producer<> changes() const override;

private:
	[[nodiscard]] std::optional<QString> readGnomeWallpaper(
		bool darkMode) const;
	void setupGnomeWatcher();
	void setupKdeWatcher();
	void handleKdeWatchEvent();
	void notifyChanged();

	mutable Gio::Settings _gnomeSettings;
	gulong _gnomeChangedId = 0;
	bool _gnomeHasLightKey = false;
	bool _gnomeHasDarkKey = false;

	QString _kdeConfigPath;
	FileStamp _lastKdeStamp;
	std::unique_ptr<QFileSystemWatcher> _kdeWatcher;
	rpl::event_stream<> _changes;

};

UnixDesktopWallpaperProvider::UnixDesktopWallpaperProvider()
: _kdeConfigPath(KdePlasmaConfigPath())
, _lastKdeStamp(ReadFileStamp(_kdeConfigPath)) {
	setupGnomeWatcher();
	setupKdeWatcher();
}

UnixDesktopWallpaperProvider::~UnixDesktopWallpaperProvider() {
	if (_gnomeSettings && _gnomeChangedId) {
		_gnomeSettings.disconnect(base::take(_gnomeChangedId));
	}
}

std::optional<QString> UnixDesktopWallpaperProvider::currentWallpaperPath(
		bool darkMode) const {
	if (PreferKdeDesktop()) {
		if (auto kde = ReadKdePlasmaWallpaper(_kdeConfigPath)) {
			return kde;
		}
		return readGnomeWallpaper(darkMode);
	}
	if (auto gnome = readGnomeWallpaper(darkMode)) {
		return gnome;
	}
	return ReadKdePlasmaWallpaper(_kdeConfigPath);
}

rpl::producer<> UnixDesktopWallpaperProvider::changes() const {
	return _changes.events();
}

std::optional<QString> UnixDesktopWallpaperProvider::readGnomeWallpaper(
		bool darkMode) const {
	if (!_gnomeSettings) {
		return std::nullopt;
	}
	const auto readKey = [&](const char *key) -> std::optional<QString> {
		const auto value = _gnomeSettings.get_string(key);
		if (value.empty()) {
			return std::nullopt;
		}
		return ParseWallpaperUriOrPath(QString::fromStdString(value));
	};
	if (darkMode) {
		if (_gnomeHasDarkKey) {
			if (auto dark = readKey(kGnomePictureUriDarkKey)) {
				return dark;
			}
		}
		if (_gnomeHasLightKey) {
			return readKey(kGnomePictureUriKey);
		}
		return std::nullopt;
	}
	if (_gnomeHasLightKey) {
		if (auto light = readKey(kGnomePictureUriKey)) {
			return light;
		}
	}
	if (_gnomeHasDarkKey) {
		return readKey(kGnomePictureUriDarkKey);
	}
	return std::nullopt;
}

void UnixDesktopWallpaperProvider::setupGnomeWatcher() {
	auto source = Gio::SettingsSchemaSource::get_default();
	if (!source) {
		return;
	}
	auto schema = source.lookup(kGnomeBackgroundSchema, true);
	if (!schema) {
		return;
	}
	_gnomeHasLightKey = schema.has_key(kGnomePictureUriKey);
	_gnomeHasDarkKey = schema.has_key(kGnomePictureUriDarkKey);
	if (!_gnomeHasLightKey && !_gnomeHasDarkKey) {
		return;
	}
	_gnomeSettings = Gio::Settings::new_(kGnomeBackgroundSchema);
	if (!_gnomeSettings) {
		return;
	}
	const auto weak = base::make_weak(this);
	_gnomeChangedId = _gnomeSettings.signal_changed().connect(
		[weak](Gio::Settings, std::string key) {
			if (key == kGnomePictureUriKey
				|| key == kGnomePictureUriDarkKey) {
				Enqueue([weak] {
					if (weak) {
						weak->notifyChanged();
					}
				});
			}
		});
}

void UnixDesktopWallpaperProvider::setupKdeWatcher() {
	if (!QCoreApplication::instance() || _kdeConfigPath.isEmpty()) {
		return;
	}
	const auto parentDir = QFileInfo(_kdeConfigPath).absolutePath();
	const auto parentExists = QDir(parentDir).exists();
	const auto fileExists = QFileInfo::exists(_kdeConfigPath);
	if (!parentExists && !fileExists) {
		return;
	}
	_kdeWatcher = std::make_unique<QFileSystemWatcher>();
	if (parentExists) {
		_kdeWatcher->addPath(parentDir);
	}
	if (fileExists) {
		_kdeWatcher->addPath(_kdeConfigPath);
	}
	QObject::connect(
		_kdeWatcher.get(),
		&QFileSystemWatcher::fileChanged,
		[this](const QString &) {
			handleKdeWatchEvent();
		});
	QObject::connect(
		_kdeWatcher.get(),
		&QFileSystemWatcher::directoryChanged,
		[this](const QString &) {
			handleKdeWatchEvent();
		});
}

void UnixDesktopWallpaperProvider::handleKdeWatchEvent() {
	if (_kdeWatcher
		&& !_kdeConfigPath.isEmpty()
		&& QFileInfo::exists(_kdeConfigPath)
		&& !_kdeWatcher->files().contains(_kdeConfigPath)) {
		_kdeWatcher->addPath(_kdeConfigPath);
	}
	const auto stamp = ReadFileStamp(_kdeConfigPath);
	if (stamp == _lastKdeStamp) {
		return;
	}
	_lastKdeStamp = stamp;
	notifyChanged();
}

void UnixDesktopWallpaperProvider::notifyChanged() {
	_changes.fire({});
}

} // namespace

auto CreateNativeDesktopWallpaperProvider()
-> std::unique_ptr<DesktopWallpaperProvider> {
	return std::make_unique<UnixDesktopWallpaperProvider>();
}

} // namespace WiredGram::MaterialYou

#endif // !Q_OS_WIN && !Q_OS_MAC
