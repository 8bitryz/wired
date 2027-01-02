/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_runtime.h"

#include "lottie/lottie_icon_override.h"
#include "tests/test_named_checks.hpp"
#include "ui/image/svg_safety.h"
#include "ui/style/style_core.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_palette.h"
#include "wiredgram/wiredgram_files.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <rpl/lifetime.h>
#include <zlib.h>

#include <array>
#include <optional>
#include <utility>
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

[[nodiscard]] QByteArray MakeVerticalBarSvg() {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect x=\"10\" y=\"2\" width=\"4\" height=\"20\" fill=\"#000000\"/>"
		"</svg>");
}

[[nodiscard]] QByteArray MakeLShapeSvg() {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect x=\"2\" y=\"2\" width=\"4\" height=\"20\" fill=\"#000000\"/>"
		"<rect x=\"2\" y=\"18\" width=\"20\" height=\"4\" fill=\"#000000\"/>"
		"</svg>");
}

[[nodiscard]] QByteArray MakeHorizontalBarPng() {
	auto image = QImage(24, 24, QImage::Format_ARGB32);
	image.fill(Qt::transparent);
	for (auto y = 10; y < 14; ++y) {
		for (auto x = 2; x < 22; ++x) {
			image.setPixelColor(x, y, QColor(20, 90, 210, 255));
		}
	}
	return EncodePng(image);
}

[[nodiscard]] QByteArray MakeOpaquePng() {
	auto image = QImage(24, 24, QImage::Format_RGB888);
	image.fill(QColor(255, 255, 255));
	return EncodePng(image);
}

[[nodiscard]] QByteArray MakeUnsafeSvg() {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<script>alert(1)</script>"
		"<rect x=\"10\" y=\"2\" width=\"4\" height=\"20\" fill=\"#000000\"/>"
		"</svg>");
}

[[nodiscard]] QByteArray MakeSingleIconPack(
		const QString &packId,
		const QString &packName,
		const QString &version,
		const QString &desktopKey,
		const QString &fileName,
		const QByteArray &assetBytes) {
	const auto metadata = QJsonDocument(QJsonObject{
		{ u"packId"_q, packId },
		{ u"packName"_q, packName },
		{ u"author"_q, u"@tester"_q },
		{ u"version"_q, version },
		{ u"desktop"_q, QJsonObject{
			{ desktopKey, fileName },
		} },
	}).toJson(QJsonDocument::Compact);
	return BuildZipArchive({
		{ QByteArray("metadata.json"), metadata },
		{ fileName.toUtf8(), assetBytes },
	});
}

[[nodiscard]] QImage RenderIcon(
		const style::icon &icon,
		std::optional<QColor> colorOverride = std::nullopt) {
	auto canvas = QImage(icon.size(), QImage::Format_ARGB32_Premultiplied);
	canvas.fill(Qt::transparent);
	auto painter = QPainter(&canvas);
	if (colorOverride.has_value()) {
		icon.paint(painter, QPoint(0, 0), canvas.width(), *colorOverride);
	} else {
		icon.paint(painter, QPoint(0, 0), canvas.width());
	}
	return canvas;
}

[[nodiscard]] bool IsLit(const QImage &image, int x, int y) {
	return qAlpha(image.pixel(x, y)) > 200;
}

[[nodiscard]] bool IsClear(const QImage &image, int x, int y) {
	return qAlpha(image.pixel(x, y)) == 0;
}

[[nodiscard]] bool MatchesStockSquare(const QImage &image) {
	return IsLit(image, 12, 12)
		&& IsLit(image, 12, 5)
		&& IsLit(image, 5, 12)
		&& IsLit(image, 18, 5);
}

[[nodiscard]] bool MatchesVerticalBar(const QImage &image) {
	return IsLit(image, 12, 12)
		&& IsLit(image, 12, 5)
		&& IsClear(image, 5, 12)
		&& IsClear(image, 18, 12);
}

[[nodiscard]] bool MatchesHorizontalBar(const QImage &image) {
	return IsLit(image, 12, 12)
		&& IsLit(image, 5, 12)
		&& IsLit(image, 18, 12)
		&& IsClear(image, 12, 5)
		&& IsClear(image, 12, 18);
}

