/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_settings.h"
#include "rpl/distinct_until_changed.h"
#include "rpl/map.h"

#include "wiredgram/wiredgram_files.h"

#include <QtCore/QAbstractEventDispatcher>
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QTimer>

#include <algorithm>
#include <cmath>
#include <limits>

namespace WiredGram {
namespace {

[[nodiscard]] QString VersionKey() {
	return u"version"_q;
}

[[nodiscard]] QString AccountsKey() {
	return u"accounts"_q;
}

[[nodiscard]] std::optional<int> ReadExactInt(const QJsonValue &value) {
	if (!value.isDouble()) {
		return std::nullopt;
	}
	const auto number = value.toDouble();
	if (!std::isfinite(number)
		|| std::trunc(number) != number
		|| number < double(std::numeric_limits<int>::min())
		|| number > double(std::numeric_limits<int>::max())) {
		return std::nullopt;
	}
	return static_cast<int>(number);
}

[[nodiscard]] bool ReadBool(
		const QJsonObject &object,
		QStringView key,
		bool fallback) {
	const auto val = object.value(key);
	return val.isBool() ? val.toBool() : fallback;
}

[[nodiscard]] int ReadInt(
		const QJsonObject &object,
		QStringView key,
		int fallback) {
	return ReadExactInt(object.value(key)).value_or(fallback);
}

[[nodiscard]] double ReadDouble(
		const QJsonObject &object,
		QStringView key,
		double fallback) {
	const auto val = object.value(key);
	if (!val.isDouble()) {
		return fallback;
	}
	const auto number = val.toDouble();
	return std::isfinite(number) ? number : fallback;
}

[[nodiscard]] QString ReadString(
		const QJsonObject &object,
		QStringView key,
		const QString &fallback) {
	const auto val = object.value(key);
	return val.isString() ? val.toString() : fallback;
}

[[nodiscard]] std::optional<QStringList> ReadStrictStringList(
		const QJsonValue &val) {
	if (!val.isArray()) {
		return std::nullopt;
	}
	const auto array = val.toArray();
	auto result = QStringList();
	result.reserve(array.size());
	for (const auto &entry : array) {
		if (!entry.isString()) {
			return std::nullopt;
		}
		result.push_back(entry.toString());
	}
	return result;
}

[[nodiscard]] QStringList ReadStringList(
		const QJsonObject &object,
		QStringView key,
		const QStringList &fallback) {
	return ReadStrictStringList(object.value(key)).value_or(fallback);
}

[[nodiscard]] QJsonArray ToJsonArray(const QStringList &values) {
	auto array = QJsonArray();
	for (const auto &entry : values) {
		array.append(entry);
	}
	return array;
}

} // namespace

QString Settings::DefaultPath(const QString &workingDir) {
	if (workingDir.isEmpty()) {
		return QString();
	}
	return QDir(workingDir).filePath(u"tdata/wiredgram_settings.json"_q);
}

QString Settings::SectionKey(Section section) {
	switch (section) {
	case Section::MaterialYou: return u"materialYou"_q;
	case Section::Ghost: return u"ghost"_q;
	case Section::Archive: return u"archive"_q;
	case Section::LocalPremium: return u"localPremium"_q;
	case Section::General: return u"general"_q;
	case Section::IconPacks: return u"iconPacks"_q;
	}
	return u"general"_q;
}

QString Settings::AccountKey(AccountId userId) {
	return (userId > 0) ? QString::number(userId) : QString();
}

std::optional<Settings::AccountId> Settings::ParseAccountKey(QStringView key) {
	if (key.isEmpty()) {
		return std::nullopt;
	}
	auto ok = false;
	const auto parsed = key.toULongLong(&ok, 10);
	if (!ok || parsed == 0 || QString::number(parsed) != key) {
		return std::nullopt;
	}
	return AccountId(parsed);
}

size_t Settings::SectionIndex(Section section) {
	const auto index = static_cast<size_t>(section);
	return (index < kSectionCount) ? index : size_t(0);
}

std::optional<Settings::Section> Settings::ParseSectionKey(QStringView key) {
	const auto sections = std::array{
		Section::MaterialYou,
		Section::Ghost,
		Section::Archive,
		Section::LocalPremium,
		Section::General,
		Section::IconPacks,
	};
	for (const auto section : sections) {
		if (key == SectionKey(section)) {
			return section;
		}
	}
	return std::nullopt;
}

Settings::Settings(QString path, int saveDelayMs)
: _path(std::move(path))
, _saveDelayMs(std::max(0, saveDelayMs)) {
}

Settings::~Settings() {
	cancelPendingSave();
	if (_dirty && !_path.isEmpty()) {
		save(nullptr);
	}
}

const QString &Settings::path() const {
	return _path;
}

void Settings::setPath(QString path) {
	_path = std::move(path);
}

int Settings::saveDelayMs() const {
	return _saveDelayMs;
}

void Settings::setSaveDelayMs(int delayMs) {
	_saveDelayMs = std::max(0, delayMs);
}

void Settings::applyDefaults() {
	cancelPendingSave();
	_dirty = false;
	_schemaVersion = kSchemaVersion;
	_unknownTopLevel = QJsonObject();
	for (auto &section : _sections) {
		section = QJsonObject();
	}
	_accounts = QJsonObject();
}

Settings::LoadResult Settings::load() {
	cancelPendingSave();
	_dirty = false;

	if (_path.isEmpty()) {
		applyDefaults();
		_lastLoadResult = {
			.status = LoadStatus::ReadError,
			.schemaVersion = kSchemaVersion,
			.error = u"Empty settings file path"_q,
		};
		return _lastLoadResult;
	}

	if (!QFileInfo::exists(_path)) {
		applyDefaults();
		_lastLoadResult = {
			.status = LoadStatus::NotFound,
			.schemaVersion = kSchemaVersion,
		};
		return _lastLoadResult;
	}

	auto bytes = QByteArray();
	auto readError = QString();
	if (!ReadFileBytes(_path, bytes, &readError)) {
		applyDefaults();
		_lastLoadResult = {
			.status = LoadStatus::ReadError,
			.schemaVersion = kSchemaVersion,
			.error = std::move(readError),
		};
		return _lastLoadResult;
	}

	auto parseError = QJsonParseError();
	const auto document = QJsonDocument::fromJson(bytes, &parseError);
	if (parseError.error != QJsonParseError::NoError) {
		applyDefaults();
		_lastLoadResult = {
			.status = LoadStatus::ParseError,
			.schemaVersion = kSchemaVersion,
			.error = parseError.errorString(),
		};
		return _lastLoadResult;
	}
	if (!document.isObject()) {
		applyDefaults();
		_lastLoadResult = {
			.status = LoadStatus::InvalidFormat,
			.schemaVersion = kSchemaVersion,
			.error = u"Settings root must be a JSON object"_q,
		};
		return _lastLoadResult;
	}

	const auto root = document.object();
	auto loadedVersion = kSchemaVersion;
	if (const auto versionIt = root.constFind(VersionKey())
		; versionIt != root.constEnd()) {
		const auto parsedVersion = ReadExactInt(versionIt.value());
		if (!parsedVersion || *parsedVersion < 1) {
			applyDefaults();
			_lastLoadResult = {
				.status = LoadStatus::InvalidFormat,
				.schemaVersion = kSchemaVersion,
				.error = u"Settings schema version must be a positive integer"_q,
			};
			return _lastLoadResult;
		}
		loadedVersion = *parsedVersion;
	}

	auto nextUnknown = QJsonObject();
	auto nextSections = std::array<QJsonObject, kSectionCount>();
	auto nextAccounts = QJsonObject();

	for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
		const auto key = it.key();
		if (key == VersionKey()) {
			continue;
		}
		if (key == AccountsKey()) {
			if (it.value().isObject()) {
				nextAccounts = it.value().toObject();
			}
			continue;
		}
		if (const auto section = ParseSectionKey(key)) {
			if (it.value().isObject()) {
				nextSections[SectionIndex(*section)] = it.value().toObject();
			}
			continue;
		}
		nextUnknown.insert(key, it.value());
	}

