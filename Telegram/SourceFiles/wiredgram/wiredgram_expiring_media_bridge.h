/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_expiring_media.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>

#include <optional>

class HistoryItem;

namespace WiredGram {

[[nodiscard]] QByteArray SerializeRawMtpMedia(const MTPMessageMedia &media);
[[nodiscard]] std::optional<MTPMessageMedia> TryDeserializeRawMtpMedia(
	QByteArrayView bytes);

void CaptureExpiringItemMedia(
	not_null<HistoryItem*> item,
	const MTPMessageMedia *rawMtpMedia = nullptr,
	bool markAsExpired = false);

[[nodiscard]] bool InterceptExpiringMediaBurn(not_null<HistoryItem*> item);
[[nodiscard]] bool InterceptMessageTTLExpiry(not_null<HistoryItem*> item);
[[nodiscard]] bool TryPreserveExpiringItemOnDeletion(
	not_null<HistoryItem*> item);
[[nodiscard]] bool ShouldPreserveIncomingTtlMedia(
	not_null<const HistoryItem*> item);
[[nodiscard]] bool ShouldPreserveMediaOnEdition(
	not_null<HistoryItem*> item,
	const MTPMessageMedia *incomingMedia);
[[nodiscard]] bool TryRestoreExpiredTtlMediaFromArchive(
	not_null<HistoryItem*> item);
void EnsurePreservedExpiringMediaLoaded(
	not_null<HistoryItem*> item);

[[nodiscard]] bool IsExpiredPreservedItem(not_null<const HistoryItem*> item);
[[nodiscard]] bool IsPhotoPreservedInExpiringArchive(
	not_null<const HistoryItem*> item);
[[nodiscard]] bool CanBurnExpiringItem(not_null<const HistoryItem*> item);
void BurnExpiringItem(not_null<HistoryItem*> item);

} // namespace WiredGram
