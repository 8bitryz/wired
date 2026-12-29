/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_hidden_participants_bridge.h"

#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "ui/text/text_entity.h"

namespace WiredGram {
namespace {

[[nodiscard]] QString SanitizeUsername(const QString &username) {
	auto trimmed = TextUtilities::SingleLine(username).trimmed();
	if (trimmed.startsWith(u'@')) {
		trimmed = trimmed.mid(1);
	}
	return trimmed;
}

[[nodiscard]] HiddenParticipantProfile ProfileFromUser(
		not_null<const UserData*> user) {
	return {
		.accessHash = user->accessHash(),
		.firstName = user->firstName,
		.lastName = user->lastName,
		.username = user->username(),
	};
}

class SessionHiddenParticipantHydrator final
	: public HiddenParticipantUserHydrator {
public:
	explicit SessionHiddenParticipantHydrator(Data::Session &data);

	[[nodiscard]] HiddenParticipantLiveUser inspectUser(
		uint64 userId) const override;
	void hydrateMinimalUser(
		uint64 userId,
		const HiddenParticipantProfile &profile) override;

private:
	Data::Session &_data;

};

SessionHiddenParticipantHydrator::SessionHiddenParticipantHydrator(
	Data::Session &data)
: _data(data) {
}

HiddenParticipantLiveUser SessionHiddenParticipantHydrator::inspectUser(
		uint64 userId) const {
	const auto id = UserId(userId);
	if (const auto loaded = _data.userLoaded(id)) {
		return {
			.state = HiddenParticipantUserLoadState::FullyLoaded,
			.profile = ProfileFromUser(loaded),
		};
	}
	if (const auto minimal = _data.userMinimalLoaded(id)) {
		return {
			.state = HiddenParticipantUserLoadState::MinimalLoaded,
			.profile = ProfileFromUser(minimal),
		};
	}
	return {
		.state = HiddenParticipantUserLoadState::NotLoaded,
	};
}

void SessionHiddenParticipantHydrator::hydrateMinimalUser(
		uint64 userId,
		const HiddenParticipantProfile &profile) {
	if (!IsValidHiddenParticipantAccessHash(profile.accessHash)) {
		return;
	}
	const auto user = _data.user(UserId(userId));
	if (user->isMinimalLoaded()) {
		return;
	}
	if (!user->accessHash()) {
		user->setAccessHash(profile.accessHash);
	}
	const auto cleanUsername = SanitizeUsername(profile.username);
	if (!cleanUsername.isEmpty()) {
		user->setUsername(cleanUsername);
	}
	user->setName(
		TextUtilities::SingleLine(profile.firstName),
		TextUtilities::SingleLine(profile.lastName),
		QString(),
		user->editableUsername());
	user->setLoadedStatus(PeerData::LoadedStatus::Minimal);
}

} // namespace

HiddenParticipantsHydrationStats HydrateHiddenParticipants(
		not_null<Main::Session*> session,
		const SqlHiddenParticipantsPersistence &persistence) {
	auto hydrator = SessionHiddenParticipantHydrator(session->data());
	return HydrateAllHiddenParticipants(
		persistence,
		session->wiredgramHiddenParticipants(),
		hydrator);
}

HiddenParticipantsHydrationStats HydrateHiddenParticipantsChannelForSession(
		not_null<Main::Session*> session,
		const SqlHiddenParticipantsPersistence &persistence,
		uint64 channelId) {
	auto hydrator = SessionHiddenParticipantHydrator(session->data());
	return HydrateHiddenParticipantsChannel(
		channelId,
		persistence,
		session->wiredgramHiddenParticipants(),
		hydrator);
}

} // namespace WiredGram
