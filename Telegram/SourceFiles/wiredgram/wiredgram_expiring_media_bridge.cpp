/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_expiring_media_bridge.h"

#include "base/unixtime.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "storage/cache/storage_cache_database.h"
#include "ui/image/image.h"
#include "ui/image/image_prepare.h"

#include <QtCore/QBuffer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

#include <cstring>

namespace WiredGram {
namespace {

[[nodiscard]] ExpiringMediaKind ClassifyItemMediaKind(
		not_null<const HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return ExpiringMediaKind::None;
	}
	if (media->photo()) {
		return ExpiringMediaKind::Photo;
	}
	if (const auto document = media->document()) {
		if (document->isVideoMessage()) {
			return ExpiringMediaKind::VideoNote;
		}
		if (document->isVoiceMessage()) {
			return ExpiringMediaKind::Voice;
		}
		if (document->isVideoFile()) {
			return ExpiringMediaKind::Video;
		}
		return ExpiringMediaKind::Document;
	}
	return ExpiringMediaKind::Other;
}

[[nodiscard]] ExpiringMediaMetadata BuildItemMetadata(
		not_null<const HistoryItem*> item,
		const MTPMessageMedia *rawMtpMedia,
		bool markAsExpired,
		int64 nowSeconds) {
	const auto history = item->history();
	const auto media = item->media();
	auto meta = ExpiringMediaMetadata{
		.peerId = history->peer->id.value,
		.topicId = item->topicRootId().bare,
		.msgId = item->id.bare,
		.mediaKind = ClassifyItemMediaKind(item),
		.ttlSeconds = media ? int64(media->ttlSeconds()) : int64(0),
		.storedAt = nowSeconds,
		.lastAccessedAt = nowSeconds,
		.expired = markAsExpired || item->isWiredGramExpired(),
		.expiredAt = (markAsExpired || item->isWiredGramExpired())
			? nowSeconds
			: int64(0),
	};
	if (media) {
		if (const auto photo = media->photo()) {
			meta.mimeType = u"image/jpeg"_q;
			meta.fileName = u"photo_%1.jpg"_q.arg(photo->id);
		} else if (const auto document = media->document()) {
			meta.mimeType = document->mimeString();
			meta.fileName = document->filename();
		}
	}
	if (rawMtpMedia) {
		meta.rawMtpMedia = SerializeRawMtpMedia(*rawMtpMedia);
	}
	return meta;
}

[[nodiscard]] QByteArray ExtractSyncPhotoBytes(not_null<PhotoData*> photo) {
	const auto active = photo->activeMediaView();
	if (!active) {
		return {};
	}
	const auto bytes = active->imageBytes(Data::PhotoSize::Large);
	if (!bytes.isEmpty()) {
		return bytes;
	}
	if (const auto image = active->image(Data::PhotoSize::Large)) {
		auto encoded = QByteArray();
		auto buffer = QBuffer(&encoded);
		if (buffer.open(QIODevice::WriteOnly)
			&& image->original().save(&buffer, "JPEG", 92)) {
			return encoded;
		}
	}
	return {};
}

[[nodiscard]] QByteArray ExtractSyncDocumentBytes(
		not_null<DocumentData*> document) {
	if (document->size > ExpiringMediaArchive::kMaxFileBytes) {
		return {};
	}
	if (const auto active = document->activeMediaView()) {
		const auto bytes = active->bytes();
		if (!bytes.isEmpty()) {
			return bytes;
		}
	}
	const auto path = document->filepath(true);
	if (path.isEmpty()) {
		return {};
	}
	const auto info = QFileInfo(path);
	if (!info.exists()
		|| info.size() <= 0
		|| info.size() > ExpiringMediaArchive::kMaxFileBytes) {
		return {};
	}
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	return file.readAll();
}

void ScheduleAsyncCacheCapture(
		not_null<HistoryItem*> item,
		ExpiringMediaMetadata meta) {
	const auto media = item->media();
	if (!media) {
		return;
	}
	auto key = Storage::Cache::Key();
	if (const auto photo = media->photo()) {
		key = photo->location(Data::PhotoSize::Large).file().cacheKey();
	} else if (const auto document = media->document()) {
		if (document->size <= ExpiringMediaArchive::kMaxFileBytes) {
			key = document->cacheKey();
		}
	}
	if (!key) {
		return;
	}
	const auto weak = base::make_weak(&item->history()->session());
	item->history()->owner().cache().get(key, [
		weak,
		meta = std::move(meta)
	](QByteArray &&value) mutable {
		if (value.isEmpty()
			|| value.size() > ExpiringMediaArchive::kMaxFileBytes) {
			return;
		}
		crl::on_main(weak, [
			weak,
			meta = std::move(meta),
			value = std::move(value)
		] {
			auto &archive = weak->wiredgramExpiringMedia();
			if (archive.hasEntry(meta.peerId, meta.msgId)
				&& !archive.hasBlob(meta.peerId, meta.msgId)) {
				archive.storeMedia(meta, value, base::unixtime::now());
			}
		});
	});
}

[[nodiscard]] bool IsEmptyOrExpiredTtlMedia(const MTPMessageMedia &media) {
	return media.match([](const MTPDmessageMediaEmpty &) {
		return true;
	}, [](const MTPDmessageMediaPhoto &data) {
		return !data.vphoto();
	}, [](const MTPDmessageMediaDocument &data) {
		return !data.vdocument();
	}, [](const auto &) {
		return false;
	});
}

} // namespace

