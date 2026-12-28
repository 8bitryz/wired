/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#ifdef Q_OS_WIN

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QCoreApplication>

#include <gsl/util>
#include <rpl/event_stream.h>

#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <array>

namespace WiredGram::MaterialYou {
namespace {

using Microsoft::WRL::ComPtr;

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
using NativeEventResult = qintptr;
#else // Qt >= 6.0.0
using NativeEventResult = long;
#endif // Qt < 6.0.0

[[nodiscard]] std::optional<QString> TakeCoTaskString(LPWSTR raw) {
	if (!raw) {
		return std::nullopt;
	}
	const auto cleanup = gsl::finally([&] {
		CoTaskMemFree(raw);
	});
	if (*raw == L'\0') {
		return std::nullopt;
	}
	return QString::fromWCharArray(raw);
}

[[nodiscard]] std::optional<QString> ReadDesktopWallpaperCom() {
	const auto hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	const auto shouldUninit = SUCCEEDED(hrInit);
	const auto uninitGuard = gsl::finally([&] {
		if (shouldUninit) {
			CoUninitialize();
		}
	});
	if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE) {
		return std::nullopt;
	}

	auto wallpaper = ComPtr<IDesktopWallpaper>();
	if (FAILED(CoCreateInstance(
			CLSID_DesktopWallpaper,
			nullptr,
			CLSCTX_ALL,
			IID_PPV_ARGS(&wallpaper)))
		|| !wallpaper) {
		return std::nullopt;
	}

	auto rawPath = LPWSTR(nullptr);
	if (wallpaper->GetWallpaper(nullptr, &rawPath) == S_OK) {
		if (auto shared = TakeCoTaskString(rawPath)) {
			return shared;
		}
	} else if (rawPath) {
		CoTaskMemFree(rawPath);
	}

	auto monitorCount = UINT(0);
	if (FAILED(wallpaper->GetMonitorDevicePathCount(&monitorCount))) {
		return std::nullopt;
	}
	for (auto i = UINT(0); i != monitorCount; ++i) {
		auto monitorId = LPWSTR(nullptr);
		if (FAILED(wallpaper->GetMonitorDevicePathAt(i, &monitorId))
			|| !monitorId) {
			continue;
		}
		const auto monitorGuard = gsl::finally([&] {
			CoTaskMemFree(monitorId);
		});
		auto monitorPath = LPWSTR(nullptr);
		if (SUCCEEDED(wallpaper->GetWallpaper(monitorId, &monitorPath))) {
			if (auto resolved = TakeCoTaskString(monitorPath)) {
				return resolved;
			}
		} else if (monitorPath) {
			CoTaskMemFree(monitorPath);
		}
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<QString> ReadDesktopWallpaperSpi() {
	auto buffer = std::array<wchar_t, 4096>{};
	if (!SystemParametersInfoW(
			SPI_GETDESKWALLPAPER,
			UINT(buffer.size()),
			buffer.data(),
			0)) {
		return std::nullopt;
	}
	buffer.back() = L'\0';
	if (buffer[0] == L'\0') {
		return std::nullopt;
	}
	return QString::fromWCharArray(buffer.data());
}

[[nodiscard]] bool IsWallpaperSettingChange(WPARAM wParam, LPARAM lParam) {
	if (wParam == SPI_SETDESKWALLPAPER) {
		return true;
	}
	if (lParam == 0) {
		return false;
	}
	const auto name = reinterpret_cast<LPCWSTR>(lParam);
	return (_wcsicmp(name, L"Wallpaper") == 0);
}

class WinDesktopWallpaperProvider final
	: public DesktopWallpaperProvider
	, public QAbstractNativeEventFilter {
public:
	WinDesktopWallpaperProvider();
	~WinDesktopWallpaperProvider() override;

	[[nodiscard]] std::optional<QString> currentWallpaperPath(
		bool darkMode) const override;
	[[nodiscard]] rpl::producer<> changes() const override;

	bool nativeEventFilter(
		const QByteArray &eventType,
		void *message,
		NativeEventResult *result) override;

private:
	bool _filterInstalled = false;
	rpl::event_stream<> _changes;

};

WinDesktopWallpaperProvider::WinDesktopWallpaperProvider() {
	if (const auto app = QCoreApplication::instance()) {
		app->installNativeEventFilter(this);
		_filterInstalled = true;
	}
}

WinDesktopWallpaperProvider::~WinDesktopWallpaperProvider() {
	if (_filterInstalled) {
		if (const auto app = QCoreApplication::instance()) {
			app->removeNativeEventFilter(this);
		}
	}
}

std::optional<QString> WinDesktopWallpaperProvider::currentWallpaperPath(
		bool) const {
	if (auto path = ReadDesktopWallpaperCom()) {
		return path;
	}
	return ReadDesktopWallpaperSpi();
}

rpl::producer<> WinDesktopWallpaperProvider::changes() const {
	return _changes.events();
}

bool WinDesktopWallpaperProvider::nativeEventFilter(
		const QByteArray &eventType,
		void *message,
		NativeEventResult *result) {
	if (eventType != "windows_generic_MSG" || !message) {
		return false;
	}
	const auto msg = static_cast<const MSG*>(message);
	if (msg->message == WM_SETTINGCHANGE
		&& IsWallpaperSettingChange(msg->wParam, msg->lParam)) {
		_changes.fire({});
	}
	return false;
}

} // namespace

auto CreateNativeDesktopWallpaperProvider()
-> std::unique_ptr<DesktopWallpaperProvider> {
	return std::make_unique<WinDesktopWallpaperProvider>();
}

} // namespace WiredGram::MaterialYou

#endif // Q_OS_WIN
