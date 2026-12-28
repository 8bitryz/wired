/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_wallpaper_seed.h"

#ifdef Q_OS_MAC

#include "base/integration.h"
#include "base/weak_ptr.h"

#include <rpl/event_stream.h>

#import <AppKit/AppKit.h>

@interface WiredGramWallpaperObserver : NSObject

- (instancetype)initWithCallback:(Fn<void()>)callback;
- (void)wallpaperContextChanged:(NSNotification *)notification;

@end

@implementation WiredGramWallpaperObserver {
	Fn<void()> _callback;
}

- (instancetype)initWithCallback:(Fn<void()>)callback {
	if (self = [super init]) {
		_callback = std::move(callback);
	}
	return self;
}

- (void)wallpaperContextChanged:(NSNotification *)notification {
	if (_callback) {
		_callback();
	}
}

@end

namespace WiredGram::MaterialYou {
namespace {

[[nodiscard]] std::optional<QString> ReadMacActiveScreenWallpaperPath() {
	@autoreleasepool {
		NSScreen *screen = [[NSApplication sharedApplication] keyWindow].screen;
		if (!screen) {
			screen = [NSScreen mainScreen];
		}
		if (!screen) {
			NSArray<NSScreen *> *screens = [NSScreen screens];
			if (screens.count > 0) {
				screen = screens[0];
			}
		}
		if (!screen) {
			return std::nullopt;
		}
		NSURL *url = [[NSWorkspace sharedWorkspace]
			desktopImageURLForScreen:screen];
		if (!url || ![url isFileURL]) {
			return std::nullopt;
		}
		NSString *path = url.path;
		if (!path || path.length == 0) {
			return std::nullopt;
		}
		return QString::fromUtf8([path UTF8String]);
	}
}

[[nodiscard]] std::optional<WallpaperFileIdentity> ReadMacWallpaperIdentity() {
	const auto path = ReadMacActiveScreenWallpaperPath();
	if (!path) {
		return std::nullopt;
	}
	return ProbeWallpaperFile(*path);
}

class MacDesktopWallpaperProvider final
	: public DesktopWallpaperProvider
	, public base::has_weak_ptr {
public:
	MacDesktopWallpaperProvider();
	~MacDesktopWallpaperProvider() override;

	[[nodiscard]] std::optional<QString> currentWallpaperPath(
		bool darkMode) const override;
	[[nodiscard]] rpl::producer<> changes() const override;
	void checkForChanges(bool darkMode) override;

private:
	std::optional<WallpaperFileIdentity> _lastIdentity;
	WiredGramWallpaperObserver *_observer = nil;
	rpl::event_stream<> _changes;

};

MacDesktopWallpaperProvider::MacDesktopWallpaperProvider()
: _lastIdentity(ReadMacWallpaperIdentity()) {
	const auto weak = base::make_weak(this);
	auto callback = Fn<void()>([weak] {
		dispatch_async(dispatch_get_main_queue(), ^{
			auto run = [weak] {
				if (weak) {
					weak->checkForChanges(false);
				}
			};
			if (base::Integration::Exists()) {
				base::Integration::Instance().enterFromEventLoop(
					std::move(run));
			} else {
				run();
			}
		});
	});

	_observer = [[WiredGramWallpaperObserver alloc]
		initWithCallback:std::move(callback)];
	[[NSNotificationCenter defaultCenter]
		addObserver:_observer
		selector:@selector(wallpaperContextChanged:)
		name:NSApplicationDidBecomeActiveNotification
		object:nil];
	[[[NSWorkspace sharedWorkspace] notificationCenter]
		addObserver:_observer
		selector:@selector(wallpaperContextChanged:)
		name:NSWorkspaceActiveSpaceDidChangeNotification
		object:nil];
}

MacDesktopWallpaperProvider::~MacDesktopWallpaperProvider() {
	if (_observer) {
		[[NSNotificationCenter defaultCenter] removeObserver:_observer];
		[[[NSWorkspace sharedWorkspace] notificationCenter]
			removeObserver:_observer];
		[_observer release];
		_observer = nil;
	}
}

std::optional<QString> MacDesktopWallpaperProvider::currentWallpaperPath(
		bool) const {
	return ReadMacActiveScreenWallpaperPath();
}

rpl::producer<> MacDesktopWallpaperProvider::changes() const {
	return _changes.events();
}

void MacDesktopWallpaperProvider::checkForChanges(bool) {
	const auto next = ReadMacWallpaperIdentity();
	if (next == _lastIdentity) {
		return;
	}
	_lastIdentity = next;
	_changes.fire({});
}

} // namespace

auto CreateNativeDesktopWallpaperProvider()
-> std::unique_ptr<DesktopWallpaperProvider> {
	return std::make_unique<MacDesktopWallpaperProvider>();
}

} // namespace WiredGram::MaterialYou

#endif // Q_OS_MAC
