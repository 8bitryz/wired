/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "settings/sections/settings_wiredgram_general.h"
#include "wiredgram/wiredgram_settings.h"

#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/sections/settings_wiredgram.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/buttons.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_local_premium.h"
#include "wiredgram/wiredgram_hidden_participants.h"
#include "wiredgram/wiredgram_registration_date.h"

#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"

namespace Settings {
namespace {

using namespace Builder;

void AddPreference(
		SectionBuilder &builder,
		WiredGram::Preference pref,
		rpl::producer<QString> title) {
	const auto button = builder.addButton({
		.id = u"wiredgram/general/"_q + pref.key.toString(),
		.title = std::move(title),
		.st = &st::settingsButtonNoIcon,
		.toggled = pref.value(),
	});
	if (button) {
		button->toggledValue() | rpl::on_next([=](bool enabled) {
			if (enabled != pref.enabled()) {
				WiredGram::Settings::Global().setBool(
					WiredGram::Settings::Section::General,
					pref.key.toString(),
					enabled);
			}
		}, button->lifetime());
	}
}

void BuildLocalPremiumSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/general/local_premium"_q,
		.title = tr::lng_settings_wiredgram_local_premium(),
		.keywords = {
			u"wiredgram"_q,
			u"local premium"_q,
			u"sponsored"_q,
			u"ads"_q,
			u"promos"_q,
			u"limits"_q,
		},
	});
	const auto hideAds = builder.addButton({
		.id = u"wiredgram/general/local_premium/hide_ads"_q,
		.title = tr::lng_settings_wiredgram_local_premium_hide_ads(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::HideAdsAndPromosEnabledValue(),
		.keywords = {
			u"wiredgram"_q,
			u"local premium"_q,
			u"hide ads"_q,
			u"ads"_q,
			u"promos"_q,
			u"sponsored"_q,
		},
	});
	if (hideAds) {
		hideAds->toggledValue(
		) | rpl::filter([](bool checked) {
			return (checked != WiredGram::HideAdsAndPromosEnabled());
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetHideAdsAndPromosEnabled(checked);
		}, hideAds->lifetime());
	}
	const auto recent = builder.addButton({
		.id = u"wiredgram/general/local_premium/recent_stickers"_q,
		.title = tr::lng_settings_wiredgram_local_premium_recent_stickers(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::LocalPremiumConfigValue(
		) | rpl::map([](const WiredGram::LocalPremiumConfig &config) {
			return config.moreRecentStickers;
		}),
		.keywords = { u"recent stickers"_q },
	});
	if (recent) {
		recent->toggledValue(
		) | rpl::filter([](bool checked) {
			const auto config = WiredGram::ReadLocalPremiumConfig();
			return checked != config.moreRecentStickers;
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetMoreRecentStickers(checked);
		}, recent->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_local_premium_about());
	builder.addSkip();
	const auto folders = builder.addButton({
		.id = u"wiredgram/general/local_premium/local_folders"_q,
		.title = tr::lng_settings_wiredgram_local_premium_folders(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::LocalFolderUnlocksEnabledValue(),
		.keywords = {
			u"wiredgram"_q,
			u"local premium"_q,
			u"folders"_q,
			u"all chats"_q,
			u"reorder"_q,
			u"tags"_q,
		},
	});
	if (folders) {
		folders->toggledValue(
		) | rpl::filter([](bool checked) {
			return (checked != WiredGram::LocalFolderUnlocksEnabled());
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetLocalFolderUnlocksEnabled(checked);
		}, folders->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(
		tr::lng_settings_wiredgram_local_premium_folders_about());
	builder.addSkip();
	const auto boost = builder.addButton({
		.id = u"wiredgram/general/local_premium/boost_transfers"_q,
		.title = tr::lng_settings_wiredgram_boost_transfers(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::LocalPremiumConfigValue(
		) | rpl::map([](const WiredGram::LocalPremiumConfig &config) {
			return config.boostTransfers;
		}),
		.keywords = { u"download"_q, u"upload"_q, u"speed"_q },
	});
	if (boost) {
		boost->toggledValue(
		) | rpl::filter([](bool checked) {
			const auto config = WiredGram::ReadLocalPremiumConfig();
			return checked != config.boostTransfers;
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetBoostTransfers(checked);
		}, boost->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_boost_transfers_about());
	builder.addSkip();
	const auto customEmoji = builder.addButton({
		.id = u"wiredgram/general/local_premium/local_custom_emoji"_q,
		.title = tr::lng_settings_wiredgram_local_premium_custom_emoji(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::LocalCustomEmojiEnabledValue(),
		.keywords = {
			u"wiredgram"_q,
			u"local premium"_q,
			u"custom emoji"_q,
			u"emoji"_q,
		},
	});
	if (customEmoji) {
		customEmoji->toggledValue(
		) | rpl::filter([](bool checked) {
			return (checked != WiredGram::LocalCustomEmojiEnabled());
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetLocalCustomEmojiEnabled(checked);
		}, customEmoji->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(
		tr::lng_settings_wiredgram_local_premium_custom_emoji_about());
}

void BuildRegistrationDateSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/general/registration_date"_q,
		.title = tr::lng_wiredgram_profile(),
		.keywords = {
			u"wiredgram"_q,
			u"registration date"_q,
			u"estimate"_q,
			u"profile"_q,
		},
	});
	AddPreference(
		builder,
		WiredGram::kShowPeerId,
		tr::lng_wiredgram_show_peer_id());
	AddPreference(
		builder,
		WiredGram::kBotApiId,
		tr::lng_wiredgram_bot_api_id());
	AddPreference(
		builder,
		WiredGram::kProfileDc,
		tr::lng_wiredgram_profile_dc());
	const auto toggle = builder.addButton({
		.id = u"wiredgram/general/registration_date/enabled"_q,
		.title = tr::lng_settings_wiredgram_registration_date(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::RegistrationDateEstimateEnabledValue(),
		.keywords = {
			u"wiredgram"_q,
			u"registration"_q,
			u"registration date"_q,
			u"estimate"_q,
			u"account age"_q,
			u"profile"_q,
		},
	});
	if (toggle) {
		toggle->toggledValue(
		) | rpl::filter([](bool checked) {
			return (checked != WiredGram::RegistrationDateEstimateEnabled());
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetRegistrationDateEstimateEnabled(checked);
		}, toggle->lifetime());
	}
	builder.addSkip();
	builder.addDividerText(
		tr::lng_settings_wiredgram_registration_date_about());
}

void BuildHiddenParticipantsSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/general/hidden_participants"_q,
		.title = tr::lng_settings_wiredgram_hidden_participants(),
		.keywords = {
			u"wiredgram"_q,
			u"hidden participant"_q,
			u"hidden participants"_q,
			u"members"_q,
			u"groups"_q,
		},
	});
	const auto toggle = builder.addButton({
		.id = u"wiredgram/general/hidden_participants/enabled"_q,
		.title = tr::lng_settings_wiredgram_hidden_participants(),
		.st = &st::settingsButtonNoIcon,
		.toggled = WiredGram::HiddenParticipantsEnabledValue(),
		.keywords = {
			u"wiredgram"_q,
			u"hidden participant"_q,
			u"hidden participants"_q,
			u"discover"_q,
			u"members"_q,
			u"groups"_q,
		},
	});
	if (toggle) {
		toggle->toggledValue(
		) | rpl::filter([](bool checked) {
			return (checked != WiredGram::HiddenParticipantsEnabled());
		}) | rpl::on_next([](bool checked) {
			WiredGram::SetHiddenParticipantsEnabled(checked);
		}, toggle->lifetime());
	}
	const auto controller = builder.controller();
	builder.addButton({
		.id = u"wiredgram/general/hidden_participants/clear_cache"_q,
		.title = tr::lng_settings_wiredgram_hidden_participants_clear(),
		.st = &st::settingsAttentionButton,
		.onClick = [=] {
			if (!controller) {
				return;
			}
			const auto weak = base::make_weak(controller);
			controller->show(Ui::MakeConfirmBox({
				.text = tr::lng_settings_wiredgram_hidden_participants_clear_confirm(),
				.confirmed = [=](Fn<void()> close) {
					if (const auto strong = weak.get()) {
						strong->session()
							.wiredgramHiddenParticipants()
							.clearAll();
						close();
						strong->showToast(
							tr::lng_settings_wiredgram_hidden_participants_cleared(
								tr::now));
					} else {
						close();
					}
				},
				.confirmText = tr::lng_settings_wiredgram_hidden_participants_clear_button(),
				.confirmStyle = &st::attentionBoxButton,
			}));
		},
		.keywords = {
			u"wiredgram"_q,
			u"hidden participant"_q,
			u"hidden participants"_q,
			u"clear"_q,
			u"cache"_q,
			u"wipe"_q,
			u"delete"_q,
		},
	});
	builder.addSkip();
	builder.addDividerText(
		tr::lng_settings_wiredgram_hidden_participants_about());
}

void BuildGeneralPreferencesSection(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/general/preferences"_q,
		.title = tr::lng_settings_wiredgram_preferences(),
		.keywords = {
			u"wiredgram"_q,
			u"general"_q,
			u"preferences"_q,
			u"toggles"_q,
		},
	});
	AddPreference(
		builder,
		WiredGram::kInstantNotifications,
		tr::lng_wiredgram_instant_notifications());
	AddPreference(
		builder,
		WiredGram::kMaterialSounds,
		tr::lng_wiredgram_material_sounds());
	builder.addSkip();
	builder.addDividerText(tr::lng_settings_wiredgram_preferences_about());
}

void BuildWiredGramGeneralSectionContent(SectionBuilder &builder) {
	BuildLocalPremiumSection(builder);
	BuildRegistrationDateSection(builder);
	BuildHiddenParticipantsSection(builder);
	BuildGeneralPreferencesSection(builder);
	builder.addSkip();
	builder.addSubsectionTitle({
		.id = u"wiredgram/general/experimental"_q,
		.title = tr::lng_wiredgram_experimental(),
	});
	AddPreference(
		builder,
		WiredGram::kRoundSeek,
		tr::lng_wiredgram_round_seek());
	AddPreference(
		builder,
		WiredGram::kBulkDelete,
		tr::lng_wiredgram_bulk_delete());
	AddPreference(
		builder,
		WiredGram::kGameePhotos,
		tr::lng_wiredgram_gamee_photos());
	builder.addDividerText(tr::lng_wiredgram_gamee_warning());
	AddPreference(
		builder,
		WiredGram::kLargeOnline,
		tr::lng_wiredgram_large_online());
	AddPreference(
		builder,
		WiredGram::kAndroidWebview,
		tr::lng_wiredgram_android_webview());
}

class WiredGramGeneral final : public Section<WiredGramGeneral> {
public:
	WiredGramGeneral(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = WiredGramGeneral::Id(),
	.parentId = WiredGramId(),
	.title = &tr::lng_settings_wiredgram_general,
	.icon = &st::menuIconManage,
}, BuildWiredGramGeneralSectionContent);

const SectionBuildMethod kWiredGramGeneralSection = kMeta.build;

WiredGramGeneral::WiredGramGeneral(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> WiredGramGeneral::title() {
	return tr::lng_settings_wiredgram_general();
}

void WiredGramGeneral::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);

	build(content, kWiredGramGeneralSection);

	Ui::ResizeFitChild(this, content);
}

} // namespace

Type WiredGramGeneralId() {
	return WiredGramGeneral::Id();
}

} // namespace Settings
