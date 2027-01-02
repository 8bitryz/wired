/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/basic_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>

#include <rpl/event_stream.h>
#include <rpl/producer.h>
#include <rpl/variable.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

class QTimer;

namespace WiredGram {

class Settings final {
public:
	static constexpr auto kSchemaVersion = 1;
	static constexpr auto kDefaultSaveDelayMs = 1000;
	static constexpr auto kSectionCount = 6;

	using AccountId = uint64;

	enum class Section {
		MaterialYou,
		Ghost,
		Archive,
		LocalPremium,
		General,
		IconPacks,
	};

	enum class LoadStatus {
		NotLoaded,
		Ok,
		NotFound,
		ReadError,
		ParseError,
		InvalidFormat,
	};

	struct LoadResult {
		LoadStatus status = LoadStatus::NotLoaded;
		int schemaVersion = kSchemaVersion;
		QString error;

		[[nodiscard]] bool ok() const {
			return (status == LoadStatus::Ok)
				|| (status == LoadStatus::NotFound);
		}
		[[nodiscard]] bool loadedFromDisk() const {
			return (status == LoadStatus::Ok);
		}
	};

	[[nodiscard]] static Settings &Global();
	[[nodiscard]] static QString DefaultPath(const QString &workingDir);
	[[nodiscard]] static QString SectionKey(Section section);
	[[nodiscard]] static QString AccountKey(AccountId userId);
	[[nodiscard]] static std::optional<AccountId> ParseAccountKey(
		QStringView key);

	explicit Settings(
		QString path = QString(),
		int saveDelayMs = kDefaultSaveDelayMs);
	Settings(const Settings &) = delete;
	Settings &operator=(const Settings &) = delete;
	~Settings();

	[[nodiscard]] const QString &path() const;
	void setPath(QString path);

	[[nodiscard]] int saveDelayMs() const;
	void setSaveDelayMs(int delayMs);

	LoadResult load();
	LoadResult loadFrom(const QString &path);
	[[nodiscard]] const LoadResult &lastLoadResult() const;

	[[nodiscard]] int schemaVersion() const;
	[[nodiscard]] bool isDirty() const;
	[[nodiscard]] bool hasPendingSave() const;

	bool flush(QString *error = nullptr);
	bool save(QString *error = nullptr);
	void resetToDefaults();

	[[nodiscard]] QJsonObject sectionObject(Section section) const;
	bool setSectionObject(Section section, const QJsonObject &object);
	bool updateSectionObject(Section section, const QJsonObject &patch);

	[[nodiscard]] QJsonValue value(
		Section section,
		QStringView key,
		const QJsonValue &fallback = QJsonValue()) const;
	[[nodiscard]] bool boolValue(
		Section section,
		QStringView key,
		bool fallback = false) const;
	[[nodiscard]] int intValue(
		Section section,
		QStringView key,
		int fallback = 0) const;
	[[nodiscard]] double doubleValue(
		Section section,
		QStringView key,
		double fallback = 0.0) const;
	[[nodiscard]] QString stringValue(
		Section section,
		QStringView key,
		const QString &fallback = QString()) const;
	[[nodiscard]] QStringList stringListValue(
		Section section,
		QStringView key,
		const QStringList &fallback = {}) const;

	bool setValue(
		Section section,
		const QString &key,
		const QJsonValue &value);
	bool setBool(Section section, const QString &key, bool value);
	bool setInt(Section section, const QString &key, int value);
	bool setDouble(Section section, const QString &key, double value);
	bool setString(Section section, const QString &key, const QString &value);
	bool setStringList(
		Section section,
		const QString &key,
		const QStringList &value);
	bool removeKey(Section section, const QString &key);

	[[nodiscard]] bool hasAccountOverrides(AccountId userId) const;
	[[nodiscard]] std::vector<AccountId> accountIds() const;
	[[nodiscard]] QJsonObject accountObject(AccountId userId) const;
	[[nodiscard]] QJsonObject accountSectionObject(
		AccountId userId,
		Section section) const;
	bool setAccountSectionObject(
		AccountId userId,
		Section section,
		const QJsonObject &object);

	[[nodiscard]] std::optional<QJsonValue> accountValueOverride(
		AccountId userId,
		Section section,
		QStringView key) const;
	[[nodiscard]] std::optional<bool> accountBoolOverride(
		AccountId userId,
		Section section,
		QStringView key) const;
	[[nodiscard]] std::optional<int> accountIntOverride(
		AccountId userId,
		Section section,
		QStringView key) const;
	[[nodiscard]] std::optional<double> accountDoubleOverride(
		AccountId userId,
		Section section,
		QStringView key) const;
	[[nodiscard]] std::optional<QString> accountStringOverride(
		AccountId userId,
		Section section,
		QStringView key) const;
	[[nodiscard]] std::optional<QStringList> accountStringListOverride(
		AccountId userId,
		Section section,
		QStringView key) const;

