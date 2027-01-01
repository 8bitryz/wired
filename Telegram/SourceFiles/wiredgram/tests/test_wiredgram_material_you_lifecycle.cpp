/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_material_you_controller.h"

#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_material_you_settings.h"
#include "wiredgram/wiredgram_os_appearance.h"

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>

#include <memory>
#include <optional>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::Settings;
using namespace WiredGram::MaterialYou;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

class FakeOsAppearanceProvider final : public OsAppearanceProvider {
public:
	explicit FakeOsAppearanceProvider(OsAppearanceSnapshot initial = {});

	[[nodiscard]] OsAppearanceSnapshot current() const override;
	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override;

	void emitSnapshot(OsAppearanceSnapshot snapshot);

private:
	OsAppearanceSnapshot _current;
	rpl::event_stream<OsAppearanceSnapshot> _changes;

};

struct AppliedRecord {
	PaletteRequest request;
	GeneratedPalette generated;
};

class FakeThemeHost final : public ThemeHost {
public:
	explicit FakeThemeHost(bool initialNightMode = false);

	[[nodiscard]] bool isNightMode() const override;
	void applyMaterialYouPalette(
		const GeneratedPalette &generated,
		const PaletteRequest &request) override;
	void restoreEmbeddedTheme(bool nightMode) override;

	void setNightMode(bool nightMode);
	[[nodiscard]] const std::vector<AppliedRecord> &applied() const;
	[[nodiscard]] const std::vector<bool> &restoredPolarities() const;

private:
	bool _nightMode = false;
	std::vector<AppliedRecord> _applied;
	std::vector<bool> _restoredPolarities;

};

FakeOsAppearanceProvider::FakeOsAppearanceProvider(
	OsAppearanceSnapshot initial)
: _current(initial) {
}

OsAppearanceSnapshot FakeOsAppearanceProvider::current() const {
	return _current;
}

rpl::producer<OsAppearanceSnapshot> FakeOsAppearanceProvider::changes() const {
	return _changes.events();
}

void FakeOsAppearanceProvider::emitSnapshot(OsAppearanceSnapshot snapshot) {
	_current = snapshot;
	_changes.fire(std::move(snapshot));
}

FakeThemeHost::FakeThemeHost(bool initialNightMode)
: _nightMode(initialNightMode) {
}

bool FakeThemeHost::isNightMode() const {
	return _nightMode;
}

void FakeThemeHost::applyMaterialYouPalette(
		const GeneratedPalette &generated,
		const PaletteRequest &request) {
	_applied.push_back({
		.request = request,
		.generated = generated,
	});
}

void FakeThemeHost::restoreEmbeddedTheme(bool nightMode) {
	_restoredPolarities.push_back(nightMode);
}

void FakeThemeHost::setNightMode(bool nightMode) {
	_nightMode = nightMode;
}

const std::vector<AppliedRecord> &FakeThemeHost::applied() const {
	return _applied;
}

const std::vector<bool> &FakeThemeHost::restoredPolarities() const {
	return _restoredPolarities;
}

[[nodiscard]] QString CheckThemeAndWallpaperPrecedence() {
	const auto stock = ThemeOrigin{ .embeddedPath = true };
	const auto local = ThemeOrigin{ .embeddedPath = false };
	const auto cloud = ThemeOrigin{ .embeddedPath = true, .cloud = true };
	return FirstFailure({
		ExpectTrue("stock theme keeps dynamic colors", !stock.external()),
		ExpectTrue("local import takes precedence", local.external()),
		ExpectTrue("cloud id takes precedence over path", cloud.external()),
		ExpectTrue(
			"default wallpaper gets tint",
			stock.usesEmbeddedPaper(true, false)),
		ExpectTrue(
			"stock theme wallpaper gets tint",
			stock.usesEmbeddedPaper(false, true)),
		ExpectTrue(
			"customized wallpaper stays untouched",
			!stock.usesEmbeddedPaper(false, false)),
		ExpectTrue(
			"local theme wallpaper stays untouched",
			!local.usesEmbeddedPaper(false, true)),
		ExpectTrue(
			"cloud theme wallpaper stays untouched",
			!cloud.usesEmbeddedPaper(false, true)),
	});
}