[[nodiscard]] bool MatchesLShape(const QImage &image) {
	return IsLit(image, 4, 12)
		&& IsLit(image, 12, 20)
		&& IsClear(image, 12, 12)
		&& IsClear(image, 18, 5);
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

class RepaintProbeWidget final : public QWidget {
public:
	explicit RepaintProbeWidget(QWidget *parent = nullptr);

	[[nodiscard]] int paintCount() const;
	void resetPaintCount();

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	int _paintCount = 0;

};

RepaintProbeWidget::RepaintProbeWidget(QWidget *parent)
: QWidget(parent) {
	resize(32, 32);
}

int RepaintProbeWidget::paintCount() const {
	return _paintCount;
}

void RepaintProbeWidget::resetPaintCount() {
	_paintCount = 0;
}

void RepaintProbeWidget::paintEvent(QPaintEvent *) {
	++_paintCount;
}

[[nodiscard]] QString CheckFreshStartupBundledSolarDisabledStockRendering() {
	static const auto kSettingsMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");

	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"Failed to create QTemporaryDir"_q;
	}
	auto settings = Settings(Settings::DefaultPath(tempDir.path()));
	settings.load();

	auto runtime = IconPackRuntime(
		settings,
		IconPackManager::DefaultStorageDir(tempDir.path()));
	runtime.start();

	const auto solar = runtime.manager().packSummary(u"solar"_q);
	const auto icon = MakeTestIcon(&kSettingsMask);
	const auto rendered = RenderIcon(icon);

	auto secondStartSignals = 0;
	auto lifetime = rpl::lifetime();
	style::PaletteChanged() | rpl::on_next([&] {
		++secondStartSignals;
	}, lifetime);
	const auto versionBeforeSecondStart = style::IconPackVersion();
	const auto paletteBeforeSecondStart = style::PaletteVersion();
	runtime.start();

	return FirstFailure({
		ExpectTrue("runtime started", runtime.started()),
		ExpectTrue(
			"bundled solar registered and disabled by default",
			solar.has_value()
				&& solar->bundled
				&& !solar->enabled
				&& solar->desktopIconCount > 0),
		ExpectTrue(
			"no enabled packs on fresh profile",
			runtime.manager().enabledIds().isEmpty()),
		ExpectTrue("renders stock square when disabled", MatchesStockSquare(rendered)),
		ExpectTrue(
			"second start() is idempotent no-op",
			secondStartSignals == 0
				&& style::IconPackVersion() == versionBeforeSecondStart
				&& style::PaletteVersion() == paletteBeforeSecondStart),
	});
}

[[nodiscard]] QString CheckPersistedStartupBeforeFirstRenderAndPrunesMissing() {
	static const auto kPersistedSettingsMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");

	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"Failed to create QTemporaryDir"_q;
	}
	const auto settingsPath = Settings::DefaultPath(tempDir.path());
	const auto storageDir = IconPackManager::DefaultStorageDir(tempDir.path());
	const auto customPackBytes = MakeSingleIconPack(
		u"custom.startup"_q,
		u"Custom Startup"_q,
		u"1.0"_q,
		u"menu/settings"_q,
		u"settings.svg"_q,
		MakeVerticalBarSvg());
	auto writeErr = QString();
	if (!WiredGram::WriteFileAtomic(
			QDir(storageDir).filePath(u"custom.startup.icons"_q),
			customPackBytes,
			&writeErr)) {
		return u"Failed to seed persisted pack: "_q + writeErr;
	}

	{
		auto seedSettings = Settings(settingsPath);
		seedSettings.setStringList(
			Settings::Section::IconPacks,
			QString(kSettingsOrderKey),
			QStringList{ u"missing.pack"_q, u"custom.startup"_q, u"solar"_q });
		seedSettings.setStringList(
			Settings::Section::IconPacks,
			QString(kSettingsEnabledKey),
			QStringList{ u"missing.pack"_q, u"custom.startup"_q, u"solar"_q });
		if (!seedSettings.flush(&writeErr)) {
			return u"Failed to flush seeded settings: "_q + writeErr;
		}
	}

	auto settings = Settings(settingsPath);
	const auto loadResult = settings.load();
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	const auto icon = MakeTestIcon(&kPersistedSettingsMask);
	const auto firstRender = RenderIcon(icon);
	const auto solarFallthrough = runtime.manager().resolveStaticIcon(
		QLatin1String("title_button_close"));
	const auto expectedOrder = QStringList{ u"custom.startup"_q, u"solar"_q };

	return FirstFailure({
		ExpectTrue("seeded settings loaded", loadResult.loadedFromDisk()),
		ExpectTrue(
			"missing pack pruned from order",
			runtime.manager().order() == expectedOrder),
		ExpectTrue(
			"missing pack pruned from enabledIds",
			runtime.manager().enabledIds() == expectedOrder),
		ExpectTrue(
			"pruned order persisted back to settings",
			settings.stringListValue(
				Settings::Section::IconPacks,
				QString(kSettingsOrderKey)) == expectedOrder),
		ExpectTrue(
			"very first render uses persisted override without stock flash",
			MatchesVerticalBar(firstRender)),
		ExpectTrue(
			"enabled bundled solar serves non-overridden keys",
			!solarFallthrough.isEmpty()
				&& !Images::SanitizeSvg(solarFallthrough).isEmpty()),
	});
}