	_schemaVersion = std::max(kSchemaVersion, loadedVersion);
	_unknownTopLevel = std::move(nextUnknown);
	for (auto i = size_t(0); i < kSectionCount; ++i) {
		_sections[i] = std::move(nextSections[i]);
	}
	_accounts = std::move(nextAccounts);
	_dirty = false;

	_lastLoadResult = {
		.status = LoadStatus::Ok,
		.schemaVersion = loadedVersion,
	};
	return _lastLoadResult;
}

Settings::LoadResult Settings::loadFrom(const QString &path) {
	_path = path;
	return load();
}

const Settings::LoadResult &Settings::lastLoadResult() const {
	return _lastLoadResult;
}

int Settings::schemaVersion() const {
	return _schemaVersion;
}

bool Settings::isDirty() const {
	return _dirty;
}

bool Settings::hasPendingSave() const {
	return (_saveTimer && _saveTimer->isActive());
}

void Settings::scheduleSave() {
	_dirty = true;
	if (_path.isEmpty() || !QAbstractEventDispatcher::instance()) {
		return;
	}
	if (!_saveTimer) {
		_saveTimer = std::make_unique<QTimer>();
		_saveTimer->setSingleShot(true);
		QObject::connect(
			_saveTimer.get(),
			&QTimer::timeout,
			_saveTimer.get(),
			[this] { handleScheduledSave(); });
	}
	_saveTimer->start(_saveDelayMs);
}

