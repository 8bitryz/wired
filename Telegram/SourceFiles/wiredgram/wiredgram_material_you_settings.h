/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "wiredgram/wiredgram_material_you_palette.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QString>
#include <QtCore/QStringView>

#include <rpl/producer.h>

#include <optional>

namespace WiredGram::MaterialYou {

enum class SeedSource {
	SystemAccent,
	DesktopWallpaper,
	CustomColor,
};

struct MaterialYouSettingsData {
	bool enabled = false;
	SeedSource source = SeedSource::SystemAccent;
	Argb customSeedArgb = kDefaultSeedArgb;
	std::optional<Argb> cachedSeedArgb;

	friend bool operator==(
		const MaterialYouSettingsData &,
		const MaterialYouSettingsData &) = default;
};

[[nodiscard]] QString SeedSourceToKey(SeedSource source);
[[nodiscard]] std::optional<SeedSource> ParseSeedSourceKey(QStringView key);
[[nodiscard]] QString FormatSeedHex(Argb argb);
[[nodiscard]] std::optional<Argb> ParseSeedHex(QStringView text);
[[nodiscard]] std::optional<Argb> ParseSeedJsonValue(const QJsonValue &value);

[[nodiscard]] MaterialYouSettingsData ReadMaterialYouSettings(
	const QJsonObject &section);
[[nodiscard]] MaterialYouSettingsData ReadMaterialYouSettings(
	const Settings &settings);

class MaterialYouSettings final {
public:
	explicit MaterialYouSettings(Settings &settings = Settings::Global());

	[[nodiscard]] MaterialYouSettingsData current() const;
	[[nodiscard]] bool enabled() const;
	[[nodiscard]] SeedSource source() const;
	[[nodiscard]] Argb customSeedArgb() const;
	[[nodiscard]] std::optional<Argb> cachedSeedArgb() const;

	bool setEnabled(bool enabled);
	bool setSource(SeedSource source);
	bool setCustomSeedArgb(Argb argb);
	bool setCachedSeedArgb(std::optional<Argb> argb);
	bool setData(const MaterialYouSettingsData &data);

	[[nodiscard]] rpl::producer<MaterialYouSettingsData> value() const;
	[[nodiscard]] rpl::producer<MaterialYouSettingsData> changes() const;
	[[nodiscard]] rpl::producer<bool> enabledValue() const;
	[[nodiscard]] rpl::producer<SeedSource> sourceValue() const;
	[[nodiscard]] rpl::producer<Argb> customSeedArgbValue() const;
	[[nodiscard]] auto cachedSeedArgbValue() const
	-> rpl::producer<std::optional<Argb>>;

private:
	Settings &_settings;

};

} // namespace WiredGram::MaterialYou