[[nodiscard]] QString CheckLiveRefreshStackSwitchingAndRepaint() {
	static const auto kLiveMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");

	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"Failed to create QTemporaryDir"_q;
	}
	auto settings = Settings(Settings::DefaultPath(tempDir.path()));
	settings.load();
	auto runtime = IconPackRuntime(
		settings,
		IconPackManager::DefaultStorageDir(tempDir.path()));
	runtime.start();

	auto customPalette = style::palette();
	customPalette.finalize();
	customPalette.setColor(
		QLatin1String("windowActiveTextFg"),
		QColor(0xD9, 0x46, 0xEF, 0xFF));

	const auto icon = MakeTestIcon(&kLiveMask);
	const auto paletteCopy = icon.withPalette(customPalette);
	const auto stockRender = RenderIcon(icon);

	auto probe = RepaintProbeWidget();
	probe.show();
	QCoreApplication::processEvents();
	probe.resetPaintCount();

	auto paletteChanges = 0;
	auto lifetime = rpl::lifetime();
	style::PaletteChanged() | rpl::on_next([&] {
		++paletteChanges;
	}, lifetime);

	const auto packAV1 = MakeSingleIconPack(
		u"pack.a"_q,
		u"Pack A"_q,
		u"1.0"_q,
		u"menu/settings"_q,
		u"a.svg"_q,
		MakeVerticalBarSvg());
	const auto packB = MakeSingleIconPack(
		u"pack.b"_q,
		u"Pack B"_q,
		u"1.0"_q,
		u"menu/settings"_q,
		u"b.png"_q,
		MakeHorizontalBarPng());
	const auto packAV2 = MakeSingleIconPack(
		u"pack.a"_q,
		u"Pack A"_q,
		u"2.0"_q,
		u"menu/settings"_q,
		u"a2.svg"_q,
		MakeLShapeSvg());

	const auto versionBeforeA = style::IconPackVersion();
	const auto installA = runtime.manager().installFromBytes(packAV1, true);
	QCoreApplication::processEvents();
	const auto versionAfterA = style::IconPackVersion();
	const auto paintCountAfterA = probe.paintCount();
	const auto renderA = RenderIcon(icon);
	const auto renderAPaletteCopy = RenderIcon(paletteCopy);
	const auto instanceA = icon.instance(QColor(0x16, 0x8A, 0xCD, 0xFF));

	const auto installB = runtime.manager().installFromBytes(packB, true);
	const auto renderB = RenderIcon(icon);

	const auto movedA = runtime.manager().movePack(u"pack.a"_q, 0);
	const auto renderAfterMove = RenderIcon(icon);

	const auto updateA = runtime.manager().installFromBytes(packAV2, true);
	const auto renderAV2 = RenderIcon(icon);

	const auto disabledA = runtime.manager().setPackEnabled(u"pack.a"_q, false);
	const auto renderAfterDisableA = RenderIcon(icon);

	auto deleteErr = QString();
	const auto deletedB = runtime.manager().deletePack(u"pack.b"_q, &deleteErr);
	const auto renderReverted = RenderIcon(icon);
	const auto renderRevertedPaletteCopy = RenderIcon(paletteCopy);

	const auto versionBeforeSolar = style::IconPackVersion();
	const auto enabledSolar = runtime.manager().setPackEnabled(u"solar"_q, true);
	const auto versionAfterSolar = style::IconPackVersion();
	const auto solarSettings = runtime.manager().resolveStaticIcon(
		QLatin1String("menu/settings"));
	const auto solarTitleClose = runtime.manager().resolveStaticIcon(
		QLatin1String("title_button_close"));

	return FirstFailure({
		ExpectTrue("initial render is stock", MatchesStockSquare(stockRender)),
		ExpectTrue("install Pack A succeeded", installA.ok()),
		ExpectTrue("install Pack A bumped IconPackVersion", versionAfterA > versionBeforeA),
		ExpectTrue("install Pack A repainted visible widget", paintCountAfterA >= 1),
		ExpectTrue("Pack A live render matches vertical bar", MatchesVerticalBar(renderA)),
		ExpectTrue("Pack A withPalette copy invalidated live", MatchesVerticalBar(renderAPaletteCopy)),
		ExpectTrue("Pack A instance() invalidated live", MatchesVerticalBar(instanceA)),
		ExpectTrue("install Pack B succeeded", installB.ok()),
		ExpectTrue("Pack B prepended on top renders horizontal PNG", MatchesHorizontalBar(renderB)),
		ExpectTrue("movePack Pack A to top succeeded", movedA),
		ExpectTrue("reordering switches live back to Pack A", MatchesVerticalBar(renderAfterMove)),
		ExpectTrue("in-place update Pack A v2 succeeded", updateA.ok() && updateA.updated),
		ExpectTrue("in-place update renders Pack A v2 L-shape", MatchesLShape(renderAV2)),
		ExpectTrue("disabling Pack A succeeded", disabledA),
		ExpectTrue("disabling Pack A falls through live to Pack B", MatchesHorizontalBar(renderAfterDisableA)),
		ExpectTrue("deleting Pack B succeeded", deletedB && deleteErr.isEmpty()),
		ExpectTrue("reverted live to stock square", MatchesStockSquare(renderReverted)),
		ExpectTrue("withPalette reverted live to stock square", MatchesStockSquare(renderRevertedPaletteCopy)),
		ExpectTrue("enabling bundled solar succeeded", enabledSolar),
		ExpectTrue("enabling solar bumped IconPackVersion", versionAfterSolar > versionBeforeSolar),
		ExpectTrue(
			"enabled solar resolves desktop and bridged keys",
			!solarSettings.isEmpty() && !solarTitleClose.isEmpty()),
		ExpectTrue("all 7 live mutations fired PaletteChanged", paletteChanges == 7),
	});
}

