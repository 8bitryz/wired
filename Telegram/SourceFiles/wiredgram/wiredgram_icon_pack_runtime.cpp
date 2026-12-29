/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_runtime.h"

#include "lottie/lottie_icon_override.h"
#include "wiredgram/wiredgram_icon_pack_preview.h"
#include "ui/image/svg_safety.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_icon_mask_ops.h"

#include <QtGui/QPainter>

#include <algorithm>

namespace WiredGram::IconPacks {
namespace {

[[nodiscard]] bool ValidateStaticRuntimeAsset(const QByteArray &bytes) {
	return style::internal::LooksLikeSvgIcon(bytes)
		? !Images::SanitizeSvg(bytes).isEmpty()
		: !style::internal::DecodeRasterIcon(bytes).isNull();
}

[[nodiscard]] Lottie::IconOverride StaticTransition(
		std::vector<LottieStaticKeyframe> frames,
		bool endpoints = false) {
	if (frames.empty()) {
		return {};
	}
	struct Mask {
		int frame = -1;
		QImage image;
	};
	return { .render = [
		frames = std::move(frames),
		endpoints,
		left = Mask(),
		right = Mask()
	](QImage &image, int index, int count, QColor color) mutable {
		if (endpoints) {
			frames.back().frame = std::max(1, count - 1);
		}
		const auto at = std::lower_bound(
			frames.begin(),
			frames.end(),
			index,
			[](const LottieStaticKeyframe &key, int frame) {
				return key.frame < frame;
			});
		const auto &a = (at == frames.begin()) ? *at : *std::prev(at);
		const auto &b = (at == frames.end()) ? a : *at;
		const auto progress = (a.frame == b.frame)
			? 0.
			: (index - a.frame) / double(b.frame - a.frame);
		const auto side = std::min(image.width(), image.height());
		const auto prepare = [&](Mask &mask, const LottieStaticKeyframe &key) {
			if (mask.frame != key.frame || mask.image.width() != side) {
				mask.frame = key.frame;
				mask.image = RenderPreviewIconMask(key.assetBytes, side);
			}
			return !mask.image.isNull();
		};
		if (!prepare(left, a) || !prepare(right, b)) {
			return false;
		}
		image.fill(Qt::transparent);
		auto painter = QPainter(&image);
		painter.setRenderHint(QPainter::SmoothPixmapTransform);
		painter.setCompositionMode(QPainter::CompositionMode_Plus);
		const auto draw = [&](const Mask &mask, double opacity) {
			const auto size = side * (0.8 + 0.2 * opacity);
			auto rect = QRectF(0., 0., size, size);
			rect.moveCenter(QRectF(image.rect()).center());
			painter.setOpacity(opacity);
			painter.drawImage(rect, mask.image);
		};
		draw(left, 1. - progress);
		draw(right, progress);
		painter.setOpacity(1.);
		painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
		painter.fillRect(image.rect(), color);
		return true;
	} };
}

[[nodiscard]] Lottie::IconOverride ResolveAnimation(
		const IconPackManager &manager,
		QStringView key) {
	if (auto match = manager.resolveLottie(key)) {
		auto &data = match->overrideData;
		return (data.kind == LottieOverrideKind::Animation)
			? Lottie::IconOverride{ .animation = std::move(data.animationBytes) }
			: StaticTransition(std::move(data.keyframes));
	}
	auto from = QByteArray();
	auto to = QByteArray();
	if (key == u"chat/voice_to_video" || key == u"chat/video_to_voice") {
		from = manager.resolveStaticIcon(u"chat/input_record");
		to = manager.resolveStaticIcon(u"chat/input_video");
		if (key == u"chat/video_to_voice") {
			std::swap(from, to);
		}
	} else if (key == u"profile_muting" || key == u"profile_unmuting") {
		from = manager.resolveStaticIcon(u"profile/unmute");
		to = manager.resolveStaticIcon(u"profile/mute");
		if (key == u"profile_unmuting") {
			std::swap(from, to);
		}
	}
	if (from.isEmpty() && to.isEmpty()) {
		return {};
	}
	if (from.isEmpty() || to.isEmpty()) {
		return StaticTransition({ { 0, from.isEmpty() ? to : from } });
	}
	return StaticTransition({ { 0, from }, { 1, to } }, true);
}

} // namespace

IconPackRuntime::IconPackRuntime(Settings &settings, QString storageDir)
: _manager(settings, std::move(storageDir)) {
	_manager.setStaticAssetValidator(&ValidateStaticRuntimeAsset);
}

IconPackRuntime::~IconPackRuntime() {
	stop();
}

void IconPackRuntime::start() {
	if (_started) {
		return;
	}
	_started = true;

	_manager.registerBundledSolarPack();
	_manager.loadFromDisk();

	Lottie::SetIconOverrideResolver([this](QStringView key) {
		return ResolveAnimation(_manager, key);
	});
	style::SetIconOverrideResolver(_manager.makeStaticIconResolver());
	style::ApplyIconPack();

	_manager.changes(
	) | rpl::on_next([] {
		style::ApplyIconPack();
	}, _lifetime);
}

void IconPackRuntime::stop() {
	if (!_started) {
		return;
	}
	_started = false;
	_lifetime.destroy();
	Lottie::SetIconOverrideResolver({});
	style::SetIconOverrideResolver({});
}

bool IconPackRuntime::started() const {
	return _started;
}

IconPackManager &IconPackRuntime::manager() {
	return _manager;
}

const IconPackManager &IconPackRuntime::manager() const {
	return _manager;
}

} // namespace WiredGram::IconPacks
