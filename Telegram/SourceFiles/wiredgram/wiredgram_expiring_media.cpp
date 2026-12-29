/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_expiring_media.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDataStream>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QIODevice>
#include <QtCore/QRandomGenerator>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>

#include <algorithm>
#include <array>
#include <cstring>
#include <unordered_set>

namespace WiredGram {
namespace {

constexpr auto kPayloadMagic = std::array<char, 4>{ 'W', 'G', 'T', '1' };
constexpr auto kPayloadVersion = quint8(1);
constexpr auto kBlobIdBytes = 16;
constexpr auto kEvictionBatchLimit = 64;
constexpr auto kOrphanScanPageSize = 512;
constexpr auto kReloadIndexLimit = 50000;
constexpr auto kSecondsPerDay = int64(86400);

[[nodiscard]] bool IsValidBlobId(const QString &blobId) {
	if (blobId.size() != kBlobIdBytes * 2) {
		return false;
	}
	for (const auto ch : blobId) {
		const auto c = ch.unicode();
		const auto isDigit = (c >= u'0' && c <= u'9');
		const auto isHex = (c >= u'a' && c <= u'f');
		if (!isDigit && !isHex) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] QString GenerateBlobId() {
	auto raw = QByteArray(kBlobIdBytes, Qt::Uninitialized);
	auto generator = QRandomGenerator::system();
	auto offset = qsizetype(0);
	while (offset < raw.size()) {
		const auto word = generator->generate();
		const auto chunk = std::min<qsizetype>(
			sizeof(word),
			raw.size() - offset);
		std::memcpy(raw.data() + offset, &word, size_t(chunk));
		offset += chunk;
	}
	return QString::fromLatin1(raw.toHex());
}

void WriteBytes(QDataStream &stream, const QByteArray &bytes) {
	stream << quint32(bytes.size());
	if (!bytes.isEmpty()) {
		stream.writeRawData(bytes.constData(), int(bytes.size()));
	}
}

[[nodiscard]] bool ReadBytes(QDataStream &stream, QByteArray &out) {
	auto size = quint32(0);
	stream >> size;
	if (stream.status() != QDataStream::Ok) {
		return false;
	}
	if (size == 0) {
		out.clear();
		return true;
	}
	if (size > quint32(16 * 1024 * 1024)) {
		return false;
	}
	out.resize(qsizetype(size));
	const auto read = stream.readRawData(out.data(), int(size));
	return (read == int(size)) && (stream.status() == QDataStream::Ok);
}

void WriteString(QDataStream &stream, const QString &value) {
	WriteBytes(stream, value.toUtf8());
}

[[nodiscard]] bool ReadString(QDataStream &stream, QString &out) {
	auto bytes = QByteArray();
	if (!ReadBytes(stream, bytes)) {
		return false;
	}
	out = QString::fromUtf8(bytes);
	return true;
}

[[nodiscard]] bool WriteEncryptedFileAtomic(
		const QString &finalPath,
		QByteArrayView ciphertext,
		QString *errorOut) {
	const auto dir = QFileInfo(finalPath).dir();
	if (!dir.exists() && !dir.mkpath(u"."_q)) {
		if (errorOut) {
			*errorOut = u"Failed to create TTL media directory: "_q
				+ dir.path();
		}
		return false;
	}
	QFile::setPermissions(
		dir.path(),
		QFileDevice::ReadOwner
			| QFileDevice::WriteOwner
			| QFileDevice::ExeOwner);

	auto file = QSaveFile(finalPath);
	if (!file.open(QIODevice::WriteOnly)
		|| !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
		|| file.write(ciphertext.data(), ciphertext.size()) != ciphertext.size()
		|| !file.commit()) {
		*errorOut = file.errorString();
		return false;
	}
	return true;
}

} // namespace

size_t ExpiringMediaArchive::KeyHash::operator()(
		const Key &key) const noexcept {
	const auto h1 = std::hash<uint64>{}(key.peerId);
	const auto h2 = std::hash<int64>{}(key.msgId);
	return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
}

QString ExpiringMediaArchive::SaveExpiringMediaKey() {
	return u"saveExpiringMedia"_q;
}

QString ExpiringMediaArchive::StorageDirName() {
	return u"wiredgram_ttl_media"_q;
}

QByteArray ExpiringMediaArchive::SerializeMetadataPayload(
		const ExpiringMediaMetadata &metadata) {
	auto out = QByteArray();
	auto stream = QDataStream(&out, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::BigEndian);
	stream.writeRawData(kPayloadMagic.data(), int(kPayloadMagic.size()));
	stream << kPayloadVersion;
	stream << quint8(metadata.mediaKind);
	stream << qint64(metadata.ttlSeconds);
	stream << quint8(metadata.expired ? 1 : 0);
	stream << qint64(metadata.expiredAt);
	WriteString(stream, metadata.blobId);
	WriteString(stream, metadata.mimeType);
	WriteString(stream, metadata.fileName);
	WriteBytes(stream, metadata.sha256);
	WriteBytes(stream, metadata.rawMtpMedia);
	return out;
}

auto ExpiringMediaArchive::DeserializeMetadataPayload(
		QByteArrayView bytes,
		uint64 peerId,
		int64 topicId,
		int64 msgId,
		int64 storedAt,
		int64 lastAccessedAt,
		int64 byteSize)
-> std::optional<ExpiringMediaMetadata> {
	if (bytes.size() < qsizetype(kPayloadMagic.size()) + 1) {
		return std::nullopt;
	}
	if (std::memcmp(bytes.data(), kPayloadMagic.data(), kPayloadMagic.size())
			!= 0) {
		return std::nullopt;
	}
	auto copy = QByteArray(bytes.data(), bytes.size());
	auto stream = QDataStream(&copy, QIODevice::ReadOnly);
	stream.setVersion(QDataStream::Qt_6_0);
	stream.setByteOrder(QDataStream::BigEndian);
	stream.skipRawData(int(kPayloadMagic.size()));

	auto version = quint8(0);
	auto kindRaw = quint8(0);
	auto ttlSeconds = qint64(0);
	auto expiredRaw = quint8(0);
	auto expiredAt = qint64(0);
	stream >> version >> kindRaw >> ttlSeconds >> expiredRaw >> expiredAt;
	if (stream.status() != QDataStream::Ok || version != kPayloadVersion) {
		return std::nullopt;
	}
	if (kindRaw > quint8(ExpiringMediaKind::Other)) {
		return std::nullopt;
	}

	auto result = ExpiringMediaMetadata{
		.peerId = peerId,
		.topicId = topicId,
		.msgId = msgId,
		.mediaKind = static_cast<ExpiringMediaKind>(kindRaw),
		.ttlSeconds = int64(ttlSeconds),
		.storedAt = storedAt,
		.lastAccessedAt = lastAccessedAt,
		.byteSize = byteSize,
		.expired = (expiredRaw != 0),
		.expiredAt = int64(expiredAt),
	};
	if (!ReadString(stream, result.blobId)
		|| !ReadString(stream, result.mimeType)
		|| !ReadString(stream, result.fileName)
		|| !ReadBytes(stream, result.sha256)
		|| !ReadBytes(stream, result.rawMtpMedia)) {
		return std::nullopt;
	}
	if (!result.blobId.isEmpty() && !IsValidBlobId(result.blobId)) {
		return std::nullopt;
	}
	return result;
}

DbStatus ExpiringMediaArchive::RemoveDirectory(const QString &dirPath) {
	if (dirPath.isEmpty()) {
		return {};
	}
	auto dir = QDir(dirPath);
	if (!dir.exists()) {
		return {};
	}
	if (!dir.removeRecursively()) {
		return {
			DbError::IoError,
			u"Failed to remove TTL media directory: "_q + dirPath,
		};
	}
	return {};
}

DbStatus ExpiringMediaArchive::RemoveDomainDirectories(
		const QString &tdataDir,
		const QString &domainDataName) {
	if (tdataDir.isEmpty() || domainDataName.isEmpty()) {
		return {
			DbError::InvalidArgument,
			u"Empty tdata directory or domain name"_q,
		};
	}
	auto cleanName = domainDataName;
	cleanName.replace(QChar('#'), QString());
	const auto basePrefix = u"user_"_q + cleanName;
	const auto numberedPrefix = basePrefix + QChar('#');
	const auto suffix = QChar('/') + StorageDirName();

	const auto dir = QDir(tdataDir);
	if (const auto status = RemoveDirectory(
			dir.filePath(basePrefix + suffix)); !status) {
		return status;
	}
	if (!dir.exists()) {
		return {};
	}
	const auto entries = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
	for (const auto &entry : entries) {
		if (entry == basePrefix || entry.startsWith(numberedPrefix)) {
			if (const auto status = RemoveDirectory(
					dir.filePath(entry + suffix)); !status) {
				return status;
			}
		}
	}
	return {};
}

int64 ExpiringMediaArchive::DirectoryDiskUsageBytes(const QString &dirPath) {
	if (dirPath.isEmpty()) {
		return 0;
	}
	const auto dir = QDir(dirPath);
	if (!dir.exists()) {
		return 0;
	}
	auto total = int64(0);
	const auto entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
	for (const auto &info : entries) {
		total += std::max(int64(0), int64(info.size()));
	}
	return total;
}

ExpiringMediaArchive::ExpiringMediaArchive(
	Settings &settings,
	Settings::AccountId accountId,
	LocalDatabase *database,
	QString storageDir,
	std::shared_ptr<const PayloadCipher> cipher,
	ExpiringMediaLimits limits)
: _settings(settings)
, _accountId(accountId)
, _database(database)
, _storageDir(std::move(storageDir))
, _cipher(std::move(cipher))
, _limits(limits)
, _enabledState(computeEnabled()) {
	_settings.sectionChanges(
		Settings::Section::Archive
	) | rpl::on_next([=] {
		refreshFromSettings();
	}, _lifetime);
	reloadFromDatabase();
}

Settings::AccountId ExpiringMediaArchive::accountId() const {
	return _accountId;
}

const QString &ExpiringMediaArchive::storageDir() const {
	return _storageDir;
}

LocalDatabase *ExpiringMediaArchive::database() const {
	return _database;
}

ExpiringMediaLimits ExpiringMediaArchive::limits() const {
	return _limits;
}

void ExpiringMediaArchive::setLimits(ExpiringMediaLimits limits) {
	_limits = limits;
}

void ExpiringMediaArchive::setStorage(
		LocalDatabase *database,
		QString storageDir,
		std::shared_ptr<const PayloadCipher> cipher) {
	_database = database;
	_storageDir = std::move(storageDir);
	_cipher = std::move(cipher);
	reloadFromDatabase();
}

void ExpiringMediaArchive::reloadFromDatabase() {
	_index.clear();
	if (!_database || !_database->isOpen()) {
		return;
	}
	const auto listed = _database->listAllExpiringMedia(kReloadIndexLimit);
	if (!listed) {
		return;
	}
	_index.reserve(listed.value.size());
	for (const auto &row : listed.value) {
		const auto parsed = DeserializeMetadataPayload(
			row.payload,
			row.peerId,
			row.topicId,
			row.msgId,
			row.storedAt,
			row.lastAccessedAt,
			row.byteSize);
		if (!parsed) {
			continue;
		}
		_index[Key{ row.peerId, row.msgId }] = IndexEntry{
			.expired = parsed->expired,
			.hasBlob = !parsed->blobId.isEmpty(),
		};
	}
}

void ExpiringMediaArchive::clearLocalState() {
	_index.clear();
}

bool ExpiringMediaArchive::saveExpiringMedia() const {
	return _enabledState.current();
}

rpl::producer<bool> ExpiringMediaArchive::saveExpiringMediaValue() const {
	return _enabledState.value();
}

bool ExpiringMediaArchive::setSaveExpiringMedia(bool enabled) {
	return _settings.setBool(
		Settings::Section::Archive,
		SaveExpiringMediaKey(),
		enabled);
}

auto ExpiringMediaArchive::entriesChanged() const
-> rpl::producer<std::pair<uint64, int64>> {
	return _entriesChanged.events();
}

bool ExpiringMediaArchive::hasEntry(uint64 peerId, int64 msgId) const {
	return _index.contains(Key{ peerId, msgId });
}

bool ExpiringMediaArchive::hasBlob(uint64 peerId, int64 msgId) const {
	const auto it = _index.find(Key{ peerId, msgId });
	return (it != _index.end()) && it->second.hasBlob;
}

bool ExpiringMediaArchive::isExpired(uint64 peerId, int64 msgId) const {
	const auto it = _index.find(Key{ peerId, msgId });
	return (it != _index.end()) && it->second.expired;
}

auto ExpiringMediaArchive::cachedEntries() const
-> std::vector<std::pair<uint64, int64>> {
	auto result = std::vector<std::pair<uint64, int64>>();
	result.reserve(_index.size());
	for (const auto &[key, entry] : _index) {
		result.emplace_back(key.peerId, key.msgId);
	}
	return result;
}

ExpiringStoreResult ExpiringMediaArchive::storeMedia(
		const ExpiringMediaMetadata &metadata,
		QByteArrayView mediaBytes,
		int64 nowSeconds) {
	if (!saveExpiringMedia()) {
		return {
			.outcome = ExpiringStoreOutcome::Disabled,
			.errorMessage = u"Expiring media archive is disabled"_q,
		};
	}
	if (!metadata.peerId || metadata.msgId <= 0) {
		return {
			.outcome = ExpiringStoreOutcome::InvalidArgument,
			.errorMessage = u"Invalid peerId or msgId"_q,
		};
	}
	const auto byteSize = int64(mediaBytes.size());
	if (byteSize < 0
		|| byteSize > _limits.maxFileBytes
		|| byteSize > _limits.maxTotalBytes) {
		return {
			.outcome = ExpiringStoreOutcome::FileTooLarge,
			.errorMessage = u"Expiring media exceeds size cap"_q,
		};
	}
	if (!_database || !_database->isOpen()) {
		return {
			.outcome = ExpiringStoreOutcome::NotConfigured,
			.errorMessage = u"Archive database is not open"_q,
		};
	}
	const auto cipher = activeCipher();
	if (byteSize > 0 && (_storageDir.isEmpty() || !cipher)) {
		return {
			.outcome = ExpiringStoreOutcome::NotConfigured,
			.errorMessage = u"Encrypted TTL media directory or cipher is missing"_q,
		};
	}

	auto previousBlobId = QString();
	auto previousSha256 = QByteArray();
	auto previousByteSize = int64(0);
	auto previousExpired = false;
	auto previousExpiredAt = int64(0);
	auto previousRawMtp = QByteArray();
	const auto existing = findMetadata(metadata.peerId, metadata.msgId);
	if (existing) {
		previousBlobId = existing.value.blobId;
		previousSha256 = existing.value.sha256;
		previousByteSize = existing.value.byteSize;
		previousExpired = existing.value.expired;
		previousExpiredAt = existing.value.expiredAt;
		previousRawMtp = existing.value.rawMtpMedia;
	}

	auto prepared = metadata;
	const auto timestamp = (nowSeconds > 0) ? nowSeconds : metadata.storedAt;
	prepared.storedAt = (metadata.storedAt > 0) ? metadata.storedAt : timestamp;
	prepared.lastAccessedAt = (metadata.lastAccessedAt > 0)
		? metadata.lastAccessedAt
		: prepared.storedAt;
	prepared.byteSize = byteSize;
	prepared.expired = metadata.expired || previousExpired;
	if (prepared.expired && prepared.expiredAt <= 0) {
		prepared.expiredAt = (previousExpiredAt > 0)
			? previousExpiredAt
			: timestamp;
	}
	if (prepared.rawMtpMedia.isEmpty() && !previousRawMtp.isEmpty()) {
		prepared.rawMtpMedia = previousRawMtp;
	}

	auto newBlobId = QString();
	if (byteSize > 0) {
		prepared.sha256 = QCryptographicHash::hash(
			mediaBytes,
			QCryptographicHash::Sha256);
		const auto encrypted = cipher->encrypt(mediaBytes);
		if (!encrypted) {
			return {
				.outcome = ExpiringStoreOutcome::EncryptionFailed,
				.errorMessage = u"Failed to encrypt TTL media blob"_q,
			};
		}
		newBlobId = GenerateBlobId();
		prepared.blobId = newBlobId;
		auto ioError = QString();
		if (!WriteEncryptedFileAtomic(
				blobFilePath(newBlobId),
				*encrypted,
				&ioError)) {
			return {
				.outcome = ExpiringStoreOutcome::IoError,
				.errorMessage = ioError,
			};
		}
	} else if (!previousBlobId.isEmpty()) {
		prepared.blobId = previousBlobId;
		prepared.sha256 = previousSha256;
		prepared.byteSize = previousByteSize;
	} else {
		prepared.blobId.clear();
		prepared.sha256.clear();
	}

	const auto record = ExpiringMediaRecord{
		.peerId = prepared.peerId,
		.topicId = prepared.topicId,
		.msgId = prepared.msgId,
		.storedAt = prepared.storedAt,
		.lastAccessedAt = prepared.lastAccessedAt,
		.byteSize = prepared.byteSize,
		.payload = SerializeMetadataPayload(prepared),
	};
	const auto dbStatus = _database->upsertExpiringMedia(record);
	if (!dbStatus) {
		if (!newBlobId.isEmpty()) {
			removeBlobFile(newBlobId);
		}
		return {
			.outcome = ExpiringStoreOutcome::DatabaseError,
			.dbStatus = dbStatus,
			.errorMessage = dbStatus.message,
		};
	}

	if (!previousBlobId.isEmpty()
		&& !newBlobId.isEmpty()
		&& previousBlobId != newBlobId) {
		removeBlobFile(previousBlobId);
	}

	_index[Key{ prepared.peerId, prepared.msgId }] = IndexEntry{
		.expired = prepared.expired,
		.hasBlob = !prepared.blobId.isEmpty(),
	};
	auto evicted = enforceTotalCap(prepared.peerId, prepared.msgId);
	_entriesChanged.fire({ prepared.peerId, prepared.msgId });
	return {
		.outcome = ExpiringStoreOutcome::Stored,
		.metadata = std::move(prepared),
		.evictedMessages = std::move(evicted),
	};
}

DbStatus ExpiringMediaArchive::markExpired(
		uint64 peerId,
		int64 msgId,
		int64 expiredAt,
		const std::optional<ExpiringMediaMetadata> &fallbackMeta) {
	if (!peerId || msgId <= 0) {
		return { DbError::InvalidArgument, u"Invalid peerId or msgId"_q };
	}
	if (!_database || !_database->isOpen()) {
		return { DbError::NotOpen, u"Archive database is not open"_q };
	}

	auto updated = ExpiringMediaMetadata();
	const auto existing = findMetadata(peerId, msgId);
	if (existing) {
		updated = existing.value;
		updated.expired = true;
		if (updated.expiredAt <= 0) {
			updated.expiredAt = expiredAt;
		}
		if (fallbackMeta) {
			if (updated.rawMtpMedia.isEmpty()
				&& !fallbackMeta->rawMtpMedia.isEmpty()) {
				updated.rawMtpMedia = fallbackMeta->rawMtpMedia;
			}
			if (updated.ttlSeconds <= 0 && fallbackMeta->ttlSeconds > 0) {
				updated.ttlSeconds = fallbackMeta->ttlSeconds;
			}
			if (updated.mediaKind == ExpiringMediaKind::None) {
				updated.mediaKind = fallbackMeta->mediaKind;
			}
		}
	} else if (saveExpiringMedia() && fallbackMeta) {
		updated = *fallbackMeta;
		updated.peerId = peerId;
		updated.msgId = msgId;
		updated.byteSize = 0;
		updated.blobId.clear();
		updated.sha256.clear();
		updated.expired = true;
		updated.expiredAt = expiredAt;
		if (updated.storedAt <= 0) {
			updated.storedAt = expiredAt;
		}
		if (updated.lastAccessedAt <= 0) {
			updated.lastAccessedAt = updated.storedAt;
		}
	} else {
		return { DbError::NotFound, u"Expiring media entry not found"_q };
	}

	const auto status = _database->upsertExpiringMedia(ExpiringMediaRecord{
		.peerId = updated.peerId,
		.topicId = updated.topicId,
		.msgId = updated.msgId,
		.storedAt = updated.storedAt,
		.lastAccessedAt = updated.lastAccessedAt,
		.byteSize = updated.byteSize,
		.payload = SerializeMetadataPayload(updated),
	});
	if (status) {
		_index[Key{ peerId, msgId }] = IndexEntry{
			.expired = true,
			.hasBlob = !updated.blobId.isEmpty(),
		};
		_entriesChanged.fire({ peerId, msgId });
	}
	return status;
}

ExpiringReadResult ExpiringMediaArchive::readMedia(
		uint64 peerId,
		int64 msgId,
		int64 nowSeconds,
		bool touchLru) const {
	const auto found = findMetadata(peerId, msgId);
	if (!found) {
		return { .status = found.status };
	}
	auto meta = found.value;
	auto bytes = QByteArray();
	if (!meta.blobId.isEmpty()) {
		const auto cipher = activeCipher();
		if (_storageDir.isEmpty() || !cipher) {
			return {
				.status = {
					DbError::NotOpen,
					u"Encrypted TTL media directory or cipher is missing"_q,
				},
			};
		}
		const auto path = blobFilePath(meta.blobId);
		auto file = QFile(path);
		if (!file.open(QIODevice::ReadOnly)) {
			return {
				.status = {
					DbError::NotFound,
					u"Encrypted TTL media blob not found: "_q + path,
				},
			};
		}
		const auto ciphertext = file.readAll();
		file.close();
		const auto decrypted = cipher->decrypt(ciphertext);
		if (!decrypted) {
			return {
				.status = {
					DbError::DecryptionFailed,
					u"Failed to decrypt TTL media blob"_q,
				},
			};
		}
		if (!meta.sha256.isEmpty()) {
			const auto actualHash = QCryptographicHash::hash(
				*decrypted,
				QCryptographicHash::Sha256);
			if (actualHash != meta.sha256) {
				return {
					.status = {
						DbError::DecryptionFailed,
						u"TTL media integrity check failed"_q,
					},
				};
			}
		}
		bytes = *decrypted;
	}
	if (touchLru && nowSeconds > 0 && _database && _database->isOpen()) {
		const auto touched = _database->touchExpiringMedia(
			peerId,
			msgId,
			nowSeconds);
		if (touched) {
			meta.lastAccessedAt = nowSeconds;
		}
	}
	return {
		.status = {},
		.metadata = std::move(meta),
		.mediaBytes = std::move(bytes),
	};
}

DbResult<ExpiringMediaMetadata> ExpiringMediaArchive::findMetadata(
		uint64 peerId,
		int64 msgId) const {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, {} };
	}
	const auto found = _database->findExpiringMedia(peerId, msgId);
	if (!found) {
		return { found.status, {} };
	}
	const auto parsed = DeserializeMetadataPayload(
		found.value.payload,
		found.value.peerId,
		found.value.topicId,
		found.value.msgId,
		found.value.storedAt,
		found.value.lastAccessedAt,
		found.value.byteSize);
	if (!parsed) {
		return {
			{ DbError::DecryptionFailed, u"Malformed expiring media metadata"_q },
			{},
		};
	}
	return { {}, *parsed };
}