	[[nodiscard]] bool effectiveBool(
		AccountId userId,
		Section section,
		QStringView key,
		bool fallback = false) const;
	[[nodiscard]] int effectiveInt(
		AccountId userId,
		Section section,
		QStringView key,
		int fallback = 0) const;
	[[nodiscard]] double effectiveDouble(
		AccountId userId,
		Section section,
		QStringView key,
		double fallback = 0.0) const;
	[[nodiscard]] QString effectiveString(
		AccountId userId,
		Section section,
		QStringView key,
		const QString &fallback = QString()) const;
	[[nodiscard]] QStringList effectiveStringList(
		AccountId userId,
		Section section,
		QStringView key,
		const QStringList &fallback = {}) const;

	bool setAccountValue(
		AccountId userId,
		Section section,
		const QString &key,
		const QJsonValue &value);
	bool setAccountBool(
		AccountId userId,
		Section section,
		const QString &key,
		bool value);
	bool setAccountInt(
		AccountId userId,
		Section section,
		const QString &key,
		int value);
	bool setAccountDouble(
		AccountId userId,
		Section section,
		const QString &key,
		double value);
	bool setAccountString(
		AccountId userId,
		Section section,
		const QString &key,
		const QString &value);
	bool setAccountStringList(
		AccountId userId,
		Section section,
		const QString &key,
		const QStringList &value);
	bool clearAccountOverride(
		AccountId userId,
		Section section,
		const QString &key);
	bool clearAccountOverrides(AccountId userId);

	[[nodiscard]] QJsonObject toJsonObject() const;
	[[nodiscard]] QByteArray toJsonBytes() const;

	[[nodiscard]] rpl::producer<QJsonObject> sectionValue(
		Section section) const;
	[[nodiscard]] rpl::producer<QJsonObject> sectionChanges(
		Section section) const;
	[[nodiscard]] rpl::producer<QJsonObject> accountsValue() const;
	[[nodiscard]] rpl::producer<QJsonObject> accountsChanges() const;
	[[nodiscard]] rpl::producer<> changes() const;
	[[nodiscard]] rpl::producer<QString> saveErrors() const;

private:
	static constexpr auto kDefaultSchemaVersion = kSchemaVersion;

	[[nodiscard]] static size_t SectionIndex(Section section);
	[[nodiscard]] static std::optional<Section> ParseSectionKey(
		QStringView key);

	void applyDefaults();
	void scheduleSave();
	void cancelPendingSave();
	void handleScheduledSave();

	QString _path;
	int _saveDelayMs = kDefaultSaveDelayMs;
	int _schemaVersion = kSchemaVersion;
	LoadResult _lastLoadResult;
	QJsonObject _unknownTopLevel;
	std::array<rpl::variable<QJsonObject>, kSectionCount> _sections;
	rpl::variable<QJsonObject> _accounts;
	rpl::event_stream<> _changes;
	rpl::event_stream<QString> _saveErrors;
	std::unique_ptr<QTimer> _saveTimer;
	bool _dirty = false;

};

struct Preference {
	QStringView key;
	bool fallback = false;

	[[nodiscard]] bool enabled() const {
		return Settings::Global().boolValue(
			Settings::Section::General,
			key,
			fallback);
	}

	[[nodiscard]] rpl::producer<bool> value() const;

};

inline constexpr auto kShowPeerId = Preference{ u"showPeerId", true };
inline constexpr auto kBotApiId = Preference{ u"botApiId", true };
inline constexpr auto kProfileDc = Preference{ u"profileDc", false };
inline constexpr auto kInstantNotifications = Preference{ u"instantNotifications", true };
inline constexpr auto kMaterialSounds = Preference{ u"materialSounds", true };
inline constexpr auto kRoundSeek = Preference{ u"roundSeek", false };
inline constexpr auto kBulkDelete = Preference{ u"bulkDelete", false };
inline constexpr auto kGameePhotos = Preference{ u"gameePhotos", false };
inline constexpr auto kLargeOnline = Preference{ u"largeOnline", false };
inline constexpr auto kAndroidWebview = Preference{ u"androidWebview", false };

} // namespace WiredGram
