/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_local_premium.h"

#include "base/basic_types.h"
#include "tests/test_named_checks.hpp"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QTemporaryDir>

#include <rpl/lifetime.h>

#include <array>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::AdFetchRpc;
using WiredGram::AdPromoSurface;
using WiredGram::AllAdFetchRpcs;
using WiredGram::AllAdPromoSurfaces;
using WiredGram::AuthenticPremiumStatus;
using WiredGram::HasAuthenticServerPremiumFeature;
using WiredGram::HideAdsAndPromosEnabled;
using WiredGram::HideAdsAndPromosEnabledValue;
using WiredGram::LocalPremiumConfig;
using WiredGram::LocalPremiumConfigValue;
using WiredGram::ReadLocalPremiumConfig;
using WiredGram::ResolveServerEnforcedLimit;
using WiredGram::RetainNativeServerPremiumBehavior;
using WiredGram::ServerEnforcedPremiumFeature;
using WiredGram::ServerPremiumLimitsView;
using WiredGram::SetHideAdsAndPromosEnabled;
using WiredGram::Settings;
using WiredGram::ShouldApplyLocalPremiumGate;
using WiredGram::ShouldDispatchAdFetchRpc;
using WiredGram::ShouldShortCircuitAdFetchRpc;
using WiredGram::ShouldShowAuthenticPremiumBadge;
using WiredGram::ShouldSuppressAdSurface;
using WiredGram::ShouldSuppressBotTopBarBanner;
using WiredGram::ShouldSuppressChannelAndBotInlineSponsored;
using WiredGram::ShouldSuppressGlobalSearchSponsoredPeers;
using WiredGram::ShouldSuppressNewsFeedSponsoredPosts;
using WiredGram::ShouldSuppressProxyAndPsaPromotedChats;
using WiredGram::ShouldSuppressVideoPlayerSponsoredOverlay;
using WiredGram::SurfaceForAdFetchRpc;

[[nodiscard]] QString ExpectTrue(const char *label, bool condition) {
	return condition
		? QString()
		: QString::fromUtf8(label) + u": expected true"_q;
}

[[nodiscard]] QString CheckTransferWindows() {
	using WiredGram::TransferWindowLimit;
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	auto settings = Settings(dir.filePath(u"settings.json"_q));
	return ExpectTrue("transfer window opt-in",
		settings.load().ok()
		&& TransferWindowLimit(16, {}, settings) == 16
		&& WiredGram::SetBoostTransfers(true, settings)
		&& ReadLocalPremiumConfig(settings).boostTransfers
		&& TransferWindowLimit(16, {}, settings) == 24
		&& TransferWindowLimit(1024, {}, settings) == 1536
		&& TransferWindowLimit(16, { true }, settings) == 16
		&& WiredGram::SetBoostTransfers(false, settings)
		&& TransferWindowLimit(16, {}, settings) == 16);
}

[[nodiscard]] QString CheckRecentStickers() {
	using WiredGram::LocalRecentStickersLimit;
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = dir.filePath(u"settings.json"_q);
	auto settings = Settings(path);
	if (!settings.load().ok()
		|| LocalRecentStickersLimit(20, {}, settings) != 20
		|| !WiredGram::SetMoreRecentStickers(true, settings)
		|| !settings.flush()) {
		return u"recent stickers opt-in failed"_q;
	}
	auto saved = Settings(path);
	return ExpectTrue("recent stickers local limits",
		saved.load().loadedFromDisk()
		&& LocalRecentStickersLimit(20, {}, saved) == 100
		&& LocalRecentStickersLimit(150, {}, saved) == 150
		&& LocalRecentStickersLimit(30, { true }, saved) == 30
		&& !HideAdsAndPromosEnabled(saved)
		&& WiredGram::SetMoreRecentStickers(false, saved)
		&& LocalRecentStickersLimit(30, {}, saved) == 30);
}

