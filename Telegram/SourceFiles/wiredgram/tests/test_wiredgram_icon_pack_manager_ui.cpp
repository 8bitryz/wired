/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_preview.h"

#include "tests/test_named_checks.hpp"
#include "ui/style/style_core.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_palette.h"
#include "wiredgram/wiredgram_files.h"
#include "wiredgram/wiredgram_icon_pack_runtime.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QBuffer>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtWidgets/QApplication>

#include <zlib.h>

#include <array>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::Settings;
using namespace WiredGram::IconPacks;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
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

struct ZipEntryInput {
	QByteArray name;
	QByteArray data;
};

[[nodiscard]] QByteArray BuildZipArchive(
		const std::vector<ZipEntryInput> &entries) {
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

[[nodiscard]] QByteArray EncodePng(const QImage &image) {
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	image.save(&buffer, "PNG");
	return bytes;
}

[[nodiscard]] QByteArray MakeColoredBarPng(bool horizontal) {
	auto image = QImage(24, 24, QImage::Format_ARGB32);
	image.fill(Qt::transparent);
	for (auto y = (horizontal ? 10 : 2); y < (horizontal ? 14 : 22); ++y) {
		for (auto x = (horizontal ? 2 : 10); x < (horizontal ? 22 : 14); ++x) {
			image.setPixelColor(x, y, QColor(30, 120, 220, 255));
		}
	}
	return EncodePng(image);
}

[[nodiscard]] QByteArray MakeTestPack(
		const QString &packId,
		const QString &packName,
		const QString &version,
		const QString &author,
		const QString &desktopKey,
		const QByteArray &iconBytes) {
	auto desktop = QJsonObject();
	desktop.insert(desktopKey, u"icons/main.png"_q);
	auto meta = QJsonObject();
	meta.insert(u"schemaVersion"_q, 1);
	meta.insert(u"packId"_q, packId);
	meta.insert(u"packName"_q, packName);
	meta.insert(u"author"_q, author);
	meta.insert(u"version"_q, version);
	meta.insert(u"desktop"_q, desktop);

	return BuildZipArchive({
		{ "metadata.json", QJsonDocument(meta).toJson(QJsonDocument::Compact) },
		{ "icons/main.png", iconBytes },
	});
}

constexpr char kStockSquareSvgLiteral[] =
	"SVG:<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
	"<rect x=\"2\" y=\"2\" width=\"20\" height=\"20\" fill=\"#ffffff\"/>"
	"</svg>";

[[nodiscard]] const auto &StockSquareSvgData() {
	static const auto kData = [] {
		auto bytes = std::array<uchar, sizeof(kStockSquareSvgLiteral) - 1>{};
		for (auto i = std::size_t(0); i != bytes.size(); ++i) {
			bytes[i] = static_cast<uchar>(kStockSquareSvgLiteral[i]);
		}
		return bytes;
	}();
	return kData;
}

[[nodiscard]] style::icon MakeTestIcon(const style::internal::IconMask *mask) {
	const auto color = style::main_palette::get()->windowActiveTextFg();
	return style::icon(
		std::in_place,
		style::internal::MonoIcon(mask, color, QMargins()));
}

[[nodiscard]] QImage RenderStyleIcon(const style::icon &icon) {
	auto canvas = QImage(icon.size(), QImage::Format_ARGB32_Premultiplied);
	canvas.fill(Qt::transparent);
	auto painter = QPainter(&canvas);
	icon.paint(painter, QPoint(0, 0), canvas.width(), QColor(255, 255, 255));
	return canvas;
}

[[nodiscard]] bool IsVerticalBar(const QImage &img) {
	return (img.pixelColor(12, 2).alpha() > 200)
		&& (img.pixelColor(2, 12).alpha() == 0);
}

[[nodiscard]] bool IsHorizontalBar(const QImage &img) {
	return (img.pixelColor(2, 12).alpha() > 200)
		&& (img.pixelColor(12, 2).alpha() == 0);
}

[[nodiscard]] bool IsStockSquare(const QImage &img) {
	return (img.pixelColor(3, 3).alpha() > 200)
		&& (img.pixelColor(20, 20).alpha() > 200);
}

[[nodiscard]] bool HasExactTintColor(const QImage &tinted, QColor expected) {
	if (tinted.isNull()) {
		return false;
	}
	auto sawInk = false;
	for (auto y = 0; y != tinted.height(); ++y) {
		for (auto x = 0; x != tinted.width(); ++x) {
			const auto c = tinted.pixelColor(x, y);
			if (c.alpha() == 255) {
				sawInk = true;
				if (c.red() != expected.red()
					|| c.green() != expected.green()
					|| c.blue() != expected.blue()) {
					return false;
				}
			} else if (c.alpha() == 0) {
				if (c.red() != 0 || c.green() != 0 || c.blue() != 0) {
					return false;
				}
			}
		}
	}
	return sawInk;
}

QString CheckFreshProfileSolarAndLockedDefaultFallback() {
	QTemporaryDir tempDir;
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto settingsPath = tempDir.filePath(u"settings.json"_q);
	const auto storageDir = tempDir.filePath(u"icon_packs"_q);

	auto settings = Settings(settingsPath);
	settings.load();
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	const auto initialRows = BuildPackListRows(
		runtime.manager(),
		u"Telegram (Default)"_q,
		u"Stock fallback icons"_q);
	const auto initialSolarOverride
		= runtime.manager().resolveStaticIcon(u"settings/account"_q);

	const auto toggledOn = runtime.manager().setPackEnabled(u"solar"_q, true);
	const auto afterEnableRows = BuildPackListRows(
		runtime.manager(),
		u"Telegram (Default)"_q,
		u"Stock fallback icons"_q);
	const auto enabledSolarOverride
		= runtime.manager().resolveStaticIcon(u"settings/account"_q);

	runtime.stop();
	auto flushErr = QString();
	const auto flushed = settings.flush(&flushErr);

	auto reloadedSettings = Settings(settingsPath);
	const auto reloadedLoad = reloadedSettings.load();
	auto reloadedRuntime = IconPackRuntime(reloadedSettings, storageDir);
	reloadedRuntime.start();
	const auto reloadedRows = BuildPackListRows(
		reloadedRuntime.manager(),
		u"Telegram (Default)"_q,
		u"Stock fallback icons"_q);
	reloadedRuntime.stop();

	return FirstFailure({
		ExpectTrue(
			"fresh profile lists Solar above locked Telegram (Default)",
			initialRows.size() == 2
				&& initialRows[0].packId == u"solar"_q
				&& !initialRows[0].isDefaultFallback
				&& initialRows[0].bundled
				&& !initialRows[0].enabled
				&& initialRows[1].isDefaultFallback
				&& initialRows[1].title == u"Telegram (Default)"_q
				&& initialRows[1].enabled),
		ExpectTrue(
			"Solar has bundled badge and allows toggle/reorder/preview/export but not delete",
			initialRows.size() == 2
				&& initialRows[0].capabilities.showBundledBadge
				&& initialRows[0].capabilities.toggleable
				&& initialRows[0].capabilities.reorderable
				&& initialRows[0].capabilities.canPreview
				&& initialRows[0].capabilities.canExport
				&& !initialRows[0].capabilities.canDelete),
		ExpectTrue(
			"Telegram (Default) fallback row is fully locked",
			initialRows.size() == 2
				&& !initialRows[1].capabilities.toggleable
				&& !initialRows[1].capabilities.reorderable
				&& !initialRows[1].capabilities.canPreview
				&& !initialRows[1].capabilities.canExport
				&& !initialRows[1].capabilities.canDelete
				&& !initialRows[1].capabilities.showBundledBadge),
		ExpectTrue(
			"Solar starts disabled on fresh profile with no active override",
			initialSolarOverride.isEmpty()),
		ExpectTrue(
			"enabling Solar in one click activates overrides immediately",
			toggledOn
				&& afterEnableRows.size() == 2
				&& afterEnableRows[0].enabled
				&& !enabledSolarOverride.isEmpty()),
		ExpectTrue(
			"Solar enabled state persists across restart",
			flushed
				&& flushErr.isEmpty()
				&& reloadedLoad.loadedFromDisk()
				&& reloadedRows.size() == 2
				&& reloadedRows[0].packId == u"solar"_q
				&& reloadedRows[0].enabled),
	});
}

QString CheckSubtitlesExportNamesAndTintedPreviewStrip() {
	const auto bothMeta = IconPackMetadata{
		.packId = u"solar"_q,
		.packName = u"Solar"_q,
		.author = u"@r4in80w"_q,
		.version = u"1"_q,
	};
	const auto prefixedVerMeta = IconPackMetadata{
		.packId = u"custom"_q,
		.packName = u"Custom"_q,
		.author = u"@alice"_q,
		.version = u"v2.3"_q,
	};
	const auto versionOnlyMeta = IconPackMetadata{
		.version = u"1.5"_q,
	};
	const auto authorOnlyMeta = IconPackMetadata{
		.author = u"@solo"_q,
	};
	const auto emptyMeta = IconPackMetadata{};

	const auto packBytes = MakeTestPack(
		u"strip_pack"_q,
		u"Strip Pack"_q,
		u"1.0"_q,
		u"@stripper"_q,
		u"top_bar_search"_q,
		MakeColoredBarPng(false));
	const auto parsed = ReadIconPackArchive(packBytes);
	if (!parsed.ok()) {
		return u"failed to parse strip pack: "_q + parsed.error;
	}
	const auto strip = RenderRowPreviewStripMasks(
		*parsed.archive,
		kRowPreviewStripCount,
		kRowPreviewIconPx,
		1);
	const auto lightTint = QColor(0x33, 0x44, 0x55, 0xFF);
	const auto darkTint = QColor(0x66, 0xC2, 0x8B, 0xFF);
	const auto tintedLight = strip.empty()
		? QImage()
		: TintPreviewIconMask(strip[0].whiteAlphaMask, lightTint);
	const auto tintedDark = strip.empty()
		? QImage()
		: TintPreviewIconMask(strip[0].whiteAlphaMask, darkTint);

	auto solarStripCheck = QString();
#if defined(WIREDGRAM_HAS_QT_SVG)
	const auto solarBytes = LoadBundledSolarIconPackBytes();
	const auto solarParsed = ReadIconPackArchive(
		solarBytes,
		IconPackReadOptions{ .allowReservedPackId = true });
	const auto solarStrip = solarParsed.ok()
		? RenderRowPreviewStripMasks(
			*solarParsed.archive,
			kRowPreviewStripCount,
			kRowPreviewIconPx,
			1)
		: std::vector<PreviewIconSample>();
	solarStripCheck = ExpectTrue(
		"bundled Solar renders full 4-icon row preview strip",
		solarParsed.ok() && int(solarStrip.size()) == kRowPreviewStripCount);
#endif

	const auto solarSummary = PackSummary{ .metadata = bothMeta, .bundled = true };
	const auto userSummary = PackSummary{ .metadata = prefixedVerMeta };

	return FirstFailure({
		ExpectTrue(
			"subtitle formats author and unprefixed version",
			FormatPackSubtitle(bothMeta) == u"@r4in80w · v1"_q),
		ExpectTrue(
			"subtitle avoids double v prefix",
			FormatPackSubtitle(prefixedVerMeta) == u"@alice · v2.3"_q),
		ExpectTrue(
			"subtitle handles version-only metadata",
			FormatPackSubtitle(versionOnlyMeta) == u"v1.5"_q),
		ExpectTrue(
			"subtitle handles author-only metadata",
			FormatPackSubtitle(authorOnlyMeta) == u"@solo"_q),
		ExpectTrue(
			"subtitle handles empty metadata",
			FormatPackSubtitle(emptyMeta).isEmpty()),
		ExpectTrue(
			"suggested export filename uses <packId>.icons",
			SuggestedExportFileName(solarSummary) == u"solar.icons"_q
				&& SuggestedExportFileName(userSummary) == u"custom.icons"_q),
		ExpectTrue(
			"row preview strip renders white mask and re-tints cleanly across palettes",
			strip.size() == 1
				&& HasExactTintColor(tintedLight, lightTint)
				&& HasExactTintColor(tintedDark, darkTint)),
		solarStripCheck,
	});
}

QString CheckDragReorderGuardrailsPersistenceAndLiveApply() {
	QTemporaryDir tempDir;
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto settingsPath = tempDir.filePath(u"settings.json"_q);
	const auto storageDir = tempDir.filePath(u"icon_packs"_q);

	auto settings = Settings(settingsPath);
	settings.load();
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	static const auto kDragBarMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"test/ui_drag_bar");
	const auto testIcon = MakeTestIcon(&kDragBarMask);

	const auto verticalBytes = MakeTestPack(
		u"pack_vertical"_q,
		u"Vertical"_q,
		u"1.0"_q,
		u"@vert"_q,
		u"test/ui_drag_bar"_q,
		MakeColoredBarPng(false));
	const auto horizontalBytes = MakeTestPack(
		u"pack_horizontal"_q,
		u"Horizontal"_q,
		u"1.0"_q,
		u"@horiz"_q,
		u"test/ui_drag_bar"_q,
		MakeColoredBarPng(true));

	const auto r1 = runtime.manager().installFromBytes(verticalBytes, true);
	const auto r2 = runtime.manager().installFromBytes(horizontalBytes, true);

	const auto rowsBefore = BuildPackListRows(
		runtime.manager(),
		u"Telegram (Default)"_q);
	const auto imgBefore = RenderStyleIcon(testIcon);
	const auto revBeforeBad = runtime.manager().revision();

	const auto rejectDragFallback = ApplyPackListDragReorder(
		runtime.manager(),
		3,
		0);
	const auto rejectDropOnFallback = ApplyPackListDragReorder(
		runtime.manager(),
		0,
		3);
	const auto rejectNegative = ApplyPackListDragReorder(
		runtime.manager(),
		-1,
		0);
	const auto rejectOutOfBounds = ApplyPackListDragReorder(
		runtime.manager(),
		0,
		99);
	const auto rejectSameIndex = ApplyPackListDragReorder(
		runtime.manager(),
		1,
		1);
	const auto revAfterBad = runtime.manager().revision();

	auto changeEvents = 0;
	auto lifetime = rpl::lifetime();
	runtime.manager().changes(
	) | rpl::on_next([&] {
		++changeEvents;
	}, lifetime);

	const auto moved = ApplyPackListDragReorder(runtime.manager(), 1, 0);
	const auto rowsAfter = BuildPackListRows(
		runtime.manager(),
		u"Telegram (Default)"_q);
	const auto imgAfter = RenderStyleIcon(testIcon);

	runtime.stop();
	auto flushErr = QString();
	const auto flushed = settings.flush(&flushErr);

	auto reloadedSettings = Settings(settingsPath);
	const auto reloadedLoad = reloadedSettings.load();
	auto reloadedRuntime = IconPackRuntime(reloadedSettings, storageDir);
	reloadedRuntime.start();
	const auto reloadedRows = BuildPackListRows(
		reloadedRuntime.manager(),
		u"Telegram (Default)"_q);
	const auto imgReloaded = RenderStyleIcon(testIcon);
	reloadedRuntime.stop();

	return FirstFailure({
		ExpectTrue("both user packs installed", r1.ok() && r2.ok()),
		ExpectTrue(
			"initial order puts latest pack on top and default locked at bottom",
			rowsBefore.size() == 4
				&& rowsBefore[0].packId == u"pack_horizontal"_q
				&& rowsBefore[1].packId == u"pack_vertical"_q
				&& rowsBefore[2].packId == u"solar"_q
				&& rowsBefore[3].isDefaultFallback),
		ExpectTrue(
			"initial live icon matches top-most enabled pack (horizontal)",
			IsHorizontalBar(imgBefore)),
		ExpectTrue(
			"dragging or dropping onto locked fallback or invalid indices is rejected",
			!rejectDragFallback
				&& !rejectDropOnFallback
				&& !rejectNegative
				&& !rejectOutOfBounds
				&& !rejectSameIndex
				&& revBeforeBad == revAfterBad),
		ExpectTrue(
			"valid drag reorder succeeds, notifies changes, and keeps default locked at bottom",
			moved
				&& changeEvents == 1
				&& rowsAfter.size() == 4
				&& rowsAfter[0].packId == u"pack_vertical"_q
				&& rowsAfter[1].packId == u"pack_horizontal"_q
				&& rowsAfter[2].packId == u"solar"_q
				&& rowsAfter[3].isDefaultFallback),
		ExpectTrue(
			"drag reorder refreshes live style::icon immediately to vertical",
			IsVerticalBar(imgAfter)),
		ExpectTrue(
			"dragged order persists across restart and applies live",
			flushed
				&& flushErr.isEmpty()
				&& reloadedLoad.loadedFromDisk()
				&& reloadedRows.size() == 4
				&& reloadedRows[0].packId == u"pack_vertical"_q
				&& reloadedRows[1].packId == u"pack_horizontal"_q
				&& reloadedRows[2].packId == u"solar"_q
				&& reloadedRows[3].isDefaultFallback
				&& IsVerticalBar(imgReloaded)),
	});
}