[[nodiscard]] QString CheckUnsafeAssetValidationFallsThrough() {
	static const auto kValidationMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");

	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"Failed to create QTemporaryDir"_q;
	}
	auto settings = Settings(Settings::DefaultPath(tempDir.path()));
	settings.load();
	auto runtime = IconPackRuntime(
		settings,
		IconPackManager::DefaultStorageDir(tempDir.path()));
	runtime.start();

	const auto bottomPack = MakeSingleIconPack(
		u"pack.bottom"_q,
		u"Bottom Pack"_q,
		u"1.0"_q,
		u"menu/settings"_q,
		u"bottom.svg"_q,
		MakeVerticalBarSvg());
	const auto mixedTopMetadata = QJsonDocument(QJsonObject{
		{ u"packId"_q, u"pack.top"_q },
		{ u"packName"_q, u"Top Mixed Pack"_q },
		{ u"author"_q, u"@tester"_q },
		{ u"version"_q, u"1.0"_q },
		{ u"desktop"_q, QJsonObject{
			{ u"menu/settings"_q, u"unsafe.svg"_q },
			{ u"menu/archive"_q, u"good.svg"_q },
		} },
	}).toJson(QJsonDocument::Compact);
	const auto mixedTopPack = BuildZipArchive({
		{ QByteArray("metadata.json"), mixedTopMetadata },
		{ QByteArray("unsafe.svg"), MakeUnsafeSvg() },
		{ QByteArray("good.svg"), MakeLShapeSvg() },
	});
	const auto opaqueOnlyPack = MakeSingleIconPack(
		u"pack.opaque"_q,
		u"Opaque Pack"_q,
		u"1.0"_q,
		u"menu/settings"_q,
		u"opaque.png"_q,
		MakeOpaquePng());

	const auto installBottom = runtime.manager().installFromBytes(bottomPack, true);
	const auto installTop = runtime.manager().installFromBytes(mixedTopPack, true);
	const auto installOpaque = runtime.manager().installFromBytes(opaqueOnlyPack, true);

	const auto topSummary = runtime.manager().packSummary(u"pack.top"_q);
	const auto icon = MakeTestIcon(&kValidationMask);
	const auto rendered = RenderIcon(icon);
	const auto archiveBytes = runtime.manager().resolveStaticIcon(
		QLatin1String("menu/archive"));

	return FirstFailure({
		ExpectTrue("bottom pack installed", installBottom.ok()),
		ExpectTrue("mixed top pack installed with valid archive key", installTop.ok()),
		ExpectTrue(
			"unsafe SVG in top pack was skipped at load time",
			topSummary.has_value() && topSummary->skippedAssetCount == 1),
		ExpectTrue(
			"menu/settings falls through to bottom pack instead of stock",
			MatchesVerticalBar(rendered)),
		ExpectTrue(
			"valid asset in top pack still resolves",
			!archiveBytes.isEmpty()),
		ExpectTrue(
			"opaque-only PNG pack rejected with NoValidAssets",
			!installOpaque.ok()
				&& installOpaque.errorCode == IconPackErrorCode::NoValidAssets),
	});
}

