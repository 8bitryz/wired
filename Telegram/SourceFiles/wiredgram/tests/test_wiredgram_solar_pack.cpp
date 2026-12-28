/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_archive.h"
#include "wiredgram/wiredgram_icon_pack_bridge.h"
#include "wiredgram/wiredgram_icon_pack_manager.h"
#include "wiredgram/wiredgram_settings.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "ui/image/svg_safety.h"
#include "wiredgram/wiredgram_files.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>

#ifdef WIREDGRAM_HAS_QT_SVG
#include <QtSvg/QSvgRenderer>
#endif // WIREDGRAM_HAS_QT_SVG

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#ifdef WIREDGRAM_STANDALONE_SOLAR_TEST
namespace base {

void LogWriteMain(const QString &message) {
}

void LogWriteDebug(const QString &message, const char *file, int line) {
}

bool LogSkipDebug() {
	return true;
}

QString LogProfilePrefix() {
	return QString();
}

} // namespace base
#endif // WIREDGRAM_STANDALONE_SOLAR_TEST

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using namespace WiredGram;
using namespace WiredGram::IconPacks;

constexpr auto kPinnedDosTime = uint16(0x0000U);
constexpr auto kPinnedDosDate = uint16(((2020 - 1980) << 9) | (1 << 5) | 1);
constexpr auto kMinExpectedArchiveBytes = std::size_t(150) * 1024;
constexpr auto kMaxExpectedArchiveBytes = std::size_t(512) * 1024;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] uint16 ReadU16Le(const uchar *data) {
	return uint16(data[0]) | (uint16(data[1]) << 8);
}

[[nodiscard]] uint32 ReadU32Le(const uchar *data) {
	return uint32(data[0])
		| (uint32(data[1]) << 8)
		| (uint32(data[2]) << 16)
		| (uint32(data[3]) << 24);
}

void AppendU16Le(QByteArray &out, uint16 value) {
	out.append(char(value & 0xFFU));
	out.append(char((value >> 8) & 0xFFU));
}

void AppendU32Le(QByteArray &out, uint32 value) {
	out.append(char(value & 0xFFU));
	out.append(char((value >> 8) & 0xFFU));
	out.append(char((value >> 16) & 0xFFU));
	out.append(char((value >> 24) & 0xFFU));
}

[[nodiscard]] QByteArray BuildMinimalZip(
		const QByteArray &metadataJson,
		const QByteArray &svgBytes) {
	struct Entry {
		QByteArray name;
		QByteArray data;
	};
	const auto entries = std::array<Entry, 2>{{
		{ QByteArray("icon.svg"), svgBytes },
		{ QByteArray("metadata.json"), metadataJson },
	}};
	auto archive = QByteArray();
	auto centralDir = QByteArray();
	for (const auto &entry : entries) {
		const auto localOffset = uint32(archive.size());
		const auto crc = uint32(crc32(
			0L,
			reinterpret_cast<const Bytef*>(entry.data.constData()),
			static_cast<uInt>(entry.data.size())));
		const auto size = uint32(entry.data.size());
		const auto nameLen = uint16(entry.name.size());

		AppendU32Le(archive, 0x04034b50U);
		AppendU16Le(archive, 20);
		AppendU16Le(archive, 0);
		AppendU16Le(archive, 0);
		AppendU16Le(archive, 0);
		AppendU16Le(archive, 0);
		AppendU32Le(archive, crc);
		AppendU32Le(archive, size);
		AppendU32Le(archive, size);
		AppendU16Le(archive, nameLen);
		AppendU16Le(archive, 0);
		archive.append(entry.name);
		archive.append(entry.data);

		AppendU32Le(centralDir, 0x02014b50U);
		AppendU16Le(centralDir, 20);
		AppendU16Le(centralDir, 20);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU32Le(centralDir, crc);
		AppendU32Le(centralDir, size);
		AppendU32Le(centralDir, size);
		AppendU16Le(centralDir, nameLen);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU16Le(centralDir, 0);
		AppendU32Le(centralDir, 0);
		AppendU32Le(centralDir, localOffset);
		centralDir.append(entry.name);
	}
	const auto cdOffset = uint32(archive.size());
	const auto cdSize = uint32(centralDir.size());
	const auto count = uint16(entries.size());
	archive.append(centralDir);
	AppendU32Le(archive, 0x06054b50U);
	AppendU16Le(archive, 0);
	AppendU16Le(archive, 0);
	AppendU16Le(archive, count);
	AppendU16Le(archive, count);
	AppendU32Le(archive, cdSize);
	AppendU32Le(archive, cdOffset);
	AppendU16Le(archive, 0);
	return archive;
}

