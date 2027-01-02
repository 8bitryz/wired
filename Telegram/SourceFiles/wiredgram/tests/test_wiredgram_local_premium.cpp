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
#include <limits>
#include <vector>

namespace {

using Test::NamedChecks::Check;
using Test::NamedChecks::FirstFailure;
using WiredGram::AdFetchRpc;
using WiredGram::AdPromoSurface;
using WiredGram::AllAdFetchRpcs;
using WiredGram::AllAdPromoSurfaces;
using WiredGram::AuthenticPremiumStatus;
using WiredGram::CanReorderAllChatsFolder;
using WiredGram::CanUseCustomEmojiInPicker;
using WiredGram::CanUseLocalFolderTags;
using WiredGram::CustomEmojiPeerContext;
using WiredGram::DecodeLocalCustomEmojiEntities;
using WiredGram::EncodeCustomEmojiUrl;
using WiredGram::EncodeOutgoingCustomEmojiEntities;
using WiredGram::HasAuthenticServerPremiumFeature;
using WiredGram::HideAdsAndPromosEnabled;
using WiredGram::HideAdsAndPromosEnabledValue;
using WiredGram::LocalCustomEmojiEnabled;
using WiredGram::LocalCustomEmojiEnabledValue;
using WiredGram::LocalCustomEmojiEntity;
using WiredGram::LocalCustomEmojiEntityKind;
using WiredGram::LocalFolderUnlocksEnabled;
using WiredGram::LocalFolderUnlocksEnabledValue;
using WiredGram::LocalPremiumConfig;
using WiredGram::LocalPremiumConfigValue;
using WiredGram::MergeLocalFolderOrder;
using WiredGram::ParseCustomEmojiIdString;
using WiredGram::ParseCustomEmojiUrl;
using WiredGram::ReadLocalFolderOrder;
using WiredGram::ReadLocalFolderTagColorOverride;
using WiredGram::ReadLocalFolderTagsEnabled;
using WiredGram::ReadLocalPremiumConfig;
using WiredGram::ResolveEffectiveFolderTagsEnabled;
using WiredGram::ResolveLocalFolderTagColor;
using WiredGram::ResolveServerEnforcedLimit;
using WiredGram::RetainNativeServerPremiumBehavior;
using WiredGram::SaveLocalFolderOrder;
using WiredGram::ServerEnforcedPremiumFeature;
using WiredGram::ServerPremiumLimitsView;
using WiredGram::SetHideAdsAndPromosEnabled;
using WiredGram::SetLocalCustomEmojiEnabled;
using WiredGram::SetLocalFolderTagColor;
using WiredGram::SetLocalFolderTagsEnabled;
using WiredGram::SetLocalFolderUnlocksEnabled;
using WiredGram::Settings;
using WiredGram::ShouldApplyLocalPremiumGate;
using WiredGram::ShouldDispatchAdFetchRpc;
using WiredGram::ShouldDispatchFolderOrderRpc;
using WiredGram::ShouldDispatchFolderTagsRpc;
using WiredGram::ShouldEncodeOutgoingCustomEmojiAsLink;
using WiredGram::ShouldPersistLocalFolderOrder;
using WiredGram::ShouldReconstructLocalCustomEmojiLinks;
using WiredGram::ShouldShortCircuitAdFetchRpc;
using WiredGram::ShouldShowAuthenticPremiumBadge;
using WiredGram::ShouldStripServerFilterColor;
using WiredGram::ShouldSuppressAdSurface;
using WiredGram::ShouldSuppressBotTopBarBanner;
using WiredGram::ShouldSuppressChannelAndBotInlineSponsored;
using WiredGram::ShouldSuppressGlobalSearchSponsoredPeers;
using WiredGram::ShouldSuppressNewsFeedSponsoredPosts;
using WiredGram::ShouldSuppressProxyAndPsaPromotedChats;
using WiredGram::ShouldSuppressVideoPlayerSponsoredOverlay;
using WiredGram::ShouldUnlockLocalCustomEmojiPicker;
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
	return ExpectTrue(
		"transfer window default",
		settings.load().ok()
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
		|| LocalRecentStickersLimit(20, {}, settings) != 100
		|| !WiredGram::SetMoreRecentStickers(false, settings)
		|| !WiredGram::SetMoreRecentStickers(true, settings)
		|| !settings.flush()) {
		return u"recent stickers toggle failed"_q;
	}
	auto saved = Settings(path);
	return ExpectTrue("recent stickers local limits",
		saved.load().loadedFromDisk()
		&& LocalRecentStickersLimit(20, {}, saved) == 100
		&& LocalRecentStickersLimit(150, {}, saved) == 150
		&& LocalRecentStickersLimit(30, { true }, saved) == 30
		&& HideAdsAndPromosEnabled(saved)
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
		if (!HideAdsAndPromosEnabled(settings)) {
			return u"expected hideAdsAndPromos default to be true"_q;
		}
		if (!ReadLocalPremiumConfig(settings).hideAdsAndPromos) {
			return u"expected ReadLocalPremiumConfig default to be true"_q;
		}

		SetHideAdsAndPromosEnabled(false, settings);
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
	const auto corruptedFallbackTrue = HideAdsAndPromosEnabled(reloaded);

	SetHideAdsAndPromosEnabled(false, reloaded);
	reloaded.resetToDefaults();
	const auto resetRestoresTrue = HideAdsAndPromosEnabled(reloaded);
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
			"corrupted non-bool value falls back safely to default true",
			corruptedFallbackTrue),
		ExpectTrue("resetToDefaults restores true", resetRestoresTrue),
		ExpectTrue(
			"reload stream observed [true, false, true, false, true]",
			reloadObserved == std::vector<bool>({ true, false, true, false, true })),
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
	SetHideAdsAndPromosEnabled(false, settings);
	const auto disabledAllClear =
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
			"all 6 named predicates allow ads when disabled",
			disabledAllClear),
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

	SetHideAdsAndPromosEnabled(false, settings);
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
	SetLocalFolderUnlocksEnabled(true, settings);
	SetLocalCustomEmojiEnabled(true, settings);
	WiredGram::SetMoreRecentStickers(true, settings);
	WiredGram::SetBoostTransfers(true, settings);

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

