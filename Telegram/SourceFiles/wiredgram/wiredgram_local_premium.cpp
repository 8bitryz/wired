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
#include <unordered_set>

namespace WiredGram {
namespace {

constexpr auto kBoostTransfers = QStringView(u"boostTransfers");
constexpr auto kMoreRecentStickers = QStringView(u"moreRecentStickers");
constexpr auto kExtendedRecentLimit = 100;
constexpr auto kLocalFolderTagNoColor = -1;

[[nodiscard]] bool ReadBoolField(
		const QJsonObject &section,
		QStringView key,
		bool fallback) {
	const auto value = section.value(key);
	return value.isBool() ? value.toBool() : fallback;
}

[[nodiscard]] LocalPremiumConfig ParseLocalPremiumConfig(
		const QJsonObject &section) {
	return {
		.moreRecentStickers = ReadBoolField(
			section,
			kMoreRecentStickers,
			true),
		.boostTransfers = ReadBoolField(section, kBoostTransfers, true),
		.hideAdsAndPromos = ReadBoolField(
			section,
			kHideAdsAndPromosSettingKey,
			kHideAdsAndPromosDefault),
		.localFolderUnlocks = ReadBoolField(
			section,
			kLocalFolderUnlocksSettingKey,
			kLocalFolderUnlocksDefault),
		.localCustomEmoji = ReadBoolField(
			section,
			kLocalCustomEmojiSettingKey,
			kLocalCustomEmojiDefault),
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
		settings.boolValue(Settings::Section::LocalPremium, kBoostTransfers, true))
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

bool LocalFolderUnlocksEnabled(const Settings &settings) {
	return settings.boolValue(
		Settings::Section::LocalPremium,
		kLocalFolderUnlocksSettingKey,
		kLocalFolderUnlocksDefault);
}

bool SetLocalFolderUnlocksEnabled(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::LocalPremium,
		kLocalFolderUnlocksSettingKey.toString(),
		enabled);
}

rpl::producer<bool> LocalFolderUnlocksEnabledValue(const Settings &settings) {
	return LocalPremiumConfigValue(
		settings
	) | rpl::map([](const LocalPremiumConfig &config) {
		return config.localFolderUnlocks;
	}) | rpl::distinct_until_changed();
}

bool CanReorderAllChatsFolder(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return RetainNativeServerPremiumBehavior(status)
		|| ShouldApplyLocalPremiumGate(status, config.localFolderUnlocks);
}

bool CanReorderAllChatsFolder(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return CanReorderAllChatsFolder(status, ReadLocalPremiumConfig(settings));
}

bool ShouldPersistLocalFolderOrder(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldApplyLocalPremiumGate(status, config.localFolderUnlocks);
}

bool ShouldPersistLocalFolderOrder(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldPersistLocalFolderOrder(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ShouldDispatchFolderOrderRpc(
		AuthenticPremiumStatus status,
		const std::vector<int32> &order,
		const LocalPremiumConfig &) {
	if (RetainNativeServerPremiumBehavior(status)) {
		return true;
	}
	return order.empty() || (order.front() == 0);
}

bool ShouldDispatchFolderOrderRpc(
		AuthenticPremiumStatus status,
		const std::vector<int32> &order,
		const Settings &settings) {
	return ShouldDispatchFolderOrderRpc(
		status,
		order,
		ReadLocalPremiumConfig(settings));
}

std::vector<int32> ReadLocalFolderOrder(
		Settings::AccountId accountId,
		const Settings &settings) {
	const auto raw = settings.accountStringListOverride(
		accountId,
		Settings::Section::LocalPremium,
		kLocalFolderOrderSettingKey);
	if (!raw) {
		return {};
	}
	auto result = std::vector<int32>();
	result.reserve(raw->size());
	auto seen = std::unordered_set<int32>();
	for (const auto &entry : *raw) {
		auto ok = false;
		const auto value = entry.toInt(&ok);
		if (ok && value >= 0 && seen.insert(value).second) {
			result.push_back(int32(value));
		}
	}
	return result;
}

bool SaveLocalFolderOrder(
		Settings::AccountId accountId,
		const std::vector<int32> &order,
		Settings &settings) {
	auto encoded = QStringList();
	encoded.reserve(int(order.size()));
	auto seen = std::unordered_set<int32>();
	for (const auto id : order) {
		if (id >= 0 && seen.insert(id).second) {
			encoded.push_back(QString::number(id));
		}
	}
	return settings.setAccountStringList(
		accountId,
		Settings::Section::LocalPremium,
		kLocalFolderOrderSettingKey.toString(),
		encoded);
}

std::vector<int32> MergeLocalFolderOrder(
		const std::vector<int32> &serverOrder,
		const std::vector<int32> &savedLocalOrder) {
	if (serverOrder.empty() || savedLocalOrder.empty()) {
		return serverOrder;
	}
	auto allowed = std::unordered_set<int32>(
		serverOrder.begin(),
		serverOrder.end());
	auto placed = std::unordered_set<int32>();
	auto merged = std::vector<int32>();
	merged.reserve(serverOrder.size());
	for (const auto id : savedLocalOrder) {
		if (allowed.contains(id) && placed.insert(id).second) {
			merged.push_back(id);
		}
	}
	for (const auto id : serverOrder) {
		if (placed.insert(id).second) {
			merged.push_back(id);
		}
	}
	return merged;
}

bool CanUseLocalFolderTags(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return RetainNativeServerPremiumBehavior(status)
		|| ShouldApplyLocalPremiumGate(status, config.localFolderUnlocks);
}

bool CanUseLocalFolderTags(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return CanUseLocalFolderTags(status, ReadLocalPremiumConfig(settings));
}

bool ShouldDispatchFolderTagsRpc(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &) {
	return RetainNativeServerPremiumBehavior(status);
}

bool ShouldDispatchFolderTagsRpc(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldDispatchFolderTagsRpc(
		status,
		ReadLocalPremiumConfig(settings));
}

bool ReadLocalFolderTagsEnabled(
		Settings::AccountId accountId,
		const Settings &settings) {
	return settings.accountBoolOverride(
		accountId,
		Settings::Section::LocalPremium,
		kLocalFolderTagsEnabledSettingKey).value_or(true);
}

bool SetLocalFolderTagsEnabled(
		Settings::AccountId accountId,
		bool enabled,
		Settings &settings) {
	return settings.setAccountBool(
		accountId,
		Settings::Section::LocalPremium,
		kLocalFolderTagsEnabledSettingKey.toString(),
		enabled);
}

bool ResolveEffectiveFolderTagsEnabled(
		AuthenticPremiumStatus status,
		bool serverTagsEnabled,
		Settings::AccountId accountId,
		const Settings &settings) {
	if (RetainNativeServerPremiumBehavior(status)) {
		return serverTagsEnabled;
	}
	return ShouldApplyLocalPremiumGate(status, LocalFolderUnlocksEnabled(settings))
		? ReadLocalFolderTagsEnabled(accountId, settings)
		: serverTagsEnabled;
}

std::optional<int> ReadLocalFolderTagColorOverride(
		Settings::AccountId accountId,
		int32 filterId,
		const Settings &settings) {
	if (filterId <= 0) {
		return std::nullopt;
	}
	const auto raw = settings.accountValueOverride(
		accountId,
		Settings::Section::LocalPremium,
		kLocalFolderTagColorsSettingKey);
	if (!raw || !raw->isObject()) {
		return std::nullopt;
	}
	const auto map = raw->toObject();
	const auto entry = map.value(QString::number(filterId));
	if (!entry.isDouble()) {
		return std::nullopt;
	}
	const auto value = entry.toInt(kLocalFolderTagNoColor - 1);
	if (value == kLocalFolderTagNoColor
		|| (value >= 0 && value < kLocalFolderTagColorCount)) {
		return value;
	}
	return std::nullopt;
}

bool SetLocalFolderTagColor(
		Settings::AccountId accountId,
		int32 filterId,
		std::optional<uint8> colorIndex,
		Settings &settings) {
	if (filterId <= 0) {
		return false;
	}
	auto map = QJsonObject();
	if (const auto raw = settings.accountValueOverride(
			accountId,
			Settings::Section::LocalPremium,
			kLocalFolderTagColorsSettingKey); raw && raw->isObject()) {
		map = raw->toObject();
	}
	const auto encoded = (colorIndex && (*colorIndex < kLocalFolderTagColorCount))
		? int(*colorIndex)
		: kLocalFolderTagNoColor;
	map.insert(QString::number(filterId), encoded);
	return settings.setAccountValue(
		accountId,
		Settings::Section::LocalPremium,
		kLocalFolderTagColorsSettingKey.toString(),
		map);
}

std::optional<uint8> ResolveLocalFolderTagColor(
		int32 filterId,
		std::optional<uint8> serverColorIndex,
		Settings::AccountId accountId,
		AuthenticPremiumStatus status,
		const Settings &settings) {
	if (filterId <= 0) {
		return std::nullopt;
	}
	if (!ShouldApplyLocalPremiumGate(
			status,
			LocalFolderUnlocksEnabled(settings))) {
		return serverColorIndex;
	}
	if (const auto local = ReadLocalFolderTagColorOverride(
			accountId,
			filterId,
			settings)) {
		return (*local == kLocalFolderTagNoColor)
			? std::nullopt
			: std::make_optional(uint8(*local));
	}
	if (serverColorIndex) {
		return serverColorIndex;
	}
	return uint8(filterId % kLocalFolderTagColorCount);
}

bool ShouldStripServerFilterColor(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldApplyLocalPremiumGate(status, config.localFolderUnlocks);
}

bool ShouldStripServerFilterColor(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldStripServerFilterColor(
		status,
		ReadLocalPremiumConfig(settings));
}

bool LocalCustomEmojiEnabled(const Settings &settings) {
	return settings.boolValue(
		Settings::Section::LocalPremium,
		kLocalCustomEmojiSettingKey,
		kLocalCustomEmojiDefault);
}

bool SetLocalCustomEmojiEnabled(bool enabled, Settings &settings) {
	return settings.setBool(
		Settings::Section::LocalPremium,
		kLocalCustomEmojiSettingKey.toString(),
		enabled);
}

rpl::producer<bool> LocalCustomEmojiEnabledValue(const Settings &settings) {
	return LocalPremiumConfigValue(
		settings
	) | rpl::map([](const LocalPremiumConfig &config) {
		return config.localCustomEmoji;
	}) | rpl::distinct_until_changed();
}

bool ShouldUnlockLocalCustomEmojiPicker(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldApplyLocalPremiumGate(status, config.localCustomEmoji);
}

bool ShouldUnlockLocalCustomEmojiPicker(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldUnlockLocalCustomEmojiPicker(
		status,
		ReadLocalPremiumConfig(settings));
}

bool CanUseCustomEmojiInPicker(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return RetainNativeServerPremiumBehavior(status)
		|| ShouldUnlockLocalCustomEmojiPicker(status, config);
}

bool CanUseCustomEmojiInPicker(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return CanUseCustomEmojiInPicker(status, ReadLocalPremiumConfig(settings));
}

bool ShouldEncodeOutgoingCustomEmojiAsLink(
		AuthenticPremiumStatus status,
		CustomEmojiPeerContext peer,
		const LocalPremiumConfig &config) {
	if (RetainNativeServerPremiumBehavior(status)
		|| peer.isSavedMessages
		|| peer.isAllowedMegagroupSet) {
		return false;
	}
	return ShouldApplyLocalPremiumGate(status, config.localCustomEmoji);
}

bool ShouldEncodeOutgoingCustomEmojiAsLink(
		AuthenticPremiumStatus status,
		CustomEmojiPeerContext peer,
		const Settings &settings) {
	return ShouldEncodeOutgoingCustomEmojiAsLink(
		status,
		peer,
		ReadLocalPremiumConfig(settings));
}

bool ShouldReconstructLocalCustomEmojiLinks(
		AuthenticPremiumStatus status,
		const LocalPremiumConfig &config) {
	return ShouldApplyLocalPremiumGate(status, config.localCustomEmoji);
}

bool ShouldReconstructLocalCustomEmojiLinks(
		AuthenticPremiumStatus status,
		const Settings &settings) {
	return ShouldReconstructLocalCustomEmojiLinks(
		status,
		ReadLocalPremiumConfig(settings));
}

QString EncodeCustomEmojiUrl(uint64 documentId) {
	return documentId
		? (kCustomEmojiUrlPrefix.toString() + QString::number(documentId))
		: QString();
}

std::optional<uint64> ParseCustomEmojiIdString(QStringView data) {
	if (data.isEmpty()) {
		return std::nullopt;
	}
	for (const auto ch : data) {
		if (ch < QChar('0') || ch > QChar('9')) {
			return std::nullopt;
		}
	}
	auto ok = false;
	const auto parsed = data.toULongLong(&ok);
	if (!ok || !parsed) {
		return std::nullopt;
	}
	return parsed;
}

std::optional<uint64> ParseCustomEmojiUrl(QStringView url) {
	if (!url.startsWith(kCustomEmojiUrlPrefix, Qt::CaseInsensitive)) {
		return std::nullopt;
	}
	return ParseCustomEmojiIdString(url.mid(kCustomEmojiUrlPrefix.size()));
}

auto EncodeOutgoingCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	CustomEmojiPeerContext peer,
	const LocalPremiumConfig &config)
-> std::vector<LocalCustomEmojiEntity> {
	if (!ShouldEncodeOutgoingCustomEmojiAsLink(status, peer, config)) {
		return entities;
	}
	for (auto &entity : entities) {
		if (entity.kind != LocalCustomEmojiEntityKind::CustomEmoji
			|| entity.length <= 0) {
			continue;
		}
		if (const auto id = ParseCustomEmojiIdString(entity.data)) {
			entity.kind = LocalCustomEmojiEntityKind::CustomUrl;
			entity.data = EncodeCustomEmojiUrl(*id);
		}
	}
	return entities;
}

auto EncodeOutgoingCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	CustomEmojiPeerContext peer,
	const Settings &settings)
-> std::vector<LocalCustomEmojiEntity> {
	return EncodeOutgoingCustomEmojiEntities(
		std::move(entities),
		status,
		peer,
		ReadLocalPremiumConfig(settings));
}

auto DecodeLocalCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	const LocalPremiumConfig &config)
-> std::vector<LocalCustomEmojiEntity> {
	if (!ShouldReconstructLocalCustomEmojiLinks(status, config)) {
		return entities;
	}
	for (auto &entity : entities) {
		if (entity.kind != LocalCustomEmojiEntityKind::CustomUrl
			|| entity.length <= 0) {
			continue;
		}
		if (const auto id = ParseCustomEmojiUrl(entity.data)) {
			entity.kind = LocalCustomEmojiEntityKind::CustomEmoji;
			entity.data = QString::number(*id);
		}
	}
	return entities;
}

auto DecodeLocalCustomEmojiEntities(
	std::vector<LocalCustomEmojiEntity> entities,
	AuthenticPremiumStatus status,
	const Settings &settings)
-> std::vector<LocalCustomEmojiEntity> {
	return DecodeLocalCustomEmojiEntities(
		std::move(entities),
		status,
		ReadLocalPremiumConfig(settings));
}

} // namespace WiredGram
