/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_deleted_archive_bridge.h"

#include "api/api_common.h"
#include "base/unixtime.h"
#include "chat_helpers/message_field.h"
#include "data/data_document.h"
#include "data/data_forum.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_poll.h"
#include "data/data_saved_messages.h"
#include "data/data_saved_sublist.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/data_channel.h"
#include "data/data_web_page.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_unread_things.h"
#include "history/view/history_view_deleted_archive_section.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_archive_manager.h"
#include "wiredgram/wiredgram_expiring_media.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <unordered_set>

namespace WiredGram {
namespace {

constexpr auto kResurrectSliceLimit = 200;

[[nodiscard]] bool IsValidEntityType(int32 raw) {
	return (raw > int32(EntityType::Invalid))
		&& (raw <= int32(EntityType::FormattedDate));
}

[[nodiscard]] auto ComputeSliceBounds(
		const std::vector<int64> &ids,
		std::optional<int64> rangeFrom,
		std::optional<int64> rangeTill,
		bool atTop,
		bool atBottom)
-> std::pair<std::optional<int64>, std::optional<int64>> {
	auto minId = std::optional<int64>();
	auto maxId = std::optional<int64>();
	if (!atTop) {
		if (rangeFrom && *rangeFrom > 0) {
			minId = *rangeFrom;
		} else if (!ids.empty()) {
			minId = *std::min_element(ids.begin(), ids.end());
		}
	}
	if (!atBottom) {
		if (rangeTill && *rangeTill > 0 && *rangeTill < ServerMaxMsgId.bare) {
			maxId = *rangeTill;
		} else if (!ids.empty()) {
			maxId = *std::max_element(ids.begin(), ids.end());
		}
	}
	return { minId, maxId };
}

void ApplyResurrectedPurges(
		not_null<History*> history,
		const std::vector<int64> &purgeIds,
		MsgId topicRootId) {
	for (const auto rawId : purgeIds) {
		if (rawId > 0) {
			PurgeStaleUnreadTrackers(history, MsgId(rawId), topicRootId);
		}
	}
}

void CleanupLoadedHistoryArchiveItems(
		not_null<Main::Session*> session,
		not_null<History*> history) {
	auto deletedIds = std::vector<FullMsgId>();
	auto expiredIds = std::vector<FullMsgId>();
	for (const auto &block : history->blocks) {
		for (const auto &element : block->messages) {
			const auto item = element->data();
			if (item->isWiredGramDeleted()) {
				deletedIds.push_back(item->fullId());
			} else if (item->isWiredGramExpired()) {
				expiredIds.push_back(item->fullId());
			}
		}
	}
	for (const auto &fullId : deletedIds) {
		if (const auto item = session->data().message(fullId)) {
			if (item->isWiredGramDeleted()) {
				item->destroy();
			}
		}
	}
	for (const auto &fullId : expiredIds) {
		if (const auto item = session->data().message(fullId)) {
			if (item->isWiredGramExpired()) {
				item->clearWiredGramExpired();
				if (item->media() && item->media()->ttlSeconds() > 0) {
					item->clearMediaAsExpired(true);
				} else {
					session->data().destroyMessageWithCacheCleanup(item);
				}
			}
		}
	}
	history->forceFullResize();
}

} // namespace

QByteArray SerializeRawMtpMessage(const MTPMessage &message) {
	auto buffer = mtpBuffer();
	message.write(buffer);
	if (buffer.isEmpty()) {
		return {};
	}
	const auto byteCount = qsizetype(buffer.size()) * qsizetype(sizeof(mtpPrime));
	auto result = QByteArray(byteCount, Qt::Uninitialized);
	std::memcpy(result.data(), buffer.constData(), size_t(byteCount));
	return result;
}

std::optional<MTPMessage> TryDeserializeRawMtpMessage(QByteArrayView bytes) {
	const auto primeSize = qsizetype(sizeof(mtpPrime));
	if (bytes.size() < primeSize || (bytes.size() % primeSize) != 0) {
		return std::nullopt;
	}
	const auto count = int(bytes.size() / primeSize);
	auto buffer = mtpBuffer(count);
	std::memcpy(buffer.data(), bytes.data(), size_t(bytes.size()));

	auto from = static_cast<const mtpPrime*>(buffer.constData());
	const auto end = from + buffer.size();
	auto parsed = MTPMessage();
	if (!parsed.read(from, end) || from != end) {
		return std::nullopt;
	}
	return parsed;
}

bool CanDecodeRawMtpMessage(QByteArrayView bytes) {
	return TryDeserializeRawMtpMessage(bytes).has_value();
}

ArchiveText ToArchiveText(const TextWithEntities &text) {
	auto result = ArchiveText{ .text = text.text };
	result.entities.reserve(size_t(text.entities.size()));
	for (const auto &entity : text.entities) {
		result.entities.push_back(ArchiveTextEntity{
			.type = int32(entity.type()),
			.offset = entity.offset(),
			.length = entity.length(),
			.data = entity.data(),
		});
	}
	return result;
}

TextWithEntities FromArchiveText(const ArchiveText &text) {
	auto result = TextWithEntities{ .text = text.text };
	const auto textLength = int(text.text.size());
	result.entities.reserve(qsizetype(text.entities.size()));
	for (const auto &entity : text.entities) {
		if (!IsValidEntityType(entity.type)) {
			continue;
		}
		auto converted = EntityInText(
			static_cast<EntityType>(entity.type),
			entity.offset,
			entity.length,
			entity.data);
		if (converted.validForText(textLength)) {
			result.entities.push_back(std::move(converted));
		}
	}
	return result;
}

std::pair<ArchivedMediaKind, QString> DescribeMediaFromItem(
		not_null<const HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return { ArchivedMediaKind::None, QString() };
	}
	if (media->photo()) {
		return { ArchivedMediaKind::Photo, u"Photo"_q };
	}
	if (const auto document = media->document()) {
		if (document->sticker()) {
			return { ArchivedMediaKind::Sticker, u"Sticker"_q };
		}
		if (document->isVoiceMessage()) {
			return { ArchivedMediaKind::Voice, u"Voice message"_q };
		}
		if (document->isVideoMessage()) {
			return { ArchivedMediaKind::VideoNote, u"Video message"_q };
		}
		if (document->isAnimation()) {
			return { ArchivedMediaKind::Animation, u"GIF"_q };
		}
		if (document->isVideoFile()) {
			return { ArchivedMediaKind::Video, u"Video"_q };
		}
		if (document->isAudioFile()) {
			return { ArchivedMediaKind::Audio, u"Audio"_q };
		}
		const auto name = document->filename();
		return {
			ArchivedMediaKind::Document,
			name.isEmpty() ? u"File"_q : (u"File: "_q + name),
		};
	}
	if (const auto poll = media->poll()) {
		const auto question = poll->question.text.trimmed();
		return {
			ArchivedMediaKind::Poll,
			question.isEmpty() ? u"Poll"_q : (u"Poll: "_q + question),
		};
	}
	if (const auto webpage = media->webpage()) {
		const auto title = !webpage->title.isEmpty()
			? webpage->title
			: webpage->displayUrl;
		return {
			ArchivedMediaKind::WebPage,
			title.isEmpty() ? u"Web page"_q : title,
		};
	}
	if (media->sharedContact()) {
		return { ArchivedMediaKind::Contact, u"Contact"_q };
	}
	if (media->location()) {
		return { ArchivedMediaKind::Geo, u"Location"_q };
	}
	if (media->storyId()) {
		return { ArchivedMediaKind::Story, u"Story"_q };
	}
	if (const auto invoice = media->invoice()) {
		if (invoice->isPaidMedia) {
			return { ArchivedMediaKind::PaidMedia, u"Paid media"_q };
		}
	}
	if (media->giveawayStart() || media->giveawayResults()) {
		return { ArchivedMediaKind::Giveaway, u"Giveaway"_q };
	}
	if (media->diceGameOutcome()) {
		return { ArchivedMediaKind::Dice, u"Dice"_q };
	}
	return { ArchivedMediaKind::Other, u"Media"_q };
}

