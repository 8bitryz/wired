/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_os_appearance.h"

#include <rpl/never.h>

namespace WiredGram::MaterialYou {
namespace {

class StubOsAppearanceProvider final : public OsAppearanceProvider {
public:
	[[nodiscard]] OsAppearanceSnapshot current() const override {
		return {};
	}

	[[nodiscard]] rpl::producer<OsAppearanceSnapshot> changes() const override {
		return rpl::never<OsAppearanceSnapshot>();
	}

};

} // namespace

auto CreateNativeOsAppearanceProvider()
-> std::unique_ptr<OsAppearanceProvider> {
	return std::make_unique<StubOsAppearanceProvider>();
}

} // namespace WiredGram::MaterialYou
