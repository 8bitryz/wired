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
	std::unique_ptr<ThemeHost> host)
: _service(service)
, _host(std::move(host))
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

	syncState(true);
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
	if (_started && _wasEnabled) {
		syncState(false);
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
