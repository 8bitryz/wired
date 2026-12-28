/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QStringView>

#include <rpl/producer.h>

#include <array>

namespace WiredGram {

inline constexpr auto kHideAdsAndPromosSettingKey
	= QStringView(u"hideAdsAndPromos");
inline constexpr auto kHideAdsAndPromosDefault = false;

inline constexpr auto kAdPromoSurfaceCount = size_t(6);
inline constexpr auto kAdFetchRpcCount = size_t(5);

enum class AdPromoSurface : uint8 {
	ChannelAndBotInlineSponsored,
	BotTopBarBanner,
	VideoPlayerSponsoredOverlay,
	NewsFeedSponsoredPosts,
	GlobalSearchSponsoredPeers,
	ProxyAndPsaPromotedChats,
};

enum class AdFetchRpc : uint8 {
	ChannelOrBotSponsoredMessages,
	VideoSponsoredMessages,
	NewsFeedSponsoredMessages,
	GlobalSearchSponsoredPeers,
	PromotedChatDialogEntry,
};

enum class ServerEnforcedPremiumFeature : uint8 {
	ProfileStarBadge,
	MessageStarBadge,
	UploadSizeLimit,
	CaptionLengthLimit,
	BioLengthLimit,
	PinnedChatsLimit,
	DialogFiltersLimit,
	DialogFilterTagsServerSync,
	ChannelsLimit,
	SavedGifsLimit,
	FavedStickersLimit,
};

struct LocalPremiumConfig {
	bool moreRecentStickers = false;
	bool boostTransfers = false;
	bool hideAdsAndPromos = kHideAdsAndPromosDefault;

	friend inline bool operator==(
		const LocalPremiumConfig &,
		const LocalPremiumConfig &) = default;
};

struct AuthenticPremiumStatus {
	bool isPremiumReal = false;

	friend inline bool operator==(
		const AuthenticPremiumStatus &,
		const AuthenticPremiumStatus &) = default;
};

struct ServerPremiumLimitsView {
	int defaultLimit = 0;
	int premiumLimit = 0;

	[[nodiscard]] constexpr int resolve(
			AuthenticPremiumStatus status) const {
		return status.isPremiumReal ? premiumLimit : defaultLimit;
	}
};

[[nodiscard]] constexpr auto AllAdPromoSurfaces()
-> std::array<AdPromoSurface, kAdPromoSurfaceCount> {
	return {
		AdPromoSurface::ChannelAndBotInlineSponsored,
		AdPromoSurface::BotTopBarBanner,
		AdPromoSurface::VideoPlayerSponsoredOverlay,
		AdPromoSurface::NewsFeedSponsoredPosts,
		AdPromoSurface::GlobalSearchSponsoredPeers,
		AdPromoSurface::ProxyAndPsaPromotedChats,
	};
}

[[nodiscard]] constexpr auto AllAdFetchRpcs()
-> std::array<AdFetchRpc, kAdFetchRpcCount> {
	return {
		AdFetchRpc::ChannelOrBotSponsoredMessages,
		AdFetchRpc::VideoSponsoredMessages,
		AdFetchRpc::NewsFeedSponsoredMessages,
		AdFetchRpc::GlobalSearchSponsoredPeers,
		AdFetchRpc::PromotedChatDialogEntry,
	};
}

[[nodiscard]] LocalPremiumConfig ReadLocalPremiumConfig(
	const Settings &settings = Settings::Global());
[[nodiscard]] rpl::producer<LocalPremiumConfig> LocalPremiumConfigValue(
	const Settings &settings = Settings::Global());

[[nodiscard]] bool HideAdsAndPromosEnabled(
	const Settings &settings = Settings::Global());
bool SetHideAdsAndPromosEnabled(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] rpl::producer<bool> HideAdsAndPromosEnabledValue(
	const Settings &settings = Settings::Global());

bool SetBoostTransfers(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] int TransferWindowLimit(
	int nativeLimit,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

bool SetMoreRecentStickers(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] int LocalRecentStickersLimit(
	int nativeLimit,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool RetainNativeServerPremiumBehavior(
	AuthenticPremiumStatus status);
[[nodiscard]] bool ShouldApplyLocalPremiumGate(
	AuthenticPremiumStatus status,
	bool localGateEnabled);

[[nodiscard]] bool ShouldShowAuthenticPremiumBadge(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldShowAuthenticPremiumBadge(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool HasAuthenticServerPremiumFeature(
	ServerEnforcedPremiumFeature feature,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool HasAuthenticServerPremiumFeature(
	ServerEnforcedPremiumFeature feature,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] int ResolveServerEnforcedLimit(
	const ServerPremiumLimitsView &limits,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] int ResolveServerEnforcedLimit(
	const ServerPremiumLimitsView &limits,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressAdSurface(
	AdPromoSurface surface,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressAdSurface(
	AdPromoSurface surface,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressChannelAndBotInlineSponsored(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressChannelAndBotInlineSponsored(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressBotTopBarBanner(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressBotTopBarBanner(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressVideoPlayerSponsoredOverlay(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressVideoPlayerSponsoredOverlay(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressNewsFeedSponsoredPosts(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressNewsFeedSponsoredPosts(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressGlobalSearchSponsoredPeers(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressGlobalSearchSponsoredPeers(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldSuppressProxyAndPsaPromotedChats(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldSuppressProxyAndPsaPromotedChats(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] AdPromoSurface SurfaceForAdFetchRpc(AdFetchRpc rpc);

[[nodiscard]] bool ShouldShortCircuitAdFetchRpc(
	AdFetchRpc rpc,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldShortCircuitAdFetchRpc(
	AdFetchRpc rpc,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldDispatchAdFetchRpc(
	AdFetchRpc rpc,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldDispatchAdFetchRpc(
	AdFetchRpc rpc,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

} // namespace WiredGram
