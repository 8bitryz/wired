/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#if defined _DEBUG || defined TDESKTOP_RELEASE_TEST_HARNESS

#include "core/application.h"
#include "core/core_settings.h"
#include "test/test_log.h"
#include "test/test_runner.h"
#include "ui/style/style_core.h"
#include "window/themes/window_theme.h"
#include "window/themes/window_themes_embedded.h"

#include "styles/palette.h"

#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

namespace Test {
namespace {

namespace Theme = Window::Theme;
using Type = Theme::EmbeddedType;

void CheckMaterialYou() {
	auto &settings = Core::App().settings();
	const auto night = Theme::IsNightMode();
	const auto initial = night ? Type::Night : Type::DayBlue;
	const auto other = night ? Type::DayBlue : Type::Night;
	Check(Theme::CurrentEmbeddedType() == initial,
		u"Fresh profile uses Day or Tinted"_q,
		Theme::Background()->themeObject().pathAbsolute);
	Check(settings.systemDarkModeEnabled()
			&& !settings.systemAccentColorEnabled(),
		u"System mode follows the desktop, accent starts manual"_q);
	const auto themes = Theme::EmbeddedThemes();
	Check(themes.size() == 4
			&& themes[0].type == Type::DayBlue
			&& themes[1].type == Type::Night
			&& themes[2].type == Type::Default
			&& themes[3].type == Type::NightGreen,
		u"Day, Tinted, Classic and Night appear in order"_q);
	for (const auto type : { Type::DayBlue, Type::Night }) {
		Check(Theme::DefaultAccentColors(type).size() == 8,
			u"Material theme has eight alternate accents"_q);
	}
	settings.setSystemDarkModeEnabled(false);
	const auto checkBackground = [] {
		const auto expected = Theme::IsNightMode() ? 0x1B1C17 : 0xFFFCF5;
		Check(st::windowBg->c == QColor::fromRgb(expected),
			u"Material window background matches the theme file"_q,
			st::windowBg->c.name());
	};
	checkBackground();
	const auto original = style::main_palette::save();
	Theme::ToggleNightMode();
	Theme::KeepApplied();
	checkBackground();
	Check(Theme::CurrentEmbeddedType() == other
			&& original != style::main_palette::save(),
		u"Switching mode changes the embedded palette"_q);
	Theme::ToggleNightMode();
	Theme::KeepApplied();
	Check(Theme::CurrentEmbeddedType() == initial
			&& original == style::main_palette::save(),
		u"Returning to the original mode restores the palette"_q);

	if (night) {
		Theme::ToggleNightMode(QString());
	} else {
		Theme::ApplyDefaultWithPath(QString());
	}
	Theme::KeepApplied();
	Theme::ToggleNightMode();
	Theme::KeepApplied();
	Theme::ToggleNightMode();
	Theme::KeepApplied();
	Check(Theme::CurrentEmbeddedType() == Type::Default,
		u"Explicit Classic survives a night mode round trip"_q);
	Theme::ResetToSomeDefault();
	Theme::KeepApplied();
	if (night) {
		Theme::ToggleNightMode();
		Theme::KeepApplied();
	}

	auto dir = QTemporaryDir();
	const auto path = dir.filePath(u"local.tdesktop-theme"_q);
	if (!dir.isValid() || !QFile::copy(Theme::NightThemePath(), path)) {
		Fail(u"Could not stage local theme"_q);
		return;
	}
	if (!Theme::Apply(path)) {
		Fail(u"Local preview refused"_q);
		return;
	}
	Theme::Revert();
	Check(Theme::CurrentEmbeddedType() == initial
			&& original == style::main_palette::save(),
		u"Cancelling an import restores the embedded theme"_q);
	for (const auto cloud : { false, true }) {
		auto theme = Data::CloudTheme();
		if (cloud) {
			theme.id = 1;
		}
		if (!Theme::Apply(cloud ? Theme::NightThemePath() : path, theme)) {
			Fail(u"Theme application refused"_q);
			return;
		}
		Theme::KeepApplied();
		Check(!Theme::CurrentEmbeddedType(),
			cloud ? u"Cloud theme retained"_q : u"Local import retained"_q);
	}
}

const auto Registered = [] {
	RegisterScenarioProvider([](not_null<Runner*> runner) {
		if (!qEnvironmentVariableIsSet("WIREDGRAM_TEST_MATERIAL_YOU")) {
			return false;
		}
		runner->add({
			.name = u"Material You lifecycle"_q,
			.then = CheckMaterialYou,
		});
		return true;
	});
	return true;
}();

} // namespace
} // namespace Test

#endif