[[nodiscard]] QString CheckLifetimeCleanupStopsRefreshAndClearsResolver() {
	static const auto kStopMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");
	static const auto kPostStopFreshMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");
	static const auto kPostDestroyFreshMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");
	static const auto kRestartedMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"menu/settings");

	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"Failed to create QTemporaryDir"_q;
	}
	const auto settingsPath = Settings::DefaultPath(tempDir.path());
	const auto storageDir = IconPackManager::DefaultStorageDir(tempDir.path());
	const auto packBytes = MakeSingleIconPack(
		u"pack.cleanup"_q,
		u"Cleanup Pack"_q,
		u"1.0"_q,
		u"menu/settings"_q,
		u"a.svg"_q,
		MakeVerticalBarSvg());

	auto settings = Settings(settingsPath);
	settings.load();
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();
	const auto installed = runtime.manager().installFromBytes(packBytes, true);
	const auto beforeStopRender = RenderIcon(MakeTestIcon(&kStopMask));

	auto paletteSignals = 0;
	auto lifetime = rpl::lifetime();
	style::PaletteChanged() | rpl::on_next([&] {
		++paletteSignals;
	}, lifetime);

	const auto packVersionBeforeStop = style::IconPackVersion();
	const auto paletteVersionBeforeStop = style::PaletteVersion();
	runtime.stop();
	runtime.stop();
	const auto signalsAfterStop = paletteSignals;

	const auto toggleOffAfterStop = runtime.manager().setPackEnabled(
		u"pack.cleanup"_q,
		false);
	const auto toggleOnAfterStop = runtime.manager().setPackEnabled(
		u"pack.cleanup"_q,
		true);
	const auto signalsAfterMutations = paletteSignals;
	const auto packVersionAfterMutations = style::IconPackVersion();
	const auto paletteVersionAfterMutations = style::PaletteVersion();
	const auto postStopFreshRender = RenderIcon(MakeTestIcon(&kPostStopFreshMask));

	auto flushErr = QString();
	const auto flushed = settings.flush(&flushErr);

	auto signalsBeforeDestroy = 0;
	auto signalsAfterDestroy = 0;
	{
		auto scopedSettings = Settings(settingsPath);
		scopedSettings.load();
		auto scopedRuntime = IconPackRuntime(scopedSettings, storageDir);
		scopedRuntime.start();
		signalsBeforeDestroy = paletteSignals;
	}
	signalsAfterDestroy = paletteSignals;
	const auto postDestroyFreshRender = RenderIcon(
		MakeTestIcon(&kPostDestroyFreshMask));

	auto restartSettings = Settings(settingsPath);
	restartSettings.load();
	auto restartedRuntime = IconPackRuntime(restartSettings, storageDir);
	restartedRuntime.start();
	const auto restartedRender = RenderIcon(MakeTestIcon(&kRestartedMask));
	restartedRuntime.stop();

	return FirstFailure({
		ExpectTrue("cleanup pack installed", installed.ok()),
		ExpectTrue("active runtime renders override", MatchesVerticalBar(beforeStopRender)),
		ExpectTrue("stop() marks runtime stopped", !runtime.started()),
		ExpectTrue("stop() does not fire PaletteChanged during teardown", signalsAfterStop == 0),
		ExpectTrue("manager mutations after stop still update state", toggleOffAfterStop && toggleOnAfterStop),
		ExpectTrue(
			"manager mutations after stop do not trigger ApplyIconPack",
			signalsAfterMutations == 0
				&& packVersionAfterMutations == packVersionBeforeStop
				&& paletteVersionAfterMutations == paletteVersionBeforeStop),
		ExpectTrue(
			"global resolver cleared on stop (uncached mask renders stock)",
			MatchesStockSquare(postStopFreshRender)),
		ExpectTrue("settings flushed", flushed && flushErr.isEmpty()),
		ExpectTrue(
			"destructor does not fire PaletteChanged and clears global resolver",
			signalsBeforeDestroy == 1
				&& signalsAfterDestroy == signalsBeforeDestroy
				&& MatchesStockSquare(postDestroyFreshRender)),
		ExpectTrue(
			"restarted runtime cleanly re-applies persisted stack",
			MatchesVerticalBar(restartedRender)),
	});
}

