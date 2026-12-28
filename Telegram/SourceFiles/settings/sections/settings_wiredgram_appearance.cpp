/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_appearance.h"

#include "lang/lang_keys.h"
#include "settings/sections/settings_wiredgram.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/wrap/vertical_layout.h"

#include "styles/style_menu_icons.h"

namespace Settings {
namespace {

using namespace Builder;

void BuildMaterialYouSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/appearance/material_you"_q,
		.title = tr::lng_settings_wiredgram_material_you(),
		.keywords = {
			u"wiredgram"_q,
			u"material you"_q,
			u"theme"_q,
			u"palette"_q,
			u"accent"_q,
			u"colors"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_material_you_about());
}

void BuildIconPackSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/appearance/icon_pack"_q,
		.title = tr::lng_settings_wiredgram_icon_pack(),
		.keywords = {
			u"wiredgram"_q,
			u"icon pack"_q,
			u"icons"_q,
			u"lottie"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_icon_pack_about());
}

void BuildWiredGramAppearanceSectionContent(SectionBuilder &builder) {
	BuildMaterialYouSection(builder);
	BuildIconPackSection(builder);
}

class WiredGramAppearance final : public Section<WiredGramAppearance> {
public:
	WiredGramAppearance(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = WiredGramAppearance::Id(),
	.parentId = WiredGramId(),
	.title = &tr::lng_settings_wiredgram_appearance,
	.icon = &st::menuIconPalette,
}, BuildWiredGramAppearanceSectionContent);

const SectionBuildMethod kWiredGramAppearanceSection = kMeta.build;

WiredGramAppearance::WiredGramAppearance(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> WiredGramAppearance::title() {
	return tr::lng_settings_wiredgram_appearance();
}

void WiredGramAppearance::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kWiredGramAppearanceSection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

Type WiredGramAppearanceId() {
	return WiredGramAppearance::Id();
}

} // namespace Settings
