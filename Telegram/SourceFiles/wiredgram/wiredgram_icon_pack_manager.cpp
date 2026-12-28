/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_icon_pack_manager.h"

#include "wiredgram/wiredgram_files.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMutex>
#include <QtCore/QMutexLocker>

#include <algorithm>

namespace WiredGram::IconPacks {

struct IconPackManager::ResolverState {
	mutable QMutex mutex;
	std::shared_ptr<const ActiveStackSnapshot> snapshot;

	[[nodiscard]] std::shared_ptr<const ActiveStackSnapshot> load() const {
		QMutexLocker lock(&mutex);
		return snapshot;
	}
	void store(std::shared_ptr<const ActiveStackSnapshot> next) {
		QMutexLocker lock(&mutex);
		snapshot = std::move(next);
	}
};

QByteArray LoadBundledSolarIconPackBytes() {
	auto file = QFile(QString(kBundledSolarResourcePath));
	if (!file.open(QIODevice::ReadOnly)) {
		return QByteArray();
	}
	return file.readAll();
}

QString IconPackManager::DefaultStorageDir(const QString &workingDir) {
	if (workingDir.isEmpty()) {
		return QString();
	}
	return QDir(workingDir).filePath(
		u"tdata/"_q + QString(kStorageFolderName));
}

IconPackManager::IconPackManager(Settings &settings, QString storageDir)
: _settings(settings)
, _storageDir(std::move(storageDir))
, _resolverState(std::make_shared<ResolverState>()) {
	rebuildSnapshot();
}

IconPackManager::~IconPackManager() {
	if (_resolverState) {
		_resolverState->store(nullptr);
	}
}

const QString &IconPackManager::storageDir() const {
	return _storageDir;
}

void IconPackManager::setStorageDir(QString storageDir) {
	_storageDir = std::move(storageDir);
}

void IconPackManager::setStaticAssetValidator(StaticAssetValidator validator) {
	_staticAssetValidator = std::move(validator);
}

QString IconPackManager::packFilePath(const QString &packId) const {
	if (_storageDir.isEmpty() || packId.isEmpty()) {
		return QString();
	}
	return QDir(_storageDir).filePath(packId + u".icons"_q);
}

IconPackReadOptions IconPackManager::makeReadOptions(bool allowReserved) const {
	return IconPackReadOptions{
		.allowReservedPackId = allowReserved,
		.staticAssetValidator = _staticAssetValidator,
	};
}

IconPackReadResult IconPackManager::registerBundledPack(
		QByteArray archiveBytes,
		QLatin1StringView expectedId) {
	auto parsed = ReadIconPackArchive(archiveBytes, makeReadOptions(true));
	if (!parsed.ok()) {
		return parsed;
	}
	const auto packId = parsed.archive->metadata().packId;
	if (!expectedId.isEmpty() && packId != expectedId) {
		return IconPackReadResult{
			.errorCode = IconPackErrorCode::InvalidMetadata,
			.error = u"Unexpected bundled icon pack ID"_q,
		};
	}
	auto archivePtr = std::make_shared<const IconPackArchive>(
		std::move(*parsed.archive));
	_packs[packId] = StoredPack{
		.archive = archivePtr,
		.bundled = true,
		.bundledRawBytes = std::move(archiveBytes),
	};
	if (!_order.contains(packId)) {
		_order.push_back(packId);
	}
	rebuildSnapshot();
	notifyChanged();
	return IconPackReadResult{
		.errorCode = IconPackErrorCode::None,
		.archive = *archivePtr,
	};
}

IconPackReadResult IconPackManager::registerBundledSolarPack() {
	auto bytes = LoadBundledSolarIconPackBytes();
	if (bytes.isEmpty()) {
		return IconPackReadResult{
			.errorCode = IconPackErrorCode::IoError,
			.error = u"Bundled Solar icon pack resource is unavailable"_q,
		};
	}
	return registerBundledPack(std::move(bytes), kBundledSolarPackId);
}

void IconPackManager::loadFromDisk() {
	auto nextPacks = base::flat_map<QString, StoredPack>();
	for (auto &[packId, stored] : _packs) {
		if (stored.bundled) {
			nextPacks.emplace(packId, std::move(stored));
		}
	}

	if (!_storageDir.isEmpty()) {
		const auto dir = QDir(_storageDir);
		if (dir.exists()) {
			const auto files = dir.entryInfoList(
				QDir::Files | QDir::Readable,
				QDir::Name);
			for (const auto &info : files) {
				if (!IsIconPackFileName(info.fileName())) {
					continue;
				}
				auto parsed = ReadIconPackFile(
					info.absoluteFilePath(),
					makeReadOptions(false));
				if (!parsed.ok()) {
					continue;
				}
				const auto packId = parsed.archive->metadata().packId;
				const auto expectedFileName = packId + u".icons"_q;
				if (info.fileName() != expectedFileName) {
					continue;
				}
				if (const auto existing = nextPacks.find(packId)
					; existing != nextPacks.end() && existing->second.bundled) {
					continue;
				}
				nextPacks[packId] = StoredPack{
					.archive = std::make_shared<const IconPackArchive>(
						std::move(*parsed.archive)),
					.bundled = false,
					.filePath = info.absoluteFilePath(),
				};
			}
		}
	}

	const auto persistedOrder = _settings.stringListValue(
		Settings::Section::IconPacks,
		QString(kSettingsOrderKey));
	const auto persistedEnabled = _settings.stringListValue(
		Settings::Section::IconPacks,
		QString(kSettingsEnabledKey));

	auto nextOrder = QStringList();
	auto seenOrder = base::flat_set<QString>();
	for (const auto &packId : persistedOrder) {
		if (nextPacks.contains(packId) && seenOrder.emplace(packId).second) {
			nextOrder.push_back(packId);
		}
	}
	for (const auto &[packId, _] : nextPacks) {
		if (seenOrder.emplace(packId).second) {
			nextOrder.push_back(packId);
		}
	}

	auto nextEnabled = base::flat_set<QString>();
	for (const auto &packId : persistedEnabled) {
		if (nextPacks.contains(packId)) {
			nextEnabled.emplace(packId);
		}
	}

	auto canonicalEnabledList = QStringList();
	for (const auto &packId : nextOrder) {
		if (nextEnabled.contains(packId)) {
			canonicalEnabledList.push_back(packId);
		}
	}

	_packs = std::move(nextPacks);
	_order = std::move(nextOrder);
	_enabled = std::move(nextEnabled);

	const auto hadPersistedKeys
		= !_settings.sectionObject(Settings::Section::IconPacks).isEmpty();
	if (hadPersistedKeys
		&& (persistedOrder != _order
			|| persistedEnabled != canonicalEnabledList)) {
		persistStackToSettings();
	}

	rebuildSnapshot();
	notifyChanged();
}

IconPackInspection IconPackManager::inspectBytes(
		QByteArrayView archiveBytes) const {
	auto parsed = ReadIconPackArchive(archiveBytes, makeReadOptions(false));
	if (!parsed.ok()) {
		return IconPackInspection{
			.errorCode = parsed.errorCode,
			.error = std::move(parsed.error),
		};
	}
	const auto packId = parsed.archive->metadata().packId;
	auto isUpdate = false;
	auto existingVersion = QString();
	if (const auto it = _packs.find(packId); it != _packs.end()) {
		if (it->second.bundled) {
			return IconPackInspection{
				.errorCode = IconPackErrorCode::ReservedPackId,
				.error = u"Cannot overwrite bundled icon pack: "_q + packId,
			};
		}
		isUpdate = true;
		existingVersion = it->second.archive->metadata().version;
	}
	return IconPackInspection{
		.errorCode = IconPackErrorCode::None,
		.isUpdate = isUpdate,
		.existingVersion = std::move(existingVersion),
		.archive = std::move(parsed.archive),
	};
}

IconPackInspection IconPackManager::inspectFile(const QString &filePath) const {
	auto bytes = QByteArray();
	auto readError = QString();
	if (!ReadFileBytes(filePath, bytes, &readError)) {
		return IconPackInspection{
			.errorCode = IconPackErrorCode::IoError,
			.error = std::move(readError),
		};
	}
	return inspectBytes(bytes);
}

IconPackInstallResult IconPackManager::installFromBytes(
		QByteArrayView archiveBytes,
		bool enableAfterInstall) {
	if (_storageDir.isEmpty()) {
		return IconPackInstallResult{
			.errorCode = IconPackErrorCode::IoError,
			.error = u"Icon pack storage directory is not configured"_q,
		};
	}
	auto inspection = inspectBytes(archiveBytes);
	if (!inspection.ok()) {
		return IconPackInstallResult{
			.errorCode = inspection.errorCode,
			.error = std::move(inspection.error),
		};
	}

	const auto packId = inspection.archive->metadata().packId;
	const auto newVersion = inspection.archive->metadata().version;
	const auto destPath = packFilePath(packId);
	auto writeError = QString();
	if (!WriteFileAtomic(destPath, archiveBytes, &writeError)) {
		return IconPackInstallResult{
			.errorCode = IconPackErrorCode::IoError,
			.error = std::move(writeError),
		};
	}

	_packs[packId] = StoredPack{
		.archive = std::make_shared<const IconPackArchive>(
			std::move(*inspection.archive)),
		.bundled = false,
		.filePath = destPath,
	};

	if (!inspection.isUpdate) {
		_order.removeAll(packId);
		_order.prepend(packId);
		if (enableAfterInstall) {
			_enabled.emplace(packId);
		} else {
			_enabled.remove(packId);
		}
	}

	persistStackToSettings();
	rebuildSnapshot();
	notifyChanged();

	return IconPackInstallResult{
		.errorCode = IconPackErrorCode::None,
		.updated = inspection.isUpdate,
		.packId = packId,
		.previousVersion = std::move(inspection.existingVersion),
		.newVersion = newVersion,
	};
}

IconPackInstallResult IconPackManager::installFromFile(
		const QString &filePath,
		bool enableAfterInstall) {
	auto bytes = QByteArray();
	auto readError = QString();
	if (!ReadFileBytes(filePath, bytes, &readError)) {
		return IconPackInstallResult{
			.errorCode = IconPackErrorCode::IoError,
			.error = std::move(readError),
		};
	}
	return installFromBytes(bytes, enableAfterInstall);
}

bool IconPackManager::exportPack(
		const QString &packId,
		const QString &destinationPath,
		QString *error) const {
	if (error) {
		error->clear();
	}
	const auto it = _packs.find(packId);
	if (it == _packs.end()) {
		if (error) {
			*error = u"Icon pack not found: "_q + packId;
		}
		return false;
	}
	if (it->second.bundled) {
		return WriteFileAtomic(
			destinationPath,
			it->second.bundledRawBytes,
			error);
	}
	auto bytes = QByteArray();
	if (!ReadFileBytes(it->second.filePath, bytes, error)) {
		return false;
	}
	return WriteFileAtomic(destinationPath, bytes, error);
}

bool IconPackManager::deletePack(const QString &packId, QString *error) {
	if (error) {
		error->clear();
	}
	const auto it = _packs.find(packId);
	if (it == _packs.end()) {
		if (error) {
			*error = u"Icon pack not found: "_q + packId;
		}
		return false;
	}
	if (it->second.bundled) {
		if (error) {
			*error = u"Cannot delete a bundled icon pack"_q;
		}
		return false;
	}
	const auto path = it->second.filePath;
	if (!path.isEmpty() && QFileInfo::exists(path)) {
		auto file = QFile(path);
		if (!file.remove()) {
			if (error) {
				*error = file.errorString();
			}
			return false;
		}
	}
	_packs.erase(it);
	_order.removeAll(packId);
	_enabled.remove(packId);
	persistStackToSettings();
	rebuildSnapshot();
	notifyChanged();
	return true;
}

bool IconPackManager::setPackEnabled(const QString &packId, bool enabled) {
	if (!_packs.contains(packId)) {
		return false;
	}
	const auto wasEnabled = _enabled.contains(packId);
	if (wasEnabled == enabled) {
		return false;
	}
	if (enabled) {
		_enabled.emplace(packId);
	} else {
		_enabled.remove(packId);
	}
	persistStackToSettings();
	rebuildSnapshot();
	notifyChanged();
	return true;
}

bool IconPackManager::setOrder(const QStringList &orderedPackIds) {
	auto nextOrder = QStringList();
	auto seen = base::flat_set<QString>();
	for (const auto &packId : orderedPackIds) {
		if (_packs.contains(packId) && seen.emplace(packId).second) {
			nextOrder.push_back(packId);
		}
	}
	for (const auto &packId : _order) {
		if (_packs.contains(packId) && seen.emplace(packId).second) {
			nextOrder.push_back(packId);
		}
	}
	if (nextOrder == _order) {
		return false;
	}
	_order = std::move(nextOrder);
	persistStackToSettings();
	rebuildSnapshot();
	notifyChanged();
	return true;
}

bool IconPackManager::movePack(const QString &packId, int targetIndex) {
	const auto currentIndex = int(_order.indexOf(packId));
	if (currentIndex < 0) {
		return false;
	}
	const auto clamped = std::clamp(targetIndex, 0, int(_order.size()) - 1);
	if (clamped == currentIndex) {
		return false;
	}
	auto nextOrder = _order;
	nextOrder.move(currentIndex, clamped);
	return setOrder(nextOrder);
}

PackSummary IconPackManager::makeSummary(
		const QString &packId,
		const StoredPack &stored) const {
	return PackSummary{
		.metadata = stored.archive->metadata(),
		.bundled = stored.bundled,
		.enabled = _enabled.contains(packId),
		.desktopIconCount = stored.archive->resolvedDesktopIconCount(),
		.lottieOverrideCount = stored.archive->lottieOverrideCount(),
		.skippedAssetCount = stored.archive->skippedAssetCount(),
		.filePath = stored.filePath,
	};
}

std::vector<PackSummary> IconPackManager::packs() const {
	auto result = std::vector<PackSummary>();
	result.reserve(std::size_t(_order.size()));
	for (const auto &packId : _order) {
		if (const auto it = _packs.find(packId); it != _packs.end()) {
			result.push_back(makeSummary(packId, it->second));
		}
	}
	return result;
}

std::optional<PackSummary> IconPackManager::packSummary(
		const QString &packId) const {
	const auto it = _packs.find(packId);
	return (it != _packs.end())
		? std::optional<PackSummary>(makeSummary(packId, it->second))
		: std::nullopt;
}

std::shared_ptr<const IconPackArchive> IconPackManager::packArchive(
		const QString &packId) const {
	const auto it = _packs.find(packId);
	return (it != _packs.end()) ? it->second.archive : nullptr;
}

QStringList IconPackManager::order() const {
	return _order;
}

QStringList IconPackManager::enabledIds() const {
	auto ids = QStringList();
	for (const auto &packId : _order) {
		if (_enabled.contains(packId)) {
			ids.push_back(packId);
		}
	}
	return ids;
}

uint64 IconPackManager::revision() const {
	return _revision;
}

QByteArray IconPackManager::resolveStaticIcon(QLatin1String desktopKey) const {
	return resolveStaticIcon(QString::fromLatin1(desktopKey));
}

QByteArray IconPackManager::resolveStaticIcon(QStringView desktopKey) const {
	const auto snapshot = _resolverState ? _resolverState->load() : nullptr;
	if (!snapshot) {
		return QByteArray();
	}
	for (const auto &pack : snapshot->enabledPacks) {
		if (auto bytes = pack->resolveStaticIcon(desktopKey); !bytes.isEmpty()) {
			return bytes;
		}
	}
	return QByteArray();
}

std::optional<ResolvedLottieOverride> IconPackManager::resolveLottie(
		QStringView lottieKey) const {
	const auto snapshot = _resolverState ? _resolverState->load() : nullptr;
	if (!snapshot) {
		return std::nullopt;
	}
	for (const auto &pack : snapshot->enabledPacks) {
		if (auto resolved = pack->resolveLottie(lottieKey)) {
			return ResolvedLottieOverride{
				.packId = pack->metadata().packId,
				.overrideData = std::move(*resolved),
			};
		}
	}
	return std::nullopt;
}

StaticIconResolver IconPackManager::makeStaticIconResolver() const {
	const auto state = _resolverState;
	return [state](QLatin1String desktopKey) -> QByteArray {
		const auto snapshot = state ? state->load() : nullptr;
		if (!snapshot) {
			return QByteArray();
		}
		const auto key = QString::fromLatin1(desktopKey);
		for (const auto &pack : snapshot->enabledPacks) {
			if (auto bytes = pack->resolveStaticIcon(key); !bytes.isEmpty()) {
				return bytes;
			}
		}
		return QByteArray();
	};
}

LottieOverrideResolver IconPackManager::makeLottieResolver() const {
	const auto state = _resolverState;
	return [state](QStringView lottieKey)
	-> std::optional<ResolvedLottieOverride> {
		const auto snapshot = state ? state->load() : nullptr;
		if (!snapshot) {
			return std::nullopt;
		}
		for (const auto &pack : snapshot->enabledPacks) {
			if (auto resolved = pack->resolveLottie(lottieKey)) {
				return ResolvedLottieOverride{
					.packId = pack->metadata().packId,
					.overrideData = std::move(*resolved),
				};
			}
		}
		return std::nullopt;
	};
}

rpl::producer<> IconPackManager::changes() const {
	return _changes.events();
}

void IconPackManager::persistStackToSettings() {
	_settings.setStringList(
		Settings::Section::IconPacks,
		QString(kSettingsOrderKey),
		_order);
	_settings.setStringList(
		Settings::Section::IconPacks,
		QString(kSettingsEnabledKey),
		enabledIds());
}

void IconPackManager::rebuildSnapshot() {
	auto next = std::make_shared<ActiveStackSnapshot>();
	for (const auto &packId : _order) {
		if (!_enabled.contains(packId)) {
			continue;
		}
		if (const auto it = _packs.find(packId); it != _packs.end()) {
			next->enabledPacks.push_back(it->second.archive);
		}
	}
	if (_resolverState) {
		_resolverState->store(std::move(next));
	}
}

void IconPackManager::notifyChanged() {
	++_revision;
	_changes.fire({});
}

} // namespace WiredGram::IconPacks
