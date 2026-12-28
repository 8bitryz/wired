/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram.h"

#include "lang/lang_keys.h"
#include "settings/sections/settings_main.h"
#include "settings/sections/settings_wiredgram_appearance.h"
#include "settings/sections/settings_wiredgram_general.h"
#include "settings/sections/settings_wiredgram_privacy.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/wrap/vertical_layout.h"

#include "styles/style_menu_icons.h"

namespace Settings {
namespace {

using namespace Builder;

void BuildWiredGramSectionContent(SectionBuilder &builder) {
	builder.addSkip();

	builder.addSectionButton({
		.title = tr::lng_settings_wiredgram_appearance(),
		.targetSection = WiredGramAppearanceId(),
		.icon = { &st::menuIconPalette },
		.keywords = {
			u"wiredgram"_q,
			u"appearance"_q,
			u"material you"_q,
			u"theme"_q,
			u"icon pack"_q,
			u"icons"_q,
		},
	});

	builder.addSectionButton({
		.title = tr::lng_settings_wiredgram_privacy(),
		.targetSection = WiredGramPrivacyId(),
		.icon = { &st::menuIconStealth },
		.keywords = {
			u"wiredgram"_q,
			u"privacy"_q,
			u"ghost mode"_q,
			u"message archive"_q,
			u"deleted"_q,
			u"edited"_q,
		},
	});

	builder.addSectionButton({
		.title = tr::lng_settings_wiredgram_general(),
		.targetSection = WiredGramGeneralId(),
		.icon = { &st::menuIconManage },
		.keywords = {
			u"wiredgram"_q,
			u"general"_q,
			u"local premium"_q,
			u"registration date"_q,
			u"hidden participant"_q,
		},
	});

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_about());
}

class WiredGram final : public Section<WiredGram> {
public:
	WiredGram(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = WiredGram::Id(),
	.parentId = MainId(),
	.title = &tr::lng_settings_wiredgram,
	.icon = &st::menuIconCustomize,
}, BuildWiredGramSectionContent);

const SectionBuildMethod kWiredGramSection = kMeta.build;

WiredGram::WiredGram(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> WiredGram::title() {
	return tr::lng_settings_wiredgram();
}

void WiredGram::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kWiredGramSection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

Type WiredGramId() {
	return WiredGram::Id();
}

} // namespace Settings
