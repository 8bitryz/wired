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

[[nodiscard]] QByteArray MakeVerticalBarSvg() {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect x=\"10\" y=\"2\" width=\"4\" height=\"20\" fill=\"#204080\"/>"
		"</svg>");
}

[[nodiscard]] QByteArray MakeUnsafeScriptSvg() {
	return QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<script>alert(1)</script>"
		"<rect x=\"10\" y=\"2\" width=\"4\" height=\"20\" fill=\"#000000\"/>"
		"</svg>");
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

[[nodiscard]] QByteArray MakeOpaqueRgbPng() {
	auto image = QImage(24, 24, QImage::Format_RGB888);
	image.fill(QColor(200, 100, 50));
	return EncodePng(image);
}

[[nodiscard]] QByteArray MakeMinimalLottieJson() {
	return QByteArray(
		"{\"v\":\"5.7.4\",\"fr\":30,\"ip\":0,\"op\":30,\"w\":64,\"h\":64,\"layers\":[]}");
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

[[nodiscard]] QImage RenderStyleIcon(
		const style::icon &icon,
		QColor colorOverride) {
	auto canvas = QImage(icon.size(), QImage::Format_ARGB32_Premultiplied);
	canvas.fill(Qt::transparent);
	auto painter = QPainter(&canvas);
	icon.paint(painter, QPoint(0, 0), canvas.width(), colorOverride);
	return canvas;
}

[[nodiscard]] QByteArray MakeTestPack(
		const QString &packId,
		const QString &packName,
		const QString &version,
		const QString &author,
		const QString &desktopKey,
		const QByteArray &iconBytes,
		bool includeLottie = false) {
	auto desktop = QJsonObject();
	desktop.insert(desktopKey, u"icons/main.png"_q);
	if (includeLottie) {
		desktop.insert(u"lottie:search"_q, u"lottie/search.json"_q);
	}
	auto meta = QJsonObject();
	meta.insert(u"schemaVersion"_q, 1);
	meta.insert(u"packId"_q, packId);
	meta.insert(u"packName"_q, packName);
	meta.insert(u"author"_q, author);
	meta.insert(u"version"_q, version);
	meta.insert(u"desktop"_q, desktop);

	auto entries = std::vector<ZipEntryInput>{
		{ "metadata.json", QJsonDocument(meta).toJson(QJsonDocument::Compact) },
		{ "icons/main.png", iconBytes },
	};
	if (includeLottie) {
		entries.push_back({ "lottie/search.json", MakeMinimalLottieJson() });
	}
	return BuildZipArchive(entries);
}

[[nodiscard]] bool IsWhiteAlphaMaskWithInk(const QImage &mask) {
	if (mask.isNull()) {
		return false;
	}
	const auto formatted = (mask.format() == QImage::Format_ARGB32_Premultiplied)
		? mask
		: mask.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	auto inkPixels = 0;
	for (auto y = 0; y != formatted.height(); ++y) {
		const auto line = reinterpret_cast<const QRgb*>(
			formatted.constScanLine(y));
		for (auto x = 0; x != formatted.width(); ++x) {
			const auto px = line[x];
			const auto a = qAlpha(px);
			if (qRed(px) != a || qGreen(px) != a || qBlue(px) != a) {
				return false;
			}
			if (a > 0) {
				++inkPixels;
			}
		}
	}
	return inkPixels > 0;
}

QString CheckChatDocumentRouting() {
	return FirstFailure({
		ExpectTrue(
			"undownloaded .icons triggers stock download",
			DecideChatDocumentAction(
				u"custom.icons"_q,
				QString(),
				false,
				true) == ChatDocumentAction::StockDownload),
		ExpectTrue(
			"downloading .icons ignores click without external open",
			DecideChatDocumentAction(
				u"custom.icons"_q,
				QString(),
				false,
				false) == ChatDocumentAction::Ignore),
		ExpectTrue(
			"downloaded .icons file opens install dialog",
			DecideChatDocumentAction(
				u"custom.icons"_q,
				u"/tmp/custom.icons"_q,
				false,
				true) == ChatDocumentAction::OpenInstallDialog),
		ExpectTrue(
			"uppercase .ICONS cached bytes opens install dialog",
			DecideChatDocumentAction(
				u"Pack.ICONS"_q,
				QString(),
				true,
				false) == ChatDocumentAction::OpenInstallDialog),
		ExpectTrue(
			"local .icons path opens dialog even if doc filename empty",
			DecideChatDocumentAction(
				QString(),
				u"/downloads/shared.icons"_q,
				false,
				true) == ChatDocumentAction::OpenInstallDialog),
		ExpectTrue(
			"native handling preserved for png",
			DecideChatDocumentAction(
				u"photo.png"_q,
				u"/tmp/photo.png"_q,
				false,
				true) == ChatDocumentAction::Native),
		ExpectTrue(
			"native handling preserved for zip",
			DecideChatDocumentAction(
				u"archive.zip"_q,
				u"/tmp/archive.zip"_q,
				false,
				true) == ChatDocumentAction::Native),
		ExpectTrue(
			"native handling preserved for theme",
			DecideChatDocumentAction(
				u"dark.tdesktop-theme"_q,
				u"/tmp/dark.tdesktop-theme"_q,
				false,
				true) == ChatDocumentAction::Native),
		ExpectTrue(
			"native handling preserved for markdown",
			DecideChatDocumentAction(
				u"readme.md"_q,
				u"/tmp/readme.md"_q,
				false,
				true) == ChatDocumentAction::Native),
		ExpectTrue(
			"native handling preserved for executable",
			DecideChatDocumentAction(
				u"installer.exe"_q,
				u"/tmp/installer.exe"_q,
				false,
				true) == ChatDocumentAction::Native),
		ExpectTrue(
			"IsIconPackDocumentName rejects substring .icons.exe",
			!IsIconPackDocumentName(
				u"fake.icons.exe"_q,
				u"/tmp/fake.icons.exe"_q)),
	});
}

QString CheckAuthorMentionParsing() {
	const auto single = ParseAuthorSegments(u"@r4in80w"_q);
	const auto wrapped = ParseAuthorSegments(
		u"Damir Tuarshev / 480 Design (@r4in80w)"_q);
	const auto multi = ParseAuthorSegments(
		u"@alice, @bob_dev & @charlie99"_q);
	const auto email = ParseAuthorSegments(u"Contact user@example.com"_q);
	const auto plain = ParseAuthorSegments(u"Plain Author"_q);
	const auto edgeCases = ParseAuthorSegments(
		u"@abc @12345 @abcdefghijklmnopqrstuvwxyz0123456 @valid_user"_q);
	const auto empty = ParseAuthorSegments(QString());

	return FirstFailure({
		ExpectTrue("empty author yields no segments", empty.empty()),
		ExpectTrue(
			"single mention parsed",
			single.size() == 1
				&& single[0].isMention()
				&& single[0].text == u"@r4in80w"_q
				&& single[0].username == u"r4in80w"_q),
		ExpectTrue(
			"wrapped display name + mention parsed",
			wrapped.size() == 3
				&& !wrapped[0].isMention()
				&& wrapped[0].text == u"Damir Tuarshev / 480 Design ("_q
				&& wrapped[1].isMention()
				&& wrapped[1].username == u"r4in80w"_q
				&& !wrapped[2].isMention()
				&& wrapped[2].text == u")"_q),
		ExpectTrue(
			"multiple mentions parsed in order",
			multi.size() == 5
				&& multi[0].username == u"alice"_q
				&& multi[1].text == u", "_q
				&& multi[2].username == u"bob_dev"_q
				&& multi[3].text == u" & "_q
				&& multi[4].username == u"charlie99"_q),
		ExpectTrue(
			"email address is not turned into mention",
			email.size() == 1
				&& !email[0].isMention()
				&& email[0].text == u"Contact user@example.com"_q),
		ExpectTrue(
			"plain author stays plain",
			plain.size() == 1
				&& !plain[0].isMention()
				&& plain[0].text == u"Plain Author"_q),
		ExpectTrue(
			"short/numeric/overlong handles ignored while valid handle parsed",
			edgeCases.size() == 2
				&& !edgeCases[0].isMention()
				&& edgeCases[1].isMention()
				&& edgeCases[1].username == u"valid_user"_q),
	});
}

QString CheckPreviewMaskSanitizationAndTinting() {
	const auto rasterMask = RenderPreviewIconMask(
		MakeColoredBarPng(false),
		24,
		1);
	const auto opaqueRejected = RenderPreviewIconMask(
		MakeOpaqueRgbPng(),
		24,
		1);
	const auto unsafeSvgRejected = RenderPreviewIconMask(
		MakeUnsafeScriptSvg(),
		24,
		1);

	const auto tintColor = QColor(0x22, 0x88, 0xEE, 0xFF);
	const auto tinted = TintPreviewIconMask(rasterMask, tintColor);
	auto sawTintedInk = false;
	auto badTintPixel = false;
	for (auto y = 0; y != tinted.height(); ++y) {
		for (auto x = 0; x != tinted.width(); ++x) {
			const auto c = tinted.pixelColor(x, y);
			if (c.alpha() == 255) {
				sawTintedInk = true;
				if (c.red() != tintColor.red()
					|| c.green() != tintColor.green()
					|| c.blue() != tintColor.blue()) {
					badTintPixel = true;
				}
			} else if (c.alpha() == 0) {
				if (c.red() != 0 || c.green() != 0 || c.blue() != 0) {
					badTintPixel = true;
				}
			}
		}
	}

	const auto svgMask = RenderPreviewIconMask(MakeVerticalBarSvg(), 24, 1);
	const auto solarBytes = LoadBundledSolarIconPackBytes();
	const auto solarRead = ReadIconPackArchive(
		solarBytes,
		IconPackReadOptions{ .allowReservedPackId = true });
	const auto solarKeys = solarRead.ok()
		? SelectPreviewDesktopKeys(*solarRead.archive, kDefaultPreviewGridCount)
		: std::vector<QString>();

	auto solarRenderCheck = QString();
#if defined(WIREDGRAM_HAS_QT_SVG)
	auto solarSamples = std::vector<PreviewIconSample>();
	if (solarRead.ok()) {
		solarSamples = RenderPreviewGridMasks(
			*solarRead.archive,
			kDefaultPreviewGridCount,
			24,
			1);
	}
	auto allSolarMasksValid = (int(solarSamples.size()) == kDefaultPreviewGridCount);
	for (const auto &sample : solarSamples) {
		if (!IsWhiteAlphaMaskWithInk(sample.whiteAlphaMask)) {
			allSolarMasksValid = false;
		}
	}
	solarRenderCheck = ExpectTrue(
		"bundled solar renders full 12-icon preview grid",
		solarRead.ok() && allSolarMasksValid);
#endif

	return FirstFailure({
		ExpectTrue(
			"safe svg renders white-alpha mask with ink",
			IsWhiteAlphaMaskWithInk(svgMask)),
		ExpectTrue(
			"bundled solar selects 12 distinct curated preview keys",
			solarRead.ok() && int(solarKeys.size()) == kDefaultPreviewGridCount),
		ExpectTrue(
			"rgba png renders white-alpha mask with ink",
			IsWhiteAlphaMaskWithInk(rasterMask)),
		ExpectTrue(
			"opaque rgb png rejected by real DecodeRasterIcon",
			opaqueRejected.isNull()),
		ExpectTrue(
			"unsafe svg rejected by real SanitizeSvg",
			unsafeSvgRejected.isNull()),
		ExpectTrue(
			"tinted preview applies exact target color and keeps transparency",
			sawTintedInk && !badTintPixel),
		solarRenderCheck,
	});
}

QString CheckPreviewKeySelectionAndDeduplication() {
	auto desktop = QJsonObject();
	desktop.insert(u"custom/a"_q, u"icons/a.png"_q);
	desktop.insert(u"custom/b"_q, u"icons/a.png"_q);
	desktop.insert(u"top_bar_search"_q, u"icons/search.png"_q);
	desktop.insert(u"menu/settings"_q, u"icons/settings.png"_q);

	auto meta = QJsonObject();
	meta.insert(u"schemaVersion"_q, 1);
	meta.insert(u"packId"_q, u"dedup_pack"_q);
	meta.insert(u"packName"_q, u"Dedup Pack"_q);
	meta.insert(u"author"_q, u"@tester"_q);
	meta.insert(u"version"_q, u"1.0"_q);
	meta.insert(u"desktop"_q, desktop);

	const auto bytes = BuildZipArchive({
		{ "metadata.json", QJsonDocument(meta).toJson(QJsonDocument::Compact) },
		{ "icons/a.png", MakeColoredBarPng(false) },
		{ "icons/search.png", MakeColoredBarPng(true) },
		{ "icons/settings.png", MakeVerticalBarSvg() },
	});
	const auto parsed = ReadIconPackArchive(bytes);
	if (!parsed.ok()) {
		return u"failed to parse dedup test pack: "_q + parsed.error;
	}
	const auto keys = SelectPreviewDesktopKeys(*parsed.archive, 12);
	return FirstFailure({
		ExpectTrue("curated keys prioritized first", keys.size() == 3),
		ExpectTrue(
			"top_bar_search comes before custom keys",
			!keys.empty() && keys[0] == u"top_bar_search"_q),
		ExpectTrue(
			"menu/settings comes second",
			keys.size() >= 2 && keys[1] == u"menu/settings"_q),
		ExpectTrue(
			"duplicate custom payload deduplicated to one entry",
			keys.size() == 3 && keys[2] == u"custom/a"_q),
	});
}

QString CheckInstallUpdateAndLiveRuntimeApply() {
	QTemporaryDir tempDir;
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto settings = Settings(tempDir.filePath(u"settings.json"_q));
	const auto storageDir = tempDir.filePath(u"icon_packs"_q);
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	static const auto kPreviewBarMask = style::internal::IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSquareSvgLiteral) - 1]>(
			*StockSquareSvgData().data()),
		QSize(24, 24),
		"test/preview_bar");
	const auto testIcon = MakeTestIcon(&kPreviewBarMask);

	const auto alphaV1Path = tempDir.filePath(u"alpha_v1.icons"_q);
	const auto alphaV1Bytes = MakeTestPack(
		u"pack_alpha"_q,
		u"Alpha Pack"_q,
		u"1.0"_q,
		u"@alpha_dev"_q,
		u"test/preview_bar"_q,
		MakeColoredBarPng(false),
		true);
	if (!WiredGram::WriteFileAtomic(alphaV1Path, alphaV1Bytes)) {
		return u"failed to write alpha_v1.icons"_q;
	}

	auto preparedAlpha = PrepareIconPackInstallFromFile(
		runtime.manager(),
		alphaV1Path);
	if (!preparedAlpha.ok()) {
		return u"prepare alpha v1 failed: "_q + preparedAlpha.error;
	}

	// Mutate the source file on disk after validation to ensure install uses validated bytes.
	if (!WiredGram::WriteFileAtomic(alphaV1Path, QByteArray("corrupted"))) {
		return u"failed to overwrite source file"_q;
	}

	const auto installAlpha = runtime.manager().installFromBytes(
		preparedAlpha.validatedArchiveBytes,
		true);
	const auto afterAlphaImg = RenderStyleIcon(testIcon, QColor(255, 255, 255));
	const auto alphaHasVertical = (afterAlphaImg.pixelColor(12, 2).alpha() > 200)
		&& (afterAlphaImg.pixelColor(2, 12).alpha() == 0);

	// Install second pack disabled (placed at top of stack, index 0).
	const auto betaV1Bytes = MakeTestPack(
		u"pack_beta"_q,
		u"Beta Pack"_q,
		u"1.0"_q,
		u"@beta_dev"_q,
		u"test/preview_bar"_q,
		MakeColoredBarPng(true));
	auto preparedBeta = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		betaV1Bytes);
	const auto installBeta = runtime.manager().installFromBytes(
		preparedBeta.validatedArchiveBytes,
		false);
	const auto orderBeforeUpdate = runtime.manager().order();
	const auto enabledBeforeUpdate = runtime.manager().enabledIds();

	// In-place update pack_alpha (v1.0 -> v2.0, horizontal bar).
	const auto alphaV2Bytes = MakeTestPack(
		u"pack_alpha"_q,
		u"Alpha Pack"_q,
		u"2.0"_q,
		u"@alpha_dev"_q,
		u"test/preview_bar"_q,
		MakeColoredBarPng(true));
	auto preparedAlphaV2 = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		alphaV2Bytes);
	const auto updateAlpha = runtime.manager().installFromBytes(
		preparedAlphaV2.validatedArchiveBytes,
		false);
	const auto afterUpdateImg = RenderStyleIcon(testIcon, QColor(255, 255, 255));
	const auto alphaNowHorizontal = (afterUpdateImg.pixelColor(2, 12).alpha() > 200)
		&& (afterUpdateImg.pixelColor(12, 2).alpha() == 0);

	// In-place update disabled pack_beta (v1.0 -> v2.0) preserves disabled state.
	const auto betaV2Bytes = MakeTestPack(
		u"pack_beta"_q,
		u"Beta Pack"_q,
		u"2.0"_q,
		u"@beta_dev"_q,
		u"test/preview_bar"_q,
		MakeColoredBarPng(false));
	auto preparedBetaV2 = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		betaV2Bytes);
	const auto updateBeta = runtime.manager().installFromBytes(
		preparedBetaV2.validatedArchiveBytes,
		true);
	const auto afterBetaUpdateImg = RenderStyleIcon(
		testIcon,
		QColor(255, 255, 255));
	const auto stillAlphaHorizontal
		= (afterBetaUpdateImg.pixelColor(2, 12).alpha() > 200)
		&& (afterBetaUpdateImg.pixelColor(12, 2).alpha() == 0);

	runtime.stop();

	return FirstFailure({
		ExpectTrue(
			"new prepare metadata & counts",
			!preparedAlpha.isUpdate
				&& preparedAlpha.archive->resolvedDesktopIconCount() == 1
				&& preparedAlpha.archive->lottieOverrideCount() == 1),
		ExpectTrue(
			"new install succeeds from validated bytes despite source mutation",
			installAlpha.ok()
				&& !installAlpha.updated
				&& QFileInfo::exists(
					QDir(storageDir).filePath(u"pack_alpha.icons"_q))),
		ExpectTrue(
			"enabled new install applies live immediately",
			alphaHasVertical),
		ExpectTrue(
			"disabled new install placed at top without enabling",
			installBeta.ok()
				&& orderBeforeUpdate.size() >= 2
				&& orderBeforeUpdate[0] == u"pack_beta"_q
				&& orderBeforeUpdate[1] == u"pack_alpha"_q
				&& enabledBeforeUpdate == QStringList{ u"pack_alpha"_q }),
		ExpectTrue(
			"in-place update inspection detects old -> new version",
			preparedAlphaV2.ok()
				&& preparedAlphaV2.isUpdate
				&& preparedAlphaV2.existingVersion == u"1.0"_q
				&& preparedAlphaV2.archive->metadata().version == u"2.0"_q),
		ExpectTrue(
			"in-place update preserves order and enabled state and refreshes live",
			updateAlpha.ok()
				&& updateAlpha.updated
				&& runtime.manager().order() == orderBeforeUpdate
				&& runtime.manager().enabledIds() == enabledBeforeUpdate
				&& alphaNowHorizontal),
		ExpectTrue(
			"in-place update of disabled pack preserves disabled state",
			preparedBetaV2.ok()
				&& preparedBetaV2.isUpdate
				&& updateBeta.ok()
				&& updateBeta.updated
				&& runtime.manager().order() == orderBeforeUpdate
				&& runtime.manager().enabledIds() == enabledBeforeUpdate
				&& stillAlphaHorizontal),
	});
}

