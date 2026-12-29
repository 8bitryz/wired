/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_privacy.h"

#include "base/unixtime.h"
#include "boxes/abstract_box.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/sections/settings_wiredgram.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/text/format_values.h"
#include "ui/widgets/buttons.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_archive_manager.h"
#include "wiredgram/wiredgram_deleted_archive.h"
#include "wiredgram/wiredgram_deleted_archive_bridge.h"
#include "wiredgram/wiredgram_edit_history.h"
#include "wiredgram/wiredgram_expiring_media.h"
#include "wiredgram/wiredgram_ghost_mode.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <rpl/distinct_until_changed.h>
#include <rpl/filter.h>
#include <rpl/map.h>
#include <rpl/then.h>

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

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/ghost_mode/workflows"_q,
		.title = tr::lng_settings_wiredgram_ghost_workflows(),
		.keywords = {
			u"ghost"_q,
			u"read on action"_q,
			u"schedule"_q,
			u"story"_q,
			u"silent"_q,
		},
	});

	const auto addWorkflowToggle = [&](
			QString id,
			rpl::producer<QString> title,
			rpl::producer<bool> value,
			Fn<bool()> current,
			Fn<void(bool)> apply,
			QStringList keywords) {
		const auto button = builder.addButton({
			.id = std::move(id),
			.title = std::move(title),
			.st = &st::settingsButtonNoIcon,
			.toggled = std::move(value),
			.keywords = std::move(keywords),
		});
		if (button) {
			button->toggledChanges(
			) | rpl::filter([=](bool checked) {
				return checked != current();
			}) | rpl::on_next([=](bool checked) {
				apply(checked);
			}, button->lifetime());
		}
	};

	addWorkflowToggle(
		u"wiredgram/privacy/ghost_mode/read_on_action"_q,
		tr::lng_settings_wiredgram_ghost_read_on_action(),
		session->wiredgramGhost().workflowsValue(
		) | rpl::map([](const WiredGram::GhostWorkflowConfig &c) {
			return c.sendReadOnAction;
		}) | rpl::distinct_until_changed(),
		[=] { return session->wiredgramGhost().sendReadOnAction(); },
		[=](bool checked) {
			session->wiredgramGhost().setSendReadOnAction(checked);
		},
		{ u"ghost"_q, u"read"_q, u"action"_q, u"send"_q });

	addWorkflowToggle(
		u"wiredgram/privacy/ghost_mode/scheduling"_q,
		tr::lng_settings_wiredgram_ghost_scheduling(),
		session->wiredgramGhost().workflowsValue(
		) | rpl::map([](const WiredGram::GhostWorkflowConfig &c) {
			return c.ghostScheduling;
		}) | rpl::distinct_until_changed(),
		[=] { return session->wiredgramGhost().ghostScheduling(); },
		[=](bool checked) {
			session->wiredgramGhost().setGhostScheduling(checked);
		},
		{ u"ghost"_q, u"schedule"_q, u"delay"_q });

	addWorkflowToggle(
		u"wiredgram/privacy/ghost_mode/confirm_story"_q,
		tr::lng_settings_wiredgram_ghost_confirm_story(),
		session->wiredgramGhost().workflowsValue(
		) | rpl::map([](const WiredGram::GhostWorkflowConfig &c) {
			return c.confirmStoryView;
		}) | rpl::distinct_until_changed(),
		[=] { return session->wiredgramGhost().confirmStoryView(); },
		[=](bool checked) {
			session->wiredgramGhost().setConfirmStoryView(checked);
		},
		{ u"ghost"_q, u"story"_q, u"confirm"_q, u"prompt"_q });

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_ghost_workflows_about());

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/ghost_mode/silent_send"_q,
		.title = tr::lng_settings_wiredgram_ghost_silent_send(),
		.keywords = { u"ghost"_q, u"silent"_q, u"sound"_q, u"mute"_q },
	});
	builder.addSkip(st::settingsSendTypeSkip);

	builder.add([session](const WidgetContext &ctx) {
		const auto container = ctx.container.get();
		auto wrap = object_ptr<Ui::VerticalLayout>(container);
		const auto inner = wrap.data();

		using Mode = WiredGram::SendSilentMode;
		const auto group = std::make_shared<Ui::RadioenumGroup<Mode>>(
			session->wiredgramGhost().sendWithoutSound());

		const auto addRadio = [&](Mode value, const QString &label) {
			inner->add(
				object_ptr<Ui::Radioenum<Mode>>(
					inner,
					group,
					value,
					label,
					st::settingsSendType),
				st::settingsSendTypePadding);
		};
		addRadio(
			Mode::Never,
			tr::lng_settings_wiredgram_ghost_silent_never(tr::now));
		addRadio(
			Mode::InGhostMode,
			tr::lng_settings_wiredgram_ghost_silent_in_ghost(tr::now));
		addRadio(
			Mode::Always,
			tr::lng_settings_wiredgram_ghost_silent_always(tr::now));

		group->setChangedCallback([=](Mode value) {
			session->wiredgramGhost().setSendWithoutSound(value);
		});
		session->wiredgramGhost().workflowsValue(
		) | rpl::map([](const WiredGram::GhostWorkflowConfig &c) {
			return c.sendWithoutSound;
		}) | rpl::distinct_until_changed(
		) | rpl::on_next([=](Mode value) {
			group->setValue(value);
		}, inner->lifetime());

		return SectionBuilder::WidgetToAdd{ .widget = std::move(wrap) };
	}, [] {
		return SearchEntry{
			.id = u"wiredgram/privacy/ghost_mode/silent_send_selector"_q,
			.title = tr::lng_settings_wiredgram_ghost_silent_send(tr::now),
			.keywords = { u"ghost"_q, u"silent"_q, u"sound"_q },
		};
	});

	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_ghost_silent_about());

	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/ghost_mode/quick_controls"_q,
		.title = tr::lng_settings_wiredgram_ghost_quick_controls(),
		.keywords = {
			u"ghost"_q,
			u"indicator"_q,
			u"header"_q,
			u"drawer"_q,
			u"lread"_q,
			u"sread"_q,
		},
	});

	addWorkflowToggle(
		u"wiredgram/privacy/ghost_mode/header_indicator"_q,
		tr::lng_settings_wiredgram_ghost_header_indicator(),
		session->wiredgramGhost().workflowsValue(
		) | rpl::map([](const WiredGram::GhostWorkflowConfig &c) {
			return c.showHeaderIndicator;
		}) | rpl::distinct_until_changed(),
		[=] { return session->wiredgramGhost().showHeaderIndicator(); },
		[=](bool checked) {
			session->wiredgramGhost().setShowHeaderIndicator(checked);
		},
		{ u"ghost"_q, u"header"_q, u"indicator"_q });

	addWorkflowToggle(
		u"wiredgram/privacy/ghost_mode/drawer_read_buttons"_q,
		tr::lng_settings_wiredgram_ghost_drawer_read_buttons(),
		session->wiredgramGhost().drawerReadButtonsVisibleValue(),
		[=] { return session->wiredgramGhost().showDrawerReadButtons(); },
		[=](bool checked) {
			session->wiredgramGhost().setShowDrawerReadButtons(checked);
		},
		{ u"ghost"_q, u"drawer"_q, u"lread"_q, u"sread"_q });

	builder.addSkip();
	builder.addDividerText(
		tr::lng_settings_wiredgram_ghost_quick_controls_about());
}