[[nodiscard]] QString CheckStartupDisabledNoop() {
	auto settings = Settings();
	auto fakeProvider = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto service = AppearanceService(settings, std::move(fakeProvider));
	auto hostOwned = std::make_unique<FakeThemeHost>(true);
	auto *host = hostOwned.get();
	auto controller = MaterialYouController(service, std::move(hostOwned));

	controller.start();

	return FirstFailure({
		ExpectTrue("controller marked started", controller.started()),
		ExpectTrue("disabled by default", !controller.enabled()),
		ExpectTrue("startup does not apply palette when disabled", host->applied().empty()),
		ExpectTrue("startup does not restore theme when disabled", host->restoredPolarities().empty()),
		ExpectTrue("appliedRequest empty when disabled", !controller.appliedRequest().has_value()),
		ExpectTrue("host night mode preserved", controller.darkMode()),
		ExpectTrue(
			"activeSeed still reflects live OS accent for status row",
			controller.activeSeed().seedArgb == 0xFF4C8DF6U
				&& controller.activeSeed().statusLabel == u"System accent"_q),
	});
}

[[nodiscard]] QString CheckStartupCachedSeedAndRevalidation() {
	auto settings = Settings();
	auto matSettings = MaterialYouSettings(settings);
	matSettings.setEnabled(true);
	matSettings.setSource(SeedSource::DesktopWallpaper);
	matSettings.setCachedSeedArgb(0xFFE09F3EU);

	auto fakeProvider = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto service = AppearanceService(settings, std::move(fakeProvider));
	auto hostOwned = std::make_unique<FakeThemeHost>(true);
	auto *host = hostOwned.get();
	auto controller = MaterialYouController(service, std::move(hostOwned));

	controller.start();
	const auto countAfterStart = host->applied().size();
	const auto startSeed = controller.activeSeed();
	const auto usingCacheAtStart = controller.usingStartupCachedSeed();

	controller.start();
	const auto countAfterSecondStart = host->applied().size();

	controller.finishStartupWallpaperCheck(0xFFE09F3EU);
	const auto countAfterMatchingWallpaper = host->applied().size();
	const auto afterMatchSeed = controller.activeSeed();
	const auto usingCacheAfterMatch = controller.usingStartupCachedSeed();

	controller.setWallpaperSeedArgb(0xFF2EA8A1U);
	const auto countAfterDifferentWallpaper = host->applied().size();
	const auto cachedAfterDifferent = matSettings.cachedSeedArgb();

	auto settingsFallback = Settings();
	auto matFallback = MaterialYouSettings(settingsFallback);
	matFallback.setEnabled(true);
	matFallback.setSource(SeedSource::DesktopWallpaper);
	matFallback.setCachedSeedArgb(0xFFE09F3EU);
	auto fallbackProvider = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto fallbackService = AppearanceService(
		settingsFallback,
		std::move(fallbackProvider));
	auto fallbackHostOwned = std::make_unique<FakeThemeHost>(false);
	auto *fallbackHost = fallbackHostOwned.get();
	auto fallbackController = MaterialYouController(
		fallbackService,
		std::move(fallbackHostOwned));

	fallbackController.start();
	fallbackController.finishStartupWallpaperCheck(std::nullopt);

	return FirstFailure({
		ExpectTrue("startup applied cached seed synchronously", countAfterStart == 1),
		ExpectTrue("second start call is idempotent", countAfterSecondStart == 1),
		ExpectTrue(
			"startup seed uses cached wallpaper seed in dark mode",
			host->applied()[0].request == PaletteRequest{
				.seed = 0xFFE09F3EU,
				.dark = true,
				.contrastLevel = kNormalContrastLevel,
			}),
		ExpectTrue(
			"startup status reports Desktop wallpaper fromCache",
			usingCacheAtStart
				&& startSeed.fromCache
				&& startSeed.seedArgb == 0xFFE09F3EU
				&& startSeed.statusLabel == u"Desktop wallpaper"_q),
		ExpectTrue(
			"matching wallpaper skips redundant repaint",
			countAfterMatchingWallpaper == 1),
		ExpectTrue(
			"matching wallpaper clears fromCache flag",
			!usingCacheAfterMatch
				&& !afterMatchSeed.fromCache
				&& afterMatchSeed.seedArgb == 0xFFE09F3EU),
		ExpectTrue(
			"different wallpaper repaints once",
			countAfterDifferentWallpaper == 2
				&& host->applied()[1].request.seed == 0xFF2EA8A1U),
		ExpectTrue(
			"different wallpaper updates cachedSeedArgb",
			cachedAfterDifferent == std::optional<Argb>(0xFF2EA8A1U)),
		ExpectTrue(
			"failed startup wallpaper falls back to OS accent",
			fallbackHost->applied().size() == 2
				&& fallbackHost->applied()[1].request.seed == 0xFF4C8DF6U
				&& !fallbackController.usingStartupCachedSeed()
				&& fallbackController.activeSeed().isFallback
				&& fallbackController.activeSeed().statusLabel
					== u"Fallback: System accent"_q
				&& matFallback.cachedSeedArgb()
					== std::optional<Argb>(0xFF4C8DF6U)),
	});
}