BufferedMessage SnapshotLiveItem(
		not_null<const HistoryItem*> item,
		QByteArray rawMtp) {
	const auto [mediaKind, mediaSummary] = DescribeMediaFromItem(item);
	const auto author = item->author();
	const auto from = item->from();
	auto snapshot = BufferedMessage();
	snapshot.meta = ArchivedMessageMetadata{
		.peerId = item->history()->peer->id.value,
		.topicId = item->topicRootId().bare,
		.msgId = item->id.bare,
		.fromId = from->id.value,
		.authorName = author->name(),
		.groupedId = item->groupId().value,
		.sentAt = int64(item->date()),
		.isService = item->isService(),
		.outgoing = item->out(),
		.mediaKind = mediaKind,
		.mediaSummary = mediaSummary,
	};
	snapshot.rawMtp = std::move(rawMtp);
	snapshot.formattedText = ToArchiveText(item->originalText());
	return snapshot;
}

void CaptureIncomingMessage(
		not_null<History*> history,
		not_null<const HistoryItem*> item,
		const MTPMessage &message) {
	if (!item->isRegular()
		|| !IsServerMsgId(item->id)
		|| item->isWiredGramDeleted()) {
		return;
	}
	auto &archive = history->session().wiredgramDeletedArchive();
	const auto isBroadcast = history->peer->isBroadcast();
	if (!archive.shouldArchivePeer(isBroadcast)) {
		return;
	}
	auto rawMtp = SerializeRawMtpMessage(message);
	archive.captureMessage(
		SnapshotLiveItem(item, std::move(rawMtp)),
		isBroadcast);
}

