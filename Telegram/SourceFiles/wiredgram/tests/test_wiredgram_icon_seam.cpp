/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "ui/image/svg_safety.h"
#include "ui/style/style_core.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_icon_mask_ops.h"
#include "ui/style/style_core_palette.h"
#include "ui/style/style_core_scale.h"

#include <QtCore/QBuffer>
#include <QtCore/QCoreApplication>
#include <QtGui/QColor>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QPainter>
#include <QtWidgets/QApplication>
#include <QtWidgets/QWidget>

#include <rpl/lifetime.h>

#include <cmath>
#include <vector>

namespace {

using Test::NamedChecks::Check;

[[nodiscard]] QString FirstFailureIn(const std::vector<QString> &failures) {
	for (const auto &failure : failures) {
		if (!failure.isEmpty()) {
			return failure;
		}
	}
	return QString();
}

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString ExpectNear(
		const char *label,
		int actual,
		int expected,
		int tolerance = 1) {
	return (std::abs(actual - expected) <= tolerance)
		? QString()
		: QString::fromUtf8(label)
			+ u": got %1 expected %2 (±%3)"_q
				.arg(actual)
				.arg(expected)
				.arg(tolerance);
}

[[nodiscard]] QString CheckWhiteMaskAndPaletteTinting() {
	auto source = QImage(4, 2, QImage::Format_ARGB32);
	source.fill(Qt::transparent);
	source.setPixelColor(0, 0, QColor(0, 0, 0, 255));
	source.setPixelColor(1, 0, QColor(220, 40, 10, 255));
	source.setPixelColor(2, 0, QColor(10, 200, 30, 128));
	source.setPixelColor(3, 0, QColor(255, 255, 255, 0));

	const auto mask = style::internal::ToWhiteAlphaMask(source);
	if (mask.isNull()) {
		return u"ToWhiteAlphaMask returned null image"_q;
	}
	if (mask.format() != QImage::Format_ARGB32_Premultiplied) {
		return u"ToWhiteAlphaMask format is not ARGB32_Premultiplied"_q;
	}

	const auto p0 = mask.pixel(0, 0);
	const auto p1 = mask.pixel(1, 0);
	const auto p2 = mask.pixel(2, 0);
	const auto p3 = mask.pixel(3, 0);

	auto failures = std::vector<QString>{
		ExpectTrue("black opaque -> white opaque", p0 == qRgba(255, 255, 255, 255)),
		ExpectTrue("red opaque -> white opaque", p1 == qRgba(255, 255, 255, 255)),
		ExpectTrue("green half-alpha -> premul white 128", p2 == qRgba(128, 128, 128, 128)),
		ExpectTrue("transparent -> zero", p3 == qRgba(0, 0, 0, 0)),
	};

	const auto palettes = std::vector<std::pair<const char*, QColor>>{
		{ "light", QColor(0x16, 0x8A, 0xCD, 0xFF) },
		{ "dark", QColor(0xF5, 0xF5, 0xF5, 0xFF) },
		{ "custom", QColor(0xD9, 0x46, 0xEF, 0xFF) },
		{ "material-you", QColor(0x38, 0x6A, 0x20, 0xFF) },
	};
	for (const auto &[label, tint] : palettes) {
		const auto tinted = style::colorizeImage(mask, tint);
		const auto opaquePx = tinted.pixel(0, 0);
		const auto halfPx = tinted.pixel(2, 0);
		const auto clearPx = tinted.pixel(3, 0);
		failures.push_back(ExpectNear(label, qRed(opaquePx), tint.red()));
		failures.push_back(ExpectNear(label, qGreen(opaquePx), tint.green()));
		failures.push_back(ExpectNear(label, qBlue(opaquePx), tint.blue()));
		failures.push_back(ExpectNear(label, qAlpha(opaquePx), 255));
		failures.push_back(ExpectNear(label, qAlpha(halfPx), 128, 2));
		failures.push_back(ExpectTrue(label, clearPx == qRgba(0, 0, 0, 0)));
	}
	return FirstFailureIn(failures);
}

[[nodiscard]] QByteArray EncodeImage(const QImage &image, const char *format) {
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	image.save(&buffer, format);
	return bytes;
}

[[nodiscard]] QByteArray MakeOversizedAlphaPng(int width, int height) {
	auto image = QImage(width, height, QImage::Format_ARGB32);
	image.fill(Qt::transparent);
	image.setPixelColor(0, 0, QColor(255, 255, 255, 255));
	return EncodeImage(image, "PNG");
}

[[nodiscard]] QString CheckSvgDetectionAndSanitization() {
	const auto cleanSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect x=\"2\" y=\"2\" width=\"20\" height=\"20\" fill=\"#000000\"/>"
		"</svg>");
	const auto bomSvg = QByteArray("\xEF\xBB\xBF  \n\t") + cleanSvg;
	const auto scriptSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">"
		"<script>alert(1)</script><rect width=\"10\" height=\"10\"/></svg>");
	const auto foreignObjectSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">"
		"<foreignObject width=\"10\" height=\"10\"/></svg>");
	const auto eventHandlerSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">"
		"<rect onload=\"evil()\" width=\"10\" height=\"10\"/></svg>");
	const auto externalHrefSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">"
		"<use href=\"https://evil.example/x.svg#a\"/></svg>");
	const auto externalCssSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\">"
		"<rect style=\"fill:url(https://evil.example/a)\" width=\"10\" height=\"10\"/></svg>");
	const auto pngHeader = QByteArray("\x89PNG\r\n\x1A\n", 8);

	return FirstFailureIn({
		ExpectTrue("detects clean svg", style::internal::LooksLikeSvgIcon(cleanSvg)),
		ExpectTrue("detects BOM+ws svg", style::internal::LooksLikeSvgIcon(bomSvg)),
		ExpectTrue("rejects png header as svg", !style::internal::LooksLikeSvgIcon(pngHeader)),
		ExpectTrue("rejects empty as svg", !style::internal::LooksLikeSvgIcon(QByteArray())),
		ExpectTrue("sanitizes clean svg", !Images::SanitizeSvg(cleanSvg).isEmpty()),
		ExpectTrue("blocks script svg", Images::SanitizeSvg(scriptSvg).isEmpty()),
		ExpectTrue("blocks foreignObject svg", Images::SanitizeSvg(foreignObjectSvg).isEmpty()),
		ExpectTrue("blocks onload handler svg", Images::SanitizeSvg(eventHandlerSvg).isEmpty()),
		ExpectTrue("blocks external href svg", Images::SanitizeSvg(externalHrefSvg).isEmpty()),
		ExpectTrue("blocks external css url svg", Images::SanitizeSvg(externalCssSvg).isEmpty()),
	});
}