QString CheckInvalidLimitAndReservedRejections() {
	QTemporaryDir tempDir;
	if (!tempDir.isValid()) {
		return u"failed to create temp dir"_q;
	}
	auto settings = Settings(tempDir.filePath(u"settings.json"_q));
	const auto storageDir = tempDir.filePath(u"icon_packs"_q);
	auto runtime = IconPackRuntime(settings, storageDir);
	runtime.start();

	const auto keepBytes = MakeTestPack(
		u"pack_keep"_q,
		u"Keep Pack"_q,
		u"1.0"_q,
		u"@keeper"_q,
		u"top_bar_search"_q,
		MakeColoredBarPng(false));
	const auto keepInstalled = runtime.manager().installFromBytes(
		keepBytes,
		true);
	const auto savedOrder = runtime.manager().order();
	const auto savedEnabled = runtime.manager().enabledIds();
	const auto savedRevision = runtime.manager().revision();

	const auto corrupt = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		QByteArray("not a zip archive at all"));

	const auto missingMeta = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		BuildZipArchive({
			{ "icons/a.png", MakeColoredBarPng(false) },
		}));

	const auto unsafePath = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		BuildZipArchive({
			{ "../escape.png", MakeColoredBarPng(false) },
		}));

	const auto reservedSolar = PrepareIconPackInstallFromBytes(
		runtime.manager(),
		MakeTestPack(
			u"solar"_q,
			u"Fake Solar"_q,
			u"9.9"_q,
			u"@spoof"_q,
			u"top_bar_search"_q,
			MakeColoredBarPng(true)));

	const auto oversizedPath = tempDir.filePath(u"huge.icons"_q);
	{
		auto hugeFile = QFile(oversizedPath);
		if (!hugeFile.open(QIODevice::WriteOnly)
			|| !hugeFile.resize(qint64(kMaxArchiveBytes) + 4096)) {
			return u"failed to create oversized test file"_q;
		}
	}
	const auto oversized = PrepareIconPackInstallFromFile(
		runtime.manager(),
		oversizedPath);

	const auto missingFile = PrepareIconPackInstallFromFile(
		runtime.manager(),
		tempDir.filePath(u"does_not_exist.icons"_q));

	runtime.stop();

	return FirstFailure({
		ExpectTrue("baseline pack installed", keepInstalled.ok()),
		ExpectTrue(
			"corrupt archive fails cleanly",
			!corrupt.ok() && corrupt.errorCode == IconPackErrorCode::InvalidArchive),
		ExpectTrue(
			"missing metadata fails cleanly",
			!missingMeta.ok()
				&& missingMeta.errorCode == IconPackErrorCode::MissingMetadata),
		ExpectTrue(
			"unsafe path fails cleanly",
			!unsafePath.ok()
				&& unsafePath.errorCode == IconPackErrorCode::UnsafePath),
		ExpectTrue(
			"reserved solar id rejected",
			!reservedSolar.ok()
				&& reservedSolar.errorCode == IconPackErrorCode::ReservedPackId),
		ExpectTrue(
			"oversized file rejected upfront",
			!oversized.ok()
				&& oversized.errorCode == IconPackErrorCode::ArchiveTooLarge),
		ExpectTrue(
			"missing file fails with io error",
			!missingFile.ok()
				&& missingFile.errorCode == IconPackErrorCode::IoError),
		ExpectTrue(
			"existing installed packs remain unaltered",
			runtime.manager().order() == savedOrder
				&& runtime.manager().enabledIds() == savedEnabled
				&& runtime.manager().revision() == savedRevision),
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
		{ "icon-preview.chat-document-routing", &CheckChatDocumentRouting },
		{ "icon-preview.author-mention-parsing", &CheckAuthorMentionParsing },
		{ "icon-preview.sanitization-mask-and-tinting", &CheckPreviewMaskSanitizationAndTinting },
		{ "icon-preview.key-selection-and-deduplication", &CheckPreviewKeySelectionAndDeduplication },
		{ "icon-preview.install-update-and-live-runtime-apply", &CheckInstallUpdateAndLiveRuntimeApply },
		{ "icon-preview.invalid-limit-and-reserved-rejections", &CheckInvalidLimitAndReservedRejections },
	};
	const auto result = Test::NamedChecks::Run(checks);
	style::internal::DestroyIcons();
	return result;
}
