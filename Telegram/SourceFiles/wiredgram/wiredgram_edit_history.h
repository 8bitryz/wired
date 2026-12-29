/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"
#include "wiredgram/wiredgram_deleted_archive.h"
#include "wiredgram/wiredgram_local_database.h"
#include "wiredgram/wiredgram_settings.h"

#include <QtCore/QByteArray>
#include <QtCore/QByteArrayView>
#include <QtCore/QString>
#include <QtCore/QStringView>

#include <rpl/event_stream.h>
#include <rpl/lifetime.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace WiredGram {

enum class EditedMarkStyle : uint8 {
	Text,
	Icon,
};

struct EditHistorySettings {
	bool saveEditHistory = false;
	bool includeChannels = false;
	EditedMarkStyle editedMarkStyle = EditedMarkStyle::Text;
	QString editedMark;
	int retentionDays = 0;

	friend inline bool operator==(
		const EditHistorySettings &,
		const EditHistorySettings &) = default;
};

struct EditRevisionMetadata {
	uint64 peerId = 0;
	int64 topicId = 0;
	int64 msgId = 0;
	uint64 fromId = 0;
	QString authorName;
	bool outgoing = false;

	friend inline bool operator==(
		const EditRevisionMetadata &,
		const EditRevisionMetadata &) = default;
};

struct EditCaptureInput {
	EditRevisionMetadata meta;
	ArchiveText previousText;
	ArchiveText nextText;
	int64 previousEditDate = 0;
	int64 capturedAt = 0;
	bool isBroadcastChannel = false;
	bool isEditHide = false;
	bool isTtlCoveredMedia = false;
	bool isServiceMessage = false;
	bool isLocalPlaceholder = false;
};

struct SavedEditRevision {
	int64 id = 0;
	EditRevisionMetadata meta;
	int64 editDate = 0;
	int64 capturedAt = 0;
	ArchiveText formattedText;

	friend inline bool operator==(
		const SavedEditRevision &,
		const SavedEditRevision &) = default;
};

enum class EditCaptureOutcome : uint8 {
	Saved,
	Disabled,
	ExcludedChannel,
	ExcludedPrivacy,
	IgnoredSilentEdit,
	IgnoredEmptyText,
	IgnoredUnchanged,
	IgnoredDuplicate,
	DatabaseError,
};

struct EditCaptureResult {
	EditCaptureOutcome outcome = EditCaptureOutcome::Disabled;
	int64 revisionId = 0;
	DbStatus status;

	[[nodiscard]] bool saved() const {
		return outcome == EditCaptureOutcome::Saved;
	}
};

class EditHistoryArchive final {
public:
	static constexpr auto kSecondsPerDay = int64(86400);

	[[nodiscard]] static QString DefaultEditedMark();
	[[nodiscard]] static QString SaveEditHistoryKey();
	[[nodiscard]] static QString EditedMarkStyleKey();
	[[nodiscard]] static QString EditedMarkKey();

	[[nodiscard]] static QString SerializeEditedMarkStyle(
		EditedMarkStyle style);
	[[nodiscard]] static EditedMarkStyle ParseEditedMarkStyle(
		QStringView value);
	[[nodiscard]] static int64 RetentionCutoff(
		int64 nowSeconds,
		int retentionDays);

	[[nodiscard]] static QByteArray SerializeRevisionPayload(
		const SavedEditRevision &revision);
	[[nodiscard]] static auto DeserializeRevisionPayload(
		QByteArrayView bytes,
		int64 id,
		uint64 peerId,
		int64 topicId,
		int64 msgId,
		int64 editDate,
		int64 capturedAt)
	-> std::optional<SavedEditRevision>;

	[[nodiscard]] static auto FilterRevisionsByQuery(
		const std::vector<SavedEditRevision> &revisions,
		const QString &query)
	-> std::vector<SavedEditRevision>;

	explicit EditHistoryArchive(
		Settings &settings,
		Settings::AccountId accountId = 0,
		LocalDatabase *database = nullptr);
	EditHistoryArchive(const EditHistoryArchive &) = delete;
	EditHistoryArchive &operator=(const EditHistoryArchive &) = delete;

	[[nodiscard]] Settings::AccountId accountId() const;
	void setDatabase(LocalDatabase *database);
	[[nodiscard]] LocalDatabase *database() const;
	void reloadFromDatabase();
	void clearLocalState();

	[[nodiscard]] EditHistorySettings settings() const;
	[[nodiscard]] rpl::producer<EditHistorySettings> settingsValue() const;

	[[nodiscard]] bool saveEditHistory() const;
	[[nodiscard]] rpl::producer<bool> saveEditHistoryValue() const;
	bool setSaveEditHistory(bool enabled);

	[[nodiscard]] bool includeChannels() const;
	[[nodiscard]] rpl::producer<bool> includeChannelsValue() const;
	bool setIncludeChannels(bool enabled);

	[[nodiscard]] EditedMarkStyle editedMarkStyle() const;
	[[nodiscard]] rpl::producer<EditedMarkStyle> editedMarkStyleValue() const;
	bool setEditedMarkStyle(EditedMarkStyle style);

	[[nodiscard]] QString editedMark() const;
	[[nodiscard]] rpl::producer<QString> editedMarkValue() const;
	bool setEditedMark(const QString &mark);

	[[nodiscard]] int retentionDays() const;
	[[nodiscard]] rpl::producer<int> retentionDaysValue() const;
	bool setRetentionDays(int days);

	[[nodiscard]] rpl::producer<> markConfigChanges() const;
	[[nodiscard]] auto revisionsChanged() const
	-> rpl::producer<std::pair<uint64, int64>>;

	[[nodiscard]] bool shouldCapturePeer(ArchivePeerKind kind) const;
	[[nodiscard]] bool shouldCapturePeer(bool isBroadcastChannel) const;

	EditCaptureResult captureEdit(const EditCaptureInput &input);

	[[nodiscard]] bool hasRevisions(
		uint64 peerId,
		int64 msgId,
		int64 nowSeconds = 0) const;
	[[nodiscard]] auto listRevisions(
		uint64 peerId,
		int64 msgId,
		int64 nowSeconds = 0,
		int limit = 200) const
	-> DbResult<std::vector<SavedEditRevision>>;

	DbResult<int> pruneExpired(int64 nowSeconds);
	DbStatus deleteRevisionsForMessage(uint64 peerId, int64 msgId);
	DbStatus deleteRevisionsForPeer(uint64 peerId);
	DbStatus deleteAllRevisions();
	[[nodiscard]] DbResult<int64> countRevisions(
		std::optional<uint64> peerId = std::nullopt,
		std::optional<int64> msgId = std::nullopt) const;

	[[nodiscard]] auto cachedEditedMessages() const
	-> std::vector<std::pair<uint64, int64>>;

private:
	struct PeerIndexCache {
		int64 minCapturedAt = 0;
		int64 loadedAt = 0;
		std::unordered_set<int64> msgIds;
	};

	[[nodiscard]] EditHistorySettings computeSettings() const;
	void refreshFromSettings();
	void invalidatePeerCache();
	void ensurePeerCacheLoaded(uint64 peerId, int64 nowSeconds) const;

	Settings &_settings;
	const Settings::AccountId _accountId = 0;
	LocalDatabase *_database = nullptr;

	rpl::variable<EditHistorySettings> _settingsState;
	rpl::event_stream<> _markConfigChanges;
	rpl::event_stream<std::pair<uint64, int64>> _revisionsChanged;
	mutable std::unordered_map<uint64, PeerIndexCache> _peerIndexCache;
	rpl::lifetime _lifetime;

};

} // namespace WiredGram
