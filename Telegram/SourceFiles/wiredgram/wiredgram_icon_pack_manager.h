/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "wiredgram/wiredgram_icon_pack_archive.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QLatin1String>
#include <QtCore/QLatin1StringView>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>

#include <rpl/event_stream.h>
#include <rpl/producer.h>

#include <memory>
#include <optional>
#include <vector>

namespace WiredGram::IconPacks {

inline constexpr auto kSettingsOrderKey = QLatin1StringView("order");
inline constexpr auto kSettingsEnabledKey = QLatin1StringView("enabled");
inline constexpr auto kStorageFolderName
	= QLatin1StringView("wiredgram_icon_packs");
inline constexpr auto kBundledSolarResourcePath
	= QLatin1StringView(":/gui/icon_packs/solar.icons");

[[nodiscard]] QByteArray LoadBundledSolarIconPackBytes();

struct PackSummary {
	IconPackMetadata metadata;
	bool bundled = false;
	bool enabled = false;
	int desktopIconCount = 0;
	int lottieOverrideCount = 0;
	int skippedAssetCount = 0;
	QString filePath;
};

struct ResolvedLottieOverride {
	QString packId;
	LottieOverride overrideData;
};

struct IconPackInspection {
	IconPackErrorCode errorCode = IconPackErrorCode::None;
	QString error;
	bool isUpdate = false;
	QString existingVersion;
	std::optional<IconPackArchive> archive;

	[[nodiscard]] bool ok() const {
		return (errorCode == IconPackErrorCode::None) && archive.has_value();
	}
};

struct IconPackInstallResult {
	IconPackErrorCode errorCode = IconPackErrorCode::None;
	QString error;
	bool updated = false;
	QString packId;
	QString previousVersion;
	QString newVersion;

	[[nodiscard]] bool ok() const {
		return (errorCode == IconPackErrorCode::None) && !packId.isEmpty();
	}
};

using StaticIconResolver = Fn<QByteArray(QLatin1String)>;
using LottieOverrideResolver
	= Fn<std::optional<ResolvedLottieOverride>(QStringView)>;

class IconPackManager final {
public:
	[[nodiscard]] static QString DefaultStorageDir(const QString &workingDir);

	explicit IconPackManager(
		Settings &settings,
		QString storageDir = QString());
	IconPackManager(const IconPackManager &) = delete;
	IconPackManager &operator=(const IconPackManager &) = delete;
	~IconPackManager();

	[[nodiscard]] const QString &storageDir() const;
	void setStorageDir(QString storageDir);

	void setStaticAssetValidator(StaticAssetValidator validator);

	IconPackReadResult registerBundledPack(
		QByteArray archiveBytes,
		QLatin1StringView expectedId = {});
	IconPackReadResult registerBundledSolarPack();
	void loadFromDisk();

	[[nodiscard]] IconPackInspection inspectBytes(
		QByteArrayView archiveBytes) const;
	[[nodiscard]] IconPackInspection inspectFile(
		const QString &filePath) const;

	IconPackInstallResult installFromBytes(
		QByteArrayView archiveBytes,
		bool enableAfterInstall = true);
	IconPackInstallResult installFromFile(
		const QString &filePath,
		bool enableAfterInstall = true);

	bool exportPack(
		const QString &packId,
		const QString &destinationPath,
		QString *error = nullptr) const;
	bool deletePack(
		const QString &packId,
		QString *error = nullptr);

	bool setPackEnabled(const QString &packId, bool enabled);
	bool setOrder(const QStringList &orderedPackIds);
	bool movePack(const QString &packId, int targetIndex);

	[[nodiscard]] std::vector<PackSummary> packs() const;
	[[nodiscard]] std::optional<PackSummary> packSummary(
		const QString &packId) const;
	[[nodiscard]] std::shared_ptr<const IconPackArchive> packArchive(
		const QString &packId) const;
	[[nodiscard]] QStringList order() const;
	[[nodiscard]] QStringList enabledIds() const;
	[[nodiscard]] uint64 revision() const;

	[[nodiscard]] QByteArray resolveStaticIcon(QLatin1String desktopKey) const;
	[[nodiscard]] QByteArray resolveStaticIcon(QStringView desktopKey) const;
	[[nodiscard]] std::optional<ResolvedLottieOverride> resolveLottie(
		QStringView lottieKey) const;

	[[nodiscard]] StaticIconResolver makeStaticIconResolver() const;
	[[nodiscard]] LottieOverrideResolver makeLottieResolver() const;

	[[nodiscard]] rpl::producer<> changes() const;

private:
	struct StoredPack {
		std::shared_ptr<const IconPackArchive> archive;
		bool bundled = false;
		QString filePath;
		QByteArray bundledRawBytes;
	};

	struct ActiveStackSnapshot {
		std::vector<std::shared_ptr<const IconPackArchive>> enabledPacks;
	};

	struct ResolverState;

	[[nodiscard]] QString packFilePath(const QString &packId) const;
	[[nodiscard]] IconPackReadOptions makeReadOptions(bool allowReserved) const;
	[[nodiscard]] PackSummary makeSummary(
		const QString &packId,
		const StoredPack &stored) const;
	void persistStackToSettings();
	void rebuildSnapshot();
	void notifyChanged();

	Settings &_settings;
	QString _storageDir;
	StaticAssetValidator _staticAssetValidator;
	base::flat_map<QString, StoredPack> _packs;
	QStringList _order;
	base::flat_set<QString> _enabled;
	std::shared_ptr<ResolverState> _resolverState;
	uint64 _revision = 0;
	rpl::event_stream<> _changes;

};

} // namespace WiredGram::IconPacks