[[nodiscard]] QString CheckAnimatedOverrides() {
	auto root = QTemporaryDir();
	auto settings = Settings(Settings::DefaultPath(root.path()));
	settings.load();
	auto runtime = IconPackRuntime(
		settings,
		IconPackManager::DefaultStorageDir(root.path()));
	runtime.start();
	const auto animation = QByteArray(
		R"({"v":"5.7.4","fr":60,"ip":0,"op":30,"w":24,"h":24,"layers":[]})");
	const auto bytes = BuildZipArchive({
		{ "metadata.json", R"({
			"packId":"animated", "packName":"Test", "version":"1",
			"author":"@test",
			"icons":{"lottie:voice_and_video":"animation.json"},
			"desktop":{
				"lottie:calls/voice":"animation.json",
				"lottie:photo_editor_pen@0":"vertical.svg",
				"lottie:photo_editor_pen@20":"horizontal.png",
				"profile/unmute":"vertical.svg",
				"profile/mute":"horizontal.png"
			}
		})" },
		{ "animation.json", animation },
		{ "vertical.svg", MakeVerticalBarSvg() },
		{ "horizontal.png", MakeHorizontalBarPng() },
	});
	if (!runtime.manager().installFromBytes(bytes, true).ok()) {
		return u"Animated fixture did not install"_q;
	}
	const auto resolve = [](QString path) {
		return Lottie::ResolveIconOverride({}, path, {});
	};
	const auto voice = u":/animations/chat/voice_to_video.tgs"_q;
	const auto pen = Lottie::ResolveIconOverride(u"photo_editor_pen"_q, {}, {});
	const auto mute = Lottie::ResolveIconOverride(u"profile_muting"_q, {}, {});
	const auto render = [](const Lottie::IconOverride &icon, int frame) {
		auto image = QImage(24, 24, QImage::Format_ARGB32_Premultiplied);
		image.fill(Qt::transparent);
		if (icon.render && icon.render(image, frame, 21, Qt::red)) {
			return image;
		}
		return QImage();
	};
	const auto first = render(pen, 0);
	const auto middle = render(pen, 10);
	const auto last = render(pen, 20);
	const auto synthetic = render(mute, 20);
	if (first.isNull() || middle.isNull() || last.isNull() || synthetic.isNull()) {
		return u"Missing static keyframes or synthesized transition"_q;
	}
	const auto resolved = resolve(voice);
	const auto call = resolve(u":/icons/calls/voice.lottie"_q);
	const auto sticker = resolve(u":/stickers/chat/voice_to_video.tgs"_q);
	const auto custom = Lottie::ResolveIconOverride({}, voice, animation);
	const auto disabled = runtime.manager().setPackEnabled(u"animated"_q, false);
	return FirstFailure({
		ExpectTrue("external media untouched", sticker.animation.isEmpty()
			&& !sticker.render && custom.animation.isEmpty() && !custom.render),
		ExpectTrue("Android animation bridge", resolved.animation == animation),
		ExpectTrue("UI Lottie resource", call.animation == animation),
		ExpectTrue("keyframe endpoints", MatchesVerticalBar(first)
			&& MatchesHorizontalBar(last)),
		ExpectTrue("tinted crossfade", middle.pixelColor(12, 12).red() == 255
			&& middle.pixelColor(12, 6).alpha() > 0
			&& middle.pixelColor(12, 6).alpha() < 255
			&& middle.pixelColor(6, 12).alpha() > 0),
		ExpectTrue("static compatibility", synthetic == last),
		ExpectTrue("live disable", disabled && resolve(voice).animation.isEmpty()),
	});
}