void Settings::cancelPendingSave() {
	if (_saveTimer && _saveTimer->isActive()) {
		_saveTimer->stop();
	}
}

void Settings::handleScheduledSave() {
	auto error = QString();
	if (!flush(&error) && !error.isEmpty()) {
		_saveErrors.fire(std::move(error));
	}
}

bool Settings::flush(QString *error) {
	cancelPendingSave();
	if (!_dirty) {
		if (error) {
			error->clear();
		}
		return true;
	}
	return save(error);
}

bool Settings::save(QString *error) {
	cancelPendingSave();
	if (_path.isEmpty()) {
		if (error) {
			*error = u"Empty settings file path"_q;
		}
		return false;
	}
	if (!WriteFileAtomic(_path, toJsonBytes(), error)) {
		return false;
	}
	_dirty = false;
	return true;
}

void Settings::resetToDefaults() {
	auto changed = !_unknownTopLevel.isEmpty()
		|| (_schemaVersion != kSchemaVersion)
		|| !_accounts.current().isEmpty();
	for (const auto &section : _sections) {
		if (!section.current().isEmpty()) {
			changed = true;
			break;
		}
	}
	if (!changed) {
		return;
	}
	_schemaVersion = kSchemaVersion;
	_unknownTopLevel = QJsonObject();
	for (auto &section : _sections) {
		section = QJsonObject();
	}
	_accounts = QJsonObject();
	scheduleSave();
	_changes.fire({});
}

QJsonObject Settings::sectionObject(Section section) const {
	return _sections[SectionIndex(section)].current();
}

bool Settings::setSectionObject(Section section, const QJsonObject &object) {
	const auto index = SectionIndex(section);
	if (_sections[index].current() == object) {
		return false;
	}
	_sections[index] = object;
	scheduleSave();
	_changes.fire({});
	return true;
}

bool Settings::updateSectionObject(Section section, const QJsonObject &patch) {
	const auto index = SectionIndex(section);
	auto next = _sections[index].current();
	for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
		next.insert(it.key(), it.value());
	}
	if (next == _sections[index].current()) {
		return false;
	}
	_sections[index] = std::move(next);
	scheduleSave();
	_changes.fire({});
	return true;
}

QJsonValue Settings::value(
		Section section,
		QStringView key,
		const QJsonValue &fallback) const {
	const auto &current = _sections[SectionIndex(section)].current();
	const auto it = current.constFind(key);
	return (it != current.constEnd()) ? it.value() : fallback;
}