bool TryArchiveAndRetainDeletedItem(
		not_null<HistoryItem*> item,
		bool forceKeepLocally) {
	if (!item->isRegular()
		|| !IsServerMsgId(item->id)
		|| item->isWiredGramDeleted()) {
		return false;
	}
	const auto history = item->history();
	const auto peer = history->peer;
	const auto isBroadcast = peer->isBroadcast();
	auto &archive = history->session().wiredgramDeletedArchive();
	if (!forceKeepLocally && !archive.shouldArchivePeer(isBroadcast)) {
		return false;
	}
	const auto snapshot = SnapshotLiveItem(item);
	const auto status = archive.archiveOnDeletion(
		peer->id.value,
		item->id.bare,
		int64(base::unixtime::now()),
		snapshot,
		isBroadcast,
		forceKeepLocally);
	if (!status && status.error != DbError::NotOpen) {
		return false;
	}
	item->markWiredGramDeleted(true);
	return true;
}

void PurgeStaleUnreadTrackers(
		not_null<History*> history,
		MsgId msgId,
		MsgId topicRootId) {
	if (!IsServerMsgId(msgId)) {
		return;
	}
	history->unreadMentions().erase(msgId);
	history->unreadReactions().erase(msgId);
	history->unreadPollVotes().erase(msgId);
	if (topicRootId) {
		if (const auto topic = history->peer->forumTopicFor(topicRootId)) {
			topic->unreadMentions().erase(msgId);
			topic->unreadReactions().erase(msgId);
			topic->unreadPollVotes().erase(msgId);
		}
	}
	if (const auto item = history->owner().message(history->peer, msgId)) {
		if (const auto topic = item->topic()) {
			topic->unreadMentions().erase(msgId);
			topic->unreadReactions().erase(msgId);
			topic->unreadPollVotes().erase(msgId);
		}
		if (const auto sublist = item->savedSublist()) {
			sublist->unreadReactions().erase(msgId);
		}
	}
}