[[nodiscard]] QString CheckToggleOnOffPreservesDayAndNightPolarity() {
	auto settings = Settings();
	auto fakeProvider = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto service = AppearanceService(settings, std::move(fakeProvider));
	auto hostOwned = std::make_unique<FakeThemeHost>(false);
	auto *host = hostOwned.get();
	auto controller = MaterialYouController(service, std::move(hostOwned));

	controller.start();

	controller.setEnabled(true);
	const auto dayOnRequest = controller.appliedRequest();
	const auto dayCached = controller.settings().cachedSeedArgb();

	controller.setEnabled(false);
	const auto dayOffRestored = host->restoredPolarities();
	const auto dayOffNightMode = host->isNightMode();

	host->setNightMode(true);
	controller.setDarkMode(true);
	controller.setEnabled(true);
	const auto nightOnRequest = controller.appliedRequest();

	controller.setEnabled(false);
	const auto nightOffRestored = host->restoredPolarities();
	const auto nightOffNightMode = host->isNightMode();

	controller.setEnabled(true);
	const auto restoresBeforeExternal = host->restoredPolarities().size();
	controller.disableForExternalTheme();
	const auto appliesAfterExternal = host->applied().size();
	controller.setDarkMode(false);
	controller.setCustomSeedArgb(0xFF628B99U);
	controller.setSource(SeedSource::CustomColor);
	const auto restoresAfterExternal = host->restoredPolarities().size();

	return FirstFailure({
		ExpectTrue(
			"toggle on in Day mode applies light palette",
			dayOnRequest == std::optional<PaletteRequest>(PaletteRequest{
				.seed = 0xFF4C8DF6U,
				.dark = false,
				.contrastLevel = kNormalContrastLevel,
			})),
		ExpectTrue(
			"toggle on persists cachedSeedArgb",
			dayCached == std::optional<Argb>(0xFF4C8DF6U)),
		ExpectTrue(
			"toggle off in Day mode restores embedded Day theme",
			dayOffRestored.size() == 1 && !dayOffRestored[0] && !dayOffNightMode),
		ExpectTrue(
			"toggle on in Night mode applies dark palette",
			nightOnRequest == std::optional<PaletteRequest>(PaletteRequest{
				.seed = 0xFF4C8DF6U,
				.dark = true,
				.contrastLevel = kNormalContrastLevel,
			})),
		ExpectTrue(
			"toggle off in Night mode restores embedded Night theme without flipping Night Mode",
			nightOffRestored.size() == 2 && nightOffRestored[1] && nightOffNightMode),
		ExpectTrue(
			"disableForExternalTheme disables Material You without restoring embedded theme",
			!controller.enabled()
				&& !controller.appliedRequest().has_value()
				&& restoresBeforeExternal == restoresAfterExternal),
		ExpectTrue(
			"external theme survives polarity and seed changes",
			host->applied().size() == appliesAfterExternal
				&& !ReadMaterialYouSettings(settings).enabled),
	});
}