bool Settings::boolValue(
		Section section,
		QStringView key,
		bool fallback) const {
	return ReadBool(_sections[SectionIndex(section)].current(), key, fallback);
}

int Settings::intValue(
		Section section,
		QStringView key,
		int fallback) const {
	return ReadInt(_sections[SectionIndex(section)].current(), key, fallback);
}

double Settings::doubleValue(
		Section section,
		QStringView key,
		double fallback) const {
	return ReadDouble(
		_sections[SectionIndex(section)].current(),
		key,
		fallback);
}

QString Settings::stringValue(
		Section section,
		QStringView key,
		const QString &fallback) const {
	return ReadString(
		_sections[SectionIndex(section)].current(),
		key,
		fallback);
}

QStringList Settings::stringListValue(
		Section section,
		QStringView key,
		const QStringList &fallback) const {
	return ReadStringList(
		_sections[SectionIndex(section)].current(),
		key,
		fallback);
}

bool Settings::setValue(
		Section section,
		const QString &key,
		const QJsonValue &value) {
	if (key.isEmpty()) {
		return false;
	}
	const auto index = SectionIndex(section);
	auto next = _sections[index].current();
	const auto it = next.constFind(key);
	if (it != next.constEnd() && it.value() == value) {
		return false;
	}
	next.insert(key, value);
	_sections[index] = std::move(next);
	scheduleSave();
	_changes.fire({});
	return true;
}

bool Settings::setBool(Section section, const QString &key, bool value) {
	return setValue(section, key, QJsonValue(value));
}

bool Settings::setInt(Section section, const QString &key, int value) {
	return setValue(section, key, QJsonValue(value));
}

bool Settings::setDouble(Section section, const QString &key, double value) {
	if (!std::isfinite(value)) {
		return false;
	}
	return setValue(section, key, QJsonValue(value));
}

bool Settings::setString(
		Section section,
		const QString &key,
		const QString &value) {
	return setValue(section, key, QJsonValue(value));
}

bool Settings::setStringList(
		Section section,
		const QString &key,
		const QStringList &value) {
	return setValue(section, key, ToJsonArray(value));
}

bool Settings::removeKey(Section section, const QString &key) {
	const auto index = SectionIndex(section);
	auto next = _sections[index].current();
	if (!next.contains(key)) {
		return false;
	}
	next.remove(key);
	_sections[index] = std::move(next);
	scheduleSave();
	_changes.fire({});
	return true;
}

bool Settings::hasAccountOverrides(AccountId userId) const {
	const auto key = AccountKey(userId);
	if (key.isEmpty()) {
		return false;
	}
	const auto &accounts = _accounts.current();
	const auto it = accounts.constFind(key);
	return (it != accounts.constEnd())
		&& it.value().isObject()
		&& !it.value().toObject().isEmpty();
}

std::vector<Settings::AccountId> Settings::accountIds() const {
	auto ids = std::vector<AccountId>();
	const auto &accounts = _accounts.current();
	for (auto it = accounts.constBegin(); it != accounts.constEnd(); ++it) {
		if (!it.value().isObject()) {
			continue;
		}
		if (const auto parsed = ParseAccountKey(it.key())) {
			ids.push_back(*parsed);
		}
	}
	std::sort(ids.begin(), ids.end());
	return ids;
}

QJsonObject Settings::accountObject(AccountId userId) const {
	const auto key = AccountKey(userId);
	if (key.isEmpty()) {
		return {};
	}
	const auto value = _accounts.current().value(key);
	return value.isObject() ? value.toObject() : QJsonObject();
}

QJsonObject Settings::accountSectionObject(
		AccountId userId,
		Section section) const {
	const auto account = accountObject(userId);
	const auto value = account.value(SectionKey(section));
	return value.isObject() ? value.toObject() : QJsonObject();
}

