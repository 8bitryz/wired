/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/style/style_core.h"

namespace style {

class palette;

class palette_data {
public:
	static constexpr auto kCount = 4;

	[[nodiscard]] inline constexpr const color &transparent() const {
		return _colors[0];
	}
	[[nodiscard]] inline constexpr const color &white() const {
		return _colors[1];
	}
	[[nodiscard]] inline constexpr const color &windowFg() const {
		return _colors[2];
	}
	[[nodiscard]] inline constexpr const color &windowActiveTextFg() const {
		return _colors[3];
	}

protected:
	void finalize(palette &that);

	internal::ColorData *data(int index) {
		return reinterpret_cast<internal::ColorData*>(_data) + index;
	}

	const internal::ColorData *data(int index) const {
		return reinterpret_cast<const internal::ColorData*>(_data) + index;
	}

	enum class Status {
		Initial,
		Created,
		Loaded,
	};

	alignas(alignof(internal::ColorData))
		char _data[sizeof(internal::ColorData) * kCount] = {};

	color _colors[kCount] = {
		data(0),
		data(1),
		data(2),
		data(3),
	};
	Status _status[kCount] = { Status::Initial };
	bool _ready = false;

};

namespace main_palette {

[[nodiscard]] not_null<const palette*> get();

} // namespace main_palette

namespace internal {

[[nodiscard]] int GetPaletteIndex(QLatin1String name);

} // namespace internal

} // namespace style