[[nodiscard]] QString CheckLocalFolderUnlocksAndOrder() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = dir.filePath(u"settings.json"_q);
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };
	const auto accountA = Settings::AccountId(1001);
	const auto accountB = Settings::AccountId(2002);

	const auto movedAllChats = std::vector<int32>{ 2, 0, 5, 3 };
	const auto frontAllChats = std::vector<int32>{ 0, 5, 2, 3 };

	auto observed = std::vector<bool>();
	auto lifetime = rpl::lifetime();
	{
		auto settings = Settings(path);
		if (!settings.load().ok()) {
			return u"initial load failed"_q;
		}
		LocalFolderUnlocksEnabledValue(
			settings
		) | rpl::on_next([&](bool value) {
			observed.push_back(value);
		}, lifetime);

		if (LocalFolderUnlocksEnabled(settings)
			|| ReadLocalPremiumConfig(settings).localFolderUnlocks) {
			return u"expected localFolderUnlocks default to be false"_q;
		}
		if (CanReorderAllChatsFolder(nonPremium, settings)
			|| !CanReorderAllChatsFolder(realPremium, settings)) {
			return u"unexpected initial CanReorderAllChatsFolder state"_q;
		}
		if (ShouldPersistLocalFolderOrder(nonPremium, settings)
			|| ShouldPersistLocalFolderOrder(realPremium, settings)) {
			return u"local folder order should not persist while toggle OFF"_q;
		}

		if (!SetLocalFolderUnlocksEnabled(true, settings)
			|| SetLocalFolderUnlocksEnabled(true, settings)) {
			return u"unexpected change return when enabling localFolderUnlocks"_q;
		}
		if (!SaveLocalFolderOrder(accountA, movedAllChats, settings)) {
			return u"failed to save local folder order for accountA"_q;
		}
		if (!SaveLocalFolderOrder(accountB, { 7, 9, 0 }, settings)) {
			return u"failed to save local folder order for accountB"_q;
		}
		auto error = QString();
		if (!settings.flush(&error)) {
			return u"flush failed: "_q + error;
		}
	}
	lifetime.destroy();

	auto reloaded = Settings(path);
	if (!reloaded.load().loadedFromDisk()) {
		return u"reload from disk failed"_q;
	}

	const auto persistedA = ReadLocalFolderOrder(accountA, reloaded);
	const auto persistedB = ReadLocalFolderOrder(accountB, reloaded);
	const auto merged = MergeLocalFolderOrder(
		{ 0, 2, 3, 8 },
		{ 2, 99, 0, 2, 5, 3 });
	const auto mergedEmptySaved = MergeLocalFolderOrder({ 0, 2, 3 }, {});
	const auto mergedEmptyServer = MergeLocalFolderOrder({}, { 2, 0 });

	const auto nonPremiumMovedRpc = ShouldDispatchFolderOrderRpc(
		nonPremium,
		movedAllChats,
		reloaded);
	const auto nonPremiumFrontRpc = ShouldDispatchFolderOrderRpc(
		nonPremium,
		frontAllChats,
		reloaded);
	const auto realPremiumMovedRpc = ShouldDispatchFolderOrderRpc(
		realPremium,
		movedAllChats,
		reloaded);
	const auto realPremiumFrontRpc = ShouldDispatchFolderOrderRpc(
		realPremium,
		frontAllChats,
		reloaded);

	const auto unlockedWhenOn = CanReorderAllChatsFolder(nonPremium, reloaded)
		&& ShouldPersistLocalFolderOrder(nonPremium, reloaded)
		&& CanReorderAllChatsFolder(realPremium, reloaded)
		&& !ShouldPersistLocalFolderOrder(realPremium, reloaded);

	reloaded.setString(
		Settings::Section::LocalPremium,
		WiredGram::kLocalFolderUnlocksSettingKey.toString(),
		u"corrupted"_q);
	const auto corruptedFallback = !LocalFolderUnlocksEnabled(reloaded)
		&& !CanReorderAllChatsFolder(nonPremium, reloaded);

	return FirstFailure({
		ExpectTrue(
			"localFolderUnlocks stream emitted [false, true]",
			observed == std::vector<bool>({ false, true })),
		ExpectTrue(
			"non-Premium unlocks All Chats reorder and local persistence when ON",
			unlockedWhenOn),
		ExpectTrue(
			"non-Premium skips Premium-only RPC when All Chats is not first",
			!nonPremiumMovedRpc),
		ExpectTrue(
			"non-Premium keeps valid RPC when All Chats remains first",
			nonPremiumFrontRpc),
		ExpectTrue(
			"real Premium always dispatches native folder order RPC",
			realPremiumMovedRpc && realPremiumFrontRpc),
		ExpectTrue(
			"accountA local folder order persisted across reload",
			persistedA == movedAllChats),
		ExpectTrue(
			"accountB local folder order isolated from accountA",
			persistedB == std::vector<int32>({ 7, 9, 0 })),
		ExpectTrue(
			"MergeLocalFolderOrder preserves local order, drops deleted, appends new",
			merged == std::vector<int32>({ 2, 0, 3, 8 })),
		ExpectTrue(
			"MergeLocalFolderOrder handles empty saved order",
			mergedEmptySaved == std::vector<int32>({ 0, 2, 3 })),
		ExpectTrue(
			"MergeLocalFolderOrder handles empty server order",
			mergedEmptyServer.empty()),
		ExpectTrue(
			"corrupted localFolderUnlocks falls back safely to false",
			corruptedFallback),
	});
}