HistoryItem *ResurrectArchivedItem(
		not_null<History*> history,
		const ResurrectedEntry &entry) {
	const auto msgId = MsgId(entry.message.meta.msgId);
	if (!IsServerMsgId(msgId) || entry.kind == ResurrectionKind::Skipped) {
		return nullptr;
	}
	if (const auto existing = history->owner().message(history->peer, msgId)) {
		if (!existing->isWiredGramDeleted()) {
			existing->markWiredGramDeleted(false);
		}
		return existing;
	}

	if (entry.kind == ResurrectionKind::RawMtp) {
		if (const auto parsed = TryDeserializeRawMtpMessage(
				entry.message.rawMtp)) {
			if (parsed->type() != mtpc_messageEmpty) {
				const auto item = history->addNewMessage(
					msgId,
					*parsed,
					MessageFlags(),
					NewMessageType::Existing);
				item->markWiredGramDeleted(false);
				return item;
			}
		}
	}

	const auto fallback = !entry.fallbackText.empty()
		? entry.fallbackText
		: DeletedMessageArchive::BuildFallbackDisplayText(entry.message);
	if (fallback.empty()) {
		return nullptr;
	}
	auto flags = MessageFlags();
	if (entry.message.meta.outgoing) {
		flags |= MessageFlag::Outgoing;
	}
	if (entry.message.meta.fromId) {
		flags |= MessageFlag::HasFromId;
	}
	auto fields = HistoryItemCommonFields{
		.id = msgId,
		.flags = flags,
		.from = PeerId(entry.message.meta.fromId),
		.replyTo = FullReplyTo{
			.topicRootId = MsgId(entry.message.meta.topicId),
		},
		.date = TimeId(entry.message.meta.sentAt),
		.groupedId = entry.message.meta.groupedId,
	};
	const auto item = history->makeMessage(
		std::move(fields),
		FromArchiveText(fallback),
		MTP_messageMediaEmpty());
	item->markWiredGramDeleted(false);
	return item;
}

void MergeDeletedIntoHistoryIds(
		not_null<History*> history,
		std::vector<MsgId> &messageIds,
		MsgRange noSkipRange) {
	auto &archive = history->session().wiredgramDeletedArchive();
	const auto atTop = (noSkipRange.from <= 1);
	const auto atBottom = (noSkipRange.till >= ServerMaxMsgId);

	auto serverIds = std::vector<int64>();
	serverIds.reserve(messageIds.size());
	for (const auto id : messageIds) {
		if (IsServerMsgId(id)) {
			serverIds.push_back(id.bare);
		}
	}
	const auto [minId, maxId] = ComputeSliceBounds(
		serverIds,
		(noSkipRange.from > 0)
			? std::optional<int64>(noSkipRange.from.bare)
			: std::nullopt,
		(noSkipRange.till > 0)
			? std::optional<int64>(noSkipRange.till.bare)
			: std::nullopt,
		atTop,
		atBottom);

	const auto archived = archive.listArchivedMessages(
		history->peer->id.value,
		std::nullopt,
		minId,
		maxId,
		kResurrectSliceLimit,
		true);
	if (!archived || archived.value.empty()) {
		return;
	}

	const auto merge = DeletedMessageArchive::MergeInlineSlice(
		serverIds,
		archived.value,
		CanDecodeRawMtpMessage);
	ApplyResurrectedPurges(history, merge.staleUnreadPurgeIds, 0);

	auto resurrectedIds = std::unordered_set<int64>();
	for (const auto &entry : merge.resurrected) {
		if (ResurrectArchivedItem(history, entry)) {
			resurrectedIds.insert(entry.message.meta.msgId);
		}
	}
	if (resurrectedIds.empty()) {
		return;
	}

	auto serverSet = std::unordered_set<int64>(
		serverIds.begin(),
		serverIds.end());
	auto merged = std::vector<MsgId>();
	merged.reserve(merge.mergedIds.size());
	for (const auto rawId : merge.mergedIds) {
		if (serverSet.contains(rawId) || resurrectedIds.contains(rawId)) {
			merged.push_back(MsgId(rawId));
		}
	}
	messageIds = std::move(merged);
}