[[nodiscard]] QString CheckPartialVoiceVideoOverrides() {
	for (const auto voice : { true, false }) {
		auto root = QTemporaryDir();
		auto settings = Settings(Settings::DefaultPath(root.path()));
		settings.load();
		auto runtime = IconPackRuntime(
			settings,
			IconPackManager::DefaultStorageDir(root.path()));
		runtime.start();
		const auto pack = MakeSingleIconPack(
			u"partial"_q,
			u"Partial"_q,
			u"1"_q,
			voice ? u"chat/input_record"_q : u"chat/input_video"_q,
			u"bar.svg"_q,
			MakeVerticalBarSvg());
		if (!runtime.manager().installFromBytes(pack, true).ok()) {
			return u"Partial voice/video fixture did not install"_q;
		}
		const auto mic = Lottie::ResolveIconOverride(
			{}, u":/animations/chat/voice_to_video.tgs"_q, {});
		const auto camera = Lottie::ResolveIconOverride(
			{}, u":/animations/chat/video_to_voice.tgs"_q, {});
		const auto &stock = voice ? camera : mic;
		const auto &custom = voice ? mic : camera;
		if (stock.render || !stock.animation.isEmpty()) {
			return u"Partial pack replaced the opposite recording mode"_q;
		}
		auto image = QImage(24, 24, QImage::Format_ARGB32_Premultiplied);
		for (const auto frame : { 0, 10, 20 }) {
			if (!custom.render
				|| !custom.render(image, frame, 21, Qt::red)
				|| !MatchesVerticalBar(image)) {
				return u"Partial pack lost its customized recording mode"_q;
			}
		}
	}
	return {};
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{
			"icon-runtime.partial-voice-video-overrides",
			CheckPartialVoiceVideoOverrides,
		},
		{ "icon-runtime.animated-overrides", CheckAnimatedOverrides },
		{
			"icon-runtime.fresh-startup-bundled-solar-disabled-stock-rendering",
			CheckFreshStartupBundledSolarDisabledStockRendering,
		},
		{
			"icon-runtime.persisted-startup-applies-before-first-render-and-prunes-missing",
			CheckPersistedStartupBeforeFirstRenderAndPrunesMissing,
		},
		{
			"icon-runtime.live-refresh-stack-switching-and-widget-repaint",
			CheckLiveRefreshStackSwitchingAndRepaint,
		},
		{
			"icon-runtime.unsafe-asset-validation-falls-through-to-lower-pack",
			CheckUnsafeAssetValidationFallsThrough,
		},
		{
			"icon-runtime.lifetime-cleanup-stops-refresh-and-clears-resolver",
			CheckLifetimeCleanupStopsRefreshAndClearsResolver,
		},
	};
}

} // namespace

int main(int argc, char **argv) {
	if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}
	auto app = QApplication(argc, argv);
	style::main_palette::reset();
	const auto result = Test::NamedChecks::Run(Checks());
	style::internal::DestroyIcons();
	return result;
}