[[nodiscard]] QString CheckRasterValidationCapsAndAlpha() {
	auto alphaImg = QImage(16, 16, QImage::Format_ARGB32);
	alphaImg.fill(Qt::transparent);
	alphaImg.setPixelColor(8, 8, QColor(20, 40, 200, 220));
	const auto alphaPng = EncodeImage(alphaImg, "PNG");

	auto opaqueImg = QImage(16, 16, QImage::Format_RGB888);
	opaqueImg.fill(QColor(255, 255, 255));
	const auto opaquePng = EncodeImage(opaqueImg, "PNG");

	const auto widePng = MakeOversizedAlphaPng(4097, 4);
	const auto tallPng = MakeOversizedAlphaPng(4, 4097);
	const auto bmpBytes = EncodeImage(alphaImg, "BMP");
	const auto jpgBytes = EncodeImage(opaqueImg, "JPG");

	const auto decodedAlpha = style::internal::DecodeRasterIcon(alphaPng);
	const auto decodedOpaque = style::internal::DecodeRasterIcon(opaquePng);
	const auto decodedWide = style::internal::DecodeRasterIcon(widePng);
	const auto decodedTall = style::internal::DecodeRasterIcon(tallPng);
	const auto decodedBmp = style::internal::DecodeRasterIcon(bmpBytes);
	const auto decodedJpg = style::internal::DecodeRasterIcon(jpgBytes);
	const auto decodedGarbage = style::internal::DecodeRasterIcon(QByteArray("not-an-image"));

	auto failures = std::vector<QString>{
		ExpectTrue("accepts alpha png", !decodedAlpha.isNull() && decodedAlpha.hasAlphaChannel()),
		ExpectTrue("alpha png dims match", decodedAlpha.size() == QSize(16, 16)),
		ExpectTrue("rejects opaque png without alpha", decodedOpaque.isNull()),
		ExpectTrue("rejects >4096 width png", decodedWide.isNull()),
		ExpectTrue("rejects >4096 height png", decodedTall.isNull()),
		ExpectTrue("rejects bmp format", decodedBmp.isNull()),
		ExpectTrue("rejects jpg format", decodedJpg.isNull()),
		ExpectTrue("rejects garbage bytes", decodedGarbage.isNull()),
	};

	if (QImageReader::supportedImageFormats().contains("webp")) {
		const auto alphaWebp = EncodeImage(alphaImg, "WEBP");
		const auto decodedWebp = style::internal::DecodeRasterIcon(alphaWebp);
		failures.push_back(ExpectTrue(
			"accepts alpha webp",
			!decodedWebp.isNull() && decodedWebp.hasAlphaChannel()));
	}
	return FirstFailureIn(failures);
}