DbStatus ExpiringMediaArchive::burnMessage(uint64 peerId, int64 msgId) {
	if (!peerId || msgId <= 0) {
		return { DbError::InvalidArgument, u"Invalid peerId or msgId"_q };
	}
	auto blobId = QString();
	const auto found = findMetadata(peerId, msgId);
	if (found) {
		blobId = found.value.blobId;
	}
	if (!blobId.isEmpty() && !removeBlobFile(blobId)) {
		return { DbError::IoError, u"Could not remove expiring media"_q };
	}
	_index.erase(Key{ peerId, msgId });
	if (!_database || !_database->isOpen()) {
		_entriesChanged.fire({ peerId, msgId });
		return {};
	}
	const auto status = _database->deleteExpiringMedia(peerId, msgId);
	if (status) {
		_entriesChanged.fire({ peerId, msgId });
	}
	return status;
}

DbStatus ExpiringMediaArchive::burnPeer(uint64 peerId) {
	if (!peerId) {
		return { DbError::InvalidArgument, u"Invalid peerId"_q };
	}
	if (_database && _database->isOpen()) {
		const auto rows = _database->listExpiringMediaForPeer(peerId);
		if (rows) {
			for (const auto &row : rows.value) {
				if (const auto parsed = DeserializeMetadataPayload(
						row.payload,
						row.peerId,
						row.topicId,
						row.msgId,
						row.storedAt,
						row.lastAccessedAt,
						row.byteSize)) {
					if (!parsed->blobId.isEmpty()
						&& !removeBlobFile(parsed->blobId)) {
						return { DbError::IoError, u"Could not remove expiring media"_q };
					}
				}
			}
		}
	}
	for (auto it = _index.begin(); it != _index.end();) {
		if (it->first.peerId == peerId) {
			it = _index.erase(it);
		} else {
			++it;
		}
	}
	if (!_database || !_database->isOpen()) {
		_entriesChanged.fire({ peerId, 0 });
		return {};
	}
	const auto status = _database->deleteExpiringMediaForPeer(peerId);
	if (status) {
		_entriesChanged.fire({ peerId, 0 });
	}
	return status;
}

