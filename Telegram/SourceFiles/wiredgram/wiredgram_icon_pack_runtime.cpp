/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_runtime.h"

#include "ui/image/svg_safety.h"
#include "ui/style/style_core_icon.h"
#include "ui/style/style_core_icon_mask_ops.h"

namespace WiredGram::IconPacks {
namespace {

[[nodiscard]] bool ValidateStaticRuntimeAsset(const QByteArray &bytes) {
	return style::internal::LooksLikeSvgIcon(bytes)
		? !Images::SanitizeSvg(bytes).isEmpty()
		: !style::internal::DecodeRasterIcon(bytes).isNull();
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