[[nodiscard]] QByteArray MakeSampleSvg(const char *tag) {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect id=\"")
		+ QByteArray(tag)
		+ QByteArray("\" x=\"2\" y=\"2\" width=\"20\" height=\"20\" fill=\"#FFFFFF\"/></svg>");
}

[[nodiscard]] QString CheckBundledResourceAndDeterministicZip() {
	const auto bytes = LoadBundledSolarIconPackBytes();
	if (bytes.isEmpty()) {
		return u"LoadBundledSolarIconPackBytes returned empty bytes"_q;
	}
	const auto size = std::size_t(bytes.size());
	if (size < kMinExpectedArchiveBytes || size > kMaxExpectedArchiveBytes) {
		return u"Bundled solar.icons size outside expected ~300 KiB range: "_q
			+ QString::number(size);
	}

	const auto *raw = reinterpret_cast<const uchar*>(bytes.constData());
	if (size < 22) {
		return u"Bundled solar.icons is smaller than ZIP EOCD"_q;
	}
	const auto eocdPos = size - 22;
	if (ReadU32Le(raw + eocdPos) != 0x06054b50U) {
		return u"Bundled solar.icons EOCD signature not at end of archive"_q;
	}
	const auto totalEntries = ReadU16Le(raw + eocdPos + 10);
	const auto cdSize = std::size_t(ReadU32Le(raw + eocdPos + 12));
	const auto cdOffset = std::size_t(ReadU32Le(raw + eocdPos + 16));
	if (totalEntries < 450 || cdOffset + cdSize != eocdPos) {
		return u"Unexpected ZIP central directory layout in solar.icons"_q;
	}

	auto names = std::vector<QString>();
	names.reserve(totalEntries);
	auto sawMetadata = false;
	auto sawLicense = false;
	auto cursor = cdOffset;
	for (auto i = uint16(0); i != totalEntries; ++i) {
		if (cursor + 46 > eocdPos
			|| ReadU32Le(raw + cursor) != 0x02014b50U) {
			return u"Invalid central directory record in solar.icons"_q;
		}
		const auto method = ReadU16Le(raw + cursor + 10);
		const auto dosTime = ReadU16Le(raw + cursor + 12);
		const auto dosDate = ReadU16Le(raw + cursor + 14);
		const auto nameLen = std::size_t(ReadU16Le(raw + cursor + 28));
		const auto extraLen = std::size_t(ReadU16Le(raw + cursor + 30));
		const auto commentLen = std::size_t(ReadU16Le(raw + cursor + 32));
		const auto name = QString::fromUtf8(
			bytes.constData() + cursor + 46,
			int(nameLen));
		if (method != 8) {
			return u"Non-deflated ZIP entry in solar.icons: "_q + name;
		}
		if (dosTime != kPinnedDosTime || dosDate != kPinnedDosDate) {
			return u"Non-pinned UTC timestamp on solar.icons entry: "_q + name;
		}
		if (name.startsWith(u"__MACOSX/"_q)
			|| name.startsWith(u".claude"_q)
			|| name.endsWith(QLatin1Char('/'))) {
			return u"Unexpected stray or directory entry in solar.icons: "_q
				+ name;
		}
		if (name == u"metadata.json"_q) {
			sawMetadata = true;
		} else if (name == u"LICENSE.txt"_q) {
			sawLicense = true;
		}
		names.push_back(name);
		cursor += 46 + nameLen + extraLen + commentLen;
	}

	auto sortedNames = names;
	std::sort(sortedNames.begin(), sortedNames.end());

	return FirstFailure({
		ExpectTrue("entries strictly sorted", names == sortedNames),
		ExpectTrue("contains metadata.json", sawMetadata),
		ExpectTrue("contains LICENSE.txt", sawLicense),
	});
}