[[nodiscard]] QString CheckDefaultsAndSettingsRoundTrip() {
	auto tempDir = QTemporaryDir();
	if (!tempDir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = tempDir.filePath(u"tdata/wiredgram_settings.json"_q);

	auto observedBools = std::vector<bool>();
	auto observedConfigs = std::vector<LocalPremiumConfig>();
	auto lifetime = rpl::lifetime();
	{
		auto settings = Settings(path);
		const auto loadMissing = settings.load();
		if (!loadMissing.ok()) {
			return u"initial load failed"_q;
		}
		if (HideAdsAndPromosEnabled(settings)) {
			return u"expected hideAdsAndPromos default to be false"_q;
		}
		if (ReadLocalPremiumConfig(settings).hideAdsAndPromos) {
			return u"expected ReadLocalPremiumConfig default to be false"_q;
		}

		HideAdsAndPromosEnabledValue(
			settings
		) | rpl::on_next([&](bool enabled) {
			observedBools.push_back(enabled);
		}, lifetime);

		LocalPremiumConfigValue(
			settings
		) | rpl::on_next([&](const LocalPremiumConfig &config) {
			observedConfigs.push_back(config);
		}, lifetime);

		const auto changedToTrue = SetHideAdsAndPromosEnabled(true, settings);
		const auto redundantTrue = SetHideAdsAndPromosEnabled(true, settings);
		if (!changedToTrue || redundantTrue) {
			return u"unexpected change return when enabling hideAdsAndPromos"_q;
		}
		if (!HideAdsAndPromosEnabled(settings)) {
			return u"expected hideAdsAndPromos to be true after toggle on"_q;
		}

		auto error = QString();
		if (!settings.flush(&error)) {
			return u"flush failed: "_q + error;
		}
	}
	lifetime.destroy();

	auto reloaded = Settings(path);
	const auto loadSaved = reloaded.load();
	if (!loadSaved.loadedFromDisk()) {
		return u"reload from disk failed: "_q + loadSaved.error;
	}
	const auto persistedTrue = HideAdsAndPromosEnabled(reloaded);

	auto reloadObserved = std::vector<bool>();
	auto reloadLifetime = rpl::lifetime();
	HideAdsAndPromosEnabledValue(
		reloaded
	) | rpl::on_next([&](bool enabled) {
		reloadObserved.push_back(enabled);
	}, reloadLifetime);

	SetHideAdsAndPromosEnabled(false, reloaded);
	const auto toggledBackFalse = !HideAdsAndPromosEnabled(reloaded);

	reloaded.setString(
		Settings::Section::LocalPremium,
		WiredGram::kHideAdsAndPromosSettingKey.toString(),
		u"corrupted"_q);
	const auto corruptedFallbackFalse = !HideAdsAndPromosEnabled(reloaded);

	SetHideAdsAndPromosEnabled(true, reloaded);
	reloaded.resetToDefaults();
	const auto resetRestoresFalse = !HideAdsAndPromosEnabled(reloaded);
	reloadLifetime.destroy();

	const auto expectedConfigs = std::vector<LocalPremiumConfig>{
		{ .hideAdsAndPromos = false },
		{ .hideAdsAndPromos = true },
	};

	return FirstFailure({
		ExpectTrue(
			"initial bool stream emitted [false, true]",
			observedBools == std::vector<bool>({ false, true })),
		ExpectTrue(
			"initial config stream emitted [false, true]",
			observedConfigs == expectedConfigs),
		ExpectTrue("true persisted across reload", persistedTrue),
		ExpectTrue("toggled back to false", toggledBackFalse),
		ExpectTrue(
			"corrupted non-bool value falls back safely to default false",
			corruptedFallbackFalse),
		ExpectTrue("resetToDefaults restores false", resetRestoresFalse),
		ExpectTrue(
			"reload stream observed [true, false, true, false]",
			reloadObserved == std::vector<bool>({ true, false, true, false })),
	});
}

[[nodiscard]] QString CheckAuthenticPremiumVsLocalPremiumSeparation() {
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };
	const auto adsOff = LocalPremiumConfig{ .hideAdsAndPromos = false };
	const auto adsOn = LocalPremiumConfig{ .hideAdsAndPromos = true };

	return FirstFailure({
		ExpectTrue(
			"non-Premium does not retain native Premium behavior",
			!RetainNativeServerPremiumBehavior(nonPremium)),
		ExpectTrue(
			"real Premium retains native server behavior",
			RetainNativeServerPremiumBehavior(realPremium)),
		ExpectTrue(
			"local gate disabled for non-Premium when toggle is OFF",
			!ShouldApplyLocalPremiumGate(nonPremium, false)),
		ExpectTrue(
			"local gate enabled for non-Premium when toggle is ON",
			ShouldApplyLocalPremiumGate(nonPremium, true)),
		ExpectTrue(
			"local gate never overrides real Premium when toggle is OFF",
			!ShouldApplyLocalPremiumGate(realPremium, false)),
		ExpectTrue(
			"local gate never overrides real Premium when toggle is ON",
			!ShouldApplyLocalPremiumGate(realPremium, true)),
		ExpectTrue(
			"non-Premium badge stays false with Hide Ads OFF",
			!ShouldShowAuthenticPremiumBadge(nonPremium, adsOff)),
		ExpectTrue(
			"non-Premium badge stays false with Hide Ads ON (no spoofing)",
			!ShouldShowAuthenticPremiumBadge(nonPremium, adsOn)),
		ExpectTrue(
			"real Premium badge stays true with Hide Ads OFF",
			ShouldShowAuthenticPremiumBadge(realPremium, adsOff)),
		ExpectTrue(
			"real Premium badge stays true with Hide Ads ON",
			ShouldShowAuthenticPremiumBadge(realPremium, adsOn)),
	});
}

