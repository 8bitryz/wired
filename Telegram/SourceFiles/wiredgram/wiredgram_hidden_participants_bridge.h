/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_hidden_participants_persistence.h"

namespace Main {
class Session;
} // namespace Main

namespace WiredGram {

HiddenParticipantsHydrationStats HydrateHiddenParticipants(
	not_null<Main::Session*> session,
	const SqlHiddenParticipantsPersistence &persistence);

HiddenParticipantsHydrationStats HydrateHiddenParticipantsChannelForSession(
	not_null<Main::Session*> session,
	const SqlHiddenParticipantsPersistence &persistence,
	uint64 channelId);

} // namespace WiredGram
