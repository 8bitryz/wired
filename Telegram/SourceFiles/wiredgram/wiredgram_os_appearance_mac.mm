/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_os_appearance.h"

#ifdef Q_OS_MAC

#include "base/integration.h"
#include "base/weak_ptr.h"

#include <rpl/variable.h>

#import <AppKit/AppKit.h>

@interface WiredGramOsAppearanceObserver : NSObject

- (instancetype)initWithCallback:(Fn<void()>)callback;
- (void)appearanceChanged:(NSNotification *)notification;

@end

@implementation WiredGramOsAppearanceObserver {
	Fn<void()> _callback;
}

- (instancetype)initWithCallback:(Fn<void()>)callback {
	if (self = [super init]) {
		_callback = std::move(callback);
	}
	return self;
}

- (void)appearanceChanged:(NSNotification *)notification {
	if (_callback) {
		_callback();
	}
}

@end

namespace WiredGram::MaterialYou {
namespace {

[[nodiscard]] std::optional<Argb> ReadMacAccentColor() {
	@autoreleasepool {
		if (@available(macOS 10.14, *)) {
			NSColor *accent = [NSColor controlAccentColor];
			if (!accent) {
				return std::nullopt;
			}
			NSColor *srgb = [accent colorUsingColorSpace:
				[NSColorSpace sRGBColorSpace]];
			if (!srgb) {
				return std::nullopt;
			}
			CGFloat r = 0.0;
			CGFloat g = 0.0;
			CGFloat b = 0.0;
			CGFloat a = 0.0;
			[srgb getRed:&r green:&g blue:&b alpha:&a];
			if (a <= 0.0) {
				return std::nullopt;
			}
			return ArgbFromUnitRgb(double(r), double(g), double(b));
		}
		return std::nullopt;
	}
}

[[nodiscard]] bool ReadMacHighContrast() {
	@autoreleasepool {
		return [[NSWorkspace sharedWorkspace]
			accessibilityDisplayShouldIncreaseContrast] == YES;
	}
}

[[nodiscard]] OsAppearanceSnapshot ReadMacSnapshot() {
	return {
		.accentArgb = ReadMacAccentColor(),
		.highContrast = ReadMacHighContrast(),
	};
}

class MacOsAppearanceProvider final
	: public OsAppearanceProvider
	, public base::has_weak_ptr {
public:
	MacOsAppearanceProvider();
	~MacOsAppearanceProvider() override;

	[[nodiscard]] OsAppearanceSnapshot current() const override;
	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override;

private:
	void refresh();

	rpl::variable<OsAppearanceSnapshot> _state;
	WiredGramOsAppearanceObserver *_observer = nil;

};

MacOsAppearanceProvider::MacOsAppearanceProvider()
: _state(ReadMacSnapshot()) {
	const auto weak = base::make_weak(this);
	auto callback = Fn<void()>([weak] {
		dispatch_async(dispatch_get_main_queue(), ^{
			auto run = [weak] {
				if (weak) {
					weak->refresh();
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

	_observer = [[WiredGramOsAppearanceObserver alloc]
		initWithCallback:std::move(callback)];
	[[NSDistributedNotificationCenter defaultCenter]
		addObserver:_observer
		selector:@selector(appearanceChanged:)
		name:@"AppleColorPreferencesChangedNotification"
		object:nil];
	[[[NSWorkspace sharedWorkspace] notificationCenter]
		addObserver:_observer
		selector:@selector(appearanceChanged:)
		name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
		object:nil];
}

MacOsAppearanceProvider::~MacOsAppearanceProvider() {
	if (_observer) {
		[[NSDistributedNotificationCenter defaultCenter]
			removeObserver:_observer];
		[[[NSWorkspace sharedWorkspace] notificationCenter]
			removeObserver:_observer];
		[_observer release];
		_observer = nil;
	}
}

OsAppearanceSnapshot MacOsAppearanceProvider::current() const {
	return _state.current();
}

rpl::producer<OsAppearanceSnapshot> MacOsAppearanceProvider::changes() const {
	return _state.changes();
}

void MacOsAppearanceProvider::refresh() {
	const auto next = ReadMacSnapshot();
	if (_state.current() == next) {
		return;
	}
	_state = next;
}

} // namespace

auto CreateNativeOsAppearanceProvider()
-> std::unique_ptr<OsAppearanceProvider> {
	return std::make_unique<MacOsAppearanceProvider>();
}

} // namespace WiredGram::MaterialYou

#endif // Q_OS_MAC