[[nodiscard]] QString CheckAllSixAdPromoSuppressionGates() {
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };
	const auto adsOff = LocalPremiumConfig{ .hideAdsAndPromos = false };
	const auto adsOn = LocalPremiumConfig{ .hideAdsAndPromos = true };

	const auto surfaces = AllAdPromoSurfaces();
	if (surfaces.size() != 6) {
		return u"expected exactly 6 ad/promo surfaces"_q;
	}

	for (const auto surface : surfaces) {
		if (ShouldSuppressAdSurface(surface, nonPremium, adsOff)) {
			return u"surface unexpectedly suppressed with toggle OFF"_q;
		}
		if (!ShouldSuppressAdSurface(surface, nonPremium, adsOn)) {
			return u"surface not suppressed for non-Premium with toggle ON"_q;
		}
		if (ShouldSuppressAdSurface(surface, realPremium, adsOff)) {
			return u"real Premium unexpectedly overridden with toggle OFF"_q;
		}
		if (ShouldSuppressAdSurface(surface, realPremium, adsOn)) {
			return u"real Premium unexpectedly overridden with toggle ON"_q;
		}
	}

	auto settings = Settings();
	const auto defaultOffAllClear =
		!ShouldSuppressChannelAndBotInlineSponsored(nonPremium, settings)
		&& !ShouldSuppressBotTopBarBanner(nonPremium, settings)
		&& !ShouldSuppressVideoPlayerSponsoredOverlay(nonPremium, settings)
		&& !ShouldSuppressNewsFeedSponsoredPosts(nonPremium, settings)
		&& !ShouldSuppressGlobalSearchSponsoredPeers(nonPremium, settings)
		&& !ShouldSuppressProxyAndPsaPromotedChats(nonPremium, settings);

	SetHideAdsAndPromosEnabled(true, settings);
	const auto nonPremiumAllSuppressed =
		ShouldSuppressChannelAndBotInlineSponsored(nonPremium, settings)
		&& ShouldSuppressBotTopBarBanner(nonPremium, settings)
		&& ShouldSuppressVideoPlayerSponsoredOverlay(nonPremium, settings)
		&& ShouldSuppressNewsFeedSponsoredPosts(nonPremium, settings)
		&& ShouldSuppressGlobalSearchSponsoredPeers(nonPremium, settings)
		&& ShouldSuppressProxyAndPsaPromotedChats(nonPremium, settings);

	const auto realPremiumRetainsNative =
		!ShouldSuppressChannelAndBotInlineSponsored(realPremium, settings)
		&& !ShouldSuppressBotTopBarBanner(realPremium, settings)
		&& !ShouldSuppressVideoPlayerSponsoredOverlay(realPremium, settings)
		&& !ShouldSuppressNewsFeedSponsoredPosts(realPremium, settings)
		&& !ShouldSuppressGlobalSearchSponsoredPeers(realPremium, settings)
		&& !ShouldSuppressProxyAndPsaPromotedChats(realPremium, settings);

	return FirstFailure({
		ExpectTrue(
			"all 6 named predicates allow ads by default (OFF)",
			defaultOffAllClear),
		ExpectTrue(
			"all 6 named predicates suppress ads for non-Premium when ON",
			nonPremiumAllSuppressed),
		ExpectTrue(
			"all 6 named predicates keep native behavior for real Premium",
			realPremiumRetainsNative),
		ExpectTrue(
			"named predicates match config overloads when ON",
			ShouldSuppressChannelAndBotInlineSponsored(nonPremium, adsOn)
				&& ShouldSuppressBotTopBarBanner(nonPremium, adsOn)
				&& ShouldSuppressVideoPlayerSponsoredOverlay(nonPremium, adsOn)
				&& ShouldSuppressNewsFeedSponsoredPosts(nonPremium, adsOn)
				&& ShouldSuppressGlobalSearchSponsoredPeers(nonPremium, adsOn)
				&& ShouldSuppressProxyAndPsaPromotedChats(nonPremium, adsOn)),
	});
}