void EditDeletedMark(
		not_null<Main::Session*> session,
		Window::SessionController *controller) {
	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_settings_wiredgram_archive_mark_placeholder(),
			session->wiredgramDeletedArchive().deletedMark()));
		field->setMaxLength(32);
		const auto save = [=] {
			session->wiredgramDeletedArchive().setDeletedMark(
				field->getLastText().trimmed());
			box->closeBox();
		};
		field->submits() | rpl::on_next(save, field->lifetime());
		box->setFocusCallback([=] {
			field->setFocusFast();
		});
		box->setTitle(tr::lng_settings_wiredgram_archive_mark_title());
		box->addButton(tr::lng_settings_save(), save);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	});
	if (controller) {
		controller->show(std::move(box));
	} else {
		Ui::show(std::move(box));
	}
}

void EditEditedMark(
		not_null<Main::Session*> session,
		Window::SessionController *controller) {
	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_settings_wiredgram_archive_edited_mark_placeholder(),
			session->wiredgramEditHistory().editedMark()));
		field->setMaxLength(32);
		const auto save = [=] {
			session->wiredgramEditHistory().setEditedMark(
				field->getLastText().trimmed());
			box->closeBox();
		};
		field->submits() | rpl::on_next(save, field->lifetime());
		box->setFocusCallback([=] {
			field->setFocusFast();
		});
		box->setTitle(tr::lng_settings_wiredgram_archive_edited_mark_title());
		box->addButton(tr::lng_settings_save(), save);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	});
	if (controller) {
		controller->show(std::move(box));
	} else {
		Ui::show(std::move(box));
	}
}