[[nodiscard]] QString CheckSecuritySchemaAttributionAndSvgSanitization() {
	const auto bytes = LoadBundledSolarIconPackBytes();
	const auto externalAttempt = ReadIconPackArchive(
		bytes,
		IconPackReadOptions{ .allowReservedPackId = false });
	const auto bundledRead = ReadIconPackArchive(
		bytes,
		IconPackReadOptions{
			.allowReservedPackId = true,
			.staticAssetValidator = [](const QByteArray &svg) {
				return !Images::SanitizeSvg(svg).isEmpty();
			},
		});
	if (!bundledRead.ok()) {
		return u"Bundled solar.icons failed ReadIconPackArchive: "_q
			+ bundledRead.error;
	}

	const auto &archive = *bundledRead.archive;
	const auto &meta = archive.metadata();
	const auto &licenseText = archive.licenseText();

	auto badSanitize = QString();
	auto badRender = QString();
	const auto checkSvgMap = [&](const base::flat_map<QString, QByteArray> &map) {
		for (const auto &[key, svgBytes] : map) {
			const auto sanitized = Images::SanitizeSvg(svgBytes);
			if (sanitized.isEmpty()) {
				badSanitize = key;
				return;
			}
#ifdef WIREDGRAM_HAS_QT_SVG
			auto renderer = QSvgRenderer(sanitized);
			if (!renderer.isValid() || renderer.defaultSize().isEmpty()) {
				badRender = key;
				return;
			}
#endif // WIREDGRAM_HAS_QT_SVG
		}
	};
	checkSvgMap(archive.desktopStaticIcons());
	if (badSanitize.isEmpty() && badRender.isEmpty()) {
		checkSvgMap(archive.androidAndIconStaticAssets());
	}

	return FirstFailure({
		ExpectTrue(
			"external read rejects reserved solar packId",
			!externalAttempt.ok()
				&& externalAttempt.errorCode
					== IconPackErrorCode::ReservedPackId),
		ExpectTrue("zero skipped assets", archive.skippedAssetCount() == 0),
		ExpectTrue("packId is solar", meta.packId == u"solar"_q),
		ExpectTrue("packName is Solar", meta.packName == u"Solar"_q),
		ExpectTrue("author is @r4in80w", meta.author == u"@r4in80w"_q),
		ExpectTrue("version is 1", meta.version == u"1"_q),
		ExpectTrue("metadata license is CC BY 4.0", meta.license == u"CC BY 4.0"_q),
		ExpectTrue(
			"metadata licenseUrl is CC BY 4.0 URL",
			meta.licenseUrl == u"https://creativecommons.org/licenses/by/4.0/"_q),
		ExpectTrue(
			"metadata attribution names Damir Tuarshev / 480 Design (@r4in80w) and modifications",
			meta.attribution.contains(u"Damir Tuarshev"_q)
				&& meta.attribution.contains(u"480 Design"_q)
				&& meta.attribution.contains(u"@r4in80w"_q)
				&& meta.attribution.contains(
					u"https://creativecommons.org/licenses/by/4.0/"_q)
				&& meta.attribution.contains(u"Adapted"_q)),
		ExpectTrue(
			"LICENSE.txt contains CC BY 4.0 attribution, link, and modification notice",
			licenseText.contains(u"Damir Tuarshev"_q)
				&& licenseText.contains(u"480 Design"_q)
				&& licenseText.contains(u"@r4in80w"_q)
				&& licenseText.contains(u"CC BY 4.0"_q)
				&& licenseText.contains(
					u"https://creativecommons.org/licenses/by/4.0/"_q)
				&& licenseText.contains(u"Modifications Notice"_q)),
		ExpectTrue(
			"all Solar SVGs pass Images::SanitizeSvg",
			badSanitize.isEmpty()),
		ExpectTrue(
			"all Solar SVGs render validly in QSvgRenderer",
			badRender.isEmpty()),
	});
}

