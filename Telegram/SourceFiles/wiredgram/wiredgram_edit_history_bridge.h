/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "ui/text/text_entity.h"
#include "wiredgram/wiredgram_edit_history.h"

class HistoryItem;
struct HistoryMessageEdition;

namespace Window {
class SessionController;
} // namespace Window

namespace WiredGram {

void CaptureEditBeforeOverwrite(
	not_null<const HistoryItem*> item,
	const HistoryMessageEdition &edition,
	const TextWithEntities &nextText,
	TimeId previousEditDate,
	bool isLocalPlaceholder);

void CaptureSavedMediaEditBeforeClear(not_null<const HistoryItem*> item);

[[nodiscard]] bool HasSavedEditHistory(not_null<const HistoryItem*> item);

void OpenEditHistoryViewer(
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item);

} // namespace WiredGram
