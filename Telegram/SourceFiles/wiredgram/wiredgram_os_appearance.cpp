/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_os_appearance.h"

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>
#include <rpl/skip.h>
#include <rpl/then.h>

#include <algorithm>
#include <cmath>

namespace WiredGram::MaterialYou {
namespace {

[[nodiscard]] std::optional<Argb> SanitizeOptionalSeed(
		std::optional<Argb> argb) {
	return argb
		? std::optional<Argb>(NormalizeOpaqueArgb(*argb))
		: std::nullopt;
}

[[nodiscard]] OsAppearanceSnapshot SanitizeSnapshot(
		OsAppearanceSnapshot snapshot) {
	snapshot.accentArgb = SanitizeOptionalSeed(snapshot.accentArgb);
	return snapshot;
}

[[nodiscard]] ResolvedSeed MakeResolved(
		Argb seedArgb,
		SeedSource requestedSource,
		ResolvedSeedOrigin resolvedFrom,
		bool isFallback,
		bool fromCache = false) {
	return {
		.seedArgb = NormalizeOpaqueArgb(seedArgb),
		.requestedSource = requestedSource,
		.resolvedFrom = resolvedFrom,
		.isFallback = isFallback,
		.fromCache = fromCache,
		.statusLabel = SeedStatusLabel(resolvedFrom, isFallback),
	};
}

} // namespace

Argb NormalizeOpaqueArgb(Argb argb) {
	return (argb & 0x00FFFFFFU) | 0xFF000000U;
}

std::optional<Argb> ArgbFromUnitRgb(double red, double green, double blue) {
	const auto valid = [](double channel) {
		return std::isfinite(channel) && channel >= 0.0 && channel <= 1.0;
	};
	if (!valid(red) || !valid(green) || !valid(blue)) {
		return std::nullopt;
	}
	const auto toByte = [](double channel) {
		return Argb(std::clamp(int(std::lround(channel * 255.0)), 0, 255));
	};
	return 0xFF000000U
		| (toByte(red) << 16)
		| (toByte(green) << 8)
		| toByte(blue);
}

bool HighContrastFromPortalContrast(uint32 contrastValue) {
	return contrastValue >= 1U;
}

std::optional<Argb> ArgbFromWinAbgr(uint32 abgr) {
	const auto alpha = (abgr >> 24) & 0xFFU;
	if (abgr == 0U || alpha == 0U) {
		return std::nullopt;
	}
	const auto red = abgr & 0xFFU;
	const auto green = (abgr >> 8) & 0xFFU;
	const auto blue = (abgr >> 16) & 0xFFU;
	return 0xFF000000U | (red << 16) | (green << 8) | blue;
}

std::optional<Argb> ArgbFromWinDwmColorization(uint32 argb) {
	const auto alpha = (argb >> 24) & 0xFFU;
	if (argb == 0U || alpha == 0U) {
		return std::nullopt;
	}
	return NormalizeOpaqueArgb(argb);
}

std::optional<Argb> ArgbFromRgbaBytes(
		uint8 red,
		uint8 green,
		uint8 blue,
		uint8 alpha) {
	if (alpha == 0U) {
		return std::nullopt;
	}
	return 0xFF000000U
		| (Argb(red) << 16)
		| (Argb(green) << 8)
		| Argb(blue);
}

QString SeedStatusLabel(ResolvedSeedOrigin origin, bool isFallback) {
	if (!isFallback) {
		switch (origin) {
		case ResolvedSeedOrigin::OsAccent:
			return u"System accent"_q;
		case ResolvedSeedOrigin::DesktopWallpaper:
			return u"Desktop wallpaper"_q;
		case ResolvedSeedOrigin::CustomColor:
			return u"Custom color"_q;
		case ResolvedSeedOrigin::QtHighlight:
			return u"Qt highlight"_q;
		case ResolvedSeedOrigin::DefaultGreen:
			return u"WiredGram green"_q;
		}
	}
	switch (origin) {
	case ResolvedSeedOrigin::OsAccent:
		return u"Fallback: System accent"_q;
	case ResolvedSeedOrigin::DesktopWallpaper:
		return u"Fallback: Desktop wallpaper"_q;
	case ResolvedSeedOrigin::CustomColor:
		return u"Fallback: Custom color"_q;
	case ResolvedSeedOrigin::QtHighlight:
		return u"Fallback: Qt highlight"_q;
	case ResolvedSeedOrigin::DefaultGreen:
		return u"Fallback: WiredGram green"_q;
	}
	return u"Fallback: WiredGram green"_q;
}

ResolvedSeed ResolveSeed(const SeedResolutionInput &input) {
	switch (input.source) {
	case SeedSource::CustomColor:
		if (input.customSeedArgb) {
			return MakeResolved(
				*input.customSeedArgb,
				input.source,
				ResolvedSeedOrigin::CustomColor,
				false);
		}
		break;
	case SeedSource::DesktopWallpaper:
		if (input.wallpaperSeedArgb) {
			return MakeResolved(
				*input.wallpaperSeedArgb,
				input.source,
				ResolvedSeedOrigin::DesktopWallpaper,
				false);
		}
		break;
	case SeedSource::SystemAccent:
		if (input.osAccentArgb) {
			return MakeResolved(
				*input.osAccentArgb,
				input.source,
				ResolvedSeedOrigin::OsAccent,
				false);
		}
		break;
	}

	if (input.source != SeedSource::SystemAccent && input.osAccentArgb) {
		return MakeResolved(
			*input.osAccentArgb,
			input.source,
			ResolvedSeedOrigin::OsAccent,
			true);
	}
	if (input.qtHighlightArgb) {
		return MakeResolved(
			*input.qtHighlightArgb,
			input.source,
			ResolvedSeedOrigin::QtHighlight,
			true);
	}
	return MakeResolved(
		kDefaultSeedArgb,
		input.source,
		ResolvedSeedOrigin::DefaultGreen,
		true);
}

ResolvedSeed ResolveStartupSeed(
		const MaterialYouSettingsData &settings,
		const OsAppearanceSnapshot &appearance,
		std::optional<Argb> qtHighlightArgb) {
	if (settings.source == SeedSource::DesktopWallpaper
		&& settings.cachedSeedArgb) {
		return MakeResolved(
			*settings.cachedSeedArgb,
			settings.source,
			ResolvedSeedOrigin::DesktopWallpaper,
			false,
			true);
	}
	return ResolveSeed({
		.source = settings.source,
		.customSeedArgb = settings.customSeedArgb,
		.wallpaperSeedArgb = std::nullopt,
		.osAccentArgb = appearance.accentArgb,
		.qtHighlightArgb = qtHighlightArgb,
	});
}

rpl::producer<OsAppearanceSnapshot> OsAppearanceProvider::value() const {
	return rpl::single(current())
		| rpl::then(changes())
		| rpl::distinct_until_changed();
}

AppearanceService::AppearanceService(
	Settings &settings,
	std::unique_ptr<OsAppearanceProvider> provider)
: _settings(settings)
, _provider(provider
	? std::move(provider)
	: CreateNativeOsAppearanceProvider())
, _osAppearance(SanitizeSnapshot(
	_provider ? _provider->current() : OsAppearanceSnapshot{}))
, _state(computeState()) {
	_settings.changes() | rpl::on_next([this](const MaterialYouSettingsData &) {
		recompute();
	}, _lifetime);

	if (_provider) {
		_provider->changes() | rpl::on_next([this](OsAppearanceSnapshot next) {
			applySnapshot(std::move(next));
		}, _lifetime);
	}
}

AppearanceService::~AppearanceService() = default;

MaterialYouSettings &AppearanceService::settings() {
	return _settings;
}

const MaterialYouSettings &AppearanceService::settings() const {
	return _settings;
}

OsAppearanceSnapshot AppearanceService::osAppearance() const {
	return _osAppearance.current();
}

ResolvedSeed AppearanceService::resolvedSeed() const {
	return _state.current().resolvedSeed;
}

ResolvedSeed AppearanceService::startupSeed() const {
	if (_wallpaperSeedArgb) {
		return resolvedSeed();
	}
	return ResolveStartupSeed(
		_settings.current(),
		_osAppearance.current(),
		_qtHighlightArgb);
}

double AppearanceService::contrastLevel() const {
	return _state.current().contrastLevel;
}

AppearanceState AppearanceService::current() const {
	return _state.current();
}

std::optional<Argb> AppearanceService::qtHighlightArgb() const {
	return _qtHighlightArgb;
}

std::optional<Argb> AppearanceService::wallpaperSeedArgb() const {
	return _wallpaperSeedArgb;
}

void AppearanceService::setQtHighlightArgb(std::optional<Argb> argb) {
	const auto next = SanitizeOptionalSeed(argb);
	if (_qtHighlightArgb == next) {
		return;
	}
	_qtHighlightArgb = next;
	recompute();
}

void AppearanceService::setWallpaperSeedArgb(std::optional<Argb> argb) {
	const auto next = SanitizeOptionalSeed(argb);
	if (_wallpaperSeedArgb == next) {
		return;
	}
	_wallpaperSeedArgb = next;
	recompute();
}

void AppearanceService::refreshOsAppearance() {
	if (!_provider) {
		return;
	}
	applySnapshot(_provider->current());
}

rpl::producer<AppearanceState> AppearanceService::stateValue() const {
	return _state.value();
}

rpl::producer<AppearanceState> AppearanceService::stateChanges() const {
	return _state.value() | rpl::skip(1);
}

auto AppearanceService::osAppearanceValue() const
-> rpl::producer<OsAppearanceSnapshot> {
	return _osAppearance.value();
}

rpl::producer<ResolvedSeed> AppearanceService::resolvedSeedValue() const {
	return _state.value()
		| rpl::map([](const AppearanceState &state) {
			return state.resolvedSeed;
		})
		| rpl::distinct_until_changed();
}

rpl::producer<double> AppearanceService::contrastLevelValue() const {
	return _state.value()
		| rpl::map([](const AppearanceState &state) {
			return state.contrastLevel;
		})
		| rpl::distinct_until_changed();
}

AppearanceState AppearanceService::computeState() const {
	const auto settingsData = _settings.current();
	const auto appearance = _osAppearance.current();
	const auto resolved = ResolveSeed({
		.source = settingsData.source,
		.customSeedArgb = settingsData.customSeedArgb,
		.wallpaperSeedArgb = _wallpaperSeedArgb,
		.osAccentArgb = appearance.accentArgb,
		.qtHighlightArgb = _qtHighlightArgb,
	});
	return {
		.settings = settingsData,
		.osAppearance = appearance,
		.resolvedSeed = resolved,
		.contrastLevel = appearance.contrastLevel(),
	};
}

void AppearanceService::applySnapshot(OsAppearanceSnapshot snapshot) {
	const auto sanitized = SanitizeSnapshot(std::move(snapshot));
	if (_osAppearance.current() == sanitized) {
		return;
	}
	_osAppearance = sanitized;
	recompute();
}

void AppearanceService::recompute() {
	auto next = computeState();
	if (_state.current() == next) {
		return;
	}
	_state = std::move(next);
}

} // namespace WiredGram::MaterialYou