DbResult<int> ExpiringMediaArchive::pruneExpired(
		int64 nowSeconds,
		int retentionDays) {
	if (retentionDays <= 0 || nowSeconds <= 0) {
		return { {}, 0 };
	}
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	const auto span = int64(retentionDays) * kSecondsPerDay;
	const auto cutoff = (nowSeconds > span) ? (nowSeconds - span) : int64(0);
	if (cutoff <= 0) {
		return { {}, 0 };
	}

	auto removedCount = 0;
	auto firstError = DbStatus();
	auto failedKeys = std::unordered_set<Key, KeyHash>();
	while (true) {
		const auto batch = _database->listExpiringMediaOlderThan(
			cutoff,
			kEvictionBatchLimit + int(failedKeys.size()));
		if (!batch) {
			return { firstError.ok() ? batch.status : firstError, removedCount };
		}
		if (batch.value.empty()) {
			break;
		}
		auto removedInBatch = 0;
		for (const auto &row : batch.value) {
			const auto key = Key{ row.peerId, row.msgId };
			if (failedKeys.contains(key)) {
				continue;
			}
			const auto parsed = DeserializeMetadataPayload(
				row.payload,
				row.peerId,
				row.topicId,
				row.msgId,
				row.storedAt,
				row.lastAccessedAt,
				row.byteSize);
			if (!parsed) {
				if (firstError.ok()) {
					firstError = {
						DbError::DecryptionFailed,
						u"Malformed expiring media metadata during pruning"_q,
					};
				}
				failedKeys.insert(key);
				continue;
			}
			if (!parsed->blobId.isEmpty() && !removeBlobFile(parsed->blobId)) {
				if (firstError.ok()) {
					firstError = {
						DbError::IoError,
						u"Failed to remove expired expiring media blob"_q,
					};
				}
				failedKeys.insert(key);
				continue;
			}
			const auto deleted = _database->deleteExpiringMedia(
				row.peerId,
				row.msgId);
			if (!deleted) {
				if (firstError.ok()) {
					firstError = deleted;
				}
				failedKeys.insert(key);
				continue;
			}
			_index.erase(key);
			_entriesChanged.fire({ row.peerId, row.msgId });
			++removedCount;
			++removedInBatch;
		}
		if (removedInBatch == 0) {
			break;
		}
	}
	return { firstError, removedCount };
}

