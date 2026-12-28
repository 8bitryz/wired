/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QString>
#include <QtCore/QStringView>

#include <rpl/producer.h>

#include <array>
#include <optional>
#include <vector>

namespace WiredGram {

inline constexpr auto kHideAdsAndPromosSettingKey
	= QStringView(u"hideAdsAndPromos");
inline constexpr auto kHideAdsAndPromosDefault = false;

inline constexpr auto kLocalFolderUnlocksSettingKey
	= QStringView(u"localFolderUnlocks");
inline constexpr auto kLocalFolderUnlocksDefault = false;

inline constexpr auto kLocalCustomEmojiSettingKey
	= QStringView(u"localCustomEmoji");
inline constexpr auto kLocalCustomEmojiDefault = false;

inline constexpr auto kLocalFolderOrderSettingKey
	= QStringView(u"localFolderOrder");
inline constexpr auto kLocalFolderTagsEnabledSettingKey
	= QStringView(u"localFolderTagsEnabled");
inline constexpr auto kLocalFolderTagColorsSettingKey
	= QStringView(u"localFolderTagColors");
inline constexpr auto kLocalFolderTagColorCount = 7;

inline constexpr auto kCustomEmojiUrlPrefix
	= QStringView(u"tg://emoji?id=");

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
	bool localFolderUnlocks = kLocalFolderUnlocksDefault;
	bool localCustomEmoji = kLocalCustomEmojiDefault;

	friend inline bool operator==(
		const LocalPremiumConfig &,
		const LocalPremiumConfig &) = default;
};

struct CustomEmojiPeerContext {
	bool isSavedMessages = false;
	bool isAllowedMegagroupSet = false;

	friend inline bool operator==(
		const CustomEmojiPeerContext &,
		const CustomEmojiPeerContext &) = default;
};

enum class LocalCustomEmojiEntityKind : uint8 {
	Other,
	CustomEmoji,
	CustomUrl,
};

struct LocalCustomEmojiEntity {
	LocalCustomEmojiEntityKind kind = LocalCustomEmojiEntityKind::Other;
	int offset = 0;
	int length = 0;
	QString data;

	friend inline bool operator==(
		const LocalCustomEmojiEntity &,
		const LocalCustomEmojiEntity &) = default;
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

[[nodiscard]] bool LocalFolderUnlocksEnabled(
	const Settings &settings = Settings::Global());
bool SetLocalFolderUnlocksEnabled(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] rpl::producer<bool> LocalFolderUnlocksEnabledValue(
	const Settings &settings = Settings::Global());

[[nodiscard]] bool CanReorderAllChatsFolder(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool CanReorderAllChatsFolder(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldPersistLocalFolderOrder(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldPersistLocalFolderOrder(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldDispatchFolderOrderRpc(
	AuthenticPremiumStatus status,
	const std::vector<int32> &order,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldDispatchFolderOrderRpc(
	AuthenticPremiumStatus status,
	const std::vector<int32> &order,
	const Settings &settings = Settings::Global());

[[nodiscard]] std::vector<int32> ReadLocalFolderOrder(
	Settings::AccountId accountId,
	const Settings &settings = Settings::Global());
bool SaveLocalFolderOrder(
	Settings::AccountId accountId,
	const std::vector<int32> &order,
	Settings &settings = Settings::Global());
[[nodiscard]] std::vector<int32> MergeLocalFolderOrder(
	const std::vector<int32> &serverOrder,
	const std::vector<int32> &savedLocalOrder);

[[nodiscard]] bool CanUseLocalFolderTags(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool CanUseLocalFolderTags(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldDispatchFolderTagsRpc(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldDispatchFolderTagsRpc(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ReadLocalFolderTagsEnabled(
	Settings::AccountId accountId,
	const Settings &settings = Settings::Global());
bool SetLocalFolderTagsEnabled(
	Settings::AccountId accountId,
	bool enabled,
	Settings &settings = Settings::Global());

[[nodiscard]] bool ResolveEffectiveFolderTagsEnabled(
	AuthenticPremiumStatus status,
	bool serverTagsEnabled,
	Settings::AccountId accountId,
	const Settings &settings = Settings::Global());

[[nodiscard]] std::optional<int> ReadLocalFolderTagColorOverride(
	Settings::AccountId accountId,
	int32 filterId,
	const Settings &settings = Settings::Global());
bool SetLocalFolderTagColor(
	Settings::AccountId accountId,
	int32 filterId,
	std::optional<uint8> colorIndex,
	Settings &settings = Settings::Global());
[[nodiscard]] std::optional<uint8> ResolveLocalFolderTagColor(
	int32 filterId,
	std::optional<uint8> serverColorIndex,
	Settings::AccountId accountId,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());
[[nodiscard]] bool ShouldStripServerFilterColor(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldStripServerFilterColor(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool LocalCustomEmojiEnabled(
	const Settings &settings = Settings::Global());
bool SetLocalCustomEmojiEnabled(
	bool enabled,
	Settings &settings = Settings::Global());
[[nodiscard]] rpl::producer<bool> LocalCustomEmojiEnabledValue(
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldUnlockLocalCustomEmojiPicker(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldUnlockLocalCustomEmojiPicker(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool CanUseCustomEmojiInPicker(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool CanUseCustomEmojiInPicker(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldEncodeOutgoingCustomEmojiAsLink(
	AuthenticPremiumStatus status,
	CustomEmojiPeerContext peer,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldEncodeOutgoingCustomEmojiAsLink(
	AuthenticPremiumStatus status,
	CustomEmojiPeerContext peer,
	const Settings &settings = Settings::Global());

[[nodiscard]] bool ShouldReconstructLocalCustomEmojiLinks(
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config);
[[nodiscard]] bool ShouldReconstructLocalCustomEmojiLinks(
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global());

[[nodiscard]] QString EncodeCustomEmojiUrl(uint64 documentId);
[[nodiscard]] std::optional<uint64> ParseCustomEmojiUrl(QStringView url);
[[nodiscard]] std::optional<uint64> ParseCustomEmojiIdString(
	QStringView data);

[[nodiscard]] auto EncodeOutgoingCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	CustomEmojiPeerContext peer,
	const LocalPremiumConfig &config)
-> std::vector<LocalCustomEmojiEntity>;
[[nodiscard]] auto EncodeOutgoingCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	CustomEmojiPeerContext peer,
	const Settings &settings = Settings::Global())
-> std::vector<LocalCustomEmojiEntity>;

[[nodiscard]] auto DecodeLocalCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config)
-> std::vector<LocalCustomEmojiEntity>;
[[nodiscard]] auto DecodeLocalCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	const Settings &settings = Settings::Global())
-> std::vector<LocalCustomEmojiEntity>;

} // namespace WiredGram
