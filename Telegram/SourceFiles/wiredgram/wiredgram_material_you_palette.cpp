/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_material_you_palette.h"

#include "cpp/cam/hct.h"
#include "cpp/dynamiccolor/material_dynamic_colors.h"
#include "cpp/quantize/celebi.h"
#include "cpp/scheme/scheme_tonal_spot.h"
#include "cpp/score/score.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace WiredGram::MaterialYou {
namespace {

using Mdc = material_color_utilities::MaterialDynamicColors;
using Hct = material_color_utilities::Hct;

struct Oklab {
	double l = 0.0;
	double a = 0.0;
	double b = 0.0;
};

[[nodiscard]] Argb OpaqueSeed(Argb argb) {
	return (argb & 0x00FFFFFFU) | 0xFF000000U;
}

[[nodiscard]] int ChannelA(Argb argb) {
	return int((argb >> 24) & 0xFFU);
}

[[nodiscard]] int ChannelR(Argb argb) {
	return int((argb >> 16) & 0xFFU);
}

[[nodiscard]] int ChannelG(Argb argb) {
	return int((argb >> 8) & 0xFFU);
}

[[nodiscard]] int ChannelB(Argb argb) {
	return int(argb & 0xFFU);
}

[[nodiscard]] Argb MakeArgb(int a, int r, int g, int b) {
	const auto clampByte = [](int v) {
		return Argb(std::clamp(v, 0, 255));
	};
	return (clampByte(a) << 24)
		| (clampByte(r) << 16)
		| (clampByte(g) << 8)
		| clampByte(b);
}

[[nodiscard]] Argb WithAlpha(Argb argb, int alpha) {
	return (argb & 0x00FFFFFFU) | (Argb(std::clamp(alpha, 0, 255)) << 24);
}

[[nodiscard]] Argb CompositeOver(Argb foreground, Argb background) {
	const auto alpha = ChannelA(foreground);
	if (alpha == 255) {
		return foreground;
	}
	const auto t = alpha / 255.0;
	const auto mix = [&](int fg, int bg) {
		return int(std::round(fg * t + bg * (1.0 - t)));
	};
	return MakeArgb(
		255,
		mix(ChannelR(foreground), ChannelR(background)),
		mix(ChannelG(foreground), ChannelG(background)),
		mix(ChannelB(foreground), ChannelB(background)));
}

[[nodiscard]] Argb BlendRgb(Argb first, Argb second, double t) {
	const auto clamped = std::clamp(t, 0.0, 1.0);
	const auto mix = [&](int a, int b) {
		return int(std::round(a + (b - a) * clamped));
	};
	return MakeArgb(
		ChannelA(first),
		mix(ChannelR(first), ChannelR(second)),
		mix(ChannelG(first), ChannelG(second)),
		mix(ChannelB(first), ChannelB(second)));
}

[[nodiscard]] double SrgbToLinear(int channel) {
	const auto v = channel / 255.0;
	return (v <= 0.03928)
		? (v / 12.92)
		: std::pow((v + 0.055) / 1.055, 2.4);
}

[[nodiscard]] double RelativeLuminance(Argb argb) {
	return 0.2126 * SrgbToLinear(ChannelR(argb))
		+ 0.7152 * SrgbToLinear(ChannelG(argb))
		+ 0.0722 * SrgbToLinear(ChannelB(argb));
}

[[nodiscard]] Oklab ToOklab(Argb argb) {
	const auto lin = [](int channel) {
		const auto v = channel / 255.0;
		return (v <= 0.04045)
			? (v / 12.92)
			: std::pow((v + 0.055) / 1.055, 2.4);
	};
	const auto r = lin(ChannelR(argb));
	const auto g = lin(ChannelG(argb));
	const auto b = lin(ChannelB(argb));
	const auto l = std::cbrt(
		0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
	const auto m = std::cbrt(
		0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
	const auto s = std::cbrt(
		0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
	return {
		.l = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
		.a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
		.b = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s,
	};
}

[[nodiscard]] double OklabDeltaE(Argb first, Argb second) {
	const auto a = ToOklab(first);
	const auto b = ToOklab(second);
	return std::sqrt(
		std::pow(a.l - b.l, 2)
		+ std::pow(a.a - b.a, 2)
		+ std::pow(a.b - b.b, 2));
}

[[nodiscard]] Argb EnsureContrast(
		Argb foreground,
		Argb background,
		double minContrast) {
	const auto opaqueBg = OpaqueSeed(background);
	if (ContrastRatio(foreground, opaqueBg) >= minContrast) {
		return foreground;
	}
	const auto alpha = ChannelA(foreground);
	const auto fgHct = Hct(OpaqueSeed(foreground));
	const auto bgLum = RelativeLuminance(opaqueBg);
	const auto fgLum = RelativeLuminance(CompositeOver(foreground, opaqueBg));
	const auto preferLighter = (fgLum >= bgLum);

	const auto searchDirection = [&](double step) -> std::optional<Argb> {
		for (auto delta = 1.0; delta <= 100.0; delta += 1.0) {
			const auto tone = std::clamp(
				fgHct.get_tone() + step * delta,
				0.0,
				100.0);
			const auto candidate = WithAlpha(
				Hct(fgHct.get_hue(), fgHct.get_chroma(), tone).ToInt(),
				alpha);
			if (ContrastRatio(candidate, opaqueBg) >= minContrast) {
				return candidate;
			}
			if (tone <= 0.0 || tone >= 100.0) {
				break;
			}
		}
		return std::nullopt;
	};

	const auto firstDir = preferLighter ? 1.0 : -1.0;
	if (const auto found = searchDirection(firstDir)) {
		return *found;
	}
	if (const auto found = searchDirection(-firstDir)) {
		return *found;
	}
	const auto white = WithAlpha(0xFFFFFFFFU, alpha);
	const auto black = WithAlpha(0xFF000000U, alpha);
	const auto bestEdge = (ContrastRatio(white, opaqueBg)
		>= ContrastRatio(black, opaqueBg))
		? 0xFFFFFFFFU
		: 0xFF000000U;
	for (auto nextAlpha = alpha
		; nextAlpha <= 255
		; nextAlpha = std::min(nextAlpha + 8, 255)) {
		const auto candidate = WithAlpha(bestEdge, nextAlpha);
		if (ContrastRatio(candidate, opaqueBg) >= minContrast
			|| nextAlpha == 255) {
			return candidate;
		}
	}
	return bestEdge;
}

[[nodiscard]] Argb EnsureContrastAgainstBoth(
		Argb foreground,
		Argb firstBg,
		Argb secondBg,
		double minContrast) {
	const auto bg1 = OpaqueSeed(firstBg);
	const auto bg2 = OpaqueSeed(secondBg);
	const auto ok = [&](Argb candidate) {
		return ContrastRatio(candidate, bg1) >= minContrast
			&& ContrastRatio(candidate, bg2) >= minContrast;
	};
	if (ok(foreground)) {
		return foreground;
	}
	const auto fgHct = Hct(OpaqueSeed(foreground));
	const auto preferLighter = (RelativeLuminance(OpaqueSeed(foreground))
		>= RelativeLuminance(bg1));
	const auto firstDir = preferLighter ? 1.0 : -1.0;
	for (const auto dir : { firstDir, -firstDir }) {
		for (auto delta = 1.0; delta <= 100.0; delta += 1.0) {
			const auto tone = std::clamp(
				fgHct.get_tone() + dir * delta,
				0.0,
				100.0);
			const auto candidate = Hct(
				fgHct.get_hue(),
				fgHct.get_chroma(),
				tone).ToInt();
			if (ok(candidate)) {
				return candidate;
			}
			if (tone <= 0.0 || tone >= 100.0) {
				break;
			}
		}
	}
	const auto whiteMin = std::min(
		ContrastRatio(0xFFFFFFFFU, bg1),
		ContrastRatio(0xFFFFFFFFU, bg2));
	const auto blackMin = std::min(
		ContrastRatio(0xFF000000U, bg1),
		ContrastRatio(0xFF000000U, bg2));
	return (whiteMin >= blackMin) ? 0xFFFFFFFFU : 0xFF000000U;
}

[[nodiscard]] Argb EnsureBgSupportsContrast(
		Argb background,
		double minContrast,
		bool dark) {
	const auto opaqueBg = OpaqueSeed(background);
	const auto bestContrast = [&](Argb candidate) {
		return std::max(
			ContrastRatio(0xFFFFFFFFU, candidate),
			ContrastRatio(0xFF000000U, candidate));
	};
	if (bestContrast(opaqueBg) >= minContrast) {
		return opaqueBg;
	}
	const auto hct = Hct(opaqueBg);
	const auto dir = dark ? 1.0 : -1.0;
	for (auto step = 1.0; step <= 40.0; step += 1.0) {
		const auto tone = std::clamp(
			hct.get_tone() + dir * step,
			0.0,
			100.0);
		const auto candidate = Hct(
			hct.get_hue(),
			hct.get_chroma(),
			tone).ToInt();
		if (bestContrast(candidate) >= minContrast) {
			return candidate;
		}
	}
	return opaqueBg;
}

[[nodiscard]] Argb EnsureBubbleSelectedBg(
		Argb selected,
		Argb base,
		Argb text,
		double minDeltaE,
		double minTextContrast,
		bool dark) {
	const auto ok = [&](Argb candidate) {
		return (OklabDeltaE(candidate, base) >= minDeltaE)
			&& (ContrastRatio(text, candidate) >= minTextContrast);
	};
	if (ok(selected)) {
		return selected;
	}
	const auto hct = Hct(OpaqueSeed(selected));
	const auto primaryDir = dark ? 1.0 : -1.0;
	for (auto step = 1.0; step <= 60.0; step += 1.0) {
		for (const auto dir : { primaryDir, -primaryDir }) {
			const auto tone = std::clamp(
				hct.get_tone() + dir * step,
				4.0,
				96.0);
			const auto candidate = Hct(
				hct.get_hue(),
				hct.get_chroma(),
				tone).ToInt();
			if (ok(candidate)) {
				return candidate;
			}
		}
	}
	return selected;
}

[[nodiscard]] const std::unordered_set<std::string_view> &ProtectedKeySet() {
	static const auto set = [] {
		auto result = std::unordered_set<std::string_view>();
		const auto &keys = ProtectedSemanticKeys();
		result.reserve(keys.size());
		for (const auto key : keys) {
			result.insert(key);
		}
		return result;
	}();
	return set;
}

} // namespace

SchemeTokens BuildSchemeTokens(const PaletteRequest &request) {
	const auto contrast = std::clamp(request.contrastLevel, -1.0, 1.0);
	const auto scheme = material_color_utilities::SchemeTonalSpot(
		Hct(OpaqueSeed(request.seed)),
		request.dark,
		contrast);
	return {
		.primary = Mdc::Primary().GetArgb(scheme),
		.onPrimary = Mdc::OnPrimary().GetArgb(scheme),
		.primaryContainer = Mdc::PrimaryContainer().GetArgb(scheme),
		.onPrimaryContainer = Mdc::OnPrimaryContainer().GetArgb(scheme),
		.inversePrimary = Mdc::InversePrimary().GetArgb(scheme),

		.secondary = Mdc::Secondary().GetArgb(scheme),
		.onSecondary = Mdc::OnSecondary().GetArgb(scheme),
		.secondaryContainer = Mdc::SecondaryContainer().GetArgb(scheme),
		.onSecondaryContainer = Mdc::OnSecondaryContainer().GetArgb(scheme),

		.tertiary = Mdc::Tertiary().GetArgb(scheme),
		.onTertiary = Mdc::OnTertiary().GetArgb(scheme),
		.tertiaryContainer = Mdc::TertiaryContainer().GetArgb(scheme),
		.onTertiaryContainer = Mdc::OnTertiaryContainer().GetArgb(scheme),

		.background = Mdc::Background().GetArgb(scheme),
		.onBackground = Mdc::OnBackground().GetArgb(scheme),
		.surface = Mdc::Surface().GetArgb(scheme),
		.surfaceDim = Mdc::SurfaceDim().GetArgb(scheme),
		.surfaceBright = Mdc::SurfaceBright().GetArgb(scheme),
		.surfaceContainerLowest = Mdc::SurfaceContainerLowest().GetArgb(scheme),
		.surfaceContainerLow = Mdc::SurfaceContainerLow().GetArgb(scheme),
		.surfaceContainer = Mdc::SurfaceContainer().GetArgb(scheme),
		.surfaceContainerHigh = Mdc::SurfaceContainerHigh().GetArgb(scheme),
		.surfaceContainerHighest = Mdc::SurfaceContainerHighest().GetArgb(scheme),
		.onSurface = Mdc::OnSurface().GetArgb(scheme),
		.onSurfaceVariant = Mdc::OnSurfaceVariant().GetArgb(scheme),

		.inverseSurface = Mdc::InverseSurface().GetArgb(scheme),
		.inverseOnSurface = Mdc::InverseOnSurface().GetArgb(scheme),

		.outline = Mdc::Outline().GetArgb(scheme),
		.outlineVariant = Mdc::OutlineVariant().GetArgb(scheme),

		.error = Mdc::Error().GetArgb(scheme),
		.onError = Mdc::OnError().GetArgb(scheme),
		.errorContainer = Mdc::ErrorContainer().GetArgb(scheme),
		.onErrorContainer = Mdc::OnErrorContainer().GetArgb(scheme),

		.shadow = Mdc::Shadow().GetArgb(scheme),
		.scrim = Mdc::Scrim().GetArgb(scheme),
	};
}

GeneratedPalette GeneratePalette(const PaletteRequest &request) {
	const auto t = BuildSchemeTokens(request);
	const auto highContrast = (request.contrastLevel >= 0.45);
	const auto textFloor = highContrast ? 6.0 : 4.5;
	const auto subTextFloor = highContrast ? 5.0 : 4.5;
	const auto iconFloor = highContrast ? 4.5 : 3.0;
	const auto bubbleSep = request.dark ? 0.11 : 0.07;
	const auto bubbleRoleFloor = highContrast
		? 4.5
		: (request.dark ? 3.2 : 2.6);

	const auto defaultChatBackground = request.dark
		? t.surfaceContainerLowest
		: t.surfaceContainer;

	const auto windowBg = t.surface;
	const auto windowBgOver = t.surfaceContainerHigh;
	const auto windowBgRipple = t.surfaceContainerHighest;

	const auto windowFg = EnsureContrast(t.onSurface, windowBg, textFloor);
	const auto windowFgOver = EnsureContrast(
		t.onSurface,
		windowBgOver,
		textFloor);
	const auto windowSubTextFg = EnsureContrast(
		t.onSurfaceVariant,
		windowBg,
		subTextFloor);
	const auto windowSubTextFgOver = EnsureContrast(
		t.onSurfaceVariant,
		windowBgOver,
		subTextFloor);
	const auto menuIconFg = EnsureContrast(
		t.onSurfaceVariant,
		windowBg,
		iconFloor);
	const auto menuIconFgOver = EnsureContrast(
		t.onSurface,
		windowBgOver,
		iconFloor);
	const auto menuFgDisabled = WithAlpha(windowSubTextFg, 0x7F);

	const auto activeButtonBg = t.primary;
	const auto activeButtonBgOver = BlendRgb(t.primary, t.onPrimary, 0.08);
	const auto activeButtonBgRipple = BlendRgb(t.primary, t.onPrimary, 0.16);
	const auto activeButtonFg = EnsureContrast(
		t.onPrimary,
		activeButtonBg,
		textFloor);
	const auto activeButtonFgOver = EnsureContrast(
		t.onPrimary,
		activeButtonBgOver,
		textFloor);
	const auto activeButtonSecondaryFg = EnsureContrast(
		BlendRgb(t.onPrimary, t.primaryContainer, 0.25),
		activeButtonBg,
		4.5);

	const auto activeTextFg = EnsureContrast(t.primary, windowBg, textFloor);
	const auto lightButtonBgOver = t.surfaceContainerHigh;
	const auto lightButtonBgRipple = t.surfaceContainerHighest;
	const auto lightButtonFgOver = EnsureContrast(
		t.primary,
		lightButtonBgOver,
		textFloor);

	const auto attentionFg = EnsureContrast(t.error, windowBg, textFloor);
	const auto attentionBgOver = CompositeOver(
		WithAlpha(t.errorContainer, 0xCC),
		windowBg);
	const auto attentionBgRipple = t.errorContainer;
	const auto attentionFgOver = EnsureContrast(
		t.onErrorContainer,
		attentionBgOver,
		textFloor);

	const auto dialogsBgActive = EnsureBgSupportsContrast(
		t.primaryContainer,
		textFloor,
		request.dark);
	const auto dialogsRippleBgActive = BlendRgb(
		t.primaryContainer,
		t.primary,
		0.14);
	const auto dialogsNameFgActive = EnsureContrast(
		t.onPrimaryContainer,
		dialogsBgActive,
		textFloor);
	const auto dialogsSubFgActive = EnsureContrast(
		BlendRgb(t.onPrimaryContainer, t.primaryContainer, 0.18),
		dialogsBgActive,
		4.5);
	const auto dialogsUnreadBgMuted = t.tertiary;
	const auto dialogsUnreadFg = EnsureContrastAgainstBoth(
		t.onPrimary,
		activeButtonBg,
		dialogsUnreadBgMuted,
		4.5);

	const auto sideBarBg = t.surfaceContainerLow;
	const auto sideBarBgActive = t.primaryContainer;
	const auto sideBarTextFg = EnsureContrast(
		t.onSurfaceVariant,
		sideBarBg,
		4.5);
	const auto sideBarIconFg = EnsureContrast(
		t.onSurfaceVariant,
		sideBarBg,
		iconFloor);
	const auto sideBarTextFgActive = EnsureContrast(
		t.onPrimaryContainer,
		sideBarBgActive,
		4.5);
	const auto sideBarIconFgActive = EnsureContrast(
		t.onPrimaryContainer,
		sideBarBgActive,
		iconFloor);

	const auto msgInBg = request.dark
		? t.surfaceContainerHigh
		: t.surfaceContainerLowest;
	const auto historyTextInFg = EnsureContrast(
		t.onSurface,
		msgInBg,
		textFloor);
	const auto msgInBgSelected = EnsureBubbleSelectedBg(
		t.secondaryContainer,
		msgInBg,
		EnsureContrast(t.onSecondaryContainer, t.secondaryContainer, textFloor),
		bubbleSep,
		textFloor,
		request.dark);
	const auto historyTextInFgSelected = EnsureContrast(
		t.onSecondaryContainer,
		msgInBgSelected,
		textFloor);

	const auto msgOutBg = EnsureBgSupportsContrast(
		t.primaryContainer,
		textFloor,
		request.dark);
	const auto historyTextOutFg = EnsureContrast(
		t.onPrimaryContainer,
		msgOutBg,
		textFloor);
	const auto rawMsgOutSelected = BlendRgb(
		t.primaryContainer,
		t.secondaryContainer,
		0.45);
	const auto msgOutBgSelected = EnsureBubbleSelectedBg(
		rawMsgOutSelected,
		msgOutBg,
		historyTextOutFg,
		bubbleSep,
		textFloor,
		request.dark);
	const auto historyTextOutFgSelected = EnsureContrast(
		t.onPrimaryContainer,
		msgOutBgSelected,
		textFloor);

	const auto historyLinkInFg = EnsureContrast(t.primary, msgInBg, textFloor);
	const auto historyLinkInFgSelected = EnsureContrast(
		t.primary,
		msgInBgSelected,
		bubbleRoleFloor);
	const auto msgInServiceFg = EnsureContrast(
		t.primary,
		msgInBg,
		bubbleRoleFloor);
	const auto msgInServiceFgSelected = EnsureContrast(
		t.primary,
		msgInBgSelected,
		bubbleRoleFloor);
	const auto msgInDateFg = EnsureContrast(
		t.onSurfaceVariant,
		msgInBg,
		bubbleRoleFloor);
	const auto msgInDateFgSelected = EnsureContrast(
		t.onSecondaryContainer,
		msgInBgSelected,
		bubbleRoleFloor);
	const auto msgInMonoFg = EnsureContrast(
		t.secondary,
		msgInBg,
		bubbleRoleFloor);
	const auto msgInMonoFgSelected = EnsureContrast(
		t.secondary,
		msgInBgSelected,
		bubbleRoleFloor);
	const auto msgInReplyBarColor = EnsureContrast(
		t.primary,
		msgInBg,
		bubbleRoleFloor);
	const auto msgInReplyBarSelColor = EnsureContrast(
		t.primary,
		msgInBgSelected,
		bubbleRoleFloor);

	const auto historyLinkOutFg = EnsureContrast(
		t.primary,
		msgOutBg,
		textFloor);
	const auto historyLinkOutFgSelected = EnsureContrast(
		t.primary,
		msgOutBgSelected,
		bubbleRoleFloor);
	const auto msgOutServiceFg = EnsureContrast(
		t.primary,
		msgOutBg,
		bubbleRoleFloor);
	const auto msgOutServiceFgSelected = EnsureContrast(
		t.primary,
		msgOutBgSelected,
		bubbleRoleFloor);
	const auto msgOutDateFg = EnsureContrast(
		t.onPrimaryContainer,
		msgOutBg,
		bubbleRoleFloor);
	const auto msgOutDateFgSelected = EnsureContrast(
		t.onPrimaryContainer,
		msgOutBgSelected,
		bubbleRoleFloor);
	const auto msgOutMonoFg = EnsureContrast(
		t.tertiary,
		msgOutBg,
		bubbleRoleFloor);
	const auto msgOutMonoFgSelected = EnsureContrast(
		t.tertiary,
		msgOutBgSelected,
		bubbleRoleFloor);
	const auto msgOutReplyBarColor = EnsureContrast(
		t.primary,
		msgOutBg,
		bubbleRoleFloor);
	const auto msgOutReplyBarSelColor = EnsureContrast(
		t.primary,
		msgOutBgSelected,
		bubbleRoleFloor);
	const auto historyOutIconFg = EnsureContrast(
		t.primary,
		msgOutBg,
		bubbleRoleFloor);
	const auto historyOutIconFgSelected = EnsureContrast(
		t.primary,
		msgOutBgSelected,
		bubbleRoleFloor);

	const auto historyFileInIconFg = EnsureContrast(
		msgInBg,
		activeButtonBg,
		iconFloor);
	const auto historyFileInIconFgSelected = EnsureContrast(
		msgInBgSelected,
		activeButtonBgRipple,
		iconFloor);
	const auto historyFileOutIconFg = EnsureContrast(
		msgOutBg,
		activeButtonBg,
		iconFloor);
	const auto historyFileOutIconFgSelected = EnsureContrast(
		msgOutBgSelected,
		activeButtonBgRipple,
		iconFloor);

	const auto toastBg = WithAlpha(t.inverseSurface, 0xEB);
	const auto toastFg = EnsureContrast(
		t.inverseOnSurface,
		CompositeOver(toastBg, windowBg),
		textFloor);
	const auto tooltipFg = EnsureContrast(
		t.onSurface,
		t.surfaceContainer,
		textFloor);
	const auto searchedMatchFg = EnsureContrast(
		t.onTertiaryContainer,
		t.tertiaryContainer,
		textFloor);
	const auto searchedCurrentMatchFg = EnsureContrast(
		t.onTertiary,
		t.tertiary,
		textFloor);

	const auto shadowFg = WithAlpha(t.shadow, 0x18);
	const auto scrollBarBg = WithAlpha(t.outline, 0x80);
	const auto scrollBarBgOver = WithAlpha(t.outline, 0xB8);
	const auto scrollBg = WithAlpha(t.outlineVariant, 0x40);
	const auto scrollBgOver = WithAlpha(t.outlineVariant, 0x66);

	const auto servicePillBase = request.dark
		? t.surfaceContainerHigh
		: t.inverseSurface;
	const auto msgServiceBg = WithAlpha(servicePillBase, 0xC4);
	const auto msgServiceBgSelected = WithAlpha(
		BlendRgb(servicePillBase, t.primary, 0.30),
		0xD4);
	const auto msgServiceFg = EnsureContrast(
		0xFFFFFFFFU,
		CompositeOver(msgServiceBg, defaultChatBackground),
		textFloor);

	const auto composeAreaBg = t.surfaceContainerLow;
	const auto composeAreaFg = EnsureContrast(
		t.onSurface,
		composeAreaBg,
		textFloor);
	const auto composeAreaFgService = EnsureContrast(
		t.onSurfaceVariant,
		composeAreaBg,
		subTextFloor);
	const auto titleFgActive = EnsureContrast(
		t.onSurface,
		t.surfaceContainerHigh,
		textFloor);
	const auto titleFg = EnsureContrast(
		t.onSurfaceVariant,
		t.surfaceContainer,
		subTextFloor);

	const auto mainMenuCloudBg = BlendRgb(
		dialogsBgActive,
		activeButtonBg,
		0.35);
	const auto mainMenuCloudFg = EnsureContrast(
		t.onPrimaryContainer,
		mainMenuCloudBg,
		textFloor);

	const auto callBarBg = dialogsBgActive;
	const auto callBarBgMuted = t.tertiaryContainer;
	const auto callBarFg = EnsureContrastAgainstBoth(
		dialogsNameFgActive,
		callBarBg,
		callBarBgMuted,
		textFloor);

	const auto botKbPrimaryBase = request.dark
		? t.primaryContainer
		: t.primary;

	auto overrides = std::vector<PaletteEntry>{
		{ "windowBg", windowBg },
		{ "windowFg", windowFg },
		{ "windowBgOver", windowBgOver },
		{ "windowBgRipple", windowBgRipple },
		{ "windowFgOver", windowFgOver },
		{ "windowSubTextFg", windowSubTextFg },
		{ "windowSubTextFgOver", windowSubTextFgOver },
		{ "windowBoldFg", windowFg },
		{ "windowBoldFgOver", windowFgOver },
		{ "windowBgActive", activeButtonBg },
		{ "windowFgActive", activeButtonFg },
		{ "windowActiveTextFg", activeTextFg },
		{ "windowShadowFg", t.shadow },
		{ "windowShadowFgFallback", t.outlineVariant },
		{ "shadowFg", shadowFg },
		{ "slideFadeOutShadowFg", t.shadow },

		{ "activeButtonBg", activeButtonBg },
		{ "activeButtonBgOver", activeButtonBgOver },
		{ "activeButtonBgRipple", activeButtonBgRipple },
		{ "activeButtonFg", activeButtonFg },
		{ "activeButtonFgOver", activeButtonFgOver },
		{ "activeButtonSecondaryFg", activeButtonSecondaryFg },
		{ "activeButtonSecondaryFgOver", activeButtonSecondaryFg },
		{ "activeLineFg", activeTextFg },
		{ "activeLineFgError", attentionFg },

		{ "lightButtonBg", windowBg },
		{ "lightButtonBgOver", lightButtonBgOver },
		{ "lightButtonBgRipple", lightButtonBgRipple },
		{ "lightButtonFg", activeTextFg },
		{ "lightButtonFgOver", lightButtonFgOver },

		{ "attentionButtonFg", attentionFg },
		{ "attentionButtonFgOver", attentionFgOver },
		{ "attentionButtonBgOver", attentionBgOver },
		{ "attentionButtonBgRipple", attentionBgRipple },

		{ "menuBg", t.surfaceContainer },
		{ "menuBgOver", windowBgOver },
		{ "menuBgRipple", windowBgRipple },
		{ "menuIconFg", menuIconFg },
		{ "menuIconFgOver", menuIconFgOver },
		{ "menuSubmenuArrowFg", windowFg },
		{ "menuFgDisabled", menuFgDisabled },
		{ "menuSeparatorFg", t.outlineVariant },

		{ "scrollBarBg", scrollBarBg },
		{ "scrollBarBgOver", scrollBarBgOver },
		{ "scrollBg", scrollBg },
		{ "scrollBgOver", scrollBgOver },

		{ "smallCloseIconFg", menuIconFg },
		{ "smallCloseIconFgOver", menuIconFgOver },

		{ "placeholderFg", windowSubTextFg },
		{ "placeholderFgActive", windowSubTextFgOver },
		{ "inputBorderFg", t.outline },
		{ "filterInputBorderFg", activeTextFg },
		{ "filterInputActiveBg", windowBg },
		{ "filterInputInactiveBg", t.surfaceContainer },
		{ "checkboxFg", menuIconFg },

		{ "botKbBg", t.surfaceContainer },
		{ "botKbDownBg", windowBgRipple },
		{ "botKbColor", windowFgOver },
		{ "botKbPrimaryBg", WithAlpha(botKbPrimaryBase, 0xCC) },
		{ "botKbInlinePrimaryBg", WithAlpha(botKbPrimaryBase, 0xB3) },

		{ "sliderBgInactive", t.outlineVariant },
		{ "sliderBgActive", activeButtonBg },

		{ "tooltipBg", t.surfaceContainer },
		{ "tooltipFg", tooltipFg },
		{ "tooltipBorderFg", t.outline },

		{ "titleBg", t.surfaceContainer },
		{ "titleBgActive", t.surfaceContainerHigh },
		{ "titleButtonBg", t.surfaceContainer },
		{ "titleButtonFg", titleFg },
		{ "titleButtonBgOver", windowBgOver },
		{ "titleButtonFgOver", titleFgActive },
		{ "titleButtonBgActive", t.surfaceContainerHigh },
		{ "titleButtonFgActive", titleFg },
		{ "titleButtonBgActiveOver", windowBgRipple },
		{ "titleButtonFgActiveOver", titleFgActive },
		{ "titleButtonCloseBg", t.surfaceContainer },
		{ "titleButtonCloseFg", titleFg },
		{ "titleButtonCloseBgActive", t.surfaceContainerHigh },
		{ "titleButtonCloseFgActive", titleFg },
		{ "titleFg", titleFg },
		{ "titleFgActive", titleFgActive },

		{ "cancelIconFg", menuIconFg },
		{ "cancelIconFgOver", menuIconFgOver },
		{ "boxBg", windowBg },
		{ "boxTextFg", windowFg },
		{ "boxTextFgError", attentionFg },
		{ "boxTitleFg", windowFg },
		{ "boxSearchBg", windowBg },
		{ "boxTitleAdditionalFg", windowSubTextFg },
		{ "boxTitleCloseFg", menuIconFg },
		{ "boxTitleCloseFgOver", menuIconFgOver },
		{ "boxDividerBg", t.surfaceContainer },
		{ "boxDividerFg", t.outlineVariant },
		{ "membersAboutLimitFg", windowSubTextFgOver },

		{ "contactsBg", windowBg },
		{ "contactsBgOver", windowBgOver },
		{ "contactsNameFg", windowFg },
		{ "contactsStatusFg", windowSubTextFg },
		{ "contactsStatusFgOver", windowSubTextFgOver },
		{ "contactsStatusFgOnline", activeTextFg },

		{ "introBg", windowBg },
		{ "introTitleFg", windowFg },
		{ "introDescriptionFg", windowSubTextFg },

		{ "dialogsMenuIconFg", menuIconFg },
		{ "dialogsMenuIconFgOver", menuIconFgOver },
		{ "dialogsBg", windowBg },
		{ "dialogsNameFg", windowFg },
		{ "dialogsChatIconFg", windowFg },
		{ "dialogsDateFg", windowSubTextFg },
		{ "dialogsTextFg", windowSubTextFg },
		{ "dialogsTextFgService", activeTextFg },
		{ "dialogsDraftFg", attentionFg },
		{ "dialogsVerifiedIconBg", activeButtonBg },
		{ "dialogsVerifiedIconFg", activeButtonFg },
		{ "dialogsSendingIconFg", windowSubTextFg },
		{ "dialogsSentIconFg", EnsureContrast(t.secondary, windowBg, 3.0) },
		{ "dialogsUnreadBg", activeButtonBg },
		{ "dialogsUnreadBgMuted", dialogsUnreadBgMuted },
		{ "dialogsUnreadFg", dialogsUnreadFg },
		{ "dialogsArchiveFg", windowFg },
		{ "dialogsOnlineBadgeFg", EnsureContrast(t.tertiary, windowBg, 3.0) },
		{ "dialogsScamFg", attentionFg },

		{ "dialogsBgOver", windowBgOver },
		{ "dialogsNameFgOver", windowFgOver },
		{ "dialogsChatIconFgOver", windowFgOver },
		{ "dialogsDateFgOver", windowSubTextFgOver },
		{ "dialogsTextFgOver", windowSubTextFgOver },
		{ "dialogsTextFgServiceOver", lightButtonFgOver },
		{
			"dialogsDraftFgOver",
			EnsureContrast(t.error, windowBgOver, textFloor),
		},
		{ "dialogsVerifiedIconBgOver", activeButtonBg },
		{ "dialogsVerifiedIconFgOver", activeButtonFg },
		{ "dialogsSendingIconFgOver", windowSubTextFgOver },
		{
			"dialogsSentIconFgOver",
			EnsureContrast(t.secondary, windowBgOver, 3.0),
		},
		{ "dialogsUnreadBgOver", activeButtonBg },
		{ "dialogsUnreadBgMutedOver", dialogsUnreadBgMuted },
		{ "dialogsUnreadFgOver", dialogsUnreadFg },
		{ "dialogsArchiveFgOver", windowFgOver },
		{
			"dialogsScamFgOver",
			EnsureContrast(t.error, windowBgOver, textFloor),
		},

		{ "dialogsBgActive", dialogsBgActive },
		{ "dialogsNameFgActive", dialogsNameFgActive },
		{ "dialogsChatIconFgActive", dialogsNameFgActive },
		{ "dialogsDateFgActive", dialogsSubFgActive },
		{ "dialogsTextFgActive", dialogsSubFgActive },
		{ "dialogsTextFgServiceActive", dialogsNameFgActive },
		{ "dialogsDraftFgActive", dialogsSubFgActive },
		{ "dialogsVerifiedIconBgActive", dialogsNameFgActive },
		{ "dialogsVerifiedIconFgActive", dialogsBgActive },
		{ "dialogsSendingIconFgActive", dialogsSubFgActive },
		{ "dialogsSentIconFgActive", dialogsNameFgActive },
		{ "dialogsUnreadBgActive", dialogsNameFgActive },
		{ "dialogsUnreadBgMutedActive", dialogsSubFgActive },
		{ "dialogsUnreadFgActive", dialogsBgActive },
		{ "dialogsOnlineBadgeFgActive", dialogsNameFgActive },
		{ "dialogsScamFgActive", dialogsSubFgActive },

		{ "dialogsRippleBg", windowBgRipple },
		{ "dialogsRippleBgActive", dialogsRippleBgActive },

		{ "searchedBarBg", t.surfaceContainer },
		{ "searchedBarFg", windowSubTextFgOver },
		{ "searchedTextMatchBg", t.tertiaryContainer },
		{ "searchedTextMatchFg", searchedMatchFg },
		{ "searchedTextCurrentMatchBg", t.tertiary },
		{ "searchedTextCurrentMatchFg", searchedCurrentMatchFg },

		{ "topBarBg", windowBg },
		{ "emojiPanBg", windowBg },
		{ "emojiPanCategories", t.surfaceContainerLow },
		{ "emojiPanHeaderFg", windowSubTextFg },
		{ "emojiPanHeaderBg", WithAlpha(t.surfaceContainerLow, 0xF2) },
		{ "emojiIconFg", menuIconFg },
		{ "emojiSubIconFgActive", windowFg },

		{ "historyTextInFg", historyTextInFg },
		{ "historyTextInFgSelected", historyTextInFgSelected },
		{ "historyTextOutFg", historyTextOutFg },
		{ "historyTextOutFgSelected", historyTextOutFgSelected },
		{ "historyLinkInFg", historyLinkInFg },
		{ "historyLinkInFgSelected", historyLinkInFgSelected },
		{ "historyLinkOutFg", historyLinkOutFg },
		{ "historyLinkOutFgSelected", historyLinkOutFgSelected },
		{ "historyFileNameInFg", historyTextInFg },
		{ "historyFileNameInFgSelected", historyTextInFgSelected },
		{ "historyFileNameOutFg", historyTextOutFg },
		{ "historyFileNameOutFgSelected", historyTextOutFgSelected },
		{ "historyOutIconFg", historyOutIconFg },
		{ "historyOutIconFgSelected", historyOutIconFgSelected },
		{ "historySendingOutIconFg", msgOutDateFg },
		{ "historySendingInIconFg", msgInDateFg },
		{ "historyUnreadBarBg", t.surfaceContainerLow },
		{ "historyUnreadBarBorder", shadowFg },
		{
			"historyUnreadBarFg",
			EnsureContrast(t.primary, t.surfaceContainerLow, textFloor),
		},
		{ "historyPeerArchiveUserpicBg", t.tertiary },

		{ "historyScrollBarBg", scrollBarBg },
		{ "historyScrollBarBgOver", scrollBarBgOver },
		{ "historyScrollBg", scrollBg },
		{ "historyScrollBgOver", scrollBgOver },

		{ "msgInBg", msgInBg },
		{ "msgInBgSelected", msgInBgSelected },
		{ "msgOutBg", msgOutBg },
		{ "msgOutBgSelected", msgOutBgSelected },
		{ "msgSelectOverlay", WithAlpha(t.primary, 0x4C) },
		{ "msgStickerOverlay", WithAlpha(t.primary, 0x7F) },
		{ "msgInServiceFg", msgInServiceFg },
		{ "msgInServiceFgSelected", msgInServiceFgSelected },
		{ "msgOutServiceFg", msgOutServiceFg },
		{ "msgOutServiceFgSelected", msgOutServiceFgSelected },
		{ "msgInShadow", WithAlpha(t.shadow, 0x24) },
		{ "msgInShadowSelected", WithAlpha(t.shadow, 0x28) },
		{ "msgOutShadow", WithAlpha(t.shadow, 0x24) },
		{ "msgOutShadowSelected", WithAlpha(t.shadow, 0x28) },
		{ "msgInDateFg", msgInDateFg },
		{ "msgInDateFgSelected", msgInDateFgSelected },
		{ "msgOutDateFg", msgOutDateFg },
		{ "msgOutDateFgSelected", msgOutDateFgSelected },
		{ "msgServiceFg", msgServiceFg },
		{ "msgServiceBg", msgServiceBg },
		{ "msgServiceBgSelected", msgServiceBgSelected },
		{ "msgInReplyBarColor", msgInReplyBarColor },
		{ "msgInReplyBarSelColor", msgInReplyBarSelColor },
		{ "msgOutReplyBarColor", msgOutReplyBarColor },
		{ "msgOutReplyBarSelColor", msgOutReplyBarSelColor },
		{ "msgImgReplyBarColor", msgServiceFg },
		{ "msgInMonoFg", msgInMonoFg },
		{ "msgOutMonoFg", msgOutMonoFg },
		{ "msgInMonoFgSelected", msgInMonoFgSelected },
		{ "msgOutMonoFgSelected", msgOutMonoFgSelected },
		{ "msgDateImgFg", msgServiceFg },

		{ "msgFileThumbLinkInFg", historyLinkInFg },
		{ "msgFileThumbLinkInFgSelected", historyLinkInFgSelected },
		{ "msgFileThumbLinkOutFg", historyLinkOutFg },
		{ "msgFileThumbLinkOutFgSelected", historyLinkOutFgSelected },
		{ "msgFileInBg", activeButtonBg },
		{ "msgFileInBgOver", activeButtonBgOver },
		{ "msgFileInBgSelected", activeButtonBgRipple },
		{ "msgFileOutBg", activeButtonBg },
		{ "msgFileOutBgSelected", activeButtonBgRipple },

		{ "historyFileInIconFg", historyFileInIconFg },
		{ "historyFileInIconFgSelected", historyFileInIconFgSelected },
		{ "historyFileInRadialFg", historyFileInIconFg },
		{ "historyFileInRadialFgSelected", historyFileInIconFgSelected },
		{ "historyFileOutIconFg", historyFileOutIconFg },
		{ "historyFileOutIconFgSelected", historyFileOutIconFgSelected },
		{ "historyFileOutRadialFg", historyFileOutIconFg },
		{ "historyFileOutRadialFgSelected", historyFileOutIconFgSelected },
		{ "historyFileThumbIconFg", historyFileInIconFg },
		{ "historyFileThumbIconFgSelected", historyFileInIconFgSelected },
		{ "historyFileThumbRadialFg", historyFileInIconFg },
		{ "historyFileThumbRadialFgSelected", historyFileInIconFgSelected },
		{ "historyVideoMessageProgressFg", msgServiceFg },

		{ "msgWaveformInActive", msgInReplyBarColor },
		{ "msgWaveformInActiveSelected", msgInReplyBarSelColor },
		{ "msgWaveformInInactive", t.outlineVariant },
		{ "msgWaveformInInactiveSelected", t.outline },
		{ "msgWaveformOutActive", msgOutReplyBarColor },
		{ "msgWaveformOutActiveSelected", msgOutReplyBarSelColor },
		{
			"msgWaveformOutInactive",
			BlendRgb(msgOutBg, msgOutReplyBarColor, 0.35),
		},
		{
			"msgWaveformOutInactiveSelected",
			BlendRgb(msgOutBgSelected, msgOutReplyBarSelColor, 0.35),
		},

		{ "msgBotKbIconFg", msgServiceFg },
		{ "mediaInFg", msgInDateFg },
		{ "mediaInFgSelected", msgInDateFgSelected },
		{ "mediaOutFg", msgOutDateFg },
		{ "mediaOutFgSelected", msgOutDateFgSelected },

		{ "toastBg", toastBg },
		{ "toastFg", toastFg },

		{ "historyToDownBg", t.surfaceContainer },
		{ "historyToDownBgOver", windowBgOver },
		{ "historyToDownBgRipple", windowBgRipple },
		{ "historyToDownFg", menuIconFg },
		{ "historyToDownFgOver", menuIconFgOver },

		{ "historyComposeAreaBg", composeAreaBg },
		{ "historyComposeAreaFg", composeAreaFg },
		{ "historyComposeAreaFgService", composeAreaFgService },
		{ "historyComposeIconFg", menuIconFg },
		{ "historyComposeIconFgOver", menuIconFgOver },
		{
			"historySendIconFg",
			EnsureContrast(t.primary, composeAreaBg, iconFloor),
		},
		{
			"historySendIconFgOver",
			EnsureContrast(t.primary, composeAreaBg, textFloor),
		},
		{ "historyPinnedBg", composeAreaBg },
		{ "historyReplyBg", composeAreaBg },
		{
			"historyReplyIconFg",
			EnsureContrast(t.primary, composeAreaBg, iconFloor),
		},
		{ "historyReplyCancelFg", menuIconFg },
		{ "historyReplyCancelFgOver", menuIconFgOver },

		{ "historyComposeButtonBg", composeAreaBg },
		{ "historyComposeButtonBgOver", windowBgOver },
		{ "historyComposeButtonBgRipple", windowBgRipple },

		{ "overviewCheckBgActive", activeButtonBg },
		{ "overviewCheckBorder", windowBg },
		{ "overviewCheckFgActive", activeButtonFg },
		{ "overviewPhotoSelectOverlay", WithAlpha(t.primary, 0x33) },

		{ "profileStatusFgOver", windowSubTextFgOver },
		{ "profileVerifiedCheckBg", activeButtonBg },
		{ "profileVerifiedCheckFg", activeButtonFg },
		{ "profileAdminStartFg", activeTextFg },

		{ "notificationsBoxMonitorFg", windowFg },
		{ "notificationsBoxScreenBg", dialogsBgActive },
		{ "notificationSampleUserpicFg", activeButtonBg },
		{ "notificationSampleCloseFg", windowSubTextFg },
		{ "notificationSampleTextFg", windowSubTextFg },
		{ "notificationSampleNameFg", windowSubTextFgOver },

		{ "mainMenuBg", windowBg },
		{ "mainMenuCoverBg", dialogsBgActive },
		{ "mainMenuCloudFg", mainMenuCloudFg },
		{ "mainMenuCloudBg", mainMenuCloudBg },

		{ "mediaPlayerBg", windowBg },
		{ "mediaPlayerActiveFg", activeButtonBg },
		{ "mediaPlayerInactiveFg", t.outlineVariant },
		{ "mediaPlayerDisabledFg", t.secondaryContainer },

		{ "mediaviewFileBg", windowBg },
		{ "mediaviewFileNameFg", windowFg },
		{ "mediaviewFileSizeFg", windowSubTextFg },
		{ "mediaviewSaveMsgBg", toastBg },
		{ "mediaviewSaveMsgFg", toastFg },

		{ "notificationBg", windowBg },

		{ "callBarBg", callBarBg },
		{ "callBarMuteRipple", dialogsRippleBgActive },
		{ "callBarBgMuted", callBarBgMuted },
		{ "callBarFg", callBarFg },

		{ "importantTooltipBg", toastBg },
		{ "importantTooltipFg", toastFg },
		{ "spellUnderline", WithAlpha(attentionFg, 0xA0) },

		{ "sideBarBg", sideBarBg },
		{ "sideBarBgActive", sideBarBgActive },
		{ "sideBarBgRipple", windowBgRipple },
		{ "sideBarTextFg", sideBarTextFg },
		{ "sideBarTextFgActive", sideBarTextFgActive },
		{ "sideBarIconFg", sideBarIconFg },
		{ "sideBarIconFgActive", sideBarIconFgActive },
		{ "sideBarBadgeBg", activeButtonBg },
		{ "sideBarBadgeBgActive", activeButtonBg },
		{ "sideBarBadgeBgMuted", dialogsUnreadBgMuted },
		{ "sideBarBadgeBgMutedActive", activeButtonBg },
		{ "sideBarBadgeFg", dialogsUnreadFg },

		{ "rankUserFg", windowSubTextFg },
		{ "dialogsMentionIconFg", activeTextFg },
		{ "dialogsReactionIconFg", attentionFg },
		{ "dialogsPollIconFg", EnsureContrast(t.tertiary, windowBg, 3.0) },
	};

	return {
		.tokens = t,
		.defaultChatBackground = defaultChatBackground,
		.overrides = std::move(overrides),
	};
}

const std::vector<std::string_view> &ProtectedSemanticKeys() {
	static const auto keys = std::vector<std::string_view>{
		"historyPeer1NameFg",
		"historyPeer1NameFgSelected",
		"historyPeer1UserpicBg",
		"historyPeer1UserpicBg2",
		"historyPeer2NameFg",
		"historyPeer2NameFgSelected",
		"historyPeer2UserpicBg",
		"historyPeer2UserpicBg2",
		"historyPeer3NameFg",
		"historyPeer3NameFgSelected",
		"historyPeer3UserpicBg",
		"historyPeer3UserpicBg2",
		"historyPeer4NameFg",
		"historyPeer4NameFgSelected",
		"historyPeer4UserpicBg",
		"historyPeer4UserpicBg2",
		"historyPeer5NameFg",
		"historyPeer5NameFgSelected",
		"historyPeer5UserpicBg",
		"historyPeer5UserpicBg2",
		"historyPeer6NameFg",
		"historyPeer6NameFgSelected",
		"historyPeer6UserpicBg",
		"historyPeer6UserpicBg2",
		"historyPeer7NameFg",
		"historyPeer7NameFgSelected",
		"historyPeer7UserpicBg",
		"historyPeer7UserpicBg2",
		"historyPeer8NameFg",
		"historyPeer8NameFgSelected",
		"historyPeer8UserpicBg",
		"historyPeer8UserpicBg2",
		"historyPeerSavedMessagesBg",
		"historyPeerSavedMessagesBg2",

		"msgFile1Bg",
		"msgFile1BgDark",
		"msgFile1BgOver",
		"msgFile1BgSelected",
		"msgFile2Bg",
		"msgFile2BgDark",
		"msgFile2BgOver",
		"msgFile2BgSelected",
		"msgFile3Bg",
		"msgFile3BgDark",
		"msgFile3BgOver",
		"msgFile3BgSelected",
		"msgFile4Bg",
		"msgFile4BgDark",
		"msgFile4BgOver",
		"msgFile4BgSelected",
		"mediaviewFileRedCornerFg",
		"mediaviewFileYellowCornerFg",
		"mediaviewFileGreenCornerFg",
		"mediaviewFileBlueCornerFg",

		"settingsIconBg1",
		"settingsIconBg2",
		"settingsIconBg3",
		"settingsIconBg4",
		"settingsIconBg5",
		"settingsIconBg6",
		"settingsIconBg8",
		"settingsIconBgArchive",
		"settingsIconFg",

		"premiumButtonBg1",
		"premiumButtonBg2",
		"premiumButtonBg3",
		"premiumButtonFg",
		"premiumIconBg1",
		"premiumIconBg2",
		"premiumIconBg3",
		"stickerPanPremium1",
		"stickerPanPremium2",

		"creditsBg1",
		"creditsBg2",
		"creditsBg3",
		"creditsFg",
		"creditsStroke",

		"callIconBg",
		"callIconFg",
		"callIconBgActive",
		"callIconFgActive",
		"callIconActiveRipple",
		"callAnswerBg",
		"callAnswerRipple",
		"callAnswerBgOuter",
		"callHangupBg",
		"callHangupRipple",
		"callMuteRipple",
		"callArrowFg",
		"callArrowMissedFg",
		"historyCallArrowInFg",
		"historyCallArrowInFgSelected",
		"historyCallArrowMissedInFg",
		"historyCallArrowMissedInFgSelected",
		"historyCallArrowOutFg",
		"historyCallArrowOutFgSelected",
		"groupCallIconFg",
		"groupCallLive1",
		"groupCallLive2",
		"groupCallMuted1",
		"groupCallMuted2",
		"groupCallLeaveBg",
		"groupCallLeaveBgRipple",
		"groupCallMemberActiveIcon",
		"groupCallMemberMutedIcon",

		"botKbSuccessBg",
		"botKbDangerBg",
		"botKbInlineSuccessBg",
		"botKbInlineDangerBg",

		"boxTextFgGood",
		"secretChatFg",
		"paymentsTipActive",
		"rankAdminFg",
		"rankOwnerFg",
		"statisticsChartLineBlue",
		"statisticsChartLineGreen",
		"statisticsChartLineRed",
		"statisticsChartLineGolden",
		"statisticsChartLineLightblue",
		"statisticsChartLineLightgreen",
		"statisticsChartLineOrange",
		"statisticsChartLineIndigo",
		"statisticsChartLinePurple",
		"statisticsChartLineCyan",
		"youtubePlayIconBg",
		"mapPointDrop",
		"mapPointDot",
	};
	return keys;
}

bool IsProtectedSemanticKey(std::string_view key) {
	return ProtectedKeySet().find(key) != ProtectedKeySet().end();
}

double ContrastRatio(Argb foreground, Argb background) {
	const auto opaqueBg = OpaqueSeed(background);
	const auto compositedFg = CompositeOver(foreground, opaqueBg);
	const auto l1 = RelativeLuminance(compositedFg);
	const auto l2 = RelativeLuminance(opaqueBg);
	const auto brightest = std::max(l1, l2);
	const auto darkest = std::min(l1, l2);
	return (brightest + 0.05) / (darkest + 0.05);
}

std::vector<Argb> ExtractSeedColorsFromPixels(
		const std::vector<Argb> &pixels,
		int maxColors,
		int desired) {
	if (pixels.empty() || maxColors <= 0 || desired <= 0) {
		return {};
	}
	auto visiblePixels = std::vector<Argb>();
	visiblePixels.reserve(pixels.size());
	for (const auto pixel : pixels) {
		if (ChannelA(pixel) > 0) {
			visiblePixels.push_back(OpaqueSeed(pixel));
		}
	}
	if (visiblePixels.empty()) {
		return {};
	}
	const auto clampedMax = static_cast<uint16_t>(
		std::clamp(maxColors, 1, 256));
	const auto quantized = material_color_utilities::QuantizeCelebi(
		visiblePixels,
		clampedMax);
	if (quantized.color_to_count.empty()) {
		return {};
	}
	auto options = material_color_utilities::ScoreOptions();
	options.desired = static_cast<size_t>(desired);
	options.fallback_color_argb = 0;
	options.filter = true;
	auto ranked = material_color_utilities::RankedSuggestions(
		quantized.color_to_count,
		options);
	if (ranked.empty()
		|| (ranked.size() == 1 && ranked.front() == Argb(0))) {
		return {};
	}
	return ranked;
}

std::optional<Argb> QuantizeWallpaperSeed(
		const std::vector<Argb> &pixels,
		int maxColors) {
	const auto suggestions = ExtractSeedColorsFromPixels(
		pixels,
		maxColors,
		kDefaultWallpaperSuggestionCount);
	if (suggestions.empty()) {
		return std::nullopt;
	}
	return suggestions.front();
}

} // namespace WiredGram::MaterialYou
