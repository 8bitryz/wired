/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_os_appearance.h"
#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_material_you_settings.h"

#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>

#include <cmath>
#include <limits>
#include <memory>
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
	explicit FakeOsAppearanceProvider(OsAppearanceSnapshot initial = {})
	: _current(initial) {
	}

	[[nodiscard]] OsAppearanceSnapshot current() const override {
		return _current;
	}

	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override {
		return _changes.events();
	}

	void setSilent(OsAppearanceSnapshot snapshot) {
		_current = snapshot;
	}

	void emitSnapshot(OsAppearanceSnapshot snapshot) {
		_current = snapshot;
		_changes.fire(std::move(snapshot));
	}

private:
	OsAppearanceSnapshot _current;
	rpl::event_stream<OsAppearanceSnapshot> _changes;

};

[[nodiscard]] QString CheckSettingsDefaultsAndRoundTrip() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"tdata/wiredgram_settings.json"_q);

	auto settings = Settings(path);
	auto materialYou = MaterialYouSettings(settings);

	const auto initial = materialYou.current();
	auto observed = std::vector<MaterialYouSettingsData>();
	auto enabledSeen = std::vector<bool>();
	auto sourceSeen = std::vector<SeedSource>();
	auto customSeedSeen = std::vector<Argb>();
	auto cachedSeedSeen = std::vector<std::optional<Argb>>();
	auto lifetime = rpl::lifetime();

	materialYou.value() | rpl::on_next([&](const MaterialYouSettingsData &v) {
		observed.push_back(v);
	}, lifetime);
	materialYou.enabledValue() | rpl::on_next([&](bool v) {
		enabledSeen.push_back(v);
	}, lifetime);
	materialYou.sourceValue() | rpl::on_next([&](SeedSource v) {
		sourceSeen.push_back(v);
	}, lifetime);
	materialYou.customSeedArgbValue() | rpl::on_next([&](Argb v) {
		customSeedSeen.push_back(v);
	}, lifetime);
	materialYou.cachedSeedArgbValue() | rpl::on_next([&](std::optional<Argb> v) {
		cachedSeedSeen.push_back(v);
	}, lifetime);

	settings.setString(
		Settings::Section::MaterialYou,
		u"futureField"_q,
		u"keep-me"_q);

	const auto changedEnabled = materialYou.setEnabled(true);
	const auto noopEnabled = materialYou.setEnabled(true);
	const auto changedSource = materialYou.setSource(
		SeedSource::DesktopWallpaper);
	const auto changedCustom = materialYou.setCustomSeedArgb(0x224C8DF6U);
	const auto changedCached = materialYou.setCachedSeedArgb(0x00E09F3EU);

	auto saveError = QString();
	if (!settings.flush(&saveError)) {
		return u"flush failed: "_q + saveError;
	}

	auto bytes = QByteArray();
	auto readError = QString();
	if (!WiredGram::ReadFileBytes(path, bytes, &readError)) {
		return u"ReadFileBytes failed: "_q + readError;
	}
	const auto doc = QJsonDocument::fromJson(bytes);
	const auto root = doc.object();
	const auto sectionObj = root.value(u"materialYou"_q).toObject();

	auto reloadedSettings = Settings(path);
	const auto loadResult = reloadedSettings.load();
	auto reloaded = MaterialYouSettings(reloadedSettings);
	const auto afterReload = reloaded.current();

	const auto clearedCached = reloaded.setCachedSeedArgb(std::nullopt);
	const auto atomicUpdated = reloaded.setData({
		.enabled = false,
		.source = SeedSource::CustomColor,
		.customSeedArgb = 0xFF7B6CE6U,
		.cachedSeedArgb = std::nullopt,
	});
	if (!reloadedSettings.flush(&saveError)) {
		return u"second flush failed: "_q + saveError;
	}
	const auto afterAtomicObj = reloadedSettings.sectionObject(
		Settings::Section::MaterialYou);

	return FirstFailure({
		ExpectTrue("default enabled is false", !initial.enabled),
		ExpectTrue(
			"default source is SystemAccent",
			initial.source == SeedSource::SystemAccent),
		ExpectTrue(
			"default custom seed is #66C28B",
			initial.customSeedArgb == kDefaultSeedArgb),
		ExpectTrue(
			"default cached seed is nullopt",
			!initial.cachedSeedArgb.has_value()),
		ExpectTrue("setEnabled returned true", changedEnabled),
		ExpectTrue("noop setEnabled returned false", !noopEnabled),
		ExpectTrue("setSource returned true", changedSource),
		ExpectTrue("setCustomSeedArgb returned true", changedCustom),
		ExpectTrue("setCachedSeedArgb returned true", changedCached),
		ExpectTrue("load succeeded", loadResult.ok() && loadResult.loadedFromDisk()),
		ExpectTrue(
			"JSON enabled persisted",
			sectionObj.value(u"enabled"_q).toBool() == true),
		ExpectTrue(
			"JSON source persisted as wallpaper",
			sectionObj.value(u"source"_q).toString() == u"wallpaper"_q),
		ExpectTrue(
			"JSON customSeed persisted as #4C8DF6",
			sectionObj.value(u"customSeed"_q).toString() == u"#4C8DF6"_q),
		ExpectTrue(
			"JSON cachedSeed persisted as #E09F3E",
			sectionObj.value(u"cachedSeed"_q).toString() == u"#E09F3E"_q),
		ExpectTrue(
			"no per-account overrides created",
			!root.contains(u"accounts"_q)),
		ExpectTrue("reloaded enabled matches", afterReload.enabled),
		ExpectTrue(
			"reloaded source matches",
			afterReload.source == SeedSource::DesktopWallpaper),
		ExpectTrue(
			"reloaded customSeed normalized opaque",
			afterReload.customSeedArgb == 0xFF4C8DF6U),
		ExpectTrue(
			"reloaded cachedSeed normalized opaque",
			afterReload.cachedSeedArgb == std::optional<Argb>(0xFFE09F3EU)),
		ExpectTrue("clear cachedSeed returned true", clearedCached),
		ExpectTrue("atomic setData returned true", atomicUpdated),
		ExpectTrue(
			"cachedSeed key removed when cleared",
			!afterAtomicObj.contains(u"cachedSeed"_q)),
		ExpectTrue(
			"unknown sibling key preserved across setData",
			afterAtomicObj.value(u"futureField"_q).toString() == u"keep-me"_q),
		ExpectTrue(
			"enabledValue emitted initial + change only",
			enabledSeen.size() == 2 && !enabledSeen[0] && enabledSeen[1]),
		ExpectTrue(
			"sourceValue emitted initial + change",
			sourceSeen.size() == 2
				&& sourceSeen[0] == SeedSource::SystemAccent
				&& sourceSeen[1] == SeedSource::DesktopWallpaper),
		ExpectTrue(
			"customSeedArgbValue emitted initial + change",
			customSeedSeen.size() == 2
				&& customSeedSeen[0] == kDefaultSeedArgb
				&& customSeedSeen[1] == 0xFF4C8DF6U),
		ExpectTrue(
			"cachedSeedArgbValue emitted initial + change",
			cachedSeedSeen.size() == 2
				&& !cachedSeedSeen[0].has_value()
				&& cachedSeedSeen[1] == std::optional<Argb>(0xFFE09F3EU)),
		ExpectTrue(
			"distinct value stream skipped unknown-key & noop updates",
			observed.size() == 5),
	});
}