[[nodiscard]] QString FormatRetentionDays(int days) {
	if (days <= 0) {
		return tr::lng_settings_wiredgram_archive_retention_forever(tr::now);
	}
	return tr::lng_days(tr::now, lt_count, days);
}

void ChooseArchiveRetention(
		not_null<Main::Session*> session,
		Window::SessionController *controller) {
	const auto values = WiredGram::ArchiveManager::kRetentionOptionsDays;
	const auto current = session->wiredgramArchiveManager().retentionDays();
	auto initial = 0;
	for (auto i = 0; i < int(values.size()); ++i) {
		if (values[size_t(i)] == current) {
			initial = i;
			break;
		}
	}
	auto box = Box([=](not_null<Ui::GenericBox*> box) {
		const auto options = std::vector<QString>{
			FormatRetentionDays(0),
			FormatRetentionDays(30),
			FormatRetentionDays(90),
			FormatRetentionDays(365),
		};
		SingleChoiceBox(box, {
			.title = tr::lng_settings_wiredgram_archive_retention_title(),
			.options = options,
			.initialSelection = initial,
			.callback = [=](int index) {
				if (index < 0 || index >= int(values.size())) {
					return;
				}
				const auto days = values[size_t(index)];
				auto &manager = session->wiredgramArchiveManager();
				manager.setRetentionDays(days);
				manager.runRetentionPruning(int64(base::unixtime::now()));
			},
		});
	});
	if (controller) {
		controller->show(std::move(box));
	} else {
		Ui::show(std::move(box));
	}
}

void ConfirmClearAllArchive(
		not_null<Main::Session*> session,
		Window::SessionController *controller) {
	auto box = Ui::MakeConfirmBox({
		.text = tr::lng_settings_wiredgram_archive_clear_all_sure(),
		.confirmed = [=](Fn<void()> close) {
			const auto cleared = WiredGram::ClearAllArchive(session);
			if (controller) {
				controller->showToast(cleared
					? tr::lng_settings_wiredgram_archive_clear_all_done(tr::now)
					: tr::lng_wiredgram_archive_clear_failed(tr::now));
			}
			close();
		},
		.confirmText = tr::lng_box_delete(),
		.confirmStyle = &st::attentionBoxButton,
		.title = tr::lng_settings_wiredgram_archive_clear_all_title(),
	});
	if (controller) {
		controller->show(std::move(box));
	} else {
		Ui::show(std::move(box));
	}
}

