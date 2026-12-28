/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_material_you_settings.h"

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>
#include <rpl/skip.h>

namespace WiredGram::MaterialYou {
namespace {

constexpr auto kSection = Settings::Section::MaterialYou;

[[nodiscard]] QString EnabledKey() {
	return u"enabled"_q;
}

[[nodiscard]] QString SourceKey() {
	return u"source"_q;
}

[[nodiscard]] QString CustomSeedKey() {
	return u"customSeed"_q;
}

[[nodiscard]] QString CachedSeedKey() {
	return u"cachedSeed"_q;
}

[[nodiscard]] Argb OpaqueSeed(Argb argb) {
	return (argb & 0x00FFFFFFU) | 0xFF000000U;
}

[[nodiscard]] int HexDigit(QChar ch) {
	const auto code = ch.unicode();
	if (code >= '0' && code <= '9') {
		return int(code - '0');
	}
	if (code >= 'a' && code <= 'f') {
		return int(code - 'a' + 10);
	}
	if (code >= 'A' && code <= 'F') {
		return int(code - 'A' + 10);
	}
	return -1;
}

[[nodiscard]] int HexByte(QStringView text, qsizetype offset) {
	const auto hi = HexDigit(text[offset]);
	const auto lo = HexDigit(text[offset + 1]);
	return (hi < 0 || lo < 0) ? -1 : ((hi << 4) | lo);
}

[[nodiscard]] QChar UpperHexNibble(unsigned int value) {
	const auto v = value & 0xFU;
	return QChar(char((v < 10U) ? ('0' + v) : ('A' + (v - 10U))));
}

} // namespace

QString SeedSourceToKey(SeedSource source) {
	switch (source) {
	case SeedSource::SystemAccent: return u"system_accent"_q;
	case SeedSource::DesktopWallpaper: return u"wallpaper"_q;
	case SeedSource::CustomColor: return u"custom"_q;
	}
	return u"system_accent"_q;
}

std::optional<SeedSource> ParseSeedSourceKey(QStringView key) {
	const auto trimmed = key.trimmed();
	if (trimmed == u"system_accent") {
		return SeedSource::SystemAccent;
	}
	if (trimmed == u"wallpaper") {
		return SeedSource::DesktopWallpaper;
	}
	if (trimmed == u"custom") {
		return SeedSource::CustomColor;
	}
	return std::nullopt;
}

QString FormatSeedHex(Argb argb) {
	const auto rgb = argb & 0x00FFFFFFU;
	auto result = QString();
	result.reserve(7);
	result.append(QChar('#'));
	for (auto shift = 20; shift >= 0; shift -= 4) {
		result.append(UpperHexNibble((rgb >> shift) & 0xFU));
	}
	return result;
}

std::optional<Argb> ParseSeedHex(QStringView text) {
	const auto trimmed = text.trimmed();
	if (trimmed.isEmpty() || trimmed[0] != QChar('#')) {
		return std::nullopt;
	}
	if (trimmed.size() == 7) {
		const auto r = HexByte(trimmed, 1);
		const auto g = HexByte(trimmed, 3);
		const auto b = HexByte(trimmed, 5);
		if (r < 0 || g < 0 || b < 0) {
			return std::nullopt;
		}
		return 0xFF000000U
			| (Argb(r) << 16)
			| (Argb(g) << 8)
			| Argb(b);
	}
	if (trimmed.size() == 9) {
		const auto a = HexByte(trimmed, 1);
		const auto r = HexByte(trimmed, 3);
		const auto g = HexByte(trimmed, 5);
		const auto b = HexByte(trimmed, 7);
		if (a <= 0 || r < 0 || g < 0 || b < 0) {
			return std::nullopt;
		}
		return 0xFF000000U
			| (Argb(r) << 16)
			| (Argb(g) << 8)
			| Argb(b);
	}
	return std::nullopt;
}

std::optional<Argb> ParseSeedJsonValue(const QJsonValue &value) {
	if (!value.isString()) {
		return std::nullopt;
	}
	return ParseSeedHex(value.toString());
}

MaterialYouSettingsData ReadMaterialYouSettings(const QJsonObject &section) {
	auto data = MaterialYouSettingsData();
	if (const auto enabled = section.value(EnabledKey()); enabled.isBool()) {
		data.enabled = enabled.toBool();
	}
	if (const auto source = section.value(SourceKey()); source.isString()) {
		if (const auto parsed = ParseSeedSourceKey(source.toString())) {
			data.source = *parsed;
		}
	}
	if (const auto parsed = ParseSeedJsonValue(section.value(CustomSeedKey()))) {
		data.customSeedArgb = *parsed;
	}
	if (const auto parsed = ParseSeedJsonValue(section.value(CachedSeedKey()))) {
		data.cachedSeedArgb = *parsed;
	}
	return data;
}

MaterialYouSettingsData ReadMaterialYouSettings(const Settings &settings) {
	return ReadMaterialYouSettings(settings.sectionObject(kSection));
}

MaterialYouSettings::MaterialYouSettings(Settings &settings)
: _settings(settings) {
}

MaterialYouSettingsData MaterialYouSettings::current() const {
	return ReadMaterialYouSettings(_settings);
}

bool MaterialYouSettings::enabled() const {
	return current().enabled;
}

SeedSource MaterialYouSettings::source() const {
	return current().source;
}

Argb MaterialYouSettings::customSeedArgb() const {
	return current().customSeedArgb;
}

std::optional<Argb> MaterialYouSettings::cachedSeedArgb() const {
	return current().cachedSeedArgb;
}

bool MaterialYouSettings::setEnabled(bool enabled) {
	return _settings.setBool(kSection, EnabledKey(), enabled);
}

bool MaterialYouSettings::setSource(SeedSource source) {
	return _settings.setString(kSection, SourceKey(), SeedSourceToKey(source));
}

bool MaterialYouSettings::setCustomSeedArgb(Argb argb) {
	return _settings.setString(
		kSection,
		CustomSeedKey(),
		FormatSeedHex(OpaqueSeed(argb)));
}

bool MaterialYouSettings::setCachedSeedArgb(std::optional<Argb> argb) {
	if (!argb) {
		return _settings.removeKey(kSection, CachedSeedKey());
	}
	return _settings.setString(
		kSection,
		CachedSeedKey(),
		FormatSeedHex(OpaqueSeed(*argb)));
}

bool MaterialYouSettings::setData(const MaterialYouSettingsData &data) {
	auto object = _settings.sectionObject(kSection);
	object.insert(EnabledKey(), data.enabled);
	object.insert(SourceKey(), SeedSourceToKey(data.source));
	object.insert(CustomSeedKey(), FormatSeedHex(OpaqueSeed(data.customSeedArgb)));
	if (data.cachedSeedArgb) {
		object.insert(
			CachedSeedKey(),
			FormatSeedHex(OpaqueSeed(*data.cachedSeedArgb)));
	} else {
		object.remove(CachedSeedKey());
	}
	return _settings.setSectionObject(kSection, object);
}

rpl::producer<MaterialYouSettingsData> MaterialYouSettings::value() const {
	return _settings.sectionValue(kSection)
		| rpl::map([](const QJsonObject &section) {
			return ReadMaterialYouSettings(section);
		})
		| rpl::distinct_until_changed();
}

rpl::producer<MaterialYouSettingsData> MaterialYouSettings::changes() const {
	return value() | rpl::skip(1);
}

rpl::producer<bool> MaterialYouSettings::enabledValue() const {
	return value()
		| rpl::map([](const MaterialYouSettingsData &data) {
			return data.enabled;
		})
		| rpl::distinct_until_changed();
}

rpl::producer<SeedSource> MaterialYouSettings::sourceValue() const {
	return value()
		| rpl::map([](const MaterialYouSettingsData &data) {
			return data.source;
		})
		| rpl::distinct_until_changed();
}

rpl::producer<Argb> MaterialYouSettings::customSeedArgbValue() const {
	return value()
		| rpl::map([](const MaterialYouSettingsData &data) {
			return data.customSeedArgb;
		})
		| rpl::distinct_until_changed();
}

auto MaterialYouSettings::cachedSeedArgbValue() const
-> rpl::producer<std::optional<Argb>> {
	return value()
		| rpl::map([](const MaterialYouSettingsData &data) {
			return data.cachedSeedArgb;
		})
		| rpl::distinct_until_changed();
}

} // namespace WiredGram::MaterialYou
