/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_material_you_settings.h"
#include "wiredgram/wiredgram_os_appearance.h"
#include "wiredgram/wiredgram_wallpaper_seed.h"

#include <rpl/lifetime.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <memory>
#include <optional>

namespace WiredGram::MaterialYou {

struct ThemeOrigin {
	bool embeddedPath = false;
	bool cloud = false;

	[[nodiscard]] bool external() const {
		return cloud || !embeddedPath;
	}

	[[nodiscard]] bool usesEmbeddedPaper(
			bool unmodifiedDefault,
			bool fromTheme) const {
		return unmodifiedDefault || (fromTheme && !external());
	}
};

class ThemeHost {
public:
	virtual ~ThemeHost() = default;

	[[nodiscard]] virtual bool isNightMode() const = 0;
	virtual void applyMaterialYouPalette(
		const GeneratedPalette &generated,
		const PaletteRequest &request) = 0;
	virtual void restoreEmbeddedTheme(bool nightMode) = 0;

};

class MaterialYouController final {
public:
	MaterialYouController(
		AppearanceService &service,
		std::unique_ptr<ThemeHost> host,
		std::unique_ptr<WallpaperSeedService> wallpaper = nullptr);
	MaterialYouController(const MaterialYouController &) = delete;
	MaterialYouController &operator=(const MaterialYouController &) = delete;
	~MaterialYouController();

	void start();
	[[nodiscard]] bool started() const;

	[[nodiscard]] AppearanceService &service();
	[[nodiscard]] const AppearanceService &service() const;
	[[nodiscard]] MaterialYouSettings &settings();
	[[nodiscard]] const MaterialYouSettings &settings() const;

	[[nodiscard]] bool enabled() const;
	[[nodiscard]] bool darkMode() const;
	[[nodiscard]] ResolvedSeed activeSeed() const;
	[[nodiscard]] rpl::producer<ResolvedSeed> activeSeedValue() const;
	[[nodiscard]] std::optional<PaletteRequest> appliedRequest() const;
	[[nodiscard]] bool usingStartupCachedSeed() const;

	void setDarkMode(bool dark);
	void setQtHighlightArgb(std::optional<Argb> argb);
	void setWallpaperSeedArgb(std::optional<Argb> argb);
	void finishStartupWallpaperCheck(std::optional<Argb> argb);
	void refreshFromWallpaper();
	void recheckWallpaperOnActivate();
	void refreshOsAppearance();

	bool setEnabled(bool enabled);
	bool setSource(SeedSource source);
	bool setCustomSeedArgb(Argb argb);
	void disableForExternalTheme();

private:
	void syncState(bool fromStartup);
	void syncWallpaperSource(SeedSource source);
	void applyFor(const ResolvedSeed &seed, double contrastLevel);
	void updateCachedSeed(Argb seedArgb);

	AppearanceService &_service;
	std::unique_ptr<ThemeHost> _host;
	std::unique_ptr<WallpaperSeedService> _wallpaper;
	rpl::variable<ResolvedSeed> _activeSeed;
	std::optional<PaletteRequest> _appliedRequest;
	bool _started = false;
	bool _darkMode = false;
	bool _wasEnabled = false;
	bool _usingStartupCachedSeed = false;
	bool _suppressDisableRestore = false;
	bool _updatingCachedSeed = false;
	bool _wallpaperSynced = false;
	bool _wallpaperSyncedDark = false;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram::MaterialYou