[[nodiscard]] QString CheckLiveNightModeOsAccentHighContrastAndQtHighlight() {
	auto settings = Settings();
	auto matSettings = MaterialYouSettings(settings);
	matSettings.setEnabled(true);

	auto fakeProviderOwned = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto *fakeProvider = fakeProviderOwned.get();
	auto service = AppearanceService(settings, std::move(fakeProviderOwned));
	auto hostOwned = std::make_unique<FakeThemeHost>(false);
	auto *host = hostOwned.get();
	auto controller = MaterialYouController(service, std::move(hostOwned));

	auto observedSeeds = std::vector<ResolvedSeed>();
	auto lifetime = rpl::lifetime();
	controller.activeSeedValue(
	) | rpl::on_next([&](const ResolvedSeed &seed) {
		observedSeeds.push_back(seed);
	}, lifetime);

	controller.start();
	const auto lightSurface = host->applied().back().generated.tokens.surface;

	host->setNightMode(true);
	controller.setDarkMode(true);
	const auto darkSurface = host->applied().back().generated.tokens.surface;
	const auto darkRequest = host->applied().back().request;

	host->setNightMode(false);
	controller.setDarkMode(false);
	const auto restoredLightRequest = host->applied().back().request;

	fakeProvider->emitSnapshot({
		.accentArgb = Argb(0xFFE5735AU),
		.highContrast = false,
	});
	const auto normalContrastTokens = host->applied().back().generated.tokens;
	const auto cachedAfterAccent = matSettings.cachedSeedArgb();

	fakeProvider->emitSnapshot({
		.accentArgb = Argb(0xFFE5735AU),
		.highContrast = true,
	});
	const auto highContrastRequest = host->applied().back().request;
	const auto highContrastTokens = host->applied().back().generated.tokens;

	controller.setQtHighlightArgb(0xFF2EA8A1U);
	const auto countBeforeOsUnset = host->applied().size();
	fakeProvider->emitSnapshot({
		.accentArgb = std::nullopt,
		.highContrast = false,
	});
	const auto qtFallbackRequest = host->applied().back().request;
	const auto qtFallbackSeed = controller.activeSeed();
	const auto cachedAfterQtFallback = matSettings.cachedSeedArgb();

	controller.setQtHighlightArgb(0xFF7B6CE6U);
	const auto qtUpdatedRequest = host->applied().back().request;
	const auto cachedAfterQtUpdate = matSettings.cachedSeedArgb();

	controller.setQtHighlightArgb(std::nullopt);
	const auto greenFallbackRequest = host->applied().back().request;
	const auto greenFallbackSeed = controller.activeSeed();
	const auto cachedAfterGreen = matSettings.cachedSeedArgb();

	const auto redChannel = [](Argb c) {
		return int((c >> 16) & 0xFFU);
	};

	return FirstFailure({
		ExpectTrue(
			"Night Mode toggle switches to dark palette immediately",
			darkRequest.dark
				&& darkRequest.seed == 0xFF4C8DF6U
				&& redChannel(darkSurface) < redChannel(lightSurface)),
		ExpectTrue(
			"Day Mode toggle returns to light palette immediately",
			!restoredLightRequest.dark
				&& restoredLightRequest.seed == 0xFF4C8DF6U),
		ExpectTrue(
			"live OS accent updates palette and cachedSeedArgb",
			cachedAfterAccent == std::optional<Argb>(0xFFE5735AU)),
		ExpectTrue(
			"live high-contrast updates contrastLevel to 0.5 with stronger contrast",
			highContrastRequest.contrastLevel == kHighContrastLevel
				&& ContrastRatio(
					highContrastTokens.onSurfaceVariant,
					highContrastTokens.surface)
					> ContrastRatio(
						normalContrastTokens.onSurfaceVariant,
						normalContrastTokens.surface)),
		ExpectTrue(
			"setting Qt highlight while OS accent active causes no extra repaint",
			countBeforeOsUnset == 5),
		ExpectTrue(
			"missing OS accent falls back to Qt highlight",
			qtFallbackRequest.seed == 0xFF2EA8A1U
				&& qtFallbackSeed.isFallback
				&& qtFallbackSeed.statusLabel == u"Fallback: Qt highlight"_q
				&& cachedAfterQtFallback == std::optional<Argb>(0xFF2EA8A1U)),
		ExpectTrue(
			"live Qt highlight change regenerates palette and updates cache",
			qtUpdatedRequest.seed == 0xFF7B6CE6U
				&& cachedAfterQtUpdate == std::optional<Argb>(0xFF7B6CE6U)),
		ExpectTrue(
			"clearing Qt highlight falls back to WiredGram green",
			greenFallbackRequest.seed == kDefaultSeedArgb
				&& greenFallbackSeed.isFallback
				&& greenFallbackSeed.statusLabel == u"Fallback: WiredGram green"_q
				&& cachedAfterGreen == std::optional<Argb>(kDefaultSeedArgb)),
		ExpectTrue(
			"activeSeedValue stream tracked live status updates",
			observedSeeds.size() >= 5),
	});
}