bool Settings::setAccountSectionObject(
		AccountId userId,
		Section section,
		const QJsonObject &object) {
	const auto accountKey = AccountKey(userId);
	if (accountKey.isEmpty()) {
		return false;
	}
	const auto sectionKey = SectionKey(section);
	auto nextAccounts = _accounts.current();
	auto account = nextAccounts.value(accountKey).toObject();
	if (object.isEmpty()) {
		if (!account.contains(sectionKey)) {
			return false;
		}
		account.remove(sectionKey);
	} else {
		const auto existing = account.constFind(sectionKey);
		if (existing != account.constEnd()
			&& existing.value().isObject()
			&& existing.value().toObject() == object) {
			return false;
		}
		account.insert(sectionKey, object);
	}
	if (account.isEmpty()) {
		nextAccounts.remove(accountKey);
	} else {
		nextAccounts.insert(accountKey, account);
	}
	if (nextAccounts == _accounts.current()) {
		return false;
	}
	_accounts = std::move(nextAccounts);
	scheduleSave();
	_changes.fire({});
	return true;
}

std::optional<QJsonValue> Settings::accountValueOverride(
		AccountId userId,
		Section section,
		QStringView key) const {
	const auto sectionObj = accountSectionObject(userId, section);
	const auto it = sectionObj.constFind(key);
	if (it == sectionObj.constEnd()) {
		return std::nullopt;
	}
	return it.value();
}

std::optional<bool> Settings::accountBoolOverride(
		AccountId userId,
		Section section,
		QStringView key) const {
	const auto val = accountValueOverride(userId, section, key);
	if (!val || !val->isBool()) {
		return std::nullopt;
	}
	return val->toBool();
}

std::optional<int> Settings::accountIntOverride(
		AccountId userId,
		Section section,
		QStringView key) const {
	const auto val = accountValueOverride(userId, section, key);
	return val ? ReadExactInt(*val) : std::nullopt;
}

std::optional<double> Settings::accountDoubleOverride(
		AccountId userId,
		Section section,
		QStringView key) const {
	const auto val = accountValueOverride(userId, section, key);
	if (!val || !val->isDouble()) {
		return std::nullopt;
	}
	const auto number = val->toDouble();
	return std::isfinite(number) ? std::optional<double>(number) : std::nullopt;
}

std::optional<QString> Settings::accountStringOverride(
		AccountId userId,
		Section section,
		QStringView key) const {
	const auto val = accountValueOverride(userId, section, key);
	if (!val || !val->isString()) {
		return std::nullopt;
	}
	return val->toString();
}

std::optional<QStringList> Settings::accountStringListOverride(
		AccountId userId,
		Section section,
		QStringView key) const {
	const auto val = accountValueOverride(userId, section, key);
	return val ? ReadStrictStringList(*val) : std::nullopt;
}

bool Settings::effectiveBool(
		AccountId userId,
		Section section,
		QStringView key,
		bool fallback) const {
	if (const auto overridden = accountBoolOverride(userId, section, key)) {
		return *overridden;
	}
	return boolValue(section, key, fallback);
}

int Settings::effectiveInt(
		AccountId userId,
		Section section,
		QStringView key,
		int fallback) const {
	if (const auto overridden = accountIntOverride(userId, section, key)) {
		return *overridden;
	}
	return intValue(section, key, fallback);
}

double Settings::effectiveDouble(
		AccountId userId,
		Section section,
		QStringView key,
		double fallback) const {
	if (const auto overridden = accountDoubleOverride(userId, section, key)) {
		return *overridden;
	}
	return doubleValue(section, key, fallback);
}

QString Settings::effectiveString(
		AccountId userId,
		Section section,
		QStringView key,
		const QString &fallback) const {
	if (const auto overridden = accountStringOverride(userId, section, key)) {
		return *overridden;
	}
	return stringValue(section, key, fallback);
}

QStringList Settings::effectiveStringList(
		AccountId userId,
		Section section,
		QStringView key,
		const QStringList &fallback) const {
	if (const auto overridden = accountStringListOverride(
			userId,
			section,
			key)) {
		return *overridden;
	}
	return stringListValue(section, key, fallback);
}