[[nodiscard]] QString CheckGeometricTransformsAndInvert() {
	using namespace style::internal;

	auto src = QImage(4, 2, QImage::Format_ARGB32_Premultiplied);
	src.fill(Qt::transparent);
	src.setPixel(0, 0, qRgba(255, 255, 255, 255));
	src.setPixel(1, 0, qRgba(100, 100, 100, 100));

	const auto flipH = ApplyIconMaskTransforms(src, IconMaskTransformFlipHorizontal);
	const auto flipV = ApplyIconMaskTransforms(src, IconMaskTransformFlipVertical);
	const auto flipHV = ApplyIconMaskTransforms(
		src,
		IconMaskTransformFlipHorizontal | IconMaskTransformFlipVertical);
	const auto rotCw = ApplyIconMaskTransforms(src, IconMaskTransformRotateCw);
	const auto rotCcw = ApplyIconMaskTransforms(src, IconMaskTransformRotateCcw);
	const auto inverted = InvertIconMask(src);

	return FirstFailureIn({
		ExpectTrue("flipH size", flipH.size() == QSize(4, 2)),
		ExpectTrue("flipH pixel (3,0)", flipH.pixel(3, 0) == qRgba(255, 255, 255, 255)),
		ExpectTrue("flipH pixel (0,0) clear", flipH.pixel(0, 0) == qRgba(0, 0, 0, 0)),
		ExpectTrue("flipV pixel (0,1)", flipV.pixel(0, 1) == qRgba(255, 255, 255, 255)),
		ExpectTrue("flipHV pixel (3,1)", flipHV.pixel(3, 1) == qRgba(255, 255, 255, 255)),
		ExpectTrue("rotCw size 2x4", rotCw.size() == QSize(2, 4)),
		ExpectTrue("rotCw pixel (1,0)", rotCw.pixel(1, 0) == qRgba(255, 255, 255, 255)),
		ExpectTrue("rotCcw size 2x4", rotCcw.size() == QSize(2, 4)),
		ExpectTrue("rotCcw pixel (0,3)", rotCcw.pixel(0, 3) == qRgba(255, 255, 255, 255)),
		ExpectTrue("invert opaque -> 0", inverted.pixel(0, 0) == qRgba(0, 0, 0, 0)),
		ExpectTrue("invert 100 -> 155", inverted.pixel(1, 0) == qRgba(155, 155, 155, 155)),
		ExpectTrue("invert 0 -> 255", inverted.pixel(3, 1) == qRgba(255, 255, 255, 255)),
	});
}

