/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#include "base/algorithm.h"
#include "base/weak_ptr.h"

#include <crl/crl_async.h>
#include <crl/crl_on_main.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QTimer>

#include <memory>

namespace WiredGram::MaterialYou {
namespace {

class CrlWallpaperScheduler final
	: public WallpaperAsyncScheduler
	, public base::has_weak_ptr {
public:
	CrlWallpaperScheduler() = default;
	~CrlWallpaperScheduler() override;

	void scheduleDebounced(int delayMs, Fn<void()> task) override;
	void cancelDebounced() override;
	void runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) override;

private:
	std::unique_ptr<QTimer> _debounceTimer;
	Fn<void()> _pendingDebounced;

};

CrlWallpaperScheduler::~CrlWallpaperScheduler() {
	cancelDebounced();
}

void CrlWallpaperScheduler::scheduleDebounced(int delayMs, Fn<void()> task) {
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

void CrlWallpaperScheduler::cancelDebounced() {
	_pendingDebounced = nullptr;
	if (_debounceTimer) {
		_debounceTimer->stop();
	}
}

void CrlWallpaperScheduler::runOffMainThread(
		Fn<std::optional<Argb>()> work,
		Fn<void(std::optional<Argb>)> onMainDone) {
	const auto weak = base::make_weak(this);
	crl::async([weak, work = std::move(work), onMainDone = std::move(onMainDone)] {
		const auto result = work ? work() : std::nullopt;
		crl::on_main(weak, [result, onMainDone] {
			if (onMainDone) {
				onMainDone(result);
			}
		});
	});
}

} // namespace

auto CreateDefaultWallpaperScheduler()
-> std::unique_ptr<WallpaperAsyncScheduler> {
	return std::make_unique<CrlWallpaperScheduler>();
}

} // namespace WiredGram::MaterialYou
