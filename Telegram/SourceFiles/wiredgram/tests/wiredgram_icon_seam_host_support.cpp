/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "base/debug_log.h"
#include "ui/effects/animation_value.h"
#include "ui/style/style_core.h"
#include "ui/style/style_core_direction.h"
#include "ui/style/style_core_palette.h"
#include "ui/style/style_core_scale.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QXmlStreamReader>
#include <QtGui/QPainter>

#include <rpl/event_stream.h>

#ifndef WIREDGRAM_HAS_QT_SVG
#include <QtSvg/QSvgRenderer>
#endif // !WIREDGRAM_HAS_QT_SVG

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

namespace style {
namespace {

int DevicePixelRatioValue = 1;
int ScaleValue = kScaleDefault;
bool RightToLeftValue = false;
auto PaletteChanges = rpl::event_stream<>();
auto PaletteVersionValue = 0;

} // namespace

int DevicePixelRatio() {
	return DevicePixelRatioValue;
}

void SetDevicePixelRatio(int ratio) {
	DevicePixelRatioValue = std::clamp(ratio, 1, kScaleMax / kScaleMin);
}

int Scale() {
	return ScaleValue;
}

void SetScale(int scale) {
	Expects(scale != 0);
	ScaleValue = scale;
}

bool RightToLeft() {
	return RightToLeftValue;
}

void SetRightToLeft(bool rtl) {
	RightToLeftValue = rtl;
}

rpl::producer<> PaletteChanged() {
	return PaletteChanges.events();
}

int PaletteVersion() {
	return PaletteVersionValue;
}

void NotifyPaletteChanged() {
	++PaletteVersionValue;
	PaletteChanges.fire({});
}

void colorizeImage(
		const QImage &src,
		const QColor &color,
		not_null<QImage*> outResult,
		QRect srcRect,
		QPoint dstPoint,
		bool useAlpha) {
	if (srcRect.isNull()) {
		srcRect = src.rect();
	} else {
		Assert(src.rect().contains(srcRect));
	}
	const auto width = srcRect.width();
	const auto height = srcRect.height();
	Assert(outResult->rect().contains(QRect(dstPoint, srcRect.size())));
	outResult->detach();

	const auto pattern = anim::shifted(color);

	constexpr auto resultIntsPerPixel = 1;
	const auto resultIntsPerLine = (outResult->bytesPerLine() >> 2);
	const auto resultIntsAdded = resultIntsPerLine - width * resultIntsPerPixel;
	auto resultInts = reinterpret_cast<uint32*>(outResult->bits())
		+ (dstPoint.y() * resultIntsPerLine)
		+ (dstPoint.x() * resultIntsPerPixel);
	Assert(resultIntsAdded >= 0);
	Assert(outResult->depth()
		== static_cast<int>((resultIntsPerPixel * sizeof(uint32)) << 3));
	Assert(outResult->bytesPerLine() == (resultIntsPerLine << 2));

	const auto maskBytesPerPixel = (src.depth() >> 3);
	const auto maskBytesPerLine = src.bytesPerLine();
	const auto maskBytesAdded = maskBytesPerLine - width * maskBytesPerPixel;
	auto maskBytes = src.constBits()
		+ (srcRect.y() * maskBytesPerLine)
		+ (srcRect.x() * maskBytesPerPixel)
		+ (useAlpha ? 3 : 0);
	Assert(maskBytesAdded >= 0);
	Assert(src.depth() == (maskBytesPerPixel << 3));
	for (auto y = 0; y != height; ++y) {
		for (auto x = 0; x != width; ++x) {
			const auto maskOpacity = static_cast<anim::ShiftedMultiplier>(
				*maskBytes) + 1;
			*resultInts = anim::unshifted(pattern * maskOpacity);
			maskBytes += maskBytesPerPixel;
			resultInts += resultIntsPerPixel;
		}
		maskBytes += maskBytesAdded;
		resultInts += resultIntsAdded;
	}

	outResult->setDevicePixelRatio(src.devicePixelRatio());
}

void palette_data::finalize(palette &that) {
	that.compute(0, -1, { 255, 255, 255, 0 });
	that.compute(1, -1, { 255, 255, 255, 255 });
	that.compute(2, -1, { 0, 0, 0, 255 });
	that.compute(3, -1, { 22, 138, 205, 255 });
}

namespace internal {

int GetPaletteIndex(QLatin1String name) {
	if (name == QLatin1String("transparent")) {
		return 0;
	} else if (name == QLatin1String("white")) {
		return 1;
	} else if (name == QLatin1String("windowFg")) {
		return 2;
	} else if (name == QLatin1String("windowActiveTextFg")) {
		return 3;
	}
	return -1;
}

} // namespace internal

struct palette::FinalizeHelper {
};

palette::palette() = default;

palette::~palette() {
	clear();
}

int palette::indexOfColor(style::color c) const {
	const auto start = data(0);
	if (c._data >= start && c._data < start + kCount) {
		return static_cast<int>(c._data - start);
	}
	return -1;
}

color palette::colorAtIndex(int index) const {
	Expects(index >= 0 && index < kCount);
	Expects(_ready);
	return _colors[index];
}

void palette::finalize() {
	if (_ready) {
		return;
	}
	_ready = true;
	palette_data::finalize(*this);
}

palette::SetResult palette::setColor(
		QLatin1String name,
		uchar r,
		uchar g,
		uchar b,
		uchar a) {
	const auto index = internal::GetPaletteIndex(name);
	if (index < 0) {
		return SetResult::KeyNotFound;
	}
	const auto duplicate = (_status[index] != Status::Initial);
	setData(index, { r, g, b, a });
	return duplicate ? SetResult::Duplicate : SetResult::Ok;
}

palette::SetResult palette::setColor(QLatin1String name, const QColor &c) {
	auto r = 0;
	auto g = 0;
	auto b = 0;
	auto a = 0;
	c.getRgb(&r, &g, &b, &a);
	return setColor(name, uchar(r), uchar(g), uchar(b), uchar(a));
}

void palette::clear() {
	for (auto i = 0; i != kCount; ++i) {
		if (_status[i] != Status::Initial) {
			data(i)->~ColorData();
			_status[i] = Status::Initial;
			_ready = false;
		}
	}
}

void palette::compute(int index, int fallbackIndex, TempColorData value) {
	if (_status[index] == Status::Initial) {
		_status[index] = Status::Created;
		new (data(index)) internal::ColorData(
			value.r,
			value.g,
			value.b,
			value.a);
	}
}

void palette::setData(int index, const internal::ColorData &value) {
	if (_status[index] == Status::Initial) {
		new (data(index)) internal::ColorData(value);
	} else {
		*data(index) = value;
	}
	_status[index] = Status::Loaded;
}

namespace main_palette {

namespace {

palette &MainPalette() {
	static auto instance = palette();
	return instance;
}

} // namespace

not_null<const palette*> get() {
	return &MainPalette();
}

void reset() {
	MainPalette().finalize();
}

int indexOfColor(color c) {
	return get()->indexOfColor(c);
}

} // namespace main_palette

} // namespace style

