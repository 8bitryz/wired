/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "wiredgram/wiredgram_icon_pack_manager.h"

#include <rpl/lifetime.h>

namespace WiredGram {
class Settings;
} // namespace WiredGram

namespace WiredGram::IconPacks {

class IconPackRuntime final {
public:
	IconPackRuntime(Settings &settings, QString storageDir);
	IconPackRuntime(const IconPackRuntime &) = delete;
	IconPackRuntime &operator=(const IconPackRuntime &) = delete;
	~IconPackRuntime();

	void start();
	void stop();

	[[nodiscard]] bool started() const;
	[[nodiscard]] IconPackManager &manager();
	[[nodiscard]] const IconPackManager &manager() const;

private:
	IconPackManager _manager;
	rpl::lifetime _lifetime;
	bool _started = false;

};

} // namespace WiredGram::IconPacks
