/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_privacy.h"

#include "lang/lang_keys.h"
#include "settings/sections/settings_wiredgram.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/wrap/vertical_layout.h"

#include "styles/style_menu_icons.h"

namespace Settings {
namespace {

using namespace Builder;

void BuildGhostModeSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/ghost_mode"_q,
		.title = tr::lng_settings_wiredgram_ghost_mode(),
		.keywords = {
			u"wiredgram"_q,
			u"ghost mode"_q,
			u"read receipts"_q,
			u"typing"_q,
			u"online"_q,
			u"stories"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_ghost_mode_about());
}

void BuildMessageArchiveSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/message_archive"_q,
		.title = tr::lng_settings_wiredgram_message_archive(),
		.keywords = {
			u"wiredgram"_q,
			u"message archive"_q,
			u"deleted"_q,
			u"edited"_q,
			u"history"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_message_archive_about());
}

void BuildWiredGramPrivacySectionContent(SectionBuilder &builder) {
	BuildGhostModeSection(builder);
	BuildMessageArchiveSection(builder);
}

class WiredGramPrivacy final : public Section<WiredGramPrivacy> {
public:
	WiredGramPrivacy(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = WiredGramPrivacy::Id(),
	.parentId = WiredGramId(),
	.title = &tr::lng_settings_wiredgram_privacy,
	.icon = &st::menuIconStealth,
}, BuildWiredGramPrivacySectionContent);

const SectionBuildMethod kWiredGramPrivacySection = kMeta.build;

WiredGramPrivacy::WiredGramPrivacy(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> WiredGramPrivacy::title() {
	return tr::lng_settings_wiredgram_privacy();
}

void WiredGramPrivacy::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kWiredGramPrivacySection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

Type WiredGramPrivacyId() {
	return WiredGramPrivacy::Id();
}

} // namespace Settings