QString CheckBundledVsUserCapabilitiesExportAndDelete() {
	QTemporaryDir tempDir;
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto settings = Settings(tempDir.filePath(u"settings.json"_q));
	settings.load();
	const auto storageDir = tempDir.filePath(u"icon_packs"_q);
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	const auto userBytes = MakeTestPack(
		u"pack_user"_q,
		u"User Pack"_q,
		u"1.2"_q,
		u"@author"_q,
		u"top_bar_search"_q,
		MakeColoredBarPng(false));
	const auto installed = runtime.manager().installFromBytes(userBytes, true);
	runtime.manager().setPackEnabled(u"solar"_q, true);

	const auto userSummary = runtime.manager().packSummary(u"pack_user"_q);
	const auto solarSummary = runtime.manager().packSummary(u"solar"_q);
	const auto userCaps = userSummary
		? PackCapabilitiesFor(*userSummary)
		: PackRowCapabilities{};
	const auto solarCaps = solarSummary
		? PackCapabilitiesFor(*solarSummary)
		: PackRowCapabilities{};

	const auto exportedSolarPath = tempDir.filePath(u"exported_solar.icons"_q);
	const auto exportedUserPath = tempDir.filePath(u"exported_user.icons"_q);
	auto solarExportErr = QString();
	auto userExportErr = QString();
	const auto solarExportOk = runtime.manager().exportPack(
		u"solar"_q,
		exportedSolarPath,
		&solarExportErr);
	const auto userExportOk = runtime.manager().exportPack(
		u"pack_user"_q,
		exportedUserPath,
		&userExportErr);
	const auto reparsedSolar = ReadIconPackFile(
		exportedSolarPath,
		IconPackReadOptions{ .allowReservedPackId = true });
	auto exportedUserBytes = QByteArray();
	const auto readExportedUser = WiredGram::ReadFileBytes(
		exportedUserPath,
		exportedUserBytes);

	auto deleteSolarErr = QString();
	const auto deleteSolarBlocked = !runtime.manager().deletePack(
		u"solar"_q,
		&deleteSolarErr);
	const auto userDiskPath = QDir(storageDir).filePath(u"pack_user.icons"_q);
	const auto userExistedBeforeDelete = QFileInfo::exists(userDiskPath);

	auto deleteUserErr = QString();
	const auto deleteUserOk = runtime.manager().deletePack(
		u"pack_user"_q,
		&deleteUserErr);
	const auto userExistsAfterDelete = QFileInfo::exists(userDiskPath);
	const auto rowsAfterDelete = BuildPackListRows(
		runtime.manager(),
		u"Telegram (Default)"_q);

	runtime.stop();

	return FirstFailure({
		ExpectTrue("user pack installed", installed.ok()),
		ExpectTrue(
			"user pack allows preview/export/delete without bundled badge",
			userSummary.has_value()
				&& userCaps.canPreview
				&& userCaps.canExport
				&& userCaps.canDelete
				&& !userCaps.showBundledBadge),
		ExpectTrue(
			"bundled Solar allows preview/export, shows badge, disallows delete",
			solarSummary.has_value()
				&& solarCaps.canPreview
				&& solarCaps.canExport
				&& !solarCaps.canDelete
				&& solarCaps.showBundledBadge),
		ExpectTrue(
			"exporting bundled Solar produces valid re-parseable .icons archive",
			solarExportOk
				&& solarExportErr.isEmpty()
				&& reparsedSolar.ok()
				&& reparsedSolar.archive->metadata().packId == u"solar"_q),
		ExpectTrue(
			"exporting user pack produces exact byte-identical .icons archive",
			userExportOk
				&& userExportErr.isEmpty()
				&& readExportedUser
				&& exportedUserBytes == userBytes),
		ExpectTrue(
			"deleting bundled Solar is refused and preserves Solar",
			deleteSolarBlocked
				&& !deleteSolarErr.isEmpty()
				&& runtime.manager().packSummary(u"solar"_q).has_value()),
		ExpectTrue(
			"deleting user pack removes disk file and updates list immediately",
			userExistedBeforeDelete
				&& deleteUserOk
				&& deleteUserErr.isEmpty()
				&& !userExistsAfterDelete
				&& rowsAfterDelete.size() == 2
				&& rowsAfterDelete[0].packId == u"solar"_q
				&& rowsAfterDelete[1].isDefaultFallback),
	});
}

