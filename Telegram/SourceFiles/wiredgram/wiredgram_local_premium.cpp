/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_local_premium.h"

#include <rpl/distinct_until_changed.h>
#include <rpl/map.h>

#include <algorithm>

namespace WiredGram {
namespace {

constexpr auto kBoostTransfers = QStringView(u"boostTransfers");
constexpr auto kMoreRecentStickers = QStringView(u"moreRecentStickers");
constexpr auto kExtendedRecentLimit = 100;

[[nodiscard]] LocalPremiumConfig ParseLocalPremiumConfig(
		const QJsonObject &section) {
	const auto hideAds = section.value(kHideAdsAndPromosSettingKey);
	return {
		.moreRecentStickers = section.value(kMoreRecentStickers).toBool(),
		.boostTransfers = section.value(kBoostTransfers).toBool(),
		.hideAdsAndPromos = hideAds.isBool()
			? hideAds.toBool()
			: kHideAdsAndPromosDefault,
	};
}

} // namespace

LocalPremiumConfig ReadLocalPremiumConfig(const Settings &settings) {
	return ParseLocalPremiumConfig(
		settings.sectionObject(Settings::Section::LocalPremium));
}

rpl::producer<LocalPremiumConfig> LocalPremiumConfigValue(
		const Settings &settings) {
	return settings.sectionValue(
		Settings::Section::LocalPremium
	) | rpl::map([](const QJsonObject &section) {
		return ParseLocalPremiumConfig(section);
	}) | rpl::distinct_until_changed();
}

bool HideAdsAndPromosEnabled(const Settings &settings) {
	return settings.boolValue(
		Settings::Section::LocalPremium,
		kHideAdsAndPromosSettingKey,
		kHideAdsAndPromosDefault);
}

bool SetHideAdsAndPromosEnabled(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::LocalPremium,
		kHideAdsAndPromosSettingKey.toString(),
		enabled);
}

rpl::producer<bool> HideAdsAndPromosEnabledValue(const Settings &settings) {
	return LocalPremiumConfigValue(
		settings
	) | rpl::map([](const LocalPremiumConfig &config) {
		return config.hideAdsAndPromos;
	}) | rpl::distinct_until_changed();
}

bool SetBoostTransfers(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::LocalPremium,
		kBoostTransfers.toString(),
		enabled);
}

int TransferWindowLimit(
		int nativeLimit,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldApplyLocalPremiumGate(
		status,
		settings.boolValue(Settings::Section::LocalPremium, kBoostTransfers))
		? nativeLimit + nativeLimit / 2
		: nativeLimit;
}

bool SetMoreRecentStickers(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::LocalPremium,
		kMoreRecentStickers.toString(),
		enabled);
}

int LocalRecentStickersLimit(
		int nativeLimit,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldApplyLocalPremiumGate(
		status,
		ReadLocalPremiumConfig(settings).moreRecentStickers)
		? std::max(nativeLimit, kExtendedRecentLimit)
		: nativeLimit;
}

bool RetainNativeServerPremiumBehavior(AuthenticPremiumStatus status) {
	return status.isPremiumReal;
}

bool ShouldApplyLocalPremiumGate(
		AuthenticPremiumStatus status,
		bool localGateEnabled) {
	return !RetainNativeServerPremiumBehavior(status) && localGateEnabled;
}

bool ShouldShowAuthenticPremiumBadge(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &) {
	return status.isPremiumReal;
}

bool ShouldShowAuthenticPremiumBadge(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldShowAuthenticPremiumBadge(
		status,
		ReadLocalPremiumConfig(settings));
}

bool HasAuthenticServerPremiumFeature(
		ServerEnforcedPremiumFeature,
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &) {
	return status.isPremiumReal;
}

bool HasAuthenticServerPremiumFeature(
		ServerEnforcedPremiumFeature feature,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return HasAuthenticServerPremiumFeature(
		feature,
		status,
		ReadLocalPremiumConfig(settings));
}

int ResolveServerEnforcedLimit(
		const ServerPremiumLimitsView &limits,
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &) {
	return limits.resolve(status);
}