[[nodiscard]] QString CheckDesktopIconKeyCoverage() {
	const auto bytes = LoadBundledSolarIconPackBytes();
	const auto read = ReadIconPackArchive(
		bytes,
		IconPackReadOptions{ .allowReservedPackId = true });
	if (!read.ok()) {
		return u"Failed to read bundled solar.icons: "_q + read.error;
	}
	const auto &archive = *read.archive;
	const auto bridgedKeys = AllBridgedDesktopKeys();
	auto missingBridged = QStringList();
	for (const auto keyView : bridgedKeys) {
		const auto key = QString::fromUtf8(keyView.data(), int(keyView.size()));
		if (archive.resolveStaticIcon(key).isEmpty()) {
			missingBridged.push_back(key);
		}
	}

	const auto requiredDesktopNative = std::array<QLatin1StringView, 12>{
		QLatin1StringView("title_button_close"),
		QLatin1StringView("title_button_maximize"),
		QLatin1StringView("title_button_minimize"),
		QLatin1StringView("title_button_restore"),
		QLatin1StringView("title_menu_dots"),
		QLatin1StringView("title_back"),
		QLatin1StringView("title_search"),
		QLatin1StringView("chat/input_smile_face"),
		QLatin1StringView("menu/wallet"),
		QLatin1StringView("settings/account"),
		QLatin1StringView("settings/folders"),
		QLatin1StringView("toast/info"),
	};
	auto missingDesktopNative = QStringList();
	for (const auto key : requiredDesktopNative) {
		const auto qKey = QString(key);
		const auto it = archive.desktopStaticIcons().find(qKey);
		if (it == archive.desktopStaticIcons().end()
			|| archive.resolveStaticIcon(qKey) != it->second) {
			missingDesktopNative.push_back(qKey);
		}
	}

	const auto requiredBridged = std::array<QLatin1StringView, 6>{
		QLatin1StringView("menu/settings"),
		QLatin1StringView("menu/archive"),
		QLatin1StringView("menu/delete"),
		QLatin1StringView("calls/call_answer"),
		QLatin1StringView("chat/input_send"),
		QLatin1StringView("folders/folders_all"),
	};
	auto missingSampleBridged = false;
	for (const auto key : requiredBridged) {
		if (archive.resolveStaticIcon(QString(key)).isEmpty()) {
			missingSampleBridged = true;
		}
	}

	return FirstFailure({
		ExpectTrue(
			"100% of Android-to-Desktop bridged keys resolve",
			missingBridged.isEmpty()),
		ExpectTrue(
			"total resolved desktop keys exceeds full bridge table",
			archive.resolvedDesktopIconCount() > int(bridgedKeys.size())),
		ExpectTrue(
			"desktop-native SVG table populated",
			archive.desktopStaticIcons().size() >= 40),
		ExpectTrue(
			"desktop-native keys resolve directly from desktop table",
			missingDesktopNative.isEmpty()),
		ExpectTrue(
			"representative Android-bridged desktop keys resolve",
			!missingSampleBridged),
	});
}