bool Settings::setAccountValue(
		AccountId userId,
		Section section,
		const QString &key,
		const QJsonValue &value) {
	if (userId == 0 || key.isEmpty()) {
		return false;
	}
	auto sectionObj = accountSectionObject(userId, section);
	const auto it = sectionObj.constFind(key);
	if (it != sectionObj.constEnd() && it.value() == value) {
		return false;
	}
	sectionObj.insert(key, value);
	return setAccountSectionObject(userId, section, sectionObj);
}

bool Settings::setAccountBool(
		AccountId userId,
		Section section,
		const QString &key,
		bool value) {
	return setAccountValue(userId, section, key, QJsonValue(value));
}

bool Settings::setAccountInt(
		AccountId userId,
		Section section,
		const QString &key,
		int value) {
	return setAccountValue(userId, section, key, QJsonValue(value));
}

bool Settings::setAccountDouble(
		AccountId userId,
		Section section,
		const QString &key,
		double value) {
	if (!std::isfinite(value)) {
		return false;
	}
	return setAccountValue(userId, section, key, QJsonValue(value));
}

bool Settings::setAccountString(
		AccountId userId,
		Section section,
		const QString &key,
		const QString &value) {
	return setAccountValue(userId, section, key, QJsonValue(value));
}

bool Settings::setAccountStringList(
		AccountId userId,
		Section section,
		const QString &key,
		const QStringList &value) {
	return setAccountValue(userId, section, key, ToJsonArray(value));
}

bool Settings::clearAccountOverride(
		AccountId userId,
		Section section,
		const QString &key) {
	if (userId == 0 || key.isEmpty()) {
		return false;
	}
	auto sectionObj = accountSectionObject(userId, section);
	if (!sectionObj.contains(key)) {
		return false;
	}
	sectionObj.remove(key);
	return setAccountSectionObject(userId, section, sectionObj);
}

bool Settings::clearAccountOverrides(AccountId userId) {
	const auto accountKey = AccountKey(userId);
	if (accountKey.isEmpty()) {
		return false;
	}
	auto nextAccounts = _accounts.current();
	if (!nextAccounts.contains(accountKey)) {
		return false;
	}
	nextAccounts.remove(accountKey);
	_accounts = std::move(nextAccounts);
	scheduleSave();
	_changes.fire({});
	return true;
}

QJsonObject Settings::toJsonObject() const {
	auto root = _unknownTopLevel;
	root.insert(VersionKey(), std::max(kSchemaVersion, _schemaVersion));
	const auto sections = std::array{
		Section::MaterialYou,
		Section::Ghost,
		Section::Archive,
		Section::LocalPremium,
		Section::General,
		Section::IconPacks,
	};
	for (const auto section : sections) {
		root.insert(
			SectionKey(section),
			_sections[SectionIndex(section)].current());
	}
	if (const auto &accounts = _accounts.current(); !accounts.isEmpty()) {
		root.insert(AccountsKey(), accounts);
	}
	return root;
}

QByteArray Settings::toJsonBytes() const {
	return QJsonDocument(toJsonObject()).toJson(QJsonDocument::Indented);
}

Settings &Settings::Global() {
	static auto instance = Settings();
	return instance;
}

rpl::producer<QJsonObject> Settings::sectionValue(Section section) const {
	return _sections[SectionIndex(section)].value();
}

rpl::producer<QJsonObject> Settings::sectionChanges(Section section) const {
	return _sections[SectionIndex(section)].changes();
}

rpl::producer<QJsonObject> Settings::accountsValue() const {
	return _accounts.value();
}

rpl::producer<QJsonObject> Settings::accountsChanges() const {
	return _accounts.changes();
}

rpl::producer<> Settings::changes() const {
	return _changes.events();
}

rpl::producer<QString> Settings::saveErrors() const {
	return _saveErrors.events();
}

rpl::producer<bool> Preference::value() const {
	return Settings::Global().sectionValue(
		Settings::Section::General
	) | rpl::map([pref = *this](const QJsonObject &section) {
		return section.value(pref.key).toBool(pref.fallback);
	}) | rpl::distinct_until_changed();
}

} // namespace WiredGram