void MergeDeletedIntoCreatedItems(
		not_null<History*> history,
		std::vector<not_null<HistoryItem*>> &items,
		bool atTop,
		bool atBottom) {
	auto &archive = history->session().wiredgramDeletedArchive();
	auto serverIds = std::vector<int64>();
	serverIds.reserve(items.size());
	for (const auto &item : items) {
		if (IsServerMsgId(item->id)) {
			serverIds.push_back(item->id.bare);
		}
	}
	const auto [minId, maxId] = ComputeSliceBounds(
		serverIds,
		std::nullopt,
		std::nullopt,
		atTop,
		atBottom);
	if (!minId && !maxId && !atTop && !atBottom) {
		return;
	}

	const auto archived = archive.listArchivedMessages(
		history->peer->id.value,
		std::nullopt,
		minId,
		maxId,
		kResurrectSliceLimit,
		true);
	if (!archived || archived.value.empty()) {
		return;
	}

	const auto merge = DeletedMessageArchive::MergeInlineSlice(
		serverIds,
		archived.value,
		CanDecodeRawMtpMessage);
	ApplyResurrectedPurges(history, merge.staleUnreadPurgeIds, 0);

	auto addedAny = false;
	for (const auto &entry : merge.resurrected) {
		if (const auto item = ResurrectArchivedItem(history, entry)) {
			if (!item->mainView()) {
				items.push_back(item);
				addedAny = true;
			}
		}
	}
	if (addedAny) {
		std::sort(
			items.begin(),
			items.end(),
			[](not_null<HistoryItem*> a, not_null<HistoryItem*> b) {
				return a->id < b->id;
			});
		items.erase(
			std::unique(items.begin(), items.end()),
			items.end());
	}
}

void MergeDeletedIntoTopicList(
		not_null<History*> history,
		MsgId topicRootId,
		std::vector<MsgId> &descendingIds,
		bool atTop,
		bool atBottom) {
	if (!topicRootId) {
		return;
	}
	auto &archive = history->session().wiredgramDeletedArchive();
	auto serverIds = std::vector<int64>();
	serverIds.reserve(descendingIds.size());
	for (const auto id : descendingIds) {
		if (IsServerMsgId(id)) {
			serverIds.push_back(id.bare);
		}
	}
	const auto [minId, maxId] = ComputeSliceBounds(
		serverIds,
		std::nullopt,
		std::nullopt,
		atTop,
		atBottom);
	if (!minId && !maxId && !atTop && !atBottom) {
		return;
	}

	const auto archived = archive.listArchivedMessages(
		history->peer->id.value,
		topicRootId.bare,
		minId,
		maxId,
		kResurrectSliceLimit,
		true);
	if (!archived || archived.value.empty()) {
		return;
	}

	const auto merge = DeletedMessageArchive::MergeInlineSlice(
		serverIds,
		archived.value,
		CanDecodeRawMtpMessage);
	ApplyResurrectedPurges(history, merge.staleUnreadPurgeIds, topicRootId);

	auto resurrectedIds = std::unordered_set<int64>();
	for (const auto &entry : merge.resurrected) {
		if (const auto item = ResurrectArchivedItem(history, entry)) {
			if (item->inThread(topicRootId)) {
				resurrectedIds.insert(entry.message.meta.msgId);
			}
		}
	}
	if (resurrectedIds.empty()) {
		return;
	}

	auto serverSet = std::unordered_set<int64>(
		serverIds.begin(),
		serverIds.end());
	auto rebuilt = std::vector<MsgId>();
	rebuilt.reserve(merge.mergedIds.size());
	for (auto i = merge.mergedIds.rbegin(); i != merge.mergedIds.rend(); ++i) {
		if (serverSet.contains(*i) || resurrectedIds.contains(*i)) {
			rebuilt.push_back(MsgId(*i));
		}
	}
	descendingIds = std::move(rebuilt);
}