DbResult<int> ExpiringMediaArchive::pruneOrphanedFiles() const {
	if (_storageDir.isEmpty()) {
		return { {}, 0 };
	}
	const auto dir = QDir(_storageDir);
	if (!dir.exists()) {
		return { {}, 0 };
	}
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	auto referenced = QSet<QString>();
	auto cursor = std::optional<std::pair<uint64, int64>>();
	while (true) {
		const auto page = _database->listExpiringMediaPage(
			cursor,
			kOrphanScanPageSize);
		if (!page) {
			return { page.status, 0 };
		}
		if (page.value.empty()) {
			break;
		}
		for (const auto &row : page.value) {
			cursor = { row.peerId, row.msgId };
			const auto parsed = DeserializeMetadataPayload(
				row.payload,
				row.peerId,
				row.topicId,
				row.msgId,
				row.storedAt,
				row.lastAccessedAt,
				row.byteSize);
			if (!parsed) {
				return {
					{
						DbError::DecryptionFailed,
						u"Malformed expiring media metadata; skipping orphan cleanup"_q,
					},
					0,
				};
			}
			if (!parsed->blobId.isEmpty()) {
				referenced.insert(parsed->blobId);
			}
		}
		if (int(page.value.size()) < kOrphanScanPageSize) {
			break;
		}
	}

	auto removed = 0;
	auto firstError = DbStatus();
	const auto entries = dir.entryInfoList(
		{ u"*.wgt"_q },
		QDir::Files | QDir::NoDotAndDotDot);
	for (const auto &info : entries) {
		const auto stem = info.completeBaseName();
		if (!referenced.contains(stem)) {
			if (QFile::remove(info.absoluteFilePath())) {
				++removed;
			} else if (firstError.ok()) {
				firstError = {
					DbError::IoError,
					u"Failed to remove orphaned TTL media file: "_q
						+ info.absoluteFilePath(),
				};
			}
		}
	}
	return { firstError, removed };
}

