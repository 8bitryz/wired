/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_os_appearance.h"

#if !defined Q_OS_WIN && !defined Q_OS_MAC

#include "base/integration.h"
#include "base/platform/linux/base_linux_xdp_utilities.h"
#include "base/weak_ptr.h"

#include <glib/glib.hpp>
#include <rpl/variable.h>

#include <string>

namespace WiredGram::MaterialYou {
namespace {

using namespace gi::repository;

constexpr auto kAppearanceNamespace = "org.freedesktop.appearance";
constexpr auto kAccentColorKey = "accent-color";
constexpr auto kContrastKey = "contrast";

[[nodiscard]] GLib::Variant UnwrapVariant(GLib::Variant value) {
	const auto variantType = GLib::VariantType::new_("v");
	while (value && value.is_of_type(variantType)) {
		value = value.get_variant();
	}
	return value;
}

[[nodiscard]] std::optional<Argb> ParseAccentVariant(GLib::Variant value) {
	value = UnwrapVariant(std::move(value));
	if (!value || !value.is_of_type(GLib::VariantType::new_("(ddd)"))) {
		return std::nullopt;
	}
	if (value.n_children() != 3) {
		return std::nullopt;
	}
	return ArgbFromUnitRgb(
		value.get_child_value(0).get_double(),
		value.get_child_value(1).get_double(),
		value.get_child_value(2).get_double());
}

[[nodiscard]] bool ParseContrastVariant(GLib::Variant value) {
	value = UnwrapVariant(std::move(value));
	if (!value || !value.is_of_type(GLib::VariantType::new_("u"))) {
		return false;
	}
	return HighContrastFromPortalContrast(value.get_uint32());
}

[[nodiscard]] OsAppearanceSnapshot ReadPortalSnapshot() {
	auto snapshot = OsAppearanceSnapshot();
	if (auto accent = base::Platform::XDP::ReadSetting(
			kAppearanceNamespace,
			kAccentColorKey)) {
		snapshot.accentArgb = ParseAccentVariant(*accent);
	}
	if (auto contrast = base::Platform::XDP::ReadSetting(
			kAppearanceNamespace,
			kContrastKey)) {
		snapshot.highContrast = ParseContrastVariant(*contrast);
	}
	return snapshot;
}

void Enqueue(FnMut<void()> update) {
	if (base::Integration::Exists()) {
		base::Integration::Instance().enterFromEventLoop(std::move(update));
	} else {
		update();
	}
}

class XdpOsAppearanceProvider final
	: public OsAppearanceProvider
	, public base::has_weak_ptr {
public:
	XdpOsAppearanceProvider();

	[[nodiscard]] OsAppearanceSnapshot current() const override;
	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override;

private:
	void updateAccent(std::optional<Argb> accent);
	void updateHighContrast(bool highContrast);

	rpl::variable<OsAppearanceSnapshot> _state;
	base::Platform::XDP::SettingWatcher _watcher;

};

XdpOsAppearanceProvider::XdpOsAppearanceProvider()
: _state(ReadPortalSnapshot())
, _watcher(Fn<void(
		const std::string &,
		const std::string &,
		GLib::Variant)>([weak = base::make_weak(this)](
			const std::string &group,
			const std::string &key,
			GLib::Variant value) {
	if (group != kAppearanceNamespace) {
		return;
	}
	if (key == kAccentColorKey) {
		const auto accent = ParseAccentVariant(std::move(value));
		Enqueue([weak, accent] {
			if (weak) {
				weak->updateAccent(accent);
			}
		});
	} else if (key == kContrastKey) {
		const auto highContrast = ParseContrastVariant(std::move(value));
		Enqueue([weak, highContrast] {
			if (weak) {
				weak->updateHighContrast(highContrast);
			}
		});
	}
})) {
}

OsAppearanceSnapshot XdpOsAppearanceProvider::current() const {
	return _state.current();
}

rpl::producer<OsAppearanceSnapshot> XdpOsAppearanceProvider::changes() const {
	return _state.changes();
}

void XdpOsAppearanceProvider::updateAccent(std::optional<Argb> accent) {
	auto next = _state.current();
	if (next.accentArgb == accent) {
		return;
	}
	next.accentArgb = accent;
	_state = next;
}

void XdpOsAppearanceProvider::updateHighContrast(bool highContrast) {
	auto next = _state.current();
	if (next.highContrast == highContrast) {
		return;
	}
	next.highContrast = highContrast;
	_state = next;
}

} // namespace

auto CreateNativeOsAppearanceProvider()
-> std::unique_ptr<OsAppearanceProvider> {
	return std::make_unique<XdpOsAppearanceProvider>();
}

} // namespace WiredGram::MaterialYou

#endif // !Q_OS_WIN && !Q_OS_MAC
