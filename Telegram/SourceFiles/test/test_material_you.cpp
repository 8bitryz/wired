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
#include "ui/chat/chat_theme.h"
#include "ui/style/style_core.h"
#include "window/themes/window_theme.h"
#include "wiredgram/wiredgram_material_you_controller.h"

#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

namespace Test {
namespace {

namespace Theme = Window::Theme;
using namespace WiredGram::MaterialYou;

void CheckMaterialYou() {
	auto &controller = Core::App().materialYou();
	auto &settings = Core::App().settings();
	const auto accents = settings.themesAccentColors().serialize();
	const auto systemAccent = settings.systemAccentColorEnabled();
	const auto night = Theme::IsNightMode();
	const auto background = Theme::Background();
	settings.setSystemDarkModeEnabled(false);
	controller.setEnabled(false);
	background->set(Data::DefaultWallPaper());
	controller.setSource(SeedSource::CustomColor);
	controller.setCustomSeedArgb(0xFF4285F4U);
	auto changes = 0;
	auto lifetime = rpl::lifetime();
	style::PaletteChanged() | rpl::on_next([&] {
		++changes;
	}, lifetime);

	const auto chatColor = QColor::fromRgb(0x687A33);
	const auto chat = Ui::ChatTheme(Ui::ChatThemeDescriptor{
		.preparePalette = [](style::palette &palette) { palette.finalize(); },
		.backgroundData = { .colors = { chatColor } },
	});
	const auto separate = chat.palette()->save();
	const auto shared = Theme::DefaultChatThemeOn(lifetime);
	const auto original = style::main_palette::save();
	controller.setEnabled(true);
	const auto request = controller.appliedRequest();
	const auto expected = request
		? QColor::fromRgba(GeneratePalette(*request).defaultChatBackground)
		: QColor();
	Check(request && changes > 0 && original != style::main_palette::save(),
		u"Enable changes the live palette"_q,
		u"notifications=%1"_q.arg(changes));
	Check(expected.isValid() && background->colorForFill() == expected
			&& shared->background().colorForFill == expected,
		u"Default paper receives the generated surface color"_q,
		u"actual=%1 expected=%2"_q
			.arg(background->colorForFill().value_or(QColor()).name())
			.arg(expected.name()));

	const auto color = QColor::fromRgb(0x123456);
	const auto paper = Data::CustomWallPaper().withBackgroundColors({ color });
	background->set(paper);
	const auto before = style::main_palette::save();
	controller.setCustomSeedArgb(0xFFCC4213U);
	Check(before != style::main_palette::save()
			&& background->paper().key() == paper.key()
			&& background->colorForFill() == color,
		u"Seed refresh preserves custom wallpaper"_q,
		background->paper().key());

	Theme::ToggleNightMode();
	const auto switched = controller.appliedRequest();
	Check(switched && switched->dark != night
			&& Theme::IsNightMode() != night
			&& background->paper().key() == paper.key()
			&& background->colorForFill() == color,
		u"Night Mode regenerates without replacing custom wallpaper"_q,
		u"night=%1 paper=%2"_q
			.arg(Theme::IsNightMode())
			.arg(background->paper().key()));
	const auto main = style::main_palette::save();
	{
		const auto scope = style::main_palette::Override(chat.palette());
		Check(style::main_palette::save() == separate
				&& chat.background().colorForFill == chatColor,
			u"Window override and custom chat keep their palette"_q,
			u"override=%1"_q.arg(style::main_palette::CurrentOverrideIdentity()));
	}
	Check(style::main_palette::save() == main && main != separate,
		u"Leaving the override restores Material You"_q,
		u"override=%1"_q.arg(style::main_palette::CurrentOverrideIdentity()));
	controller.setEnabled(false);
	Check(!controller.appliedRequest() && Theme::IsNightMode() != night
			&& background->paper().key() == paper.key(),
		u"Disable retains current polarity and wallpaper"_q,
		u"night=%1 paper=%2"_q
			.arg(Theme::IsNightMode())
			.arg(background->paper().key()));

	auto dir = QTemporaryDir();
	const auto path = dir.filePath(u"local.tdesktop-theme"_q);
	if (!dir.isValid() || !QFile::copy(Theme::NightThemePath(), path)) {
		Fail(u"Could not stage local theme"_q);
		return;
	}
	controller.setEnabled(true);
	if (!Theme::Apply(path)) {
		Fail(u"Local preview refused"_q);
		return;
	}
	const auto preview = style::main_palette::save();
	controller.setCustomSeedArgb(0xFF17995CU);
	const auto unchanged = (preview == style::main_palette::save());
	Theme::Revert();
	Check(unchanged && controller.enabled()
			&& preview != style::main_palette::save(),
		u"Preview survives a seed change and cancel restores dynamic colors"_q,
		u"unchanged=%1 enabled=%2"_q.arg(unchanged).arg(controller.enabled()));

	for (const auto cloud : { false, true }) {
		controller.setEnabled(true);
		auto theme = Data::CloudTheme();
		if (cloud) {
			theme.id = 1;
		}
		if (!Theme::Apply(cloud ? Theme::NightThemePath() : path, theme)) {
			Fail(u"Theme application refused"_q);
			return;
		}
		const auto selected = style::main_palette::save();
		Theme::KeepApplied();
		controller.setCustomSeedArgb(cloud ? 0xFF7122BDU : 0xFF0088AAU);
		Check(!controller.enabled() && selected == style::main_palette::save(),
			cloud
				? u"Cloud theme takes precedence"_q
				: u"Local import takes precedence"_q,
			u"enabled=%1"_q.arg(controller.enabled()));
	}
	Check(accents == settings.themesAccentColors().serialize()
			&& systemAccent == settings.systemAccentColorEnabled(),
		u"Upstream Color Theme preferences survive"_q,
		u"systemAccent=%1"_q.arg(settings.systemAccentColorEnabled()));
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
