/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "data/data_msg_id.h"
#include "ui/text/text_entity.h"
#include "wiredgram/wiredgram_deleted_archive.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>

#include <optional>
#include <utility>
#include <vector>

class History;
class HistoryItem;
class PeerData;
struct TextWithTags;

namespace Api {
struct SendAction;
} // namespace Api

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace WiredGram {

[[nodiscard]] QByteArray SerializeRawMtpMessage(const MTPMessage &message);
[[nodiscard]] std::optional<MTPMessage> TryDeserializeRawMtpMessage(
	QByteArrayView bytes);
[[nodiscard]] bool CanDecodeRawMtpMessage(QByteArrayView bytes);

[[nodiscard]] ArchiveText ToArchiveText(const TextWithEntities &text);
[[nodiscard]] TextWithEntities FromArchiveText(const ArchiveText &text);

[[nodiscard]] std::pair<ArchivedMediaKind, QString> DescribeMediaFromItem(
	not_null<const HistoryItem*> item);
[[nodiscard]] BufferedMessage SnapshotLiveItem(
	not_null<const HistoryItem*> item,
	QByteArray rawMtp = {});

void CaptureIncomingMessage(
	not_null<History*> history,
	not_null<const HistoryItem*> item,
	const MTPMessage &message);

[[nodiscard]] bool TryArchiveAndRetainDeletedItem(
	not_null<HistoryItem*> item,
	bool forceKeepLocally = false);

void PurgeStaleUnreadTrackers(
	not_null<History*> history,
	MsgId msgId,
	MsgId topicRootId = 0);

[[nodiscard]] HistoryItem *ResurrectArchivedItem(
	not_null<History*> history,
	const ResurrectedEntry &entry);

void MergeDeletedIntoHistoryIds(
	not_null<History*> history,
	std::vector<MsgId> &messageIds,
	MsgRange noSkipRange);

void MergeDeletedIntoCreatedItems(
	not_null<History*> history,
	std::vector<not_null<HistoryItem*>> &items,
	bool atTop,
	bool atBottom);

void MergeDeletedIntoTopicList(
	not_null<History*> history,
	MsgId topicRootId,
	std::vector<MsgId> &descendingIds,
	bool atTop,
	bool atBottom);

bool ApplyDeletedReplyPseudoQuote(
	not_null<Main::Session*> session,
	Api::SendAction &action,
	TextWithEntities &text);

bool ApplyDeletedReplyPseudoQuote(
	not_null<Main::Session*> session,
	Api::SendAction &action,
	TextWithTags &textWithTags);

void OpenViewDeletedViewer(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	MsgId topicRootId = 0);

void EraseArchivedMessages(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer,
	const std::vector<MsgId> &msgIds);

[[nodiscard]] bool ClearChatArchive(
	not_null<Main::Session*> session,
	not_null<PeerData*> peer);

[[nodiscard]] bool ClearAllArchive(not_null<Main::Session*> session);

} // namespace WiredGram