[[nodiscard]] QString CheckMalformedJsonRecovery() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}

	const auto malformedPath = tempDir.filePath(u"malformed_fields.json"_q);
	const auto malformedJson = QByteArray(R"({
		"version": 1,
		"materialYou": {
			"enabled": "yes",
			"source": "invalid_enum_value",
			"customSeed": "#GGGGGG",
			"cachedSeed": -42
		}
	})");
	if (!WiredGram::WriteFileAtomic(malformedPath, malformedJson)) {
		return u"failed to write malformed_fields.json"_q;
	}
	auto s1 = Settings(malformedPath);
	const auto load1 = s1.load();
	const auto d1 = ReadMaterialYouSettings(s1);

	const auto wrongTypesPath = tempDir.filePath(u"wrong_types.json"_q);
	const auto wrongTypesJson = QByteArray(R"({
		"version": 1,
		"materialYou": {
			"enabled": 1,
			"source": 999,
			"customSeed": 16777215,
			"cachedSeed": "#00112233"
		}
	})");
	if (!WiredGram::WriteFileAtomic(wrongTypesPath, wrongTypesJson)) {
		return u"failed to write wrong_types.json"_q;
	}
	auto s2 = Settings(wrongTypesPath);
	const auto load2 = s2.load();
	const auto d2 = ReadMaterialYouSettings(s2);

	const auto nonObjectSectionPath = tempDir.filePath(u"non_object.json"_q);
	const auto nonObjectJson = QByteArray(R"({
		"version": 1,
		"materialYou": ["corrupted", 123]
	})");
	if (!WiredGram::WriteFileAtomic(nonObjectSectionPath, nonObjectJson)) {
		return u"failed to write non_object.json"_q;
	}
	auto s3 = Settings(nonObjectSectionPath);
	const auto load3 = s3.load();
	const auto d3 = ReadMaterialYouSettings(s3);

	auto lenientSection = QJsonObject();
	lenientSection.insert(u"enabled"_q, true);
	lenientSection.insert(u"source"_q, u" custom "_q);
	lenientSection.insert(u"customSeed"_q, u" #4c8df6 "_q);
	lenientSection.insert(u"cachedSeed"_q, u"#ff2ea8a1"_q);
	const auto d4 = ReadMaterialYouSettings(lenientSection);

	return FirstFailure({
		ExpectTrue("malformed_fields loaded ok", load1.ok()),
		ExpectTrue("malformed enabled falls back false", !d1.enabled),
		ExpectTrue(
			"malformed source falls back SystemAccent",
			d1.source == SeedSource::SystemAccent),
		ExpectTrue(
			"malformed customSeed falls back #66C28B",
			d1.customSeedArgb == kDefaultSeedArgb),
		ExpectTrue(
			"malformed cachedSeed int falls back nullopt",
			!d1.cachedSeedArgb.has_value()),
		ExpectTrue("wrong_types loaded ok", load2.ok()),
		ExpectTrue("int enabled rejected to false", !d2.enabled),
		ExpectTrue(
			"int source rejected to SystemAccent",
			d2.source == SeedSource::SystemAccent),
		ExpectTrue(
			"int customSeed rejected to #66C28B",
			d2.customSeedArgb == kDefaultSeedArgb),
		ExpectTrue(
			"zero-alpha cachedSeed rejected to nullopt",
			!d2.cachedSeedArgb.has_value()),
		ExpectTrue("non-object section loaded ok", load3.ok()),
		ExpectTrue(
			"non-object section recovers to full defaults",
			d3 == MaterialYouSettingsData{}),
		ExpectTrue("trimmed valid custom source parsed", d4.source == SeedSource::CustomColor),
		ExpectTrue(
			"lowercase 6-digit hex parsed",
			d4.customSeedArgb == 0xFF4C8DF6U),
		ExpectTrue(
			"8-digit opaque hex parsed",
			d4.cachedSeedArgb == std::optional<Argb>(0xFF2EA8A1U)),
		ExpectTrue("missing hash rejected", !ParseSeedHex(u"66C28B").has_value()),
		ExpectTrue("5-digit hex rejected", !ParseSeedHex(u"#12345").has_value()),
		ExpectTrue("7-digit hex rejected", !ParseSeedHex(u"#1234567").has_value()),
		ExpectTrue("object JSON rejected", !ParseSeedJsonValue(QJsonObject()).has_value()),
		ExpectTrue("array JSON rejected", !ParseSeedJsonValue(QJsonArray()).has_value()),
		ExpectTrue("bool JSON rejected", !ParseSeedJsonValue(true).has_value()),
	});
}