[[nodiscard]] QString CheckLocalFolderTagsAndColors() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = dir.filePath(u"settings.json"_q);
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };
	const auto accountA = Settings::AccountId(3003);
	const auto accountB = Settings::AccountId(4004);

	auto settings = Settings(path);
	if (!settings.load().ok()) {
		return u"initial load failed"_q;
	}

	const auto offGates = !CanUseLocalFolderTags(nonPremium, settings)
		&& CanUseLocalFolderTags(realPremium, settings)
		&& !ShouldDispatchFolderTagsRpc(nonPremium, settings)
		&& ShouldDispatchFolderTagsRpc(realPremium, settings)
		&& !ShouldStripServerFilterColor(nonPremium, settings)
		&& !ShouldStripServerFilterColor(realPremium, settings)
		&& !ResolveEffectiveFolderTagsEnabled(
			nonPremium,
			false,
			accountA,
			settings)
		&& ResolveEffectiveFolderTagsEnabled(
			realPremium,
			true,
			accountA,
			settings)
		&& !ResolveEffectiveFolderTagsEnabled(
			realPremium,
			false,
			accountA,
			settings);

	const auto offColor = ResolveLocalFolderTagColor(
		2,
		std::nullopt,
		accountA,
		nonPremium,
		settings);

	SetLocalFolderUnlocksEnabled(true, settings);
	const auto onDefaultEnabled = CanUseLocalFolderTags(nonPremium, settings)
		&& !ShouldDispatchFolderTagsRpc(nonPremium, settings)
		&& ShouldDispatchFolderTagsRpc(realPremium, settings)
		&& ShouldStripServerFilterColor(nonPremium, settings)
		&& !ShouldStripServerFilterColor(realPremium, settings)
		&& ResolveEffectiveFolderTagsEnabled(
			nonPremium,
			false,
			accountA,
			settings);

	const auto fallbackColor = ResolveLocalFolderTagColor(
		9,
		std::nullopt,
		accountA,
		nonPremium,
		settings);
	const auto serverPreservedColor = ResolveLocalFolderTagColor(
		9,
		uint8(4),
		accountA,
		nonPremium,
		settings);

	SetLocalFolderTagsEnabled(accountA, false, settings);
	SetLocalFolderTagsEnabled(accountB, true, settings);
	SetLocalFolderTagColor(accountA, 2, uint8(5), settings);
	SetLocalFolderTagColor(accountA, 3, std::nullopt, settings);
	if (!settings.flush()) {
		return u"failed to flush local folder tags settings"_q;
	}

	auto reloaded = Settings(path);
	if (!reloaded.load().loadedFromDisk()) {
		return u"failed to reload local folder tags settings"_q;
	}

	return FirstFailure({
		ExpectTrue("folder tags gates behave natively when OFF", offGates),
		ExpectTrue("untagged folder stays untagged when OFF", !offColor),
		ExpectTrue(
			"non-Premium enables local folder tags without RPC when ON",
			onDefaultEnabled),
		ExpectTrue(
			"untagged folder gets deterministic fallback color when ON",
			fallbackColor == std::optional<uint8>(uint8(9 % 7))),
		ExpectTrue(
			"existing server color preserved when no local override exists",
			serverPreservedColor == std::optional<uint8>(uint8(4))),
		ExpectTrue(
			"accountA local tags OFF persisted across reload",
			!ReadLocalFolderTagsEnabled(accountA, reloaded)
				&& !ResolveEffectiveFolderTagsEnabled(
					nonPremium,
					true,
					accountA,
					reloaded)),
		ExpectTrue(
			"accountB local tags ON isolated from accountA",
			ReadLocalFolderTagsEnabled(accountB, reloaded)
				&& ResolveEffectiveFolderTagsEnabled(
					nonPremium,
					false,
					accountB,
					reloaded)),
		ExpectTrue(
			"real Premium ignores local tag overrides and keeps server state",
			ResolveEffectiveFolderTagsEnabled(
				realPremium,
				true,
				accountA,
				reloaded)
				&& !ResolveEffectiveFolderTagsEnabled(
					realPremium,
					false,
					accountB,
					reloaded)),
		ExpectTrue(
			"local tag color choice persisted across reload",
			ReadLocalFolderTagColorOverride(accountA, 2, reloaded) == 5
				&& ResolveLocalFolderTagColor(
					2,
					std::nullopt,
					accountA,
					nonPremium,
					reloaded) == std::optional<uint8>(uint8(5))),
		ExpectTrue(
			"explicit No Tag override suppresses tag color locally",
			ReadLocalFolderTagColorOverride(accountA, 3, reloaded) == -1
				&& !ResolveLocalFolderTagColor(
					3,
					uint8(1),
					accountA,
					nonPremium,
					reloaded)),
		ExpectTrue(
			"real Premium ignores local tag color overrides",
			ResolveLocalFolderTagColor(
				3,
				uint8(1),
				accountA,
				realPremium,
				reloaded) == std::optional<uint8>(uint8(1))
				&& !ResolveLocalFolderTagColor(
					2,
					std::nullopt,
					accountA,
					realPremium,
					reloaded)),
		ExpectTrue(
			"All Chats filter id 0 never receives a tag color",
			!SetLocalFolderTagColor(accountA, 0, uint8(2), reloaded)
				&& !ResolveLocalFolderTagColor(
					0,
					uint8(2),
					accountA,
					nonPremium,
					reloaded)),
	});
}

