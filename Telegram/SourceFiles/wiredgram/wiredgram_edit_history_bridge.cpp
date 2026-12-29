/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_edit_history_bridge.h"

#include "base/unixtime.h"
#include "data/data_peer.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "history/history_item_edition.h"
#include "history/view/history_view_edit_history_section.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"
#include "wiredgram/wiredgram_deleted_archive_bridge.h"

#include <memory>

namespace WiredGram {

void CaptureEditBeforeOverwrite(
		not_null<const HistoryItem*> item,
		const HistoryMessageEdition &edition,
		const TextWithEntities &nextText,
		TimeId previousEditDate,
		bool isLocalPlaceholder) {
	if (!item->isRegular()
		|| !IsServerMsgId(item->id)
		|| item->isWiredGramDeleted()) {
		return;
	}
	const auto history = item->history();
	const auto peer = history->peer;
	const auto isBroadcast = peer->isBroadcast();
	auto &archive = history->session().wiredgramEditHistory();
	if (!archive.shouldCapturePeer(isBroadcast)) {
		return;
	}

	auto input = EditCaptureInput();
	input.meta = EditRevisionMetadata{
		.peerId = peer->id.value,
		.topicId = item->topicRootId().bare,
		.msgId = item->id.bare,
		.fromId = item->from()->id.value,
		.authorName = item->author()->name(),
		.outgoing = item->out(),
	};
	input.previousText = ToArchiveText(item->originalText());
	input.nextText = ToArchiveText(nextText);
	input.previousEditDate = int64(previousEditDate);
	input.capturedAt = int64(base::unixtime::now());
	input.isBroadcastChannel = isBroadcast;
	input.isEditHide = edition.isEditHide;
	input.isTtlCoveredMedia = item->isTtlCoveredMedia();
	input.isServiceMessage = item->isService();
	input.isLocalPlaceholder = isLocalPlaceholder;
	archive.captureEdit(input);
}

void CaptureSavedMediaEditBeforeClear(not_null<const HistoryItem*> item) {
	if (!item->isRegular()
		|| !IsServerMsgId(item->id)
		|| item->isWiredGramDeleted()) {
		return;
	}
	const auto saved = item->Get<HistoryMessageSavedMediaData>();
	if (!saved) {
		return;
	}
	const auto history = item->history();
	const auto peer = history->peer;
	const auto isBroadcast = peer->isBroadcast();
	auto &archive = history->session().wiredgramEditHistory();
	if (!archive.shouldCapturePeer(isBroadcast)) {
		return;
	}

	const auto edited = item->Get<HistoryMessageEdited>();
	const auto previousEditDate = (edited && edited->date > 0)
		? edited->date
		: item->date();

	auto input = EditCaptureInput();
	input.meta = EditRevisionMetadata{
		.peerId = peer->id.value,
		.topicId = item->topicRootId().bare,
		.msgId = item->id.bare,
		.fromId = item->from()->id.value,
		.authorName = item->author()->name(),
		.outgoing = item->out(),
	};
	input.previousText = ToArchiveText(saved->text);
	input.nextText = ToArchiveText(item->originalText());
	input.previousEditDate = int64(previousEditDate);
	input.capturedAt = int64(base::unixtime::now());
	input.isBroadcastChannel = isBroadcast;
	input.isEditHide = item->hideEditedBadge();
	input.isTtlCoveredMedia = item->isTtlCoveredMedia();
	input.isServiceMessage = item->isService();
	input.isLocalPlaceholder = false;
	archive.captureEdit(input);
}

bool HasSavedEditHistory(not_null<const HistoryItem*> item) {
	if (!item->isRegular() || !IsServerMsgId(item->id)) {
		return false;
	}
	const auto history = item->history();
	return history->session().wiredgramEditHistory().hasRevisions(
		history->peer->id.value,
		item->id.bare,
		int64(base::unixtime::now()));
}

void OpenEditHistoryViewer(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (!HasSavedEditHistory(item)) {
		return;
	}
	controller->showSection(
		std::make_shared<HistoryView::EditHistoryMemento>(
			item->history()->peer,
			item->id));
}

} // namespace WiredGram