[[nodiscard]] QString CheckSeedFallbackChainAndLabels() {
	constexpr auto kCustom = Argb(0xFF7B6CE6U);
	constexpr auto kWallpaper = Argb(0xFFE5735AU);
	constexpr auto kOsAccent = Argb(0xFF4C8DF6U);
	constexpr auto kQtHighlight = Argb(0xFF2EA8A1U);

	const auto customDirect = ResolveSeed({
		.source = SeedSource::CustomColor,
		.customSeedArgb = Argb(0x007B6CE6U),
		.wallpaperSeedArgb = kWallpaper,
		.osAccentArgb = kOsAccent,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto customFallbackOs = ResolveSeed({
		.source = SeedSource::CustomColor,
		.customSeedArgb = std::nullopt,
		.wallpaperSeedArgb = kWallpaper,
		.osAccentArgb = kOsAccent,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto customFallbackQt = ResolveSeed({
		.source = SeedSource::CustomColor,
		.customSeedArgb = std::nullopt,
		.wallpaperSeedArgb = std::nullopt,
		.osAccentArgb = std::nullopt,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto customFallbackGreen = ResolveSeed({
		.source = SeedSource::CustomColor,
		.customSeedArgb = std::nullopt,
		.wallpaperSeedArgb = std::nullopt,
		.osAccentArgb = std::nullopt,
		.qtHighlightArgb = std::nullopt,
	});

	const auto wallpaperDirect = ResolveSeed({
		.source = SeedSource::DesktopWallpaper,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = kWallpaper,
		.osAccentArgb = kOsAccent,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto wallpaperFallbackOs = ResolveSeed({
		.source = SeedSource::DesktopWallpaper,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = std::nullopt,
		.osAccentArgb = kOsAccent,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto wallpaperFallbackQt = ResolveSeed({
		.source = SeedSource::DesktopWallpaper,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = std::nullopt,
		.osAccentArgb = std::nullopt,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto wallpaperFallbackGreen = ResolveSeed({
		.source = SeedSource::DesktopWallpaper,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = std::nullopt,
		.osAccentArgb = std::nullopt,
		.qtHighlightArgb = std::nullopt,
	});

	const auto systemDirect = ResolveSeed({
		.source = SeedSource::SystemAccent,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = kWallpaper,
		.osAccentArgb = kOsAccent,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto systemFallbackQt = ResolveSeed({
		.source = SeedSource::SystemAccent,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = kWallpaper,
		.osAccentArgb = std::nullopt,
		.qtHighlightArgb = kQtHighlight,
	});
	const auto systemFallbackGreen = ResolveSeed({
		.source = SeedSource::SystemAccent,
		.customSeedArgb = kCustom,
		.wallpaperSeedArgb = kWallpaper,
		.osAccentArgb = std::nullopt,
		.qtHighlightArgb = std::nullopt,
	});

	return FirstFailure({
		ExpectTrue("custom direct seed", customDirect.seedArgb == kCustom),
		ExpectTrue(
			"custom direct origin and label",
			customDirect.resolvedFrom == ResolvedSeedOrigin::CustomColor
				&& !customDirect.isFallback
				&& customDirect.statusLabel == u"Custom color"_q),
		ExpectTrue(
			"custom missing falls back to OS accent",
			customFallbackOs.seedArgb == kOsAccent
				&& customFallbackOs.resolvedFrom == ResolvedSeedOrigin::OsAccent
				&& customFallbackOs.isFallback
				&& customFallbackOs.statusLabel == u"Fallback: System accent"_q),
		ExpectTrue(
			"custom missing falls back to Qt highlight",
			customFallbackQt.seedArgb == kQtHighlight
				&& customFallbackQt.resolvedFrom == ResolvedSeedOrigin::QtHighlight
				&& customFallbackQt.isFallback
				&& customFallbackQt.statusLabel == u"Fallback: Qt highlight"_q),
		ExpectTrue(
			"custom missing falls back to WiredGram green",
			customFallbackGreen.seedArgb == kDefaultSeedArgb
				&& customFallbackGreen.resolvedFrom == ResolvedSeedOrigin::DefaultGreen
				&& customFallbackGreen.isFallback
				&& customFallbackGreen.statusLabel == u"Fallback: WiredGram green"_q),
		ExpectTrue(
			"wallpaper direct seed and label",
			wallpaperDirect.seedArgb == kWallpaper
				&& wallpaperDirect.resolvedFrom == ResolvedSeedOrigin::DesktopWallpaper
				&& !wallpaperDirect.isFallback
				&& wallpaperDirect.statusLabel == u"Desktop wallpaper"_q),
		ExpectTrue(
			"wallpaper missing falls back to OS accent",
			wallpaperFallbackOs.seedArgb == kOsAccent
				&& wallpaperFallbackOs.resolvedFrom == ResolvedSeedOrigin::OsAccent
				&& wallpaperFallbackOs.isFallback
				&& wallpaperFallbackOs.statusLabel == u"Fallback: System accent"_q),
		ExpectTrue(
			"wallpaper missing falls back to Qt highlight",
			wallpaperFallbackQt.seedArgb == kQtHighlight
				&& wallpaperFallbackQt.resolvedFrom == ResolvedSeedOrigin::QtHighlight
				&& wallpaperFallbackQt.isFallback
				&& wallpaperFallbackQt.statusLabel == u"Fallback: Qt highlight"_q),
		ExpectTrue(
			"wallpaper missing falls back to WiredGram green",
			wallpaperFallbackGreen.seedArgb == kDefaultSeedArgb
				&& wallpaperFallbackGreen.resolvedFrom == ResolvedSeedOrigin::DefaultGreen
				&& wallpaperFallbackGreen.isFallback
				&& wallpaperFallbackGreen.statusLabel == u"Fallback: WiredGram green"_q),
		ExpectTrue(
			"system accent direct seed and label",
			systemDirect.seedArgb == kOsAccent
				&& systemDirect.resolvedFrom == ResolvedSeedOrigin::OsAccent
				&& !systemDirect.isFallback
				&& systemDirect.statusLabel == u"System accent"_q),
		ExpectTrue(
			"system accent missing falls back to Qt highlight",
			systemFallbackQt.seedArgb == kQtHighlight
				&& systemFallbackQt.resolvedFrom == ResolvedSeedOrigin::QtHighlight
				&& systemFallbackQt.isFallback
				&& systemFallbackQt.statusLabel == u"Fallback: Qt highlight"_q),
		ExpectTrue(
			"system accent missing falls back to WiredGram green",
			systemFallbackGreen.seedArgb == kDefaultSeedArgb
				&& systemFallbackGreen.resolvedFrom == ResolvedSeedOrigin::DefaultGreen
				&& systemFallbackGreen.isFallback
				&& systemFallbackGreen.statusLabel == u"Fallback: WiredGram green"_q),
	});
}

[[nodiscard]] QString CheckPlatformColorAndContrastParsing() {
	const auto nan = std::numeric_limits<double>::quiet_NaN();
	const auto inf = std::numeric_limits<double>::infinity();

	const auto greenFromUnit = ArgbFromUnitRgb(
		102.0 / 255.0,
		194.0 / 255.0,
		139.0 / 255.0);
	const auto blackFromUnit = ArgbFromUnitRgb(0.0, 0.0, 0.0);
	const auto whiteFromUnit = ArgbFromUnitRgb(1.0, 1.0, 1.0);

	return FirstFailure({
		ExpectTrue(
			"unit RGB converts to WiredGram green",
			greenFromUnit == std::optional<Argb>(0xFF66C28BU)),
		ExpectTrue(
			"unit RGB 0,0,0 -> black",
			blackFromUnit == std::optional<Argb>(0xFF000000U)),
		ExpectTrue(
			"unit RGB 1,1,1 -> white",
			whiteFromUnit == std::optional<Argb>(0xFFFFFFFFU)),
		ExpectTrue(
			"negative unit RGB rejected",
			!ArgbFromUnitRgb(-0.01, 0.5, 0.5).has_value()),
		ExpectTrue(
			"above-one unit RGB rejected",
			!ArgbFromUnitRgb(0.5, 1.01, 0.5).has_value()),
		ExpectTrue(
			"NaN unit RGB rejected",
			!ArgbFromUnitRgb(nan, 0.5, 0.5).has_value()),
		ExpectTrue(
			"Inf unit RGB rejected",
			!ArgbFromUnitRgb(0.5, 0.5, inf).has_value()),
		ExpectTrue(
			"portal contrast 0 is normal",
			!HighContrastFromPortalContrast(0U)),
		ExpectTrue(
			"portal contrast 1 is high",
			HighContrastFromPortalContrast(1U)),
		ExpectTrue(
			"portal contrast >1 is high",
			HighContrastFromPortalContrast(2U)),
		ExpectTrue(
			"Windows ABGR swaps R and B",
			ArgbFromWinAbgr(0xFF8BC266U) == std::optional<Argb>(0xFF66C28BU)),
		ExpectTrue(
			"Windows ABGR zero alpha rejected",
			!ArgbFromWinAbgr(0x008BC266U).has_value()),
		ExpectTrue(
			"Windows DWM colorization normalizes opaque",
			ArgbFromWinDwmColorization(0xC44C8DF6U)
				== std::optional<Argb>(0xFF4C8DF6U)),
		ExpectTrue(
			"Windows DWM colorization zero rejected",
			!ArgbFromWinDwmColorization(0x00000000U).has_value()),
		ExpectTrue(
			"RGBA bytes pack to opaque ARGB",
			ArgbFromRgbaBytes(0x66U, 0xC2U, 0x8BU, 0xFFU)
				== std::optional<Argb>(0xFF66C28BU)),
		ExpectTrue(
			"RGBA bytes zero alpha rejected",
			!ArgbFromRgbaBytes(0x66U, 0xC2U, 0x8BU, 0x00U).has_value()),
		ExpectTrue(
			"contrast level helper maps false -> 0.0 and true -> 0.5",
			ContrastLevelForHighContrast(false) == kNormalContrastLevel
				&& ContrastLevelForHighContrast(true) == kHighContrastLevel),
	});
}

[[nodiscard]] QString CheckLiveAppearanceAndHighContrastPropagation() {
	auto settings = Settings();
	auto fakeRaw = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto *fake = fakeRaw.get();
	auto service = AppearanceService(settings, std::move(fakeRaw));

	auto stateHistory = std::vector<AppearanceState>();
	auto seedHistory = std::vector<ResolvedSeed>();
	auto contrastHistory = std::vector<double>();
	auto changeCount = 0;
	auto lifetime = rpl::lifetime();

	service.stateValue() | rpl::on_next([&](const AppearanceState &s) {
		stateHistory.push_back(s);
	}, lifetime);
	service.stateChanges() | rpl::on_next([&](const AppearanceState &) {
		++changeCount;
	}, lifetime);
	service.resolvedSeedValue() | rpl::on_next([&](const ResolvedSeed &s) {
		seedHistory.push_back(s);
	}, lifetime);
	service.contrastLevelValue() | rpl::on_next([&](double level) {
		contrastHistory.push_back(level);
	}, lifetime);

	const auto initialState = service.current();
	const auto normalTokens = BuildSchemeTokens(
		initialState.paletteRequest(false));

	fake->emitSnapshot({
		.accentArgb = Argb(0xFF4C8DF6U),
		.highContrast = false,
	});
	const auto countAfterDuplicate = changeCount;

	fake->emitSnapshot({
		.accentArgb = Argb(0xFF4C8DF6U),
		.highContrast = true,
	});
	const auto highContrastState = service.current();
	const auto highTokens = BuildSchemeTokens(
		highContrastState.paletteRequest(false));

	fake->emitSnapshot({
		.accentArgb = Argb(0xFFE5735AU),
		.highContrast = true,
	});
	const auto liveAccentState = service.current();

	service.setQtHighlightArgb(Argb(0xFF2EA8A1U));
	fake->emitSnapshot({
		.accentArgb = std::nullopt,
		.highContrast = false,
	});
	const auto qtFallbackState = service.current();

	service.setQtHighlightArgb(std::nullopt);
	const auto greenFallbackState = service.current();

	service.settings().setSource(SeedSource::DesktopWallpaper);
	service.setWallpaperSeedArgb(Argb(0xFFD66AA0U));
	const auto wallpaperState = service.current();

	service.settings().setSource(SeedSource::CustomColor);
	service.settings().setCustomSeedArgb(Argb(0xFF7B6CE6U));
	const auto customState = service.current();

	fake->setSilent({
		.accentArgb = Argb(0xFF33AA55U),
		.highContrast = true,
	});
	service.refreshOsAppearance();
	const auto afterSyncRefresh = service.osAppearance();

	return FirstFailure({
		ExpectTrue(
			"initial seed uses OS accent",
			initialState.resolvedSeed.seedArgb == 0xFF4C8DF6U
				&& initialState.resolvedSeed.statusLabel == u"System accent"_q
				&& initialState.contrastLevel == kNormalContrastLevel),
		ExpectTrue(
			"duplicate OS snapshot suppressed",
			countAfterDuplicate == 0),
		ExpectTrue(
			"high contrast propagates 0.5",
			highContrastState.contrastLevel == kHighContrastLevel
				&& highContrastState.paletteRequest(false).contrastLevel
					== kHighContrastLevel),
		ExpectTrue(
			"high contrast produces measurably stronger palette contrast",
			ContrastRatio(highTokens.onSurfaceVariant, highTokens.surface)
				> ContrastRatio(normalTokens.onSurfaceVariant, normalTokens.surface)),
		ExpectTrue(
			"live accent change propagated",
			liveAccentState.resolvedSeed.seedArgb == 0xFFE5735AU
				&& liveAccentState.resolvedSeed.resolvedFrom
					== ResolvedSeedOrigin::OsAccent
				&& !liveAccentState.resolvedSeed.isFallback),
		ExpectTrue(
			"unset OS accent falls back to Qt highlight",
			qtFallbackState.resolvedSeed.seedArgb == 0xFF2EA8A1U
				&& qtFallbackState.resolvedSeed.resolvedFrom
					== ResolvedSeedOrigin::QtHighlight
				&& qtFallbackState.resolvedSeed.isFallback
				&& qtFallbackState.resolvedSeed.statusLabel
					== u"Fallback: Qt highlight"_q
				&& qtFallbackState.contrastLevel == kNormalContrastLevel),
		ExpectTrue(
			"unset Qt highlight falls back to WiredGram green",
			greenFallbackState.resolvedSeed.seedArgb == kDefaultSeedArgb
				&& greenFallbackState.resolvedSeed.resolvedFrom
					== ResolvedSeedOrigin::DefaultGreen
				&& greenFallbackState.resolvedSeed.isFallback
				&& greenFallbackState.resolvedSeed.statusLabel
					== u"Fallback: WiredGram green"_q),
		ExpectTrue(
			"wallpaper mode resolves wallpaper seed",
			wallpaperState.resolvedSeed.seedArgb == 0xFFD66AA0U
				&& wallpaperState.resolvedSeed.resolvedFrom
					== ResolvedSeedOrigin::DesktopWallpaper
				&& !wallpaperState.resolvedSeed.isFallback
				&& wallpaperState.resolvedSeed.statusLabel
					== u"Desktop wallpaper"_q),
		ExpectTrue(
			"custom mode resolves custom seed",
			customState.resolvedSeed.seedArgb == 0xFF7B6CE6U
				&& customState.resolvedSeed.resolvedFrom
					== ResolvedSeedOrigin::CustomColor
				&& !customState.resolvedSeed.isFallback
				&& customState.resolvedSeed.statusLabel == u"Custom color"_q),
		ExpectTrue(
			"refreshOsAppearance reads latest synchronous snapshot",
			afterSyncRefresh.accentArgb == std::optional<Argb>(0xFF33AA55U)
				&& afterSyncRefresh.highContrast),
		ExpectTrue(
			"contrastLevelValue tracked 0.0 -> 0.5 -> 0.0 -> 0.5",
			contrastHistory.size() == 4
				&& contrastHistory[0] == kNormalContrastLevel
				&& contrastHistory[1] == kHighContrastLevel
				&& contrastHistory[2] == kNormalContrastLevel
				&& contrastHistory[3] == kHighContrastLevel),
		ExpectTrue(
			"stateChanges fired for real transitions",
			changeCount == int(stateHistory.size()) - 1 && changeCount >= 6),
		ExpectTrue("seedHistory recorded transitions", seedHistory.size() >= 6),
	});
}

[[nodiscard]] QString CheckStartupCachedSeedAndDefaultStubProvider() {
	auto settings = Settings();
	auto matSettings = MaterialYouSettings(settings);
	matSettings.setEnabled(true);
	matSettings.setSource(SeedSource::DesktopWallpaper);
	matSettings.setCachedSeedArgb(0xFFE09F3EU);

	auto fakeRaw = std::make_unique<FakeOsAppearanceProvider>(
		OsAppearanceSnapshot{
			.accentArgb = Argb(0xFF4C8DF6U),
			.highContrast = false,
		});
	auto service = AppearanceService(settings, std::move(fakeRaw));

	const auto startupCached = service.startupSeed();
	const auto liveBeforeExtraction = service.resolvedSeed();

	service.setWallpaperSeedArgb(0xFFE09F3EU);
	const auto afterMatchingWallpaper = service.startupSeed();

	service.setWallpaperSeedArgb(0xFF2EA8A1U);
	const auto afterDifferentWallpaper = service.startupSeed();

	auto defaultSettings = Settings();
	auto stubService = AppearanceService(defaultSettings);
	const auto stubState = stubService.current();

	return FirstFailure({
		ExpectTrue(
			"startup uses cachedSeed synchronously in wallpaper mode",
			startupCached.seedArgb == 0xFFE09F3EU
				&& startupCached.fromCache
				&& !startupCached.isFallback
				&& startupCached.resolvedFrom == ResolvedSeedOrigin::DesktopWallpaper
				&& startupCached.statusLabel == u"Desktop wallpaper"_q),
		ExpectTrue(
			"live resolvedSeed without wallpaper falls back to OS accent",
			liveBeforeExtraction.seedArgb == 0xFF4C8DF6U
				&& liveBeforeExtraction.isFallback
				&& liveBeforeExtraction.statusLabel == u"Fallback: System accent"_q),
		ExpectTrue(
			"matching extracted wallpaper clears fromCache with same seed",
			afterMatchingWallpaper.seedArgb == 0xFFE09F3EU
				&& !afterMatchingWallpaper.fromCache),
		ExpectTrue(
			"new extracted wallpaper replaces startup seed",
			afterDifferentWallpaper.seedArgb == 0xFF2EA8A1U
				&& !afterDifferentWallpaper.fromCache),
		ExpectTrue(
			"default stub provider resolves cleanly to WiredGram green",
			stubState.resolvedSeed.seedArgb == kDefaultSeedArgb
				&& stubState.resolvedSeed.isFallback
				&& stubState.resolvedSeed.statusLabel
					== u"Fallback: WiredGram green"_q
				&& stubState.contrastLevel == kNormalContrastLevel),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		{
			"material-you-service.settings-defaults-and-round-trip",
			CheckSettingsDefaultsAndRoundTrip,
		},
		{
			"material-you-service.malformed-json-recovery",
			CheckMalformedJsonRecovery,
		},
		{
			"material-you-service.seed-fallback-chain-and-labels",
			CheckSeedFallbackChainAndLabels,
		},
		{
			"material-you-service.platform-color-and-contrast-parsing",
			CheckPlatformColorAndContrastParsing,
		},
		{
			"material-you-service.live-appearance-and-high-contrast-propagation",
			CheckLiveAppearanceAndHighContrastPropagation,
		},
		{
			"material-you-service.startup-cached-seed-and-stub-provider",
			CheckStartupCachedSeedAndDefaultStubProvider,
		},
	});
}