QByteArray SerializeRawMtpMedia(const MTPMessageMedia &media) {
	auto buffer = mtpBuffer();
	media.write(buffer);
	if (buffer.isEmpty()) {
		return {};
	}
	const auto byteCount = qsizetype(buffer.size())
		* qsizetype(sizeof(mtpPrime));
	auto result = QByteArray(byteCount, Qt::Uninitialized);
	std::memcpy(result.data(), buffer.constData(), size_t(byteCount));
	return result;
}

std::optional<MTPMessageMedia> TryDeserializeRawMtpMedia(
		QByteArrayView bytes) {
	const auto primeSize = qsizetype(sizeof(mtpPrime));
	if (bytes.size() < primeSize || (bytes.size() % primeSize) != 0) {
		return std::nullopt;
	}
	const auto count = int(bytes.size() / primeSize);
	auto buffer = mtpBuffer(count);
	std::memcpy(buffer.data(), bytes.data(), size_t(bytes.size()));

	auto from = static_cast<const mtpPrime*>(buffer.constData());
	const auto end = from + buffer.size();
	auto parsed = MTPMessageMedia();
	if (!parsed.read(from, end) || from != end) {
		return std::nullopt;
	}
	return parsed;
}

void CaptureExpiringItemMedia(
		not_null<HistoryItem*> item,
		const MTPMessageMedia *rawMtpMedia,
		bool markAsExpired) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return;
	}
	auto &archive = item->history()->session().wiredgramExpiringMedia();
	if (!archive.saveExpiringMedia()) {
		return;
	}
	const auto now = int64(base::unixtime::now());
	const auto meta = BuildItemMetadata(item, rawMtpMedia, markAsExpired, now);

	auto bytes = QByteArray();
	if (const auto media = item->media()) {
		if (const auto photo = media->photo()) {
			bytes = ExtractSyncPhotoBytes(photo);
		} else if (const auto document = media->document()) {
			bytes = ExtractSyncDocumentBytes(document);
		}
	}

	if (!bytes.isEmpty()
		&& int64(bytes.size()) <= archive.limits().maxFileBytes) {
		archive.storeMedia(meta, bytes, now);
		return;
	}

	if (markAsExpired) {
		archive.markExpired(meta.peerId, meta.msgId, now, meta);
	} else if (rawMtpMedia || !archive.hasEntry(meta.peerId, meta.msgId)) {
		archive.storeMedia(meta, {}, now);
	}

	if (!archive.hasBlob(meta.peerId, meta.msgId)) {
		ScheduleAsyncCacheCapture(item, meta);
	}
}

bool InterceptExpiringMediaBurn(not_null<HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	auto &archive = item->history()->session().wiredgramExpiringMedia();
	if (!archive.saveExpiringMedia() && !archive.hasEntry(peerId, msgId)) {
		return false;
	}
	item->markWiredGramExpired();
	if (archive.saveExpiringMedia()) {
		CaptureExpiringItemMedia(item, nullptr, true);
	} else {
		archive.markExpired(peerId, msgId, int64(base::unixtime::now()));
	}
	item->history()->owner().requestItemResize(item);
	item->history()->owner().requestItemRepaint(item);
	return true;
}

bool InterceptMessageTTLExpiry(not_null<HistoryItem*> item) {
	if (!InterceptExpiringMediaBurn(item)) {
		return false;
	}
	item->disarmTTLForPreservation();
	return true;
}

bool TryPreserveExpiringItemOnDeletion(not_null<HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	auto &archive = item->history()->session().wiredgramExpiringMedia();
	const auto hasTtl = (item->ttlDestroyAt() > 0)
		|| (item->media() && item->media()->ttlSeconds() > 0)
		|| item->isWiredGramExpired()
		|| archive.hasEntry(peerId, msgId);
	return hasTtl && InterceptMessageTTLExpiry(item);
}

bool ShouldPreserveIncomingTtlMedia(not_null<const HistoryItem*> item) {
	if (!IsServerMsgId(item->id)) {
		return false;
	}
	const auto &archive = item->history()->session().wiredgramExpiringMedia();
	return archive.saveExpiringMedia()
		|| archive.hasEntry(item->history()->peer->id.value, item->id.bare);
}

