/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

#include <QtCore/QLatin1String>

#include <array>
#include <optional>
#include <string_view>
#include <vector>

namespace WiredGram::MaterialYou {

using Argb = uint32;

inline constexpr auto kDefaultSeedArgb = Argb(0xFF66C28BU);
inline constexpr auto kNormalContrastLevel = 0.0;
inline constexpr auto kHighContrastLevel = 0.5;
inline constexpr auto kDefaultWallpaperMaxColors = 128;
inline constexpr auto kDefaultWallpaperSuggestionCount = 4;

inline constexpr auto kPresetSeeds = std::array<Argb, 8>{
	0xFF66C28BU,
	0xFF4C8DF6U,
	0xFF2EA8A1U,
	0xFF7B6CE6U,
	0xFFD66AA0U,
	0xFFE5735AU,
	0xFFE09F3EU,
	0xFF6E7E8FU,
};

struct PaletteRequest {
	Argb seed = kDefaultSeedArgb;
	bool dark = false;
	double contrastLevel = kNormalContrastLevel;

	friend bool operator==(
		const PaletteRequest &,
		const PaletteRequest &) = default;
};

struct SchemeTokens {
	Argb primary = 0;
	Argb onPrimary = 0;
	Argb primaryContainer = 0;
	Argb onPrimaryContainer = 0;
	Argb inversePrimary = 0;

	Argb secondary = 0;
	Argb onSecondary = 0;
	Argb secondaryContainer = 0;
	Argb onSecondaryContainer = 0;

	Argb tertiary = 0;
	Argb onTertiary = 0;
	Argb tertiaryContainer = 0;
	Argb onTertiaryContainer = 0;

	Argb background = 0;
	Argb onBackground = 0;
	Argb surface = 0;
	Argb surfaceDim = 0;
	Argb surfaceBright = 0;
	Argb surfaceContainerLowest = 0;
	Argb surfaceContainerLow = 0;
	Argb surfaceContainer = 0;
	Argb surfaceContainerHigh = 0;
	Argb surfaceContainerHighest = 0;
	Argb onSurface = 0;
	Argb onSurfaceVariant = 0;

	Argb inverseSurface = 0;
	Argb inverseOnSurface = 0;

	Argb outline = 0;
	Argb outlineVariant = 0;

	Argb error = 0;
	Argb onError = 0;
	Argb errorContainer = 0;
	Argb onErrorContainer = 0;

	Argb shadow = 0;
	Argb scrim = 0;
};

struct PaletteEntry {
	std::string_view key;
	Argb color = 0;
};

struct GeneratedPalette {
	SchemeTokens tokens;
	Argb defaultChatBackground = 0;
	std::vector<PaletteEntry> overrides;
};

[[nodiscard]] SchemeTokens BuildSchemeTokens(const PaletteRequest &request);
[[nodiscard]] GeneratedPalette GeneratePalette(const PaletteRequest &request);

[[nodiscard]] const std::vector<std::string_view> &ProtectedSemanticKeys();
[[nodiscard]] bool IsProtectedSemanticKey(std::string_view key);

[[nodiscard]] double ContrastRatio(Argb foreground, Argb background);

[[nodiscard]] std::vector<Argb> ExtractSeedColorsFromPixels(
	const std::vector<Argb> &pixels,
	int maxColors = kDefaultWallpaperMaxColors,
	int desired = kDefaultWallpaperSuggestionCount);
[[nodiscard]] std::optional<Argb> QuantizeWallpaperSeed(
	const std::vector<Argb> &pixels,
	int maxColors = kDefaultWallpaperMaxColors);

template <typename Palette>
int ApplyGeneratedPalette(
		Palette &palette,
		const GeneratedPalette &generated) {
	auto applied = 0;
	for (const auto &entry : generated.overrides) {
		const auto a = static_cast<uchar>((entry.color >> 24) & 0xFFU);
		const auto r = static_cast<uchar>((entry.color >> 16) & 0xFFU);
		const auto g = static_cast<uchar>((entry.color >> 8) & 0xFFU);
		const auto b = static_cast<uchar>(entry.color & 0xFFU);
		palette.setColor(
			QLatin1String(entry.key.data(), int(entry.key.size())),
			r,
			g,
			b,
			a);
		++applied;
	}
	return applied;
}

template <typename Palette>
GeneratedPalette ApplyMaterialYouPalette(
		Palette &palette,
		const PaletteRequest &request) {
	auto generated = GeneratePalette(request);
	ApplyGeneratedPalette(palette, generated);
	return generated;
}

} // namespace WiredGram::MaterialYou