[[nodiscard]] QString CheckManagerIntegrationDefaultsDisabledAndExport() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"Failed to create QTemporaryDir"_q;
	}
	const auto bundledBytes = LoadBundledSolarIconPackBytes();
	const auto settingsPath = tempDir.filePath(u"wiredgram_settings.json"_q);
	const auto storageDir = IconPackManager::DefaultStorageDir(tempDir.path());

	auto settings = Settings(settingsPath);
	settings.load();
	auto manager = IconPackManager(settings, storageDir);
	const auto mismatch = manager.registerBundledPack(
		LoadBundledSolarIconPackBytes(),
		QLatin1StringView("other"));
	if (mismatch.errorCode != IconPackErrorCode::InvalidMetadata
		|| !manager.packs().empty()) {
		return u"Unexpected bundled ID changed registered packs"_q;
	}
	const auto reg = manager.registerBundledSolarPack();
	manager.loadFromDisk();

	const auto packsInitial = manager.packs();
	const auto summaryInitial = manager.packSummary(u"solar"_q);
	const auto enabledInitial = manager.enabledIds();
	const auto resolvedWhenDisabled
		= manager.resolveStaticIcon(QLatin1String("menu/settings"));
	const auto desktopWhenDisabled
		= manager.resolveStaticIcon(QLatin1String("title_button_close"));

	auto deleteError = QString();
	const auto deleteOk = manager.deletePack(u"solar"_q, &deleteError);

	const auto inspectSameBytes = manager.inspectBytes(bundledBytes);
	const auto installSameBytes = manager.installFromBytes(bundledBytes, true);

	const auto fakeExternalSolar = BuildMinimalZip(
		QJsonDocument(QJsonObject{
			{ u"packId"_q, u"SOLAR"_q },
			{ u"packName"_q, u"Impostor Solar"_q },
			{ u"icons"_q, QJsonObject{
				{ u"msg_settings"_q, u"icon.svg"_q },
			} },
		}).toJson(QJsonDocument::Compact),
		MakeSampleSvg("fake-solar"));
	const auto inspectUpperSolar = manager.inspectBytes(fakeExternalSolar);
	const auto installUpperSolar = manager.installFromBytes(
		fakeExternalSolar,
		true);

	const auto exportPath = tempDir.filePath(u"exported_solar.icons"_q);
	auto exportError = QString();
	const auto exportOk = manager.exportPack(u"solar"_q, exportPath, &exportError);
	auto exportedBytes = QByteArray();
	auto readExportErr = QString();
	const auto readExportOk = ReadFileBytes(
		exportPath,
		exportedBytes,
		&readExportErr);
	const auto reReadExported = ReadIconPackFile(
		exportPath,
		IconPackReadOptions{ .allowReservedPackId = true });

	const auto enableChanged = manager.setPackEnabled(u"solar"_q, true);
	const auto resolvedWhenEnabled
		= manager.resolveStaticIcon(QLatin1String("menu/settings"));
	const auto desktopWhenEnabled
		= manager.resolveStaticIcon(QLatin1String("title_button_close"));

	const auto customOverrideSvg = MakeSampleSvg("custom-top-settings");
	const auto customZip = BuildMinimalZip(
		QJsonDocument(QJsonObject{
			{ u"packId"_q, u"custom.top"_q },
			{ u"packName"_q, u"Custom Top"_q },
			{ u"author"_q, u"@custom"_q },
			{ u"version"_q, u"1.0"_q },
			{ u"desktop"_q, QJsonObject{
				{ u"menu/settings"_q, u"icon.svg"_q },
			} },
		}).toJson(QJsonDocument::Compact),
		customOverrideSvg);
	const auto customInstall = manager.installFromBytes(customZip, true);
	const auto stackedSettings
		= manager.resolveStaticIcon(QLatin1String("menu/settings"));
	const auto stackedFallthrough
		= manager.resolveStaticIcon(QLatin1String("title_button_close"));
	auto flushErr = QString();
	const auto flushOk = settings.flush(&flushErr);

	auto reloadedSettings = Settings(settingsPath);
	const auto reloadedLoad = reloadedSettings.load();
	auto reloadedManager = IconPackManager(reloadedSettings, storageDir);
	const auto reloadedReg = reloadedManager.registerBundledSolarPack();
	reloadedManager.loadFromDisk();

	auto freshDir = QTemporaryDir();
	if (!freshDir.isValid()) {
		return u"Failed to create second QTemporaryDir"_q;
	}
	auto freshSettings = Settings(freshDir.filePath(u"wiredgram_settings.json"_q));
	freshSettings.load();
	auto freshManager = IconPackManager(
		freshSettings,
		IconPackManager::DefaultStorageDir(freshDir.path()));
	const auto freshReg = freshManager.registerBundledSolarPack();
	freshManager.loadFromDisk();

	return FirstFailure({
		ExpectTrue("registerBundledSolarPack succeeds", reg.ok()),
		ExpectTrue("exactly one pack registered initially", packsInitial.size() == 1),
		ExpectTrue(
			"solar summary is bundled and disabled by default",
			summaryInitial.has_value()
				&& summaryInitial->bundled
				&& !summaryInitial->enabled
				&& summaryInitial->metadata.packId == u"solar"_q),
		ExpectTrue("enabledIds empty on fresh profile", enabledInitial.isEmpty()),
		ExpectTrue(
			"disabled solar does not override icons",
			resolvedWhenDisabled.isEmpty() && desktopWhenDisabled.isEmpty()),
		ExpectTrue(
			"bundled solar cannot be deleted",
			!deleteOk && !deleteError.isEmpty() && manager.packSummary(u"solar"_q).has_value()),
		ExpectTrue(
			"inspectBytes blocks external solar archive",
			!inspectSameBytes.ok()
				&& inspectSameBytes.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"installFromBytes blocks external solar archive",
			!installSameBytes.ok()
				&& installSameBytes.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"inspectBytes blocks case-insensitive SOLAR archive",
			!inspectUpperSolar.ok()
				&& inspectUpperSolar.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"installFromBytes blocks case-insensitive SOLAR archive",
			!installUpperSolar.ok()
				&& installUpperSolar.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"exportPack exports bundled solar byte-for-byte cleanly",
			exportOk
				&& exportError.isEmpty()
				&& readExportOk
				&& exportedBytes == bundledBytes
				&& reReadExported.ok()
				&& reReadExported.archive->resolvedDesktopIconCount()
					== summaryInitial->desktopIconCount),
		ExpectTrue(
			"enabling solar resolves bridged and desktop-native icons",
			enableChanged
				&& !resolvedWhenEnabled.isEmpty()
				&& !desktopWhenEnabled.isEmpty()
				&& !Images::SanitizeSvg(resolvedWhenEnabled).isEmpty()
				&& !Images::SanitizeSvg(desktopWhenEnabled).isEmpty()),
		ExpectTrue(
			"custom pack stacked above enabled solar overrides overlapping key and falls through",
			customInstall.ok()
				&& stackedSettings == customOverrideSvg
				&& stackedFallthrough == desktopWhenEnabled),
		ExpectTrue(
			"persisted profile retains enabled solar across restart",
			flushOk
				&& flushErr.isEmpty()
				&& reloadedLoad.ok()
				&& reloadedReg.ok()
				&& reloadedManager.enabledIds().contains(u"solar"_q)
				&& !reloadedManager.resolveStaticIcon(
					QLatin1String("title_button_close")).isEmpty()),
		ExpectTrue(
			"separate fresh profile defaults solar to disabled",
			freshReg.ok()
				&& freshManager.enabledIds().isEmpty()
				&& freshManager.order() == QStringList({ u"solar"_q })),
	});
}

} // namespace

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	const auto checks = std::vector<Check>{
		{
			"bundled_resource_and_deterministic_zip",
			&CheckBundledResourceAndDeterministicZip,
		},
		{
			"security_schema_attribution_and_svg_sanitization",
			&CheckSecuritySchemaAttributionAndSvgSanitization,
		},
		{
			"desktop_icon_key_coverage",
			&CheckDesktopIconKeyCoverage,
		},
		{
			"manager_integration_defaults_disabled_and_export",
			&CheckManagerIntegrationDefaultsDisabledAndExport,
		},
	};
	return Test::NamedChecks::Run(checks);
}
