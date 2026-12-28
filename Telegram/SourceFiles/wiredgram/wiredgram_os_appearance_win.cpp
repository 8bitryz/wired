/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_os_appearance.h"

#ifdef Q_OS_WIN

#include "base/platform/win/base_windows_safe_library.h"
#include "base/platform/win/base_windows_winrt.h"
#include "base/weak_ptr.h"

#include <crl/crl_on_main.h>

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QCoreApplication>

#include <rpl/variable.h>

#include <windows.h>

#pragma warning(push)
#pragma warning(disable:4265)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.ViewManagement.h>
#pragma warning(pop)

namespace WiredGram::MaterialYou {
namespace {

using namespace winrt::Windows::UI::ViewManagement;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
using NativeEventResult = qintptr;
#else // Qt >= 6.0.0
using NativeEventResult = long;
#endif // Qt < 6.0.0

[[nodiscard]] std::optional<Argb> ReadWinRtAccent(
		const UISettings &uiSettings) {
	if (!uiSettings) {
		return std::nullopt;
	}
	const auto color = base::WinRT::Try([&] {
		return uiSettings.GetColorValue(UIColorType::Accent);
	});
	if (!color) {
		return std::nullopt;
	}
	return ArgbFromRgbaBytes(color->R, color->G, color->B, color->A);
}

[[nodiscard]] std::optional<Argb> ReadDwmColorizationAccent() {
	using DwmGetColorizationColorFn = HRESULT(__stdcall *)(DWORD*, BOOL*);
	static const auto kDwmGetColorizationColor = []()
			-> DwmGetColorizationColorFn {
		const auto library = base::Platform::SafeLoadLibrary(L"dwmapi.dll");
		auto fn = DwmGetColorizationColorFn(nullptr);
		if (library) {
			base::Platform::LoadMethod(
				library,
				"DwmGetColorizationColor",
				fn);
		}
		return fn;
	}();
	if (!kDwmGetColorizationColor) {
		return std::nullopt;
	}
	auto color = DWORD(0);
	auto opaqueBlend = BOOL(FALSE);
	if (!SUCCEEDED(kDwmGetColorizationColor(&color, &opaqueBlend))) {
		return std::nullopt;
	}
	return ArgbFromWinDwmColorization(uint32(color));
}

[[nodiscard]] std::optional<Argb> ReadDwmRegistryAccent() {
	constexpr auto kKeyPath = L"Software\\Microsoft\\Windows\\DWM";
	constexpr auto kValueName = L"AccentColor";
	auto key = HKEY(nullptr);
	if (RegOpenKeyExW(HKEY_CURRENT_USER, kKeyPath, 0, KEY_READ, &key)
		!= ERROR_SUCCESS) {
		return std::nullopt;
	}
	auto value = DWORD(0);
	auto type = DWORD(0);
	auto size = DWORD(sizeof(value));
	const auto status = RegQueryValueExW(
		key,
		kValueName,
		nullptr,
		&type,
		reinterpret_cast<LPBYTE>(&value),
		&size);
	RegCloseKey(key);
	if (status != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(value)) {
		return std::nullopt;
	}
	return ArgbFromWinAbgr(uint32(value));
}

[[nodiscard]] bool ReadWin32HighContrast() {
	auto hcf = HIGHCONTRASTW();
	hcf.cbSize = sizeof(HIGHCONTRASTW);
	return SystemParametersInfoW(SPI_GETHIGHCONTRAST, hcf.cbSize, &hcf, FALSE)
		&& ((hcf.dwFlags & HCF_HIGHCONTRASTON) != 0);
}

[[nodiscard]] bool ReadWinRtHighContrast(
		const AccessibilitySettings &accessibility) {
	if (accessibility) {
		if (const auto result = base::WinRT::Try([&] {
				return accessibility.HighContrast();
			})) {
			return *result;
		}
	}
	return ReadWin32HighContrast();
}

[[nodiscard]] bool IsRelevantSettingChange(WPARAM wParam, LPARAM lParam) {
	if (wParam == SPI_SETHIGHCONTRAST || lParam == 0) {
		return true;
	}
	const auto name = reinterpret_cast<LPCWSTR>(lParam);
	return (_wcsicmp(name, L"ImmersiveColorSet") == 0)
		|| (_wcsicmp(name, L"HighContrast") == 0);
}

class WinOsAppearanceProvider final
	: public OsAppearanceProvider
	, public QAbstractNativeEventFilter
	, public base::has_weak_ptr {
public:
	WinOsAppearanceProvider();
	~WinOsAppearanceProvider() override;

	[[nodiscard]] OsAppearanceSnapshot current() const override;
	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override;

	bool nativeEventFilter(
		const QByteArray &eventType,
		void *message,
		NativeEventResult *result) override;

private:
	[[nodiscard]] OsAppearanceSnapshot readSnapshot() const;
	void refresh();

	UISettings _uiSettings = { nullptr };
	AccessibilitySettings _accessibilitySettings = { nullptr };
	winrt::event_token _colorToken;
	winrt::event_token _highContrastToken;
	bool _filterInstalled = false;
	rpl::variable<OsAppearanceSnapshot> _state;

};

WinOsAppearanceProvider::WinOsAppearanceProvider() {
	if (const auto ui = base::WinRT::Try([] { return UISettings(); })) {
		_uiSettings = *ui;
	}
	if (const auto a11y = base::WinRT::Try([] {
			return AccessibilitySettings();
		})) {
		_accessibilitySettings = *a11y;
	}

	_state = readSnapshot();

	const auto weak = base::make_weak(this);
	if (_uiSettings) {
		if (const auto token = base::WinRT::Try([&] {
				return _uiSettings.ColorValuesChanged([weak](
						const UISettings &,
						const winrt::Windows::Foundation::IInspectable &) {
					crl::on_main(weak, [weak] {
						if (weak) {
							weak->refresh();
						}
					});
				});
			})) {
			_colorToken = *token;
		}
	}
	if (_accessibilitySettings) {
		if (const auto token = base::WinRT::Try([&] {
				return _accessibilitySettings.HighContrastChanged([weak](
						const AccessibilitySettings &,
						const winrt::Windows::Foundation::IInspectable &) {
					crl::on_main(weak, [weak] {
						if (weak) {
							weak->refresh();
						}
					});
				});
			})) {
			_highContrastToken = *token;
		}
	}

	if (const auto app = QCoreApplication::instance()) {
		app->installNativeEventFilter(this);
		_filterInstalled = true;
	}
}

WinOsAppearanceProvider::~WinOsAppearanceProvider() {
	if (_filterInstalled) {
		if (const auto app = QCoreApplication::instance()) {
			app->removeNativeEventFilter(this);
		}
	}
	if (_uiSettings && _colorToken) {
		base::WinRT::Try([&] {
			_uiSettings.ColorValuesChanged(_colorToken);
		});
	}
	if (_accessibilitySettings && _highContrastToken) {
		base::WinRT::Try([&] {
			_accessibilitySettings.HighContrastChanged(_highContrastToken);
		});
	}
}

OsAppearanceSnapshot WinOsAppearanceProvider::current() const {
	return _state.current();
}

rpl::producer<OsAppearanceSnapshot> WinOsAppearanceProvider::changes() const {
	return _state.changes();
}

bool WinOsAppearanceProvider::nativeEventFilter(
		const QByteArray &eventType,
		void *message,
		NativeEventResult *result) {
	if (eventType != "windows_generic_MSG" || !message) {
		return false;
	}
	const auto msg = static_cast<const MSG*>(message);
	if (msg->message == WM_DWMCOLORIZATIONCOLORCHANGED
		|| msg->message == WM_SYSCOLORCHANGE
		|| (msg->message == WM_SETTINGCHANGE
			&& IsRelevantSettingChange(msg->wParam, msg->lParam))) {
		refresh();
	}
	return false;
}

OsAppearanceSnapshot WinOsAppearanceProvider::readSnapshot() const {
	auto accent = ReadWinRtAccent(_uiSettings);
	if (!accent) {
		accent = ReadDwmColorizationAccent();
	}
	if (!accent) {
		accent = ReadDwmRegistryAccent();
	}
	return {
		.accentArgb = accent,
		.highContrast = ReadWinRtHighContrast(_accessibilitySettings),
	};
}

void WinOsAppearanceProvider::refresh() {
	const auto next = readSnapshot();
	if (_state.current() == next) {
		return;
	}
	_state = next;
}

} // namespace

auto CreateNativeOsAppearanceProvider()
-> std::unique_ptr<OsAppearanceProvider> {
	return std::make_unique<WinOsAppearanceProvider>();
}

} // namespace WiredGram::MaterialYou

#endif // Q_OS_WIN