[[nodiscard]] QString CheckLocalCustomEmojiGatesAndCodec() {
	auto dir = QTemporaryDir();
	if (!dir.isValid()) {
		return u"failed to create temporary directory"_q;
	}
	const auto path = dir.filePath(u"settings.json"_q);
	const auto nonPremium = AuthenticPremiumStatus{ .isPremiumReal = false };
	const auto realPremium = AuthenticPremiumStatus{ .isPremiumReal = true };
	const auto regularChat = CustomEmojiPeerContext{};
	const auto savedMessages = CustomEmojiPeerContext{
		.isSavedMessages = true,
	};
	const auto allowedGroup = CustomEmojiPeerContext{
		.isAllowedMegagroupSet = true,
	};

	auto observed = std::vector<bool>();
	auto lifetime = rpl::lifetime();
	{
		auto settings = Settings(path);
		if (!settings.load().ok()) {
			return u"initial load failed"_q;
		}
		LocalCustomEmojiEnabledValue(
			settings
		) | rpl::on_next([&](bool value) {
			observed.push_back(value);
		}, lifetime);

		if (LocalCustomEmojiEnabled(settings)
			|| ReadLocalPremiumConfig(settings).localCustomEmoji) {
			return u"expected localCustomEmoji default to be false"_q;
		}
		if (ShouldUnlockLocalCustomEmojiPicker(nonPremium, settings)
			|| CanUseCustomEmojiInPicker(nonPremium, settings)
			|| !CanUseCustomEmojiInPicker(realPremium, settings)
			|| ShouldEncodeOutgoingCustomEmojiAsLink(
				nonPremium,
				regularChat,
				settings)
			|| ShouldReconstructLocalCustomEmojiLinks(nonPremium, settings)) {
			return u"unexpected Local Custom Emoji gate active while OFF"_q;
		}

		if (!SetLocalCustomEmojiEnabled(true, settings)
			|| SetLocalCustomEmojiEnabled(true, settings)) {
			return u"unexpected change return when enabling localCustomEmoji"_q;
		}
		if (!settings.flush()) {
			return u"failed to flush localCustomEmoji setting"_q;
		}
	}
	lifetime.destroy();

	auto reloaded = Settings(path);
	if (!reloaded.load().loadedFromDisk()) {
		return u"failed to reload localCustomEmoji setting"_q;
	}

	const auto gatesWhenOn =
		ShouldUnlockLocalCustomEmojiPicker(nonPremium, reloaded)
		&& CanUseCustomEmojiInPicker(nonPremium, reloaded)
		&& ShouldEncodeOutgoingCustomEmojiAsLink(
			nonPremium,
			regularChat,
			reloaded)
		&& !ShouldEncodeOutgoingCustomEmojiAsLink(
			nonPremium,
			savedMessages,
			reloaded)
		&& !ShouldEncodeOutgoingCustomEmojiAsLink(
			nonPremium,
			allowedGroup,
			reloaded)
		&& ShouldReconstructLocalCustomEmojiLinks(nonPremium, reloaded)
		&& !ShouldUnlockLocalCustomEmojiPicker(realPremium, reloaded)
		&& CanUseCustomEmojiInPicker(realPremium, reloaded)
		&& !ShouldEncodeOutgoingCustomEmojiAsLink(
			realPremium,
			regularChat,
			reloaded)
		&& !ShouldEncodeOutgoingCustomEmojiAsLink(
			realPremium,
			savedMessages,
			reloaded)
		&& !ShouldReconstructLocalCustomEmojiLinks(realPremium, reloaded);

	const auto sampleId = uint64(5368324170671202286ULL);
	const auto maxId = std::numeric_limits<uint64>::max();
	const auto urlValid =
		(EncodeCustomEmojiUrl(0).isEmpty())
		&& (EncodeCustomEmojiUrl(sampleId)
			== u"tg://emoji?id=5368324170671202286"_q)
		&& (ParseCustomEmojiUrl(EncodeCustomEmojiUrl(sampleId)) == sampleId)
		&& (ParseCustomEmojiUrl(EncodeCustomEmojiUrl(maxId)) == maxId)
		&& (ParseCustomEmojiUrl(u"TG://EMOJI?ID=42"_q) == uint64(42))
		&& !ParseCustomEmojiUrl(u"tg://emoji?id=0"_q)
		&& !ParseCustomEmojiUrl(u"tg://emoji?id="_q)
		&& !ParseCustomEmojiUrl(u"tg://emoji?id=-5"_q)
		&& !ParseCustomEmojiUrl(u"tg://emoji?id=123abc"_q)
		&& !ParseCustomEmojiUrl(u"tg://emoji?id=123&extra=1"_q)
		&& !ParseCustomEmojiUrl(u"tg://emoji?id=99999999999999999999999"_q)
		&& !ParseCustomEmojiUrl(u"https://t.me/emoji?id=42"_q)
		&& !ParseCustomEmojiUrl(u"tg://user?id=42"_q)
		&& !ParseCustomEmojiIdString(u"icon-emoji-star"_q)
		&& !ParseCustomEmojiIdString(u"0"_q)
		&& (ParseCustomEmojiIdString(u"5368324170671202286"_q) == sampleId);

	const auto original = std::vector<LocalCustomEmojiEntity>{
		{ LocalCustomEmojiEntityKind::Other, 0, 5, u"bold"_q },
		{
			LocalCustomEmojiEntityKind::CustomEmoji,
			6,
			2,
			u"5368324170671202286"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomUrl,
			9,
			4,
			u"https://example.com"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomEmoji,
			14,
			2,
			u"icon-emoji-local"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomEmoji,
			17,
			2,
			u"9001"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomEmoji,
			20,
			0,
			u"777"_q,
		},
	};
	const auto expectedEncoded = std::vector<LocalCustomEmojiEntity>{
		{ LocalCustomEmojiEntityKind::Other, 0, 5, u"bold"_q },
		{
			LocalCustomEmojiEntityKind::CustomUrl,
			6,
			2,
			u"tg://emoji?id=5368324170671202286"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomUrl,
			9,
			4,
			u"https://example.com"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomEmoji,
			14,
			2,
			u"icon-emoji-local"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomUrl,
			17,
			2,
			u"tg://emoji?id=9001"_q,
		},
		{
			LocalCustomEmojiEntityKind::CustomEmoji,
			20,
			0,
			u"777"_q,
		},
	};

	const auto encodedNonPremium = EncodeOutgoingCustomEmojiEntities(
		original,
		nonPremium,
		regularChat,
		reloaded);
	const auto decodedNonPremium = DecodeLocalCustomEmojiEntities(
		encodedNonPremium,
		nonPremium,
		reloaded);
	const auto encodedSaved = EncodeOutgoingCustomEmojiEntities(
		original,
		nonPremium,
		savedMessages,
		reloaded);
	const auto encodedGroup = EncodeOutgoingCustomEmojiEntities(
		original,
		nonPremium,
		allowedGroup,
		reloaded);
	const auto encodedRealPremium = EncodeOutgoingCustomEmojiEntities(
		original,
		realPremium,
		regularChat,
		reloaded);
	const auto decodedRealPremium = DecodeLocalCustomEmojiEntities(
		encodedNonPremium,
		realPremium,
		reloaded);

	SetLocalCustomEmojiEnabled(false, reloaded);
	const auto encodedWhenOff = EncodeOutgoingCustomEmojiEntities(
		original,
		nonPremium,
		regularChat,
		reloaded);
	const auto decodedWhenOff = DecodeLocalCustomEmojiEntities(
		encodedNonPremium,
		nonPremium,
		reloaded);

	reloaded.setString(
		Settings::Section::LocalPremium,
		WiredGram::kLocalCustomEmojiSettingKey.toString(),
		u"corrupted"_q);
	const auto corruptedFallback = !LocalCustomEmojiEnabled(reloaded);

	return FirstFailure({
		ExpectTrue(
			"localCustomEmoji stream emitted [false, true]",
			observed == std::vector<bool>({ false, true })),
		ExpectTrue(
			"all Local Custom Emoji gates respect non-Premium/Premium/Saved",
			gatesWhenOn),
		ExpectTrue("URL encoder and parser handle valid and invalid inputs", urlValid),
		ExpectTrue(
			"non-Premium regular chat encodes numeric CustomEmoji as tg://emoji?id=",
			encodedNonPremium == expectedEncoded),
		ExpectTrue(
			"non-Premium decode round-trips encoded entities back to original",
			decodedNonPremium == original),
		ExpectTrue(
			"Saved Messages preserves native CustomEmoji entities",
			encodedSaved == original),
		ExpectTrue(
			"allowed megagroup emoji set preserves native CustomEmoji entities",
			encodedGroup == original),
		ExpectTrue(
			"real Premium preserves native CustomEmoji entities",
			encodedRealPremium == original),
		ExpectTrue(
			"real Premium retains native URL rendering without local rewrite",
			decodedRealPremium == encodedNonPremium),
		ExpectTrue(
			"toggle OFF skips both outgoing encode and incoming decode",
			encodedWhenOff == original && decodedWhenOff == encodedNonPremium),
		ExpectTrue(
			"corrupted localCustomEmoji value falls back safely to false",
			corruptedFallback),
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
		{
			"local_folder_unlocks_and_order",
			&CheckLocalFolderUnlocksAndOrder,
		},
		{
			"local_folder_tags_and_colors",
			&CheckLocalFolderTagsAndColors,
		},
		{
			"local_custom_emoji_gates_and_codec",
			&CheckLocalCustomEmojiGatesAndCodec,
		},
	});
}