[[nodiscard]] QString CheckInkBoxDetectionAndFitting() {
	using namespace style::internal;

	auto baseRgb = QImage(24, 24, QImage::Format_RGB32);
	baseRgb.fill(Qt::black);
	for (auto y = 6; y < 18; ++y) {
		for (auto x = 6; x < 18; ++x) {
			baseRgb.setPixel(x, y, qRgb(255, 255, 255));
		}
	}
	baseRgb.setDevicePixelRatio(2.);

	const auto baseInk = ComputeMaskInkRect(baseRgb);

	auto overrideImg = QImage(32, 32, QImage::Format_ARGB32);
	overrideImg.fill(Qt::transparent);
	for (auto y = 4; y < 28; ++y) {
		for (auto x = 2; x < 26; ++x) {
			overrideImg.setPixelColor(x, y, QColor(30, 120, 200, 255));
		}
	}

	const auto fitted = FitIconMaskToBase(overrideImg, baseRgb, IconMaskTransformNone);
	const auto fittedInk = ComputeMaskInkRect(fitted);

	auto wideBase = QImage(24, 16, QImage::Format_ARGB32_Premultiplied);
	wideBase.fill(Qt::transparent);
	for (auto y = 4; y < 12; ++y) {
		for (auto x = 4; x < 20; ++x) {
			wideBase.setPixel(x, y, qRgba(255, 255, 255, 255));
		}
	}
	auto tallOverride = QImage(16, 24, QImage::Format_ARGB32);
	tallOverride.fill(Qt::transparent);
	for (auto y = 4; y < 20; ++y) {
		for (auto x = 4; x < 7; ++x) {
			tallOverride.setPixelColor(x, y, QColor(10, 10, 10, 255));
		}
	}
	for (auto y = 4; y < 7; ++y) {
		for (auto x = 4; x < 12; ++x) {
			tallOverride.setPixelColor(x, y, QColor(10, 10, 10, 255));
		}
	}
	const auto rotatedFitted = FitIconMaskToBase(
		tallOverride,
		wideBase,
		IconMaskTransformRotateCw);

	const auto invertedFitted = FitIconMaskToBase(
		overrideImg,
		baseRgb,
		IconMaskTransformInvert);

	return FirstFailureIn({
		ExpectTrue("RGB32 stock base ink rect exact", baseInk == QRect(6, 6, 12, 12)),
		ExpectTrue("fitted size matches base", fitted.size() == QSize(24, 24)),
		ExpectTrue("fitted DPR matches base", fitted.devicePixelRatio() == 2.),
		ExpectNear("fitted ink x centered", fittedInk.x(), 6, 1),
		ExpectNear("fitted ink y centered", fittedInk.y(), 6, 1),
		ExpectNear("fitted ink width", fittedInk.width(), 12, 1),
		ExpectNear("fitted ink height", fittedInk.height(), 12, 1),
		ExpectTrue("fitted center is white-alpha", fitted.pixel(12, 12) == qRgba(255, 255, 255, 255)),
		ExpectTrue("fitted corner transparent", fitted.pixel(0, 0) == qRgba(0, 0, 0, 0)),
		ExpectTrue("rotated fitted exact wide base size", rotatedFitted.size() == QSize(24, 16)),
		// After +90 CW: left col (x=4..7, y=4..20) becomes top bar (y=4..7, x=4..20); top bar becomes right edge (x=17..20, y=4..12).
		ExpectTrue("rotated top-left lit", qAlpha(rotatedFitted.pixel(5, 5)) > 200),
		ExpectTrue("rotated bottom-right lit", qAlpha(rotatedFitted.pixel(18, 10)) > 200),
		ExpectTrue("rotated bottom-left clear", qAlpha(rotatedFitted.pixel(5, 10)) == 0),
		ExpectTrue("inverted corner opaque white", invertedFitted.pixel(0, 0) == qRgba(255, 255, 255, 255)),
		ExpectTrue("inverted center transparent", invertedFitted.pixel(12, 12) == qRgba(0, 0, 0, 0)),
	});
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

void RepaintProbeWidget::paintEvent(QPaintEvent *event) {
	++_paintCount;
}

[[nodiscard]] QImage RenderIconToImage(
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

[[nodiscard]] QString CheckLiveIconPackSwitchAndInvalidation() {
	using namespace style::internal;

	static constexpr char kStockSvgLiteral[] =
		"SVG:<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect x=\"2\" y=\"2\" width=\"8\" height=\"20\" fill=\"#ffffff\"/>"
		"</svg>";
	static const auto kStockSvgData = [] {
		auto bytes = std::array<uchar, sizeof(kStockSvgLiteral) - 1>{};
		for (auto i = std::size_t(0); i != bytes.size(); ++i) {
			bytes[i] = static_cast<uchar>(kStockSvgLiteral[i]);
		}
		return bytes;
	}();
	static const auto kStockMask = IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSvgLiteral) - 1]>(*kStockSvgData.data()),
		QSize(24, 24),
		"menu/test_live_switch");
	static const auto kFlippedMask = IconMask(
		reinterpret_cast<const uchar(&)[sizeof(kStockSvgLiteral) - 1]>(*kStockSvgData.data()),
		QSize(24, 24),
		"menu/test_live_flip",
		IconMaskTransformFlipVertical);

	const auto kRightBarSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<rect x=\"14\" y=\"2\" width=\"8\" height=\"20\" fill=\"#000000\"/>"
		"</svg>");
	const auto kUnsafeSvg = QByteArray(
		"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"24\" height=\"24\" viewBox=\"0 0 24 24\">"
		"<script>alert(1)</script><rect x=\"14\" y=\"2\" width=\"8\" height=\"20\" fill=\"#000000\"/>"
		"</svg>");

	auto asymmetricPngImg = QImage(24, 24, QImage::Format_ARGB32);
	asymmetricPngImg.fill(Qt::transparent);
	// Top bar across x=4..20, y=2..6 plus left stem x=4..8, y=2..22.
	// After FlipVertical, the bar moves to the bottom (y=18..22), leaving top-right clear!
	for (auto y = 2; y < 6; ++y) {
		for (auto x = 4; x < 20; ++x) {
			asymmetricPngImg.setPixelColor(x, y, QColor(40, 120, 220, 255));
		}
	}
	for (auto y = 2; y < 22; ++y) {
		for (auto x = 4; x < 8; ++x) {
			asymmetricPngImg.setPixelColor(x, y, QColor(40, 120, 220, 255));
		}
	}
	const auto kAsymmetricPng = EncodeImage(asymmetricPngImg, "PNG");

	static const auto kSyntheticRectData = [] {
		auto bytes = QByteArray("GENERATE:SIZE:");
		auto stream = QDataStream(&bytes, QIODevice::Append);
		stream.setVersion(QDataStream::Qt_5_1);
		stream << qint32(10) << qint32(10);
		auto arr = std::array<uchar, 22>{};
		for (auto i = std::size_t(0); i != arr.size(); ++i) {
			arr[i] = static_cast<uchar>(bytes[int(i)]);
		}
		return arr;
	}();
	static const auto kSyntheticMask = IconMask(
		reinterpret_cast<const uchar(&)[22]>(*kSyntheticRectData.data()));

	const auto cleanup = gsl::finally([] {
		style::SetIconOverrideResolver({});
		style::ApplyIconPack();
	});

	auto customPalette = style::palette();
	customPalette.finalize();
	customPalette.setColor(QLatin1String("windowActiveTextFg"), QColor(0xD9, 0x46, 0xEF, 0xFF));

	const auto mainColor = style::main_palette::get()->windowActiveTextFg();
	const auto icon = style::icon(
		std::in_place,
		MonoIcon(&kStockMask, mainColor, QMargins()));
	const auto paletteCopy = icon.withPalette(customPalette);
	const auto flippedIcon = style::icon(
		std::in_place,
		MonoIcon(&kFlippedMask, mainColor, QMargins()));
	const auto syntheticIcon = style::icon(
		std::in_place,
		MonoIcon(&kSyntheticMask, mainColor, QMargins()));

	// Warm all caches on stock pack.
	const auto stockPaint = RenderIconToImage(icon);
	const auto stockOverridePaint = RenderIconToImage(icon, QColor(0x38, 0x6A, 0x20, 0xFF));
	const auto stockPaletteCopyPaint = RenderIconToImage(paletteCopy);
	const auto stockInstance = icon.instance(QColor(0x16, 0x8A, 0xCD, 0xFF));

	auto probe = RepaintProbeWidget();
	probe.show();
	QCoreApplication::processEvents();
	probe.resetPaintCount();

	auto paletteSignals = 0;
	auto lifetime = rpl::lifetime();
	style::PaletteChanged() | rpl::on_next([&] {
		++paletteSignals;
	}, lifetime);

	const auto paletteVersionBefore = style::PaletteVersion();
	const auto packVersionBefore = style::IconPackVersion();

	// Switch live to Pack A (black-filled SVG right bar + PNG top bar flipped vertically).
	auto resolverCalls = 0;
	style::SetIconOverrideResolver([=, &resolverCalls](QLatin1String key) -> QByteArray {
		++resolverCalls;
		if (key == QLatin1String("menu/test_live_switch")) {
			return kRightBarSvg;
		} else if (key == QLatin1String("menu/test_live_flip")) {
			return kAsymmetricPng;
		}
		return QByteArray();
	});
	style::ApplyIconPack();
	QCoreApplication::processEvents();
	const auto paletteSignalsAfterPackA = paletteSignals;
	const auto paletteVersionAfterPackA = style::PaletteVersion();
	const auto packVersionAfterPackA = style::IconPackVersion();
	const auto paintCountAfterPackA = probe.paintCount();

	const auto callsBeforeSynthetic = resolverCalls;
	const auto syntheticPaint = RenderIconToImage(syntheticIcon);
	const auto syntheticInvokedResolver = (resolverCalls != callsBeforeSynthetic);

	const auto packAPaint = RenderIconToImage(icon);
	const auto packAOverridePaint = RenderIconToImage(icon, QColor(0x38, 0x6A, 0x20, 0xFF));
	const auto packAPaletteCopyPaint = RenderIconToImage(paletteCopy);
	const auto packAInstance = icon.instance(QColor(0x16, 0x8A, 0xCD, 0xFF));
	auto packAProxyCanvas = QImage(icon.size(), QImage::Format_ARGB32_Premultiplied);
	packAProxyCanvas.fill(Qt::transparent);
	{
		auto p = QPainter(&packAProxyCanvas);
		icon[customPalette].paint(p, QPoint(0, 0), packAProxyCanvas.width());
	}
	const auto flippedPaint = RenderIconToImage(flippedIcon);

	// Switch live to unsafe SVG -> must sanitize-reject and fall back to stock left bar.
	style::SetIconOverrideResolver([=](QLatin1String key) -> QByteArray {
		return (key == QLatin1String("menu/test_live_switch"))
			? kUnsafeSvg
			: QByteArray();
	});
	style::ApplyIconPack();
	const auto unsafeFallbackPaint = RenderIconToImage(icon);

	// Clear override -> revert to stock with zero stale pixels.
	style::SetIconOverrideResolver({});
	style::ApplyIconPack();
	const auto revertedPaint = RenderIconToImage(icon);
	const auto revertedPaletteCopyPaint = RenderIconToImage(paletteCopy);

	const auto sample = [](const QImage &image, int x, int y) {
		return image.pixel(style::ConvertScale(x), style::ConvertScale(y));
	};

	const auto litOnRight = [&](int from, int till) {
		for (auto y = from; y != till; ++y) {
			if (qAlpha(flippedPaint.pixel(style::ConvertScale(14), y)) > 200) {
				return true;
			}
		}
		return false;
	};
	const auto middle = flippedPaint.height() / 2;

	// Center of fitted right bar is centered in base canvas (base ink is 8x20 -> fitted is 8x20 centered at x=8..16, y=2..22).
	// Wait: stock left bar is at x=2..10, y=2..22 (x=5 lit, x=12 clear).
	// Override right bar ink is 8x20, centered inside 24x24 -> x=8..16, y=2..22 (x=4 clear, x=12 lit!).
	return FirstFailureIn({
		ExpectTrue("IconMask key stored", QLatin1String(kStockMask.key()) == QLatin1String("menu/test_live_switch")),
		ExpectTrue("IconMask transforms stored", kFlippedMask.transforms() == IconMaskTransformFlipVertical),
		ExpectTrue("stock paint left lit", qAlpha(sample(stockPaint, 5, 12)) > 200),
		ExpectTrue("stock paint center clear", qAlpha(sample(stockPaint, 12, 12)) == 0),
		ExpectTrue("stock colorOverride left lit", qAlpha(sample(stockOverridePaint, 5, 12)) > 200),
		ExpectTrue("stock withPalette left lit", qAlpha(sample(stockPaletteCopyPaint, 5, 12)) > 200),
		ExpectTrue("stock instance left lit", qAlpha(sample(stockInstance, 5, 12)) > 200),
		ExpectTrue("ApplyIconPack fires PaletteChanged", paletteSignalsAfterPackA == 1),
		ExpectTrue("ApplyIconPack bumps PaletteVersion", paletteVersionAfterPackA == paletteVersionBefore + 1),
		ExpectTrue("ApplyIconPack bumps IconPackVersion", packVersionAfterPackA == packVersionBefore + 1),
		ExpectTrue("ApplyIconPack triggers widget repaint", paintCountAfterPackA >= 1),
		ExpectTrue("All three switches fired PaletteChanged", paletteSignals == 3),
		ExpectTrue(
			"Pack A canvas size preserved",
			packAPaint.size() == stockPaint.size()
				&& stockPaint.size() == style::ConvertScale(QSize(24, 24))),
		ExpectTrue("Pack A paint center lit", qAlpha(sample(packAPaint, 12, 12)) > 200),
		ExpectTrue("Pack A paint old left cleared (zero stale)", qAlpha(sample(packAPaint, 4, 12)) == 0),
		ExpectTrue("Pack A colorOverride center lit", qAlpha(sample(packAOverridePaint, 12, 12)) > 200),
		ExpectTrue("Pack A colorOverride old left cleared", qAlpha(sample(packAOverridePaint, 4, 12)) == 0),
		ExpectTrue("Pack A withPalette copy center lit", qAlpha(sample(packAPaletteCopyPaint, 12, 12)) > 200),
		ExpectTrue("Pack A withPalette copy old left cleared", qAlpha(sample(packAPaletteCopyPaint, 4, 12)) == 0),
		ExpectNear("Pack A withPalette copy retains custom red tint", qRed(sample(packAPaletteCopyPaint, 12, 12)), 0xD9, 2),
		ExpectTrue("Pack A proxy paint center lit", qAlpha(sample(packAProxyCanvas, 12, 12)) > 200),
		ExpectTrue("Pack A instance center lit", qAlpha(sample(packAInstance, 12, 12)) > 200),
		ExpectTrue("Pack A instance old left cleared", qAlpha(sample(packAInstance, 4, 12)) == 0),
		ExpectTrue("Synthetic rect mask skips key", kSyntheticMask.key() == nullptr),
		ExpectTrue("Synthetic rect skips resolver", !syntheticInvokedResolver),
		ExpectTrue("Synthetic rect follows scale", syntheticPaint.size() == style::ConvertScale(QSize(10, 10))),
		ExpectTrue("Pack A flipped PNG bottom-right lit", litOnRight(middle, flippedPaint.height())),
		ExpectTrue("Pack A flipped PNG top-right clear", !litOnRight(0, middle)),
		ExpectTrue("Unsafe SVG falls back to stock left lit", qAlpha(sample(unsafeFallbackPaint, 5, 12)) > 200),
		ExpectTrue("Unsafe SVG clears override center", qAlpha(sample(unsafeFallbackPaint, 12, 12)) == 0),
		ExpectTrue("Reverted stock left lit", qAlpha(sample(revertedPaint, 5, 12)) > 200),
		ExpectTrue("Reverted stock center cleared", qAlpha(sample(revertedPaint, 12, 12)) == 0),
		ExpectTrue("Reverted withPalette left lit", qAlpha(sample(revertedPaletteCopyPaint, 5, 12)) > 200),
		ExpectTrue("Reverted withPalette center cleared", qAlpha(sample(revertedPaletteCopyPaint, 12, 12)) == 0),
	});
}

[[nodiscard]] std::vector<Check> Checks() {
	return {
		{
			"icon-seam.white-mask-and-palette-tinting",
			CheckWhiteMaskAndPaletteTinting,
		},
		{
			"icon-seam.svg-detection-and-sanitization",
			CheckSvgDetectionAndSanitization,
		},
		{
			"icon-seam.raster-validation-caps-and-alpha",
			CheckRasterValidationCapsAndAlpha,
		},
		{
			"icon-seam.geometric-transforms-and-invert",
			CheckGeometricTransformsAndInvert,
		},
		{
			"icon-seam.ink-box-detection-and-fitting",
			CheckInkBoxDetectionAndFitting,
		},
		{
			"icon-seam.live-switch-invalidation-and-repaint",
			CheckLiveIconPackSwitchAndInvalidation,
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