[[nodiscard]] QString CheckNonDispatchOfSuppressedAdFetches() {
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };
	const auto rpcs = AllAdFetchRpcs();

	auto settings = Settings();
	auto dispatched = std::vector<AdFetchRpc>();
	const auto runDispatchPass = [&](AuthenticPremiumStatus status) {
		dispatched.clear();
		for (const auto rpc : rpcs) {
			if (ShouldShortCircuitAdFetchRpc(rpc, status, settings)) {
				continue;
			}
			if (ShouldDispatchAdFetchRpc(rpc, status, settings)) {
				dispatched.push_back(rpc);
			}
		}
		return dispatched.size();
	};

	const auto nonPremiumOffCount = runDispatchPass(nonPremium);
	const auto realPremiumOffCount = runDispatchPass(realPremium);

	SetHideAdsAndPromosEnabled(true, settings);
	const auto nonPremiumOnCount = runDispatchPass(nonPremium);
	const auto realPremiumOnCount = runDispatchPass(realPremium);

	const auto mappingValid =
		(SurfaceForAdFetchRpc(AdFetchRpc::ChannelOrBotSponsoredMessages)
			== AdPromoSurface::ChannelAndBotInlineSponsored)
		&& (SurfaceForAdFetchRpc(AdFetchRpc::VideoSponsoredMessages)
			== AdPromoSurface::VideoPlayerSponsoredOverlay)
		&& (SurfaceForAdFetchRpc(AdFetchRpc::NewsFeedSponsoredMessages)
			== AdPromoSurface::NewsFeedSponsoredPosts)
		&& (SurfaceForAdFetchRpc(AdFetchRpc::GlobalSearchSponsoredPeers)
			== AdPromoSurface::GlobalSearchSponsoredPeers)
		&& (SurfaceForAdFetchRpc(AdFetchRpc::PromotedChatDialogEntry)
			== AdPromoSurface::ProxyAndPsaPromotedChats);

	return FirstFailure({
		ExpectTrue("all 5 ad-fetch RPCs map to expected surfaces", mappingValid),
		ExpectTrue(
			"non-Premium with Hide Ads OFF dispatches all 5 ad fetches",
			nonPremiumOffCount == rpcs.size()),
		ExpectTrue(
			"real Premium with Hide Ads OFF retains native dispatch",
			realPremiumOffCount == rpcs.size()),
		ExpectTrue(
			"non-Premium with Hide Ads ON dispatches zero ad fetches",
			nonPremiumOnCount == 0),
		ExpectTrue(
			"real Premium with Hide Ads ON retains native dispatch",
			realPremiumOnCount == rpcs.size()),
	});
}

