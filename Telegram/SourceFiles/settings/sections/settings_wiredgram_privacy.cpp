/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_privacy.h"

#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/sections/settings_wiredgram.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/checkbox.h"
#include "ui/wrap/vertical_layout.h"
#include "wiredgram/wiredgram_ghost_mode.h"

#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

#include <rpl/filter.h>

#include <array>

namespace Settings {
namespace {

using namespace Builder;

struct GhostToggleDescriptor {
	WiredGram::GhostToggle toggle = WiredGram::GhostToggle::SuppressReadMessages;
	QString id;
	not_null<const tr::phrase<>*> title;
	QString lockId;
	not_null<const tr::phrase<>*> lockTitle;
	QStringList keywords;
};

[[nodiscard]] std::array<GhostToggleDescriptor, 5> GhostToggleDescriptors() {
	using Toggle = WiredGram::GhostToggle;
	return {{
		{
			.toggle = Toggle::SuppressReadMessages,
			.id = u"wiredgram/privacy/ghost_mode/read_messages"_q,
			.title = &tr::lng_settings_wiredgram_ghost_read_messages,
			.lockId = u"wiredgram/privacy/ghost_mode/lock_read_messages"_q,
			.lockTitle = &tr::lng_settings_wiredgram_ghost_lock_read_messages,
			.keywords = { u"ghost"_q, u"read"_q, u"receipts"_q, u"messages"_q },
		},
		{
			.toggle = Toggle::SuppressReadStories,
			.id = u"wiredgram/privacy/ghost_mode/read_stories"_q,
			.title = &tr::lng_settings_wiredgram_ghost_read_stories,
			.lockId = u"wiredgram/privacy/ghost_mode/lock_read_stories"_q,
			.lockTitle = &tr::lng_settings_wiredgram_ghost_lock_read_stories,
			.keywords = { u"ghost"_q, u"stories"_q, u"views"_q },
		},
		{
			.toggle = Toggle::SuppressOnlineStatus,
			.id = u"wiredgram/privacy/ghost_mode/online"_q,
			.title = &tr::lng_settings_wiredgram_ghost_online,
			.lockId = u"wiredgram/privacy/ghost_mode/lock_online"_q,
			.lockTitle = &tr::lng_settings_wiredgram_ghost_lock_online,
			.keywords = { u"ghost"_q, u"online"_q, u"status"_q, u"presence"_q },
		},
		{
			.toggle = Toggle::SuppressTyping,
			.id = u"wiredgram/privacy/ghost_mode/typing"_q,
			.title = &tr::lng_settings_wiredgram_ghost_typing,
			.lockId = u"wiredgram/privacy/ghost_mode/lock_typing"_q,
			.lockTitle = &tr::lng_settings_wiredgram_ghost_lock_typing,
			.keywords = { u"ghost"_q, u"typing"_q, u"upload"_q, u"activity"_q },
		},
		{
			.toggle = Toggle::ForceOffline,
			.id = u"wiredgram/privacy/ghost_mode/force_offline"_q,
			.title = &tr::lng_settings_wiredgram_ghost_force_offline,
			.lockId = u"wiredgram/privacy/ghost_mode/lock_force_offline"_q,
			.lockTitle = &tr::lng_settings_wiredgram_ghost_lock_force_offline,
			.keywords = { u"ghost"_q, u"offline"_q, u"force"_q },
		},
	}};
}

void BuildGhostModeSection(SectionBuilder &builder) {
	const auto session = builder.session();
	const auto descriptors = GhostToggleDescriptors();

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

	const auto master = builder.addButton({
		.id = u"wiredgram/privacy/ghost_mode/master"_q,
		.title = tr::lng_settings_wiredgram_ghost_master(),
		.icon = { &st::menuIconStealth },
		.toggled = session->wiredgramGhost().activeValue(),
		.keywords = { u"ghost mode"_q, u"master"_q, u"privacy"_q },
	});
	if (master) {
		master->toggledChanges(
		) | rpl::filter([=](bool checked) {
			return checked != session->wiredgramGhost().isActive();
		}) | rpl::on_next([=](bool checked) {
			session->wiredgramGhost().setMasterEnabled(checked);
		}, master->lifetime());
	}

	for (const auto &entry : descriptors) {
		const auto toggle = entry.toggle;
		const auto button = builder.addButton({
			.id = entry.id,
			.title = (*entry.title)(),
			.st = &st::settingsButtonNoIcon,
			.toggled = session->wiredgramGhost().toggleValue(toggle),
			.keywords = entry.keywords,
		});
		if (button) {
			button->toggledChanges(
			) | rpl::filter([=](bool checked) {
				return checked != session->wiredgramGhost().toggle(toggle);
			}) | rpl::on_next([=](bool checked) {
				session->wiredgramGhost().setToggle(toggle, checked);
			}, button->lifetime());
		}
	}

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_ghost_mode_about());

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/ghost_mode/scope"_q,
		.title = tr::lng_settings_wiredgram_ghost_scope(),
		.keywords = { u"ghost"_q, u"scope"_q, u"global"_q, u"account"_q },
	});
	builder.addSkip(st::settingsSendTypeSkip);

	builder.add([session](const WidgetContext &ctx) {
		const auto container = ctx.container.get();
		auto wrap = object_ptr<Ui::VerticalLayout>(container);
		const auto inner = wrap.data();

		using Scope = WiredGram::GhostScope;
		const auto group = std::make_shared<Ui::RadioenumGroup<Scope>>(
			session->wiredgramGhost().scope());

		const auto addRadio = [&](Scope value, const QString &label) {
			inner->add(
				object_ptr<Ui::Radioenum<Scope>>(
					inner,
					group,
					value,
					label,
					st::settingsSendType),
				st::settingsSendTypePadding);
		};
		addRadio(
			Scope::Global,
			tr::lng_settings_wiredgram_ghost_scope_global(tr::now));
		addRadio(
			Scope::PerAccount,
			tr::lng_settings_wiredgram_ghost_scope_account(tr::now));

		group->setChangedCallback([=](Scope value) {
			session->wiredgramGhost().setScope(value);
		});
		session->wiredgramGhost().scopeValue(
		) | rpl::on_next([=](Scope value) {
			group->setValue(value);
		}, inner->lifetime());

		return SectionBuilder::WidgetToAdd{ .widget = std::move(wrap) };
	}, [] {
		return SearchEntry{
			.id = u"wiredgram/privacy/ghost_mode/scope_selector"_q,
			.title = tr::lng_settings_wiredgram_ghost_scope(tr::now),
			.keywords = { u"ghost"_q, u"scope"_q, u"global"_q, u"account"_q },
		};
	});

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_ghost_scope_about());

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/ghost_mode/locks"_q,
		.title = tr::lng_settings_wiredgram_ghost_locks(),
		.keywords = { u"ghost"_q, u"lock"_q, u"master"_q },
	});
	builder.addSkip(st::settingsCheckboxesSkip);

	for (const auto &entry : descriptors) {
		const auto toggle = entry.toggle;
		const auto checkbox = builder.addCheckbox({
			.id = entry.lockId,
			.title = (*entry.lockTitle)(),
			.checked = session->wiredgramGhost().isLocked(toggle),
			.keywords = entry.keywords,
		});
		if (checkbox) {
			checkbox->checkedChanges(
			) | rpl::filter([=](bool checked) {
				return checked != session->wiredgramGhost().isLocked(toggle);
			}) | rpl::on_next([=](bool checked) {
				session->wiredgramGhost().setLocked(toggle, checked);
			}, checkbox->lifetime());

			session->wiredgramGhost().lockedValue(
				toggle
			) | rpl::on_next([=](bool locked) {
				if (checkbox->checked() != locked) {
					checkbox->setChecked(locked);
				}
			}, checkbox->lifetime());
		}
	}

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_ghost_locks_about());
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