bool ShouldPreserveMediaOnEdition(
		not_null<HistoryItem*> item,
		const MTPMessageMedia *incomingMedia) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	const auto currentMedia = item->media();
	if (!currentMedia) {
		return false;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	auto &archive = item->history()->session().wiredgramExpiringMedia();
	const auto isExpiring = (currentMedia->ttlSeconds() > 0)
		|| item->isWiredGramExpired()
		|| archive.hasEntry(peerId, msgId);
	if (!isExpiring) {
		return false;
	}
	if (!archive.saveExpiringMedia() && !archive.hasEntry(peerId, msgId)) {
		return false;
	}
	if (!incomingMedia || !IsEmptyOrExpiredTtlMedia(*incomingMedia)) {
		return false;
	}
	return InterceptExpiringMediaBurn(item);
}

bool TryRestoreExpiredTtlMediaFromArchive(not_null<HistoryItem*> item) {
	if (!IsServerMsgId(item->id)) {
		return false;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	const auto &archive = item->history()->session().wiredgramExpiringMedia();
	if (!archive.hasEntry(peerId, msgId)) {
		return false;
	}
	const auto found = archive.findMetadata(peerId, msgId);
	if (!found || found.value.rawMtpMedia.isEmpty()) {
		return false;
	}
	const auto mtpMedia = TryDeserializeRawMtpMedia(found.value.rawMtpMedia);
	if (!mtpMedia) {
		return false;
	}
	auto created = HistoryItem::CreateMedia(item, *mtpMedia);
	if (!created) {
		return false;
	}
	item->overrideMedia(std::move(created));
	item->markWiredGramExpired();
	EnsurePreservedExpiringMediaLoaded(item);
	return true;
}

void EnsurePreservedExpiringMediaLoaded(not_null<HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return;
	}
	const auto media = item->media();
	if (!media) {
		return;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	const auto &archive = item->history()->session().wiredgramExpiringMedia();
	if (!archive.hasBlob(peerId, msgId)) {
		return;
	}

	if (const auto photo = media->photo()) {
		const auto active = photo->activeMediaView();
		if (active && active->loaded()) {
			return;
		}
		const auto read = archive.readMedia(
			peerId,
			msgId,
			int64(base::unixtime::now()),
			true);
		if (!read || read.mediaBytes.isEmpty()) {
			return;
		}
		auto image = Images::Read({ .content = read.mediaBytes }).image;
		if (image.isNull()) {
			return;
		}
		auto view = photo->createMediaView();
		view->set(
			Data::PhotoSize::Large,
			Data::PhotoSize::Large,
			std::move(image),
			read.mediaBytes);
		photo->owner().keepAlive(std::move(view));
		return;
	}

	if (const auto document = media->document()) {
		const auto active = document->activeMediaView();
		if (active && active->loaded()) {
			return;
		}
		const auto read = archive.readMedia(
			peerId,
			msgId,
			int64(base::unixtime::now()),
			true);
		if (!read || read.mediaBytes.isEmpty()) {
			return;
		}
		auto view = document->createMediaView();
		view->setBytes(read.mediaBytes);
		document->owner().keepAlive(std::move(view));
		return;
	}
}

bool IsExpiredPreservedItem(not_null<const HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	if (item->isWiredGramExpired()) {
		return true;
	}
	const auto &archive = item->history()->session().wiredgramExpiringMedia();
	return archive.isExpired(item->history()->peer->id.value, item->id.bare);
}

bool IsPhotoPreservedInExpiringArchive(not_null<const HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	const auto &archive = item->history()->session().wiredgramExpiringMedia();
	return item->isWiredGramExpired()
		|| archive.hasEntry(peerId, msgId)
		|| (archive.saveExpiringMedia()
			&& item->media()
			&& item->media()->ttlSeconds() > 0);
}

bool CanBurnExpiringItem(not_null<const HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	const auto peerId = item->history()->peer->id.value;
	const auto msgId = item->id.bare;
	const auto &archive = item->history()->session().wiredgramExpiringMedia();
	if (item->isWiredGramExpired() || archive.hasEntry(peerId, msgId)) {
		return true;
	}
	return archive.saveExpiringMedia()
		&& item->media()
		&& (item->media()->ttlSeconds() > 0);
}

void BurnExpiringItem(not_null<HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return;
	}
	const auto history = item->history();
	const auto peerId = history->peer->id.value;
	const auto msgId = item->id.bare;
	auto &archive = history->session().wiredgramExpiringMedia();

	const auto wasExpiredAutoDelete = item->isWiredGramExpired()
		&& (!item->media() || !item->media()->ttlSeconds());
	const auto hasTtlMedia = item->media() && (item->media()->ttlSeconds() > 0);

	if (!archive.burnMessage(peerId, msgId)) {
		return;
	}
	item->clearWiredGramExpired();

	if (hasTtlMedia) {
		item->clearMediaAsExpired(true);
		history->owner().requestItemResize(item);
		history->owner().requestItemRepaint(item);
		return;
	}

	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			document->clearLocalCache();
		} else if (const auto photo = media->photo()) {
			photo->clearLocalCache();
		}
	}
	if (wasExpiredAutoDelete) {
		history->owner().destroyMessageWithCacheCleanup(item);
	} else {
		history->owner().requestItemResize(item);
		history->owner().requestItemRepaint(item);
	}
}

} // namespace WiredGram