[[nodiscard]] QString CheckCustomColorPresetsAndStatusRow() {
	auto settings = Settings();
	auto fakeProvider = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto service = AppearanceService(settings, std::move(fakeProvider));
	auto hostOwned = std::make_unique<FakeThemeHost>(false);
	auto *host = hostOwned.get();
	auto controller = MaterialYouController(service, std::move(hostOwned));

	controller.start();

	controller.setSource(SeedSource::CustomColor);
	const auto disabledStatus = controller.activeSeed();
	const auto appliesWhileDisabled = host->applied().size();

	controller.setEnabled(true);
	const auto defaultPresetRequest = host->applied().back().request;

	controller.setCustomSeedArgb(kPresetSeeds[3]);
	const auto chosenPresetRequest = host->applied().back().request;

	controller.setCustomSeedArgb(0xFF12AB34U);
	const auto editorColorRequest = host->applied().back().request;
	const auto finalStatus = controller.activeSeed();
	const auto finalCached = controller.settings().cachedSeedArgb();

	return FirstFailure({
		ExpectTrue("8 presets exist", kPresetSeeds.size() == 8),
		ExpectTrue(
			"first preset is WiredGram green #66C28B",
			kPresetSeeds[0] == kDefaultSeedArgb),
		ExpectTrue(
			"status row updates in Custom mode even before enabling",
			appliesWhileDisabled == 0
				&& disabledStatus.seedArgb == kDefaultSeedArgb
				&& !disabledStatus.isFallback
				&& disabledStatus.statusLabel == u"Custom color"_q),
		ExpectTrue(
			"enabling in Custom mode applies default #66C28B preset",
			defaultPresetRequest.seed == kDefaultSeedArgb),
		ExpectTrue(
			"selecting preset swatch updates palette live",
			chosenPresetRequest.seed == kPresetSeeds[3]),
		ExpectTrue(
			"selecting arbitrary ColorEditor seed updates palette, status, and cache",
			editorColorRequest.seed == 0xFF12AB34U
				&& finalStatus.seedArgb == 0xFF12AB34U
				&& !finalStatus.isFallback
				&& finalStatus.statusLabel == u"Custom color"_q
				&& finalCached == std::optional<Argb>(0xFF12AB34U)),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		{
			"material-you-lifecycle.theme-and-wallpaper-precedence",
			CheckThemeAndWallpaperPrecedence,
		},
		{
			"material-you-lifecycle.startup-disabled-noop",
			CheckStartupDisabledNoop,
		},
		{
			"material-you-lifecycle.startup-cached-seed-and-revalidation",
			CheckStartupCachedSeedAndRevalidation,
		},
		{
			"material-you-lifecycle.toggle-on-off-preserves-day-and-night-polarity",
			CheckToggleOnOffPreservesDayAndNightPolarity,
		},
		{
			"material-you-lifecycle.live-night-mode-os-accent-high-contrast-qt-highlight",
			CheckLiveNightModeOsAccentHighContrastAndQtHighlight,
		},
		{
			"material-you-lifecycle.custom-color-presets-and-status-row",
			CheckCustomColorPresetsAndStatusRow,
		},
	});
}
