/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#include "base/algorithm.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QMetaObject>
#include <QtCore/QThreadPool>
#include <QtCore/QTimer>

#include <rpl/never.h>

#include <atomic>
#include <memory>
#include <thread>

namespace WiredGram::MaterialYou {
namespace {

class StubDesktopWallpaperProvider final : public DesktopWallpaperProvider {
public:
	[[nodiscard]] std::optional<QString> currentWallpaperPath(
		bool) const override {
		return std::nullopt;
	}

	[[nodiscard]] rpl::producer<> changes() const override {
		return rpl::never<>();
	}

};

class StandaloneWallpaperScheduler final : public WallpaperAsyncScheduler {
public:
	StandaloneWallpaperScheduler();
	~StandaloneWallpaperScheduler() override;

	void scheduleDebounced(int delayMs, Fn<void()> task) override;
	void cancelDebounced() override;
	void runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) override;

private:
	std::shared_ptr<std::atomic<bool>> _alive;
	std::unique_ptr<QTimer> _debounceTimer;
	Fn<void()> _pendingDebounced;

};

StandaloneWallpaperScheduler::StandaloneWallpaperScheduler()
: _alive(std::make_shared<std::atomic<bool>>(true)) {
}

StandaloneWallpaperScheduler::~StandaloneWallpaperScheduler() {
	_alive->store(false, std::memory_order_release);
	cancelDebounced();
}

void StandaloneWallpaperScheduler::scheduleDebounced(
		int delayMs,
		Fn<void()> task) {
	if (!QCoreApplication::instance()) {
		if (task) {
			task();
		}
		return;
	}
	_pendingDebounced = std::move(task);
	if (!_debounceTimer) {
		_debounceTimer = std::make_unique<QTimer>();
		_debounceTimer->setSingleShot(true);
		QObject::connect(
			_debounceTimer.get(),
			&QTimer::timeout,
			[this] {
				if (const auto run = base::take(_pendingDebounced)) {
					run();
				}
			});
	}
	_debounceTimer->start(delayMs);
}

void StandaloneWallpaperScheduler::cancelDebounced() {
	_pendingDebounced = nullptr;
	if (_debounceTimer) {
		_debounceTimer->stop();
	}
}

void StandaloneWallpaperScheduler::runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) {
	if (const auto app = QCoreApplication::instance()) {
		const auto alive = _alive;
		QThreadPool::globalInstance()->start([
			app,
			alive,
			work = std::move(work),
			onMainDone = std::move(onMainDone)
		] {
			if (!alive->load(std::memory_order_acquire)) {
				return;
			}
			const auto result = work ? work() : std::nullopt;
			if (!alive->load(std::memory_order_acquire)) {
				return;
			}
			QMetaObject::invokeMethod(
				app,
				[alive, result, onMainDone] {
					if (alive->load(std::memory_order_acquire) && onMainDone) {
						onMainDone(result);
					}
				},
				Qt::QueuedConnection);
		});
		return;
	}
	auto result = std::optional<Argb>();
	auto worker = std::thread([&] {
		result = work ? work() : std::nullopt;
	});
	worker.join();
	if (onMainDone) {
		onMainDone(result);
	}
}

} // namespace

auto CreateNativeDesktopWallpaperProvider()
-> std::unique_ptr<DesktopWallpaperProvider> {
	return std::make_unique<StubDesktopWallpaperProvider>();
}

auto CreateDefaultWallpaperScheduler()
-> std::unique_ptr<WallpaperAsyncScheduler> {
	return std::make_unique<StandaloneWallpaperScheduler>();
}

} // namespace WiredGram::MaterialYou
