/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "base/flat_map.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QLatin1StringView>
#include <QtCore/QString>
#include <QtCore/QStringView>

#include <cstddef>
#include <optional>
#include <vector>

namespace WiredGram::IconPacks {

inline constexpr auto kMaxArchiveBytes = std::size_t(32) * 1024 * 1024;
inline constexpr auto kMaxTotalUncompressedBytes
	= std::size_t(64) * 1024 * 1024;
inline constexpr auto kMaxZipEntries = 3000;
inline constexpr auto kMaxMetadataBytes = std::size_t(1) * 1024 * 1024;
inline constexpr auto kMaxStaticIconBytes = std::size_t(1) * 1024 * 1024;
inline constexpr auto kMaxLottieBytes = std::size_t(4) * 1024 * 1024;
inline constexpr auto kMaxEntryPathBytes = std::size_t(4096);
inline constexpr auto kMaxPackIdLength = 64;
inline constexpr auto kMaxPackNameLength = 64;
inline constexpr auto kMaxAuthorLength = 128;
inline constexpr auto kMaxVersionLength = 64;
inline constexpr auto kMaxLicenseLength = 64;
inline constexpr auto kMaxLicenseUrlLength = 256;
inline constexpr auto kMaxAttributionLength = 512;
inline constexpr auto kMaxRasterSide = 4096;
inline constexpr auto kBundledSolarPackId = QLatin1StringView("solar");

enum class IconPackErrorCode {
	None,
	EmptyInput,
	ArchiveTooLarge,
	InvalidArchive,
	TooManyEntries,
	UncompressedTooLarge,
	UnsafePath,
	MissingMetadata,
	MetadataTooLarge,
	InvalidMetadata,
	ReservedPackId,
	AssetTooLarge,
	NoValidAssets,
	IoError,
};

struct IconPackMetadata {
	QString packId;
	QString packName;
	QString author;
	QString version;
	QString license;
	QString licenseUrl;
	QString attribution;
};

struct LottieStaticKeyframe {
	int frame = 0;
	QByteArray assetBytes;
};

enum class LottieOverrideKind {
	Animation,
	StaticKeyframes,
};

struct LottieOverride {
	LottieOverrideKind kind = LottieOverrideKind::Animation;
	QByteArray animationBytes;
	std::vector<LottieStaticKeyframe> keyframes;
};

using StaticAssetValidator = Fn<bool(const QByteArray &bytes)>;

struct IconPackReadOptions {
	bool allowReservedPackId = false;
	StaticAssetValidator staticAssetValidator;
};

class IconPackArchive final {
public:
	IconPackArchive() = default;

	[[nodiscard]] const IconPackMetadata &metadata() const {
		return _metadata;
	}
	[[nodiscard]] const QString &licenseText() const {
		return _licenseText;
	}
	[[nodiscard]] int resolvedDesktopIconCount() const {
		return int(_resolvedDesktopKeys.size());
	}
	[[nodiscard]] const std::vector<QString> &resolvedDesktopKeys() const {
		return _resolvedDesktopKeys;
	}
	[[nodiscard]] int lottieOverrideCount() const {
		return _lottieOverrideCount;
	}
	[[nodiscard]] int skippedAssetCount() const {
		return _skippedAssetCount;
	}
	[[nodiscard]] bool empty() const {
		return _desktopStaticIcons.empty()
			&& _iconsStaticByKey.empty()
			&& _desktopLottieOverrides.empty()
			&& _iconsLottieOverrides.empty();
	}

	[[nodiscard]] QByteArray resolveStaticIcon(QStringView desktopKey) const;
	[[nodiscard]] std::optional<LottieOverride> resolveLottie(
		QStringView lottieKey) const;

	[[nodiscard]] const base::flat_map<QString, QByteArray> &desktopStaticIcons() const {
		return _desktopStaticIcons;
	}
	[[nodiscard]] const base::flat_map<QString, QByteArray> &androidAndIconStaticAssets() const {
		return _iconsStaticByKey;
	}

private:
	friend struct IconPackArchiveBuilder;

	IconPackMetadata _metadata;
	QString _licenseText;
	base::flat_map<QString, QByteArray> _desktopStaticIcons;
	base::flat_map<QString, QByteArray> _iconsStaticByKey;
	base::flat_map<QString, LottieOverride> _desktopLottieOverrides;
	base::flat_map<QString, LottieOverride> _iconsLottieOverrides;
	std::vector<QString> _resolvedDesktopKeys;
	int _lottieOverrideCount = 0;
	int _skippedAssetCount = 0;

};

struct IconPackReadResult {
	IconPackErrorCode errorCode = IconPackErrorCode::None;
	QString error;
	std::optional<IconPackArchive> archive;

	[[nodiscard]] bool ok() const {
		return (errorCode == IconPackErrorCode::None) && archive.has_value();
	}
};

[[nodiscard]] bool IsIconPackFileName(QStringView fileName);
[[nodiscard]] bool IsReservedPackId(QStringView packId);
[[nodiscard]] bool IsValidPackId(QStringView packId);

[[nodiscard]] bool ValidateStaticIconBytes(const QByteArray &bytes);
[[nodiscard]] bool ValidateLottieAnimationBytes(const QByteArray &bytes);

[[nodiscard]] IconPackReadResult ReadIconPackArchive(
	QByteArrayView archiveBytes,
	const IconPackReadOptions &options = {});

[[nodiscard]] IconPackReadResult ReadIconPackFile(
	const QString &filePath,
	const IconPackReadOptions &options = {});

} // namespace WiredGram::IconPacks