QString CheckEndToEndInstallEnableReorderExportDeleteFlow() {
	QTemporaryDir tempDir;
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	const auto settingsPath = tempDir.filePath(u"settings.json"_q);
	const auto storageDir = tempDir.filePath(u"icon_packs"_q);
	auto settings = Settings(settingsPath);
	settings.load();
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	static const auto kE2eBarMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"test/ui_e2e_bar");
	const auto testIcon = MakeTestIcon(&kE2eBarMask);

	const auto initialStock = IsStockSquare(RenderStyleIcon(testIcon));

	// Step 1: Enable bundled Solar in one click.
	const auto solarOn = runtime.manager().setPackEnabled(u"solar"_q, true);

	// Step 2: Install pack_a from local .icons file (via shared Prepare helper).
	const auto packAPath = tempDir.filePath(u"pack_a.icons"_q);
	const auto packABytes = MakeTestPack(
		u"pack_a"_q,
		u"Pack A"_q,
		u"1.0"_q,
		u"@dev_a"_q,
		u"test/ui_e2e_bar"_q,
		MakeColoredBarPng(false));
	if (!WiredGram::WriteFileAtomic(packAPath, packABytes)) {
		return u"failed to write pack_a.icons"_q;
	}
	const auto prepA = PrepareIconPackInstallFromFile(
		runtime.manager(),
		packAPath);
	const auto instA = runtime.manager().installFromBytes(
		prepA.validatedArchiveBytes,
		true);
	const auto afterAIsVertical = IsVerticalBar(RenderStyleIcon(testIcon));

	// Step 3: Install pack_b from local .icons file (horizontal bar, top of stack).
	const auto packBPath = tempDir.filePath(u"pack_b.icons"_q);
	const auto packBBytes = MakeTestPack(
		u"pack_b"_q,
		u"Pack B"_q,
		u"1.0"_q,
		u"@dev_b"_q,
		u"test/ui_e2e_bar"_q,
		MakeColoredBarPng(true));
	if (!WiredGram::WriteFileAtomic(packBPath, packBBytes)) {
		return u"failed to write pack_b.icons"_q;
	}
	const auto prepB = PrepareIconPackInstallFromFile(
		runtime.manager(),
		packBPath);
	const auto instB = runtime.manager().installFromBytes(
		prepB.validatedArchiveBytes,
		true);
	const auto afterBIsHorizontal = IsHorizontalBar(RenderStyleIcon(testIcon));

	// Step 4: Reorder pack_a above pack_b -> vertical bar wins live.
	const auto reordered = ApplyPackListDragReorder(runtime.manager(), 1, 0);
	const auto afterReorderIsVertical = IsVerticalBar(RenderStyleIcon(testIcon));

	// Step 5: Disable pack_a -> pack_b (horizontal) shines through live.
	const auto disabledA = runtime.manager().setPackEnabled(u"pack_a"_q, false);
	const auto afterDisableAIsHorizontal
		= IsHorizontalBar(RenderStyleIcon(testIcon));

	// Step 6: Export pack_a and Solar.
	const auto expAPath = tempDir.filePath(u"exp_a.icons"_q);
	const auto expSolarPath = tempDir.filePath(u"exp_solar.icons"_q);
	const auto expAOk = runtime.manager().exportPack(u"pack_a"_q, expAPath);
	const auto expSolarOk = runtime.manager().exportPack(u"solar"_q, expSolarPath);

	// Step 7: Delete pack_b -> falls back to stock square (pack_a disabled).
	const auto delBOk = runtime.manager().deletePack(u"pack_b"_q);
	const auto afterDelBIsStock = IsStockSquare(RenderStyleIcon(testIcon));

	// Step 8: Re-enable pack_a -> vertical bar live; delete pack_a -> stock square.
	const auto reenabledA = runtime.manager().setPackEnabled(u"pack_a"_q, true);
	const auto afterReenableAIsVertical
		= IsVerticalBar(RenderStyleIcon(testIcon));
	const auto delAOk = runtime.manager().deletePack(u"pack_a"_q);
	const auto afterDelAIsStock = IsStockSquare(RenderStyleIcon(testIcon));

	// Step 9: Disable Solar -> all packs off, only Solar + Default remain.
	const auto solarOff = runtime.manager().setPackEnabled(u"solar"_q, false);
	const auto finalRows = BuildPackListRows(
		runtime.manager(),
		u"Telegram (Default)"_q);

	runtime.stop();

	return FirstFailure({
		ExpectTrue("initial icon renders stock default", initialStock),
		ExpectTrue("Solar enables in one click", solarOn),
		ExpectTrue(
			"pack_a prepares and installs from file and applies vertical bar live",
			prepA.ok() && instA.ok() && afterAIsVertical),
		ExpectTrue(
			"pack_b installs on top and applies horizontal bar live",
			prepB.ok() && instB.ok() && afterBIsHorizontal),
		ExpectTrue(
			"drag reorder moves pack_a to top and applies vertical bar live",
			reordered && afterReorderIsVertical),
		ExpectTrue(
			"disabling top pack falls through live to lower enabled pack",
			disabledA && afterDisableAIsHorizontal),
		ExpectTrue(
			"exporting both user and bundled packs succeeds",
			expAOk
				&& expSolarOk
				&& QFileInfo::exists(expAPath)
				&& QFileInfo::exists(expSolarPath)),
		ExpectTrue(
			"deleting pack_b reverts live to stock default",
			delBOk && afterDelBIsStock),
		ExpectTrue(
			"re-enabling and deleting pack_a toggles and reverts live cleanly",
			reenabledA && afterReenableAIsVertical && delAOk && afterDelAIsStock),
		ExpectTrue(
			"disabling Solar leaves Solar disabled above locked Telegram (Default)",
			solarOff
				&& finalRows.size() == 2
				&& finalRows[0].packId == u"solar"_q
				&& !finalRows[0].enabled
				&& finalRows[1].isDefaultFallback
				&& finalRows[1].enabled),
	});
}

} // namespace

int main(int argc, char **argv) {
	if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}
	auto app = QApplication(argc, argv);
	style::main_palette::reset();

	const std::vector<Check> checks = {
		{
			"icon-manager-ui.fresh-profile-solar-and-locked-default",
			&CheckFreshProfileSolarAndLockedDefaultFallback,
		},
		{
			"icon-manager-ui.subtitles-export-names-and-tinted-strip",
			&CheckSubtitlesExportNamesAndTintedPreviewStrip,
		},
		{
			"icon-manager-ui.drag-reorder-guardrails-persistence-live",
			&CheckDragReorderGuardrailsPersistenceAndLiveApply,
		},
		{
			"icon-manager-ui.bundled-vs-user-capabilities-export-delete",
			&CheckBundledVsUserCapabilitiesExportAndDelete,
		},
		{
			"icon-manager-ui.e2e-install-enable-reorder-export-delete",
			&CheckEndToEndInstallEnableReorderExportDeleteFlow,
		},
	};
	const auto result = Test::NamedChecks::Run(checks);
	style::internal::DestroyIcons();
	return result;
}
