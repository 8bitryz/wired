/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_material_you_settings.h"

#include <QtCore/QString>

#include <rpl/lifetime.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <memory>
#include <optional>

namespace WiredGram::MaterialYou {

struct OsAppearanceSnapshot {
	std::optional<Argb> accentArgb;
	bool highContrast = false;

	[[nodiscard]] double contrastLevel() const {
		return highContrast ? kHighContrastLevel : kNormalContrastLevel;
	}

	friend bool operator==(
		const OsAppearanceSnapshot &,
		const OsAppearanceSnapshot &) = default;
};

enum class ResolvedSeedOrigin {
	OsAccent,
	DesktopWallpaper,
	CustomColor,
	QtHighlight,
	DefaultGreen,
};

struct SeedResolutionInput {
	SeedSource source = SeedSource::SystemAccent;
	std::optional<Argb> customSeedArgb = kDefaultSeedArgb;
	std::optional<Argb> wallpaperSeedArgb;
	std::optional<Argb> osAccentArgb;
	std::optional<Argb> qtHighlightArgb;
};

struct ResolvedSeed {
	Argb seedArgb = kDefaultSeedArgb;
	SeedSource requestedSource = SeedSource::SystemAccent;
	ResolvedSeedOrigin resolvedFrom = ResolvedSeedOrigin::DefaultGreen;
	bool isFallback = true;
	bool fromCache = false;
	QString statusLabel;

	friend bool operator==(
		const ResolvedSeed &,
		const ResolvedSeed &) = default;
};

struct AppearanceState {
	MaterialYouSettingsData settings;
	OsAppearanceSnapshot osAppearance;
	ResolvedSeed resolvedSeed;
	double contrastLevel = kNormalContrastLevel;

	[[nodiscard]] PaletteRequest paletteRequest(bool dark) const {
		return {
			.seed = resolvedSeed.seedArgb,
			.dark = dark,
			.contrastLevel = contrastLevel,
		};
	}

	friend bool operator==(
		const AppearanceState &,
		const AppearanceState &) = default;
};

[[nodiscard]] inline double ContrastLevelForHighContrast(bool highContrast) {
	return highContrast ? kHighContrastLevel : kNormalContrastLevel;
}

[[nodiscard]] Argb NormalizeOpaqueArgb(Argb argb);
[[nodiscard]] std::optional<Argb> ArgbFromUnitRgb(
	double red,
	double green,
	double blue);
[[nodiscard]] bool HighContrastFromPortalContrast(uint32 contrastValue);
[[nodiscard]] std::optional<Argb> ArgbFromWinAbgr(uint32 abgr);
[[nodiscard]] std::optional<Argb> ArgbFromWinDwmColorization(uint32 argb);
[[nodiscard]] std::optional<Argb> ArgbFromRgbaBytes(
	uint8 red,
	uint8 green,
	uint8 blue,
	uint8 alpha = 255);

[[nodiscard]] QString SeedStatusLabel(
	ResolvedSeedOrigin origin,
	bool isFallback);

[[nodiscard]] ResolvedSeed ResolveSeed(const SeedResolutionInput &input);
[[nodiscard]] ResolvedSeed ResolveStartupSeed(
	const MaterialYouSettingsData &settings,
	const OsAppearanceSnapshot &appearance,
	std::optional<Argb> qtHighlightArgb = std::nullopt);

class OsAppearanceProvider {
public:
	virtual ~OsAppearanceProvider() = default;

	[[nodiscard]] virtual OsAppearanceSnapshot current() const = 0;
	[[nodiscard]] virtual rpl::producer<OsAppearanceSnapshot> changes() const = 0;

	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> value() const;

};

[[nodiscard]] auto CreateNativeOsAppearanceProvider()
-> std::unique_ptr<OsAppearanceProvider>;

class AppearanceService final {
public:
	explicit AppearanceService(
		Settings &settings = Settings::Global(),
		std::unique_ptr<OsAppearanceProvider> provider = nullptr);
	AppearanceService(const AppearanceService &) = delete;
	AppearanceService &operator=(const AppearanceService &) = delete;
	~AppearanceService();

	[[nodiscard]] MaterialYouSettings &settings();
	[[nodiscard]] const MaterialYouSettings &settings() const;

	[[nodiscard]] OsAppearanceSnapshot osAppearance() const;
	[[nodiscard]] ResolvedSeed resolvedSeed() const;
	[[nodiscard]] ResolvedSeed startupSeed() const;
	[[nodiscard]] double contrastLevel() const;
	[[nodiscard]] AppearanceState current() const;

	[[nodiscard]] std::optional<Argb> qtHighlightArgb() const;
	[[nodiscard]] std::optional<Argb> wallpaperSeedArgb() const;

	void setQtHighlightArgb(std::optional<Argb> argb);
	void setWallpaperSeedArgb(std::optional<Argb> argb);
	void refreshOsAppearance();

	[[nodiscard]] rpl::producer<AppearanceState> stateValue() const;
	[[nodiscard]] rpl::producer<AppearanceState> stateChanges() const;
	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> osAppearanceValue() const;
	[[nodiscard]] rpl::producer<ResolvedSeed> resolvedSeedValue() const;
	[[nodiscard]] rpl::producer<double> contrastLevelValue() const;

private:
	[[nodiscard]] AppearanceState computeState() const;
	void applySnapshot(OsAppearanceSnapshot snapshot);
	void recompute();

	MaterialYouSettings _settings;
	std::unique_ptr<OsAppearanceProvider> _provider;
	rpl::variable<OsAppearanceSnapshot> _osAppearance;
	std::optional<Argb> _qtHighlightArgb;
	std::optional<Argb> _wallpaperSeedArgb;
	rpl::variable<AppearanceState> _state;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram::MaterialYou