int ResolveServerEnforcedLimit(
		const ServerPremiumLimitsView &limits,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ResolveServerEnforcedLimit(
		limits,
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressAdSurface(
		AdPromoSurface surface,
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	switch (surface) {
	case AdPromoSurface::ChannelAndBotInlineSponsored:
	case AdPromoSurface::BotTopBarBanner:
	case AdPromoSurface::VideoPlayerSponsoredOverlay:
	case AdPromoSurface::NewsFeedSponsoredPosts:
	case AdPromoSurface::GlobalSearchSponsoredPeers:
	case AdPromoSurface::ProxyAndPsaPromotedChats:
		return ShouldApplyLocalPremiumGate(status, config.hideAdsAndPromos);
	}
	return false;
}

bool ShouldSuppressAdSurface(
		AdPromoSurface surface,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressAdSurface(
		surface,
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressChannelAndBotInlineSponsored(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		AdPromoSurface::ChannelAndBotInlineSponsored,
		status,
		config);
}

bool ShouldSuppressChannelAndBotInlineSponsored(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressChannelAndBotInlineSponsored(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressBotTopBarBanner(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		AdPromoSurface::BotTopBarBanner,
		status,
		config);
}

bool ShouldSuppressBotTopBarBanner(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressBotTopBarBanner(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressVideoPlayerSponsoredOverlay(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		AdPromoSurface::VideoPlayerSponsoredOverlay,
		status,
		config);
}

bool ShouldSuppressVideoPlayerSponsoredOverlay(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressVideoPlayerSponsoredOverlay(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressNewsFeedSponsoredPosts(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		AdPromoSurface::NewsFeedSponsoredPosts,
		status,
		config);
}

bool ShouldSuppressNewsFeedSponsoredPosts(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressNewsFeedSponsoredPosts(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressGlobalSearchSponsoredPeers(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		AdPromoSurface::GlobalSearchSponsoredPeers,
		status,
		config);
}

bool ShouldSuppressGlobalSearchSponsoredPeers(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressGlobalSearchSponsoredPeers(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldSuppressProxyAndPsaPromotedChats(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		AdPromoSurface::ProxyAndPsaPromotedChats,
		status,
		config);
}

bool ShouldSuppressProxyAndPsaPromotedChats(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldSuppressProxyAndPsaPromotedChats(
		status,
		ReadLocalPremiumConfig(settings));
}

AdPromoSurface SurfaceForAdFetchRpc(AdFetchRpc rpc) {
	switch (rpc) {
	case AdFetchRpc::ChannelOrBotSponsoredMessages:
		return AdPromoSurface::ChannelAndBotInlineSponsored;
	case AdFetchRpc::VideoSponsoredMessages:
		return AdPromoSurface::VideoPlayerSponsoredOverlay;
	case AdFetchRpc::NewsFeedSponsoredMessages:
		return AdPromoSurface::NewsFeedSponsoredPosts;
	case AdFetchRpc::GlobalSearchSponsoredPeers:
		return AdPromoSurface::GlobalSearchSponsoredPeers;
	case AdFetchRpc::PromotedChatDialogEntry:
		return AdPromoSurface::ProxyAndPsaPromotedChats;
	}
	return AdPromoSurface::ChannelAndBotInlineSponsored;
}

bool ShouldShortCircuitAdFetchRpc(
		AdFetchRpc rpc,
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldSuppressAdSurface(
		SurfaceForAdFetchRpc(rpc),
		status,
		config);
}

bool ShouldShortCircuitAdFetchRpc(
		AdFetchRpc rpc,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldShortCircuitAdFetchRpc(
		rpc,
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldDispatchAdFetchRpc(
		AdFetchRpc rpc,
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return !ShouldShortCircuitAdFetchRpc(rpc, status, config);
}

bool ShouldDispatchAdFetchRpc(
		AdFetchRpc rpc,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldDispatchAdFetchRpc(
		rpc,
		status,
		ReadLocalPremiumConfig(settings));
}

} // namespace WiredGram