DbStatus ExpiringMediaArchive::wipeAll() {
	auto previousKeys = cachedEntries();
	_index.clear();
	auto result = DbStatus();
	if (_database && _database->isOpen()) {
		const auto dbStatus = _database->deleteAllExpiringMedia();
		if (!dbStatus) {
			result = dbStatus;
		}
	}
	const auto dirStatus = RemoveDirectory(_storageDir);
	if (!dirStatus && result.ok()) {
		result = dirStatus;
	}
	for (const auto &key : previousKeys) {
		_entriesChanged.fire_copy(key);
	}
	return result;
}

int64 ExpiringMediaArchive::diskUsageBytes() const {
	return DirectoryDiskUsageBytes(_storageDir);
}

DbResult<int64> ExpiringMediaArchive::totalBytes() const {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	return _database->totalExpiringMediaBytes();
}

DbResult<int64> ExpiringMediaArchive::count(
		std::optional<uint64> peerId) const {
	if (!_database || !_database->isOpen()) {
		return { { DbError::NotOpen, u"Archive database is not open"_q }, 0 };
	}
	return _database->countExpiringMedia(peerId);
}

bool ExpiringMediaArchive::computeEnabled() const {
	return _settings.boolValue(
		Settings::Section::Archive,
		SaveExpiringMediaKey(),
		false);
}