bool ApplyDeletedReplyPseudoQuote(
		not_null<Main::Session*> session,
		Api::SendAction &action,
		TextWithEntities &text) {
	if (!action.replyTo.messageId) {
		return false;
	}
	const auto target = session->data().message(action.replyTo.messageId);
	if (!target || !target->isWiredGramDeleted()) {
		return false;
	}
	const auto topicRootId = action.replyTo.topicRootId
		? action.replyTo.topicRootId
		: target->topicRootId();
	const auto monoforumPeerId = action.replyTo.monoforumPeerId;
	const auto mediaSummary = DescribeMediaFromItem(target).second;
	const auto plan = DeletedMessageArchive::FormatDeletedReplyQuote({
		.targetIsDeleted = true,
		.authorName = target->author()->name(),
		.targetText = ToArchiveText(target->originalText()),
		.mediaSummary = mediaSummary,
		.outgoingText = ToArchiveText(text),
		.boldEntityType = int32(EntityType::Bold),
		.blockquoteEntityType = int32(EntityType::Blockquote),
	});
	if (!plan.stripServerReplyTarget) {
		return false;
	}
	action.replyTo = FullReplyTo{
		.messageId = topicRootId
			? FullMsgId(target->history()->peer->id, topicRootId)
			: FullMsgId(),
		.topicRootId = topicRootId,
		.monoforumPeerId = monoforumPeerId,
	};
	text = FromArchiveText(plan.resultText);
	return true;
}

bool ApplyDeletedReplyPseudoQuote(
		not_null<Main::Session*> session,
		Api::SendAction &action,
		TextWithTags &textWithTags) {
	auto text = TextWithEntities{
		textWithTags.text,
		TextUtilities::ConvertTextTagsToEntities(textWithTags.tags),
	};
	if (!ApplyDeletedReplyPseudoQuote(session, action, text)) {
		return false;
	}
	textWithTags = TextWithTags{
		.text = std::move(text.text),
		.tags = TextUtilities::ConvertEntitiesToTextTags(text.entities),
	};
	return true;
}

void OpenViewDeletedViewer(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		MsgId topicRootId) {
	controller->showSection(
		std::make_shared<HistoryView::DeletedArchiveMemento>(
			peer,
			topicRootId));
}

void EraseArchivedMessages(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer,
		const std::vector<MsgId> &msgIds) {
	auto &deleted = session->wiredgramDeletedArchive();
	auto &expiring = session->wiredgramExpiringMedia();
	const auto peerId = peer->id.value;
	for (const auto msgId : msgIds) {
		if (!IsServerMsgId(msgId)) {
			continue;
		}
		deleted.permanentlyEraseMessage(peerId, msgId.bare);
		if (expiring.hasEntry(peerId, msgId.bare)) {
			expiring.burnMessage(peerId, msgId.bare);
		}
		if (const auto item = session->data().message(peer, msgId)) {
			if (item->isWiredGramDeleted()) {
				item->destroy();
			}
		}
	}
}

bool ClearChatArchive(
		not_null<Main::Session*> session,
		not_null<PeerData*> peer) {
	if (!session->wiredgramArchiveManager().clearChatArchive(peer->id.value)) {
		return false;
	}
	if (const auto history = session->data().historyLoaded(peer)) {
		CleanupLoadedHistoryArchiveItems(session, history);
	}
	return true;
}

bool ClearAllArchive(not_null<Main::Session*> session) {
	if (!session->wiredgramArchiveManager().clearAllArchive()) {
		return false;
	}
	auto histories = std::vector<not_null<History*>>();
	const auto collect = [&](not_null<PeerData*> peer) {
		if (const auto history = session->data().historyLoaded(peer)) {
			histories.push_back(history);
		}
	};
	session->data().enumerateUsers([&](not_null<UserData*> user) {
		collect(user);
	});
	session->data().enumerateGroups([&](not_null<PeerData*> group) {
		collect(group);
	});
	session->data().enumerateBroadcasts([&](not_null<ChannelData*> channel) {
		collect(channel);
	});
	for (const auto &history : histories) {
		CleanupLoadedHistoryArchiveItems(session, history);
	}
	return true;
}

} // namespace WiredGram