#ifndef WIREDGRAM_HAS_QT_SVG

namespace {

[[nodiscard]] double ParseSvgNumber(QStringView raw) {
	auto s = raw.trimmed().toString();
	if (s.endsWith(u"px"_q, Qt::CaseInsensitive)) {
		s.chop(2);
	}
	auto ok = false;
	const auto value = s.toDouble(&ok);
	return ok ? value : 0.;
}

[[nodiscard]] QColor ParseSvgFill(const QXmlStreamAttributes &attrs) {
	if (!attrs.hasAttribute(u"fill"_q)) {
		return QColor(Qt::black);
	}
	const auto raw = attrs.value(u"fill"_q).toString().trimmed();
	if (raw.compare(u"none"_q, Qt::CaseInsensitive) == 0) {
		return QColor(Qt::transparent);
	}
	auto color = QColor::fromString(raw);
	if (!color.isValid()) {
		return QColor(Qt::black);
	}
	if (attrs.hasAttribute(u"fill-opacity"_q)) {
		const auto op = ParseSvgNumber(attrs.value(u"fill-opacity"_q));
		color.setAlphaF(std::clamp(op, 0., 1.));
	}
	return color;
}

} // namespace

QSvgRenderer::QSvgRenderer(const QByteArray &contents) {
	auto xml = QXmlStreamReader(contents);
	auto sawSvg = false;
	while (!xml.atEnd()) {
		const auto token = xml.readNext();
		if (token != QXmlStreamReader::StartElement) {
			continue;
		}
		const auto name = xml.name();
		const auto attrs = xml.attributes();
		if (name.compare(u"svg"_q, Qt::CaseInsensitive) == 0) {
			sawSvg = true;
			const auto w = ParseSvgNumber(attrs.value(u"width"_q));
			const auto h = ParseSvgNumber(attrs.value(u"height"_q));
			if (attrs.hasAttribute(u"viewBox"_q)) {
				const auto parts = attrs.value(u"viewBox"_q).toString()
					.split(QRegularExpression(u"[\\s,]+"_q), Qt::SkipEmptyParts);
				if (parts.size() == 4) {
					_viewBox = QRectF(
						parts[0].toDouble(),
						parts[1].toDouble(),
						parts[2].toDouble(),
						parts[3].toDouble());
				}
			}
			if (w > 0. && h > 0.) {
				_defaultSize = QSize(int(std::lround(w)), int(std::lround(h)));
			} else if (!_viewBox.isEmpty()) {
				_defaultSize = QSize(
					int(std::lround(_viewBox.width())),
					int(std::lround(_viewBox.height())));
			}
			if (_viewBox.isEmpty() && !_defaultSize.isEmpty()) {
				_viewBox = QRectF(0., 0., _defaultSize.width(), _defaultSize.height());
			}
		} else if (name.compare(u"rect"_q, Qt::CaseInsensitive) == 0) {
			const auto x = ParseSvgNumber(attrs.value(u"x"_q));
			const auto y = ParseSvgNumber(attrs.value(u"y"_q));
			const auto w = ParseSvgNumber(attrs.value(u"width"_q));
			const auto h = ParseSvgNumber(attrs.value(u"height"_q));
			const auto fill = ParseSvgFill(attrs);
			if (w > 0. && h > 0. && fill.alpha() > 0) {
				_shapes.push_back({ QRectF(x, y, w, h), fill });
			}
		}
	}
	_valid = sawSvg && !xml.hasError() && !_defaultSize.isEmpty();
}

bool QSvgRenderer::isValid() const {
	return _valid;
}

QSize QSvgRenderer::defaultSize() const {
	return _defaultSize;
}

QRectF QSvgRenderer::viewBoxF() const {
	return _viewBox;
}

void QSvgRenderer::render(QPainter *painter, const QRectF &bounds) {
	if (!_valid || !painter || _viewBox.isEmpty() || bounds.isEmpty()) {
		return;
	}
	painter->save();
	const auto sx = bounds.width() / _viewBox.width();
	const auto sy = bounds.height() / _viewBox.height();
	painter->translate(bounds.topLeft());
	painter->scale(sx, sy);
	painter->translate(-_viewBox.topLeft());
	for (const auto &shape : _shapes) {
		painter->fillRect(shape.rect, shape.fill);
	}
	painter->restore();
}

#endif // !WIREDGRAM_HAS_QT_SVG