void AddArchiveToggle(
		SectionBuilder &builder,
		QString id,
		rpl::producer<QString> title,
		rpl::producer<bool> value,
		Fn<bool()> current,
		Fn<void(bool)> apply,
		QStringList keywords) {
	const auto button = builder.addButton({
		.id = std::move(id),
		.title = std::move(title),
		.st = &st::settingsButtonNoIcon,
		.toggled = std::move(value),
		.keywords = std::move(keywords),
	});
	if (button) {
		button->toggledChanges(
		) | rpl::filter([=](bool checked) {
			return checked != current();
		}) | rpl::on_next([=](bool checked) {
			apply(checked);
		}, button->lifetime());
	}
}

void BuildMessageArchiveSection(SectionBuilder &builder) {
	const auto session = builder.session();
	const auto archive = &session->wiredgramDeletedArchive();
	const auto editHistory = &session->wiredgramEditHistory();
	const auto expiringMedia = &session->wiredgramExpiringMedia();
	const auto archiveManager = &session->wiredgramArchiveManager();
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/privacy/message_archive"_q,
		.title = tr::lng_settings_wiredgram_message_archive(),
		.keywords = {
			u"wiredgram"_q,
			u"message archive"_q,
			u"deleted"_q,
			u"edited"_q,
			u"expiring"_q,
			u"ttl"_q,
			u"view once"_q,
			u"history"_q,
		},
	});

	AddArchiveToggle(
		builder,
		u"wiredgram/privacy/message_archive/save_deleted"_q,
		tr::lng_settings_wiredgram_archive_save_deleted(),
		archive->saveDeletedMessagesValue(),
		[=] { return archive->saveDeletedMessages(); },
		[=](bool checked) {
			archive->setSaveDeletedMessages(
				checked);
		},
		{ u"deleted"_q, u"archive"_q, u"save"_q, u"messages"_q });
	AddArchiveToggle(
		builder,
		u"wiredgram/privacy/message_archive/save_edit_history"_q,
		tr::lng_settings_wiredgram_archive_save_edits(),
		editHistory->saveEditHistoryValue(),
		[=] { return editHistory->saveEditHistory(); },
		[=](bool checked) {
			editHistory->setSaveEditHistory(checked);
		},
		{ u"edit"_q, u"history"_q, u"archive"_q, u"revisions"_q });
	AddArchiveToggle(
		builder,
		u"wiredgram/privacy/message_archive/save_expiring"_q,
		tr::lng_settings_wiredgram_archive_save_expiring(),
		expiringMedia->saveExpiringMediaValue(),
		[=] { return expiringMedia->saveExpiringMedia(); },
		[=](bool checked) {
			expiringMedia->setSaveExpiringMedia(checked);
		},
		{
			u"expiring"_q,
			u"ttl"_q,
			u"view once"_q,
			u"self destruct"_q,
			u"burn"_q,
			u"archive"_q,
		});
	AddArchiveToggle(
		builder,
		u"wiredgram/privacy/message_archive/include_channels"_q,
		tr::lng_settings_wiredgram_archive_include_channels(),
		archive->includeChannelsValue(),
		[=] { return archive->includeChannels(); },
		[=](bool checked) {
			archive->setIncludeChannels(checked);
		},
		{ u"deleted"_q, u"edited"_q, u"archive"_q, u"channels"_q });
	AddArchiveToggle(
		builder,
		u"wiredgram/privacy/message_archive/fade"_q,
		tr::lng_settings_wiredgram_archive_fade(),
		archive->fadeDeletedMessagesValue(),
		[=] { return archive->fadeDeletedMessages(); },
		[=](bool checked) {
			archive->setFadeDeletedMessages(
				checked);
		},
		{ u"deleted"_q, u"fade"_q, u"opacity"_q });

	const auto controller = builder.controller();
	builder.addButton({
		.id = u"wiredgram/privacy/message_archive/mark"_q,
		.title = tr::lng_settings_wiredgram_archive_mark(),
		.st = &st::settingsButtonNoIcon,
		.label = archive->deletedMarkValue(
		) | rpl::map([](const QString &mark) {
			return mark.trimmed().isEmpty()
				? tr::lng_settings_wiredgram_archive_mark_none(tr::now)
				: mark;
		}),
		.onClick = [=] { EditDeletedMark(session, controller); },
		.keywords = { u"deleted"_q, u"mark"_q, u"label"_q },
	});
	AddArchiveToggle(
		builder,
		u"wiredgram/privacy/message_archive/edited_mark_icon"_q,
		tr::lng_settings_wiredgram_archive_edited_mark_icon(),
		editHistory->editedMarkStyleValue(
		) | rpl::map([](WiredGram::EditedMarkStyle style) {
			return style == WiredGram::EditedMarkStyle::Icon;
		}) | rpl::distinct_until_changed(),
		[=] {
			return editHistory->editedMarkStyle()
				== WiredGram::EditedMarkStyle::Icon;
		},
		[=](bool checked) {
			editHistory->setEditedMarkStyle(checked
				? WiredGram::EditedMarkStyle::Icon
				: WiredGram::EditedMarkStyle::Text);
		},
		{ u"edited"_q, u"mark"_q, u"icon"_q, u"vector"_q });
	builder.addButton({
		.id = u"wiredgram/privacy/message_archive/edited_mark"_q,
		.title = tr::lng_settings_wiredgram_archive_edited_mark(),
		.st = &st::settingsButtonNoIcon,
		.label = editHistory->editedMarkValue(
		) | rpl::map([](const QString &mark) {
			return mark.trimmed().isEmpty()
				? tr::lng_settings_wiredgram_archive_mark_none(tr::now)
				: mark;
		}),
		.onClick = [=] { EditEditedMark(session, controller); },
		.keywords = { u"edited"_q, u"mark"_q, u"label"_q },
	});
	builder.addButton({
		.id = u"wiredgram/privacy/message_archive/retention"_q,
		.title = tr::lng_settings_wiredgram_archive_retention(),
		.st = &st::settingsButtonNoIcon,
		.label = archiveManager->retentionDaysValue(
		) | rpl::map([](int days) {
			return FormatRetentionDays(days);
		}),
		.onClick = [=] { ChooseArchiveRetention(session, controller); },
		.keywords = { u"archive"_q, u"retention"_q, u"days"_q, u"expire"_q },
	});
	builder.addButton({
		.id = u"wiredgram/privacy/message_archive/storage"_q,
		.title = tr::lng_settings_wiredgram_archive_storage(),
		.st = &st::settingsButtonNoIcon,
		.label = rpl::single(rpl::empty) | rpl::then(
			archiveManager->archiveChanged()
		) | rpl::map([=] {
			const auto usage = archiveManager->storageUsage();
			return Ui::FormatSizeText(usage ? usage.value.totalBytes() : 0);
		}),
		.onClick = [=] {
			if (!controller) {
				return;
			}
			const auto usage = archiveManager->storageUsage();
			const auto dbBytes = usage ? usage.value.databaseBytes : int64(0);
			const auto ttlBytes = usage ? usage.value.ttlMediaBytes : int64(0);
			controller->showToast(
				tr::lng_settings_wiredgram_archive_storage_details(
					tr::now,
					lt_db,
					Ui::FormatSizeText(dbBytes),
					lt_ttl,
					Ui::FormatSizeText(ttlBytes)));
		},
		.keywords = {
			u"archive"_q,
			u"storage"_q,
			u"usage"_q,
			u"size"_q,
			u"database"_q,
			u"ttl"_q,
		},
	});
	builder.addButton({
		.id = u"wiredgram/privacy/message_archive/clear_all"_q,
		.title = tr::lng_settings_wiredgram_archive_clear_all(),
		.st = &st::settingsAttentionButton,
		.onClick = [=] { ConfirmClearAllArchive(session, controller); },
		.keywords = { u"archive"_q, u"clear"_q, u"delete"_q, u"wipe"_q },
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