void ExpiringMediaArchive::refreshFromSettings() {
	_enabledState = computeEnabled();
}

QString ExpiringMediaArchive::blobFilePath(const QString &blobId) const {
	return QDir(_storageDir).filePath(blobId + u".wgt"_q);
}

bool ExpiringMediaArchive::removeBlobFile(const QString &blobId) const {
	if (_storageDir.isEmpty() || !IsValidBlobId(blobId)) {
		return false;
	}
	const auto path = blobFilePath(blobId);
	if (!QFileInfo::exists(path)) {
		return true;
	}
	return QFile::remove(path);
}

std::shared_ptr<const PayloadCipher> ExpiringMediaArchive::activeCipher() const {
	if (_cipher) {
		return _cipher;
	}
	return _database ? _database->payloadCipher() : nullptr;
}

auto ExpiringMediaArchive::enforceTotalCap(
		uint64 protectedPeerId,
		int64 protectedMsgId)
-> std::vector<std::pair<uint64, int64>> {
	auto evicted = std::vector<std::pair<uint64, int64>>();
	if (!_database || !_database->isOpen()) {
		return evicted;
	}
	const auto totalResult = _database->totalExpiringMediaBytes();
	if (!totalResult) {
		return evicted;
	}
	auto total = totalResult.value;
	while (total > _limits.maxTotalBytes) {
		const auto oldest = _database->listExpiringMediaOldest(
			kEvictionBatchLimit);
		if (!oldest || oldest.value.empty()) {
			break;
		}
		auto evictedAny = false;
		for (const auto &row : oldest.value) {
			if (total <= _limits.maxTotalBytes) {
				break;
			}
			if (row.peerId == protectedPeerId
				&& row.msgId == protectedMsgId) {
				continue;
			}
			if (const auto parsed = DeserializeMetadataPayload(
					row.payload,
					row.peerId,
					row.topicId,
					row.msgId,
					row.storedAt,
					row.lastAccessedAt,
					row.byteSize)) {
				if (!parsed->blobId.isEmpty()
					&& !removeBlobFile(parsed->blobId)) {
					continue;
				}
			}
			if (_database->deleteExpiringMedia(row.peerId, row.msgId)) {
				_index.erase(Key{ row.peerId, row.msgId });
				total = std::max(int64(0), total - row.byteSize);
				evicted.emplace_back(row.peerId, row.msgId);
				_entriesChanged.fire({ row.peerId, row.msgId });
				evictedAny = true;
			}
		}
		if (!evictedAny) {
			break;
		}
	}
	return evicted;
}

} // namespace WiredGram
