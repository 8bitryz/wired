/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_material_you_controller.h"

#include "base/algorithm.h"

#include <gsl/util>

namespace WiredGram::MaterialYou {

MaterialYouController::MaterialYouController(
	AppearanceService &service,
	std::unique_ptr<ThemeHost> host,
	std::unique_ptr<WallpaperSeedService> wallpaper)
: _service(service)
, _host(std::move(host))
, _wallpaper(std::move(wallpaper))
, _activeSeed(_service.current().resolvedSeed)
, _darkMode(_host ? _host->isNightMode() : false) {
}

MaterialYouController::~MaterialYouController() = default;

void MaterialYouController::start() {
	if (_started) {
		return;
	}
	_started = true;
	if (_host) {
		_darkMode = _host->isNightMode();
	}

	_service.stateChanges(
	) | rpl::on_next([this](const AppearanceState &) {
		if (!_updatingCachedSeed) {
			syncState(false);
		}
	}, _lifetime);

	if (_wallpaper) {
		_wallpaper->seedExtracted(
		) | rpl::on_next([this](std::optional<Argb> seed) {
			finishStartupWallpaperCheck(seed);
		}, _lifetime);

		_wallpaper->providerChanges(
		) | rpl::on_next([this] {
			if (_started
				&& _service.settings().source() == SeedSource::DesktopWallpaper) {
				_wallpaper->requestRefresh(
					_darkMode,
					WallpaperRefreshMode::Debounced);
			}
		}, _lifetime);
	}

	syncState(true);

	if (_wallpaper
		&& _service.settings().source() == SeedSource::DesktopWallpaper) {
		_wallpaperSynced = true;
		_wallpaperSyncedDark = _darkMode;
		_wallpaper->requestRefresh(
			_darkMode,
			WallpaperRefreshMode::StartupRevalidate);
	}
}

bool MaterialYouController::started() const {
	return _started;
}

AppearanceService &MaterialYouController::service() {
	return _service;
}

const AppearanceService &MaterialYouController::service() const {
	return _service;
}

MaterialYouSettings &MaterialYouController::settings() {
	return _service.settings();
}

const MaterialYouSettings &MaterialYouController::settings() const {
	return _service.settings();
}

bool MaterialYouController::enabled() const {
	return _service.settings().enabled();
}

bool MaterialYouController::darkMode() const {
	return _darkMode;
}

ResolvedSeed MaterialYouController::activeSeed() const {
	return _activeSeed.current();
}

rpl::producer<ResolvedSeed> MaterialYouController::activeSeedValue() const {
	return _activeSeed.value();
}

std::optional<PaletteRequest> MaterialYouController::appliedRequest() const {
	return _appliedRequest;
}

bool MaterialYouController::usingStartupCachedSeed() const {
	return _usingStartupCachedSeed;
}

void MaterialYouController::setDarkMode(bool dark) {
	if (_darkMode == dark) {
		return;
	}
	_darkMode = dark;
	if (!_started) {
		return;
	}
	if (_wasEnabled) {
		syncState(false);
	} else {
		syncWallpaperSource(_service.settings().source());
	}
}

void MaterialYouController::setQtHighlightArgb(std::optional<Argb> argb) {
	_service.setQtHighlightArgb(argb);
}

void MaterialYouController::setWallpaperSeedArgb(std::optional<Argb> argb) {
	const auto hadStartupCache = base::take(_usingStartupCachedSeed);
	_service.setWallpaperSeedArgb(argb);
	if (hadStartupCache && _started) {
		syncState(false);
	}
}

void MaterialYouController::finishStartupWallpaperCheck(
		std::optional<Argb> argb) {
	setWallpaperSeedArgb(argb);
}

void MaterialYouController::refreshFromWallpaper() {
	if (!_wallpaper) {
		return;
	}
	_wallpaperSynced = true;
	_wallpaperSyncedDark = _darkMode;
	_wallpaper->requestRefresh(_darkMode, WallpaperRefreshMode::ManualForce);
}

void MaterialYouController::recheckWallpaperOnActivate() {
	if (!_started
		|| !_wallpaper
		|| _service.settings().source() != SeedSource::DesktopWallpaper) {
		return;
	}
	_wallpaper->recheckOnActivate(_darkMode);
}

void MaterialYouController::refreshOsAppearance() {
	_service.refreshOsAppearance();
}

bool MaterialYouController::setEnabled(bool enabled) {
	return _service.settings().setEnabled(enabled);
}

bool MaterialYouController::setSource(SeedSource source) {
	if (source != SeedSource::DesktopWallpaper) {
		_usingStartupCachedSeed = false;
	}
	return _service.settings().setSource(source);
}

bool MaterialYouController::setCustomSeedArgb(Argb argb) {
	return _service.settings().setCustomSeedArgb(argb);
}

void MaterialYouController::disableForExternalTheme() {
	if (!_service.settings().enabled()) {
		return;
	}
	_suppressDisableRestore = true;
	const auto reset = gsl::finally([this] {
		_suppressDisableRestore = false;
	});
	_service.settings().setEnabled(false);
}

void MaterialYouController::syncState(bool fromStartup) {
	const auto state = _service.current();
	const auto nowEnabled = state.settings.enabled;

	if (!nowEnabled) {
		const auto wasEnabled = base::take(_wasEnabled);
		_usingStartupCachedSeed = false;
		_appliedRequest = std::nullopt;
		_activeSeed = state.resolvedSeed;
		if (wasEnabled && !_suppressDisableRestore && _host) {
			_darkMode = _host->isNightMode();
			_host->restoreEmbeddedTheme(_darkMode);
		}
		if (!fromStartup) {
			syncWallpaperSource(state.settings.source);
		}
		return;
	}

	auto seed = ResolvedSeed();
	if (fromStartup) {
		seed = _service.startupSeed();
		_usingStartupCachedSeed = seed.fromCache;
	} else if (_usingStartupCachedSeed
		&& state.settings.source == SeedSource::DesktopWallpaper
		&& !_service.wallpaperSeedArgb()
		&& state.settings.cachedSeedArgb) {
		seed = _service.startupSeed();
	} else {
		_usingStartupCachedSeed = false;
		seed = state.resolvedSeed;
	}

	_wasEnabled = true;
	_activeSeed = seed;
	applyFor(seed, state.contrastLevel);

	if (!fromStartup) {
		syncWallpaperSource(state.settings.source);
	}
}

void MaterialYouController::syncWallpaperSource(SeedSource source) {
	if (!_wallpaper) {
		return;
	}
	if (source != SeedSource::DesktopWallpaper) {
		_wallpaper->cancelPending();
		_wallpaperSynced = false;
		return;
	}
	if (!_wallpaperSynced || _wallpaperSyncedDark != _darkMode) {
		_wallpaperSynced = true;
		_wallpaperSyncedDark = _darkMode;
		_wallpaper->requestRefresh(_darkMode, WallpaperRefreshMode::Immediate);
	}
}

void MaterialYouController::applyFor(
		const ResolvedSeed &seed,
		double contrastLevel) {
	const auto request = PaletteRequest{
		.seed = seed.seedArgb,
		.dark = _darkMode,
		.contrastLevel = contrastLevel,
	};
	if (_appliedRequest == request) {
		return;
	}
	const auto generated = GeneratePalette(request);
	if (_host) {
		_host->applyMaterialYouPalette(generated, request);
	}
	_appliedRequest = request;
	updateCachedSeed(seed.seedArgb);
}

void MaterialYouController::updateCachedSeed(Argb seedArgb) {
	const auto normalized = NormalizeOpaqueArgb(seedArgb);
	if (_service.settings().cachedSeedArgb() == normalized) {
		return;
	}
	_updatingCachedSeed = true;
	const auto reset = gsl::finally([this] {
		_updatingCachedSeed = false;
	});
	_service.settings().setCachedSeedArgb(normalized);
}

} // namespace WiredGram::MaterialYou