[[nodiscard]] QString CheckNonSpoofingOfServerEnforcedLimits() {
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };

	auto settings = Settings();
	SetHideAdsAndPromosEnabled(true, settings);

	const auto features = std::array<ServerEnforcedPremiumFeature, 11>{
		ServerEnforcedPremiumFeature::ProfileStarBadge,
		ServerEnforcedPremiumFeature::MessageStarBadge,
		ServerEnforcedPremiumFeature::UploadSizeLimit,
		ServerEnforcedPremiumFeature::CaptionLengthLimit,
		ServerEnforcedPremiumFeature::BioLengthLimit,
		ServerEnforcedPremiumFeature::PinnedChatsLimit,
		ServerEnforcedPremiumFeature::DialogFiltersLimit,
		ServerEnforcedPremiumFeature::DialogFilterTagsServerSync,
		ServerEnforcedPremiumFeature::ChannelsLimit,
		ServerEnforcedPremiumFeature::SavedGifsLimit,
		ServerEnforcedPremiumFeature::FavedStickersLimit,
	};
	for (const auto feature : features) {
		if (HasAuthenticServerPremiumFeature(feature, nonPremium, settings)) {
			return u"server-enforced feature spoofed for non-Premium"_q;
		}
		if (!HasAuthenticServerPremiumFeature(feature, realPremium, settings)) {
			return u"server-enforced feature withheld from real Premium"_q;
		}
	}

	const auto uploadMaxParts = ServerPremiumLimitsView{
		.defaultLimit = 4000,
		.premiumLimit = 8000,
	};
	const auto captionLength = ServerPremiumLimitsView{
		.defaultLimit = 1024,
		.premiumLimit = 2048,
	};
	const auto bioLength = ServerPremiumLimitsView{
		.defaultLimit = 70,
		.premiumLimit = 140,
	};
	const auto pinnedChats = ServerPremiumLimitsView{
		.defaultLimit = 5,
		.premiumLimit = 10,
	};
	const auto dialogFilters = ServerPremiumLimitsView{
		.defaultLimit = 10,
		.premiumLimit = 20,
	};
	const auto channels = ServerPremiumLimitsView{
		.defaultLimit = 500,
		.premiumLimit = 1000,
	};
	const auto savedGifs = ServerPremiumLimitsView{
		.defaultLimit = 200,
		.premiumLimit = 400,
	};
	const auto favedStickers = ServerPremiumLimitsView{
		.defaultLimit = 5,
		.premiumLimit = 10,
	};

	return FirstFailure({
		ExpectTrue(
			"upload cap stays non-Premium (4000 parts / 2 GiB) when Hide Ads ON",
			ResolveServerEnforcedLimit(uploadMaxParts, nonPremium, settings)
				== 4000),
		ExpectTrue(
			"upload cap stays real Premium (8000 parts / 4 GiB)",
			ResolveServerEnforcedLimit(uploadMaxParts, realPremium, settings)
				== 8000),
		ExpectTrue(
			"caption cap stays 1024 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(captionLength, nonPremium, settings)
				== 1024),
		ExpectTrue(
			"caption cap stays 2048 for real Premium",
			ResolveServerEnforcedLimit(captionLength, realPremium, settings)
				== 2048),
		ExpectTrue(
			"bio cap stays 70 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(bioLength, nonPremium, settings) == 70),
		ExpectTrue(
			"bio cap stays 140 for real Premium",
			ResolveServerEnforcedLimit(bioLength, realPremium, settings) == 140),
		ExpectTrue(
			"pinned chats cap stays 5 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(pinnedChats, nonPremium, settings) == 5),
		ExpectTrue(
			"pinned chats cap stays 10 for real Premium",
			ResolveServerEnforcedLimit(pinnedChats, realPremium, settings)
				== 10),
		ExpectTrue(
			"dialog filters cap stays 10 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(dialogFilters, nonPremium, settings)
				== 10),
		ExpectTrue(
			"dialog filters cap stays 20 for real Premium",
			ResolveServerEnforcedLimit(dialogFilters, realPremium, settings)
				== 20),
		ExpectTrue(
			"channels cap stays 500 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(channels, nonPremium, settings) == 500),
		ExpectTrue(
			"channels cap stays 1000 for real Premium",
			ResolveServerEnforcedLimit(channels, realPremium, settings)
				== 1000),
		ExpectTrue(
			"saved GIFs cap stays 200 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(savedGifs, nonPremium, settings) == 200),
		ExpectTrue(
			"saved GIFs cap stays 400 for real Premium",
			ResolveServerEnforcedLimit(savedGifs, realPremium, settings)
				== 400),
		ExpectTrue(
			"faved stickers cap stays 5 for non-Premium when Hide Ads ON",
			ResolveServerEnforcedLimit(favedStickers, nonPremium, settings)
				== 5),
		ExpectTrue(
			"faved stickers cap stays 10 for real Premium",
			ResolveServerEnforcedLimit(favedStickers, realPremium, settings)
				== 10),
		ExpectTrue(
			"authentic profile/message badge remains false for non-Premium",
			!ShouldShowAuthenticPremiumBadge(nonPremium, settings)),
		ExpectTrue(
			"authentic profile/message badge remains true for real Premium",
			ShouldShowAuthenticPremiumBadge(realPremium, settings)),
	});
}

} // namespace

int main() {
	return Test::NamedChecks::Run({
		{ "transfer_windows", &CheckTransferWindows },
		{ "local_recent_stickers", &CheckRecentStickers },
		{
			"defaults_and_settings_round_trip",
			&CheckDefaultsAndSettingsRoundTrip,
		},
		{
			"authentic_premium_vs_local_premium_separation",
			&CheckAuthenticPremiumVsLocalPremiumSeparation,
		},
		{
			"all_six_ad_promo_suppression_gates",
			&CheckAllSixAdPromoSuppressionGates,
		},
		{
			"non_dispatch_of_suppressed_ad_fetches",
			&CheckNonDispatchOfSuppressedAdFetches,
		},
		{
			"non_spoofing_of_server_enforced_limits",
			&CheckNonSpoofingOfServerEnforcedLimits,
		},
	});
}
