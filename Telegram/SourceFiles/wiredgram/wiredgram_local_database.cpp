/*
This file is part of Telegram Desktop,
the official desktop application for the Telegram messaging service.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "wiredgram/wiredgram_local_database.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QRandomGenerator>

#include <sqlite3.h>

#include <array>
#include <cstring>
#include <limits>

namespace WiredGram {
namespace {

constexpr auto kEnvelopeVersion = uint8(1);
constexpr auto kMagic = std::array<char, 4>{ 'W', 'G', 'D', '1' };
constexpr auto kNonceSize = qsizetype(16);
constexpr auto kLengthSize = qsizetype(4);
constexpr auto kTagSize = qsizetype(32);
constexpr auto kBlockSize = qsizetype(16);
constexpr auto kInnerHeaderSize = qsizetype(kMagic.size())
	+ kLengthSize
	+ kNonceSize;
constexpr auto kInnerFixedSize = kInnerHeaderSize + kTagSize;
constexpr auto kMinInnerSize = ((kInnerFixedSize + kBlockSize - 1)
	/ kBlockSize) * kBlockSize;
constexpr auto kMinCiphertextSize = 1 + kNonceSize + kMinInnerSize;

constexpr auto kMigrationV1Sql = R"sql(
CREATE TABLE IF NOT EXISTS archived_messages (
	peer_id INTEGER NOT NULL,
	topic_id INTEGER NOT NULL DEFAULT 0,
	msg_id INTEGER NOT NULL,
	sent_at INTEGER NOT NULL,
	archived_at INTEGER NOT NULL,
	payload BLOB NOT NULL,
	PRIMARY KEY (peer_id, msg_id)
);
CREATE INDEX IF NOT EXISTS idx_archived_messages_peer_topic_msg
	ON archived_messages (peer_id, topic_id, msg_id DESC);
CREATE INDEX IF NOT EXISTS idx_archived_messages_archived_at
	ON archived_messages (archived_at ASC, peer_id, msg_id);

CREATE TABLE IF NOT EXISTS message_edit_revisions (
	id INTEGER PRIMARY KEY AUTOINCREMENT,
	peer_id INTEGER NOT NULL,
	topic_id INTEGER NOT NULL DEFAULT 0,
	msg_id INTEGER NOT NULL,
	edit_date INTEGER NOT NULL,
	captured_at INTEGER NOT NULL,
	payload BLOB NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_message_edit_revisions_msg
	ON message_edit_revisions (peer_id, msg_id, edit_date DESC, id DESC);
CREATE INDEX IF NOT EXISTS idx_message_edit_revisions_peer_topic
	ON message_edit_revisions (peer_id, topic_id, msg_id DESC);
CREATE INDEX IF NOT EXISTS idx_message_edit_revisions_captured_at
	ON message_edit_revisions (captured_at ASC, id ASC);

CREATE TABLE IF NOT EXISTS ghost_read_watermarks (
	peer_id INTEGER NOT NULL,
	topic_id INTEGER NOT NULL DEFAULT 0,
	updated_at INTEGER NOT NULL,
	payload BLOB NOT NULL,
	PRIMARY KEY (peer_id, topic_id)
);
CREATE INDEX IF NOT EXISTS idx_ghost_read_watermarks_updated_at
	ON ghost_read_watermarks (updated_at ASC);

CREATE TABLE IF NOT EXISTS chat_privacy_rules (
	peer_id INTEGER PRIMARY KEY,
	updated_at INTEGER NOT NULL,
	payload BLOB NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_chat_privacy_rules_updated_at
	ON chat_privacy_rules (updated_at ASC);

CREATE TABLE IF NOT EXISTS hidden_participants (
	channel_id INTEGER NOT NULL,
	user_id INTEGER NOT NULL,
	last_seen_at INTEGER NOT NULL,
	payload BLOB NOT NULL,
	PRIMARY KEY (channel_id, user_id)
);
CREATE INDEX IF NOT EXISTS idx_hidden_participants_channel_last_seen
	ON hidden_participants (channel_id, last_seen_at DESC, user_id DESC);
)sql";

constexpr auto kMigrationV2Sql = R"sql(
CREATE TABLE IF NOT EXISTS expiring_media (
	peer_id INTEGER NOT NULL,
	topic_id INTEGER NOT NULL DEFAULT 0,
	msg_id INTEGER NOT NULL,
	stored_at INTEGER NOT NULL,
	last_accessed_at INTEGER NOT NULL,
	byte_size INTEGER NOT NULL,
	payload BLOB NOT NULL,
	PRIMARY KEY (peer_id, msg_id)
);
CREATE INDEX IF NOT EXISTS idx_expiring_media_lru
	ON expiring_media (last_accessed_at ASC, stored_at ASC, peer_id ASC, msg_id ASC);
CREATE INDEX IF NOT EXISTS idx_expiring_media_peer
	ON expiring_media (peer_id, msg_id);
)sql";

struct MigrationStep {
	int version = 0;
	const char *sql = nullptr;
};

constexpr auto kMigrations = std::array<MigrationStep, 2>{{
	{ 1, kMigrationV1Sql },
	{ 2, kMigrationV2Sql },
}};

void FillRandomBytes(char *dst, qsizetype size) {
	auto generator = QRandomGenerator::system();
	auto offset = qsizetype(0);
	while (offset < size) {
		const auto word = generator->generate();
		const auto chunk = std::min<qsizetype>(sizeof(word), size - offset);
		std::memcpy(dst + offset, &word, size_t(chunk));
		offset += chunk;
	}
}

void WriteLe32(char *dst, uint32 value) {
	dst[0] = char(value & 0xFF);
	dst[1] = char((value >> 8) & 0xFF);
	dst[2] = char((value >> 16) & 0xFF);
	dst[3] = char((value >> 24) & 0xFF);
}

[[nodiscard]] uint32 ReadLe32(const char *src) {
	return uint32(uchar(src[0]))
		| (uint32(uchar(src[1])) << 8)
		| (uint32(uchar(src[2])) << 16)
		| (uint32(uchar(src[3])) << 24);
}

[[nodiscard]] QByteArray ComputeEnvelopeTag(
		uint8 version,
		QByteArrayView body) {
	auto hash = QCryptographicHash(QCryptographicHash::Sha256);
	const auto versionByte = char(version);
	hash.addData(QByteArrayView(&versionByte, 1));
	hash.addData(body);
	return hash.result();
}

[[nodiscard]] bool ConstantTimeEqual(QByteArrayView a, QByteArrayView b) {
	if (a.size() != b.size()) {
		return false;
	}
	auto diff = uchar(0);
	for (auto i = qsizetype(0); i < a.size(); ++i) {
		diff |= uchar(a[i]) ^ uchar(b[i]);
	}
	return diff == 0;
}

class Statement final {
public:
	Statement() = default;
	~Statement() {
		reset();
	}

	Statement(const Statement &) = delete;
	Statement &operator=(const Statement &) = delete;

	[[nodiscard]] DbStatus prepare(sqlite3 *db, const char *sql) {
		reset();
		const auto rc = sqlite3_prepare_v2(db, sql, -1, &_stmt, nullptr);
		if (rc != SQLITE_OK || !_stmt) {
			return {
				DbError::SqliteError,
				QString::fromUtf8(sqlite3_errmsg(db)),
			};
		}
		return {};
	}

	[[nodiscard]] sqlite3_stmt *get() const {
		return _stmt;
	}

	void reset() {
		if (_stmt) {
			sqlite3_finalize(_stmt);
			_stmt = nullptr;
		}
	}

private:
	sqlite3_stmt *_stmt = nullptr;

};

[[nodiscard]] sqlite3_int64 ToSqlInt64(uint64 value) {
	return static_cast<sqlite3_int64>(value);
}

[[nodiscard]] uint64 FromSqlUint64(sqlite3_int64 value) {
	return static_cast<uint64>(value);
}

[[nodiscard]] QByteArray ReadBlobColumn(sqlite3_stmt *stmt, int col) {
	const auto ptr = sqlite3_column_blob(stmt, col);
	const auto size = sqlite3_column_bytes(stmt, col);
	if (!ptr || size <= 0) {
		return {};
	}
	return QByteArray(static_cast<const char*>(ptr), size);
}

[[nodiscard]] bool BindBlob(
		sqlite3_stmt *stmt,
		int index,
		QByteArrayView bytes) {
	const auto data = bytes.isEmpty()
		? static_cast<const void*>("")
		: static_cast<const void*>(bytes.data());
	return sqlite3_bind_blob(
		stmt,
		index,
		data,
		int(bytes.size()),
		SQLITE_TRANSIENT) == SQLITE_OK;
}

[[nodiscard]] DbStatus SqliteError(sqlite3 *db) {
	return {
		DbError::SqliteError,
		QString::fromUtf8(sqlite3_errmsg(db)),
	};
}

[[nodiscard]] DbStatus NotOpenError() {
	return { DbError::NotOpen, u"Database is not open"_q };
}

void RollbackSql(sqlite3 *db) {
	sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
}

[[nodiscard]] DbStatus ExecSql(sqlite3 *db, const char *sql) {
	char *errMsg = nullptr;
	const auto rc = sqlite3_exec(db, sql, nullptr, nullptr, &errMsg);
	if (rc != SQLITE_OK) {
		const auto message = errMsg
			? QString::fromUtf8(errMsg)
			: QString::fromUtf8(sqlite3_errmsg(db));
		if (errMsg) {
			sqlite3_free(errMsg);
		}
		return { DbError::SqliteError, message };
	}
	return {};
}

[[nodiscard]] DbResult<QString> QuerySingleText(
		sqlite3 *db,
		const char *sql) {
	auto stmt = Statement();
	if (const auto status = stmt.prepare(db, sql); !status) {
		return { status, {} };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_ROW) {
		const auto raw = sqlite3_column_text(stmt.get(), 0);
		return {
			{},
			raw ? QString::fromUtf8(reinterpret_cast<const char*>(raw)) : QString(),
		};
	}
	if (rc == SQLITE_DONE) {
		return { { DbError::NotFound, u"No row returned"_q }, {} };
	}
	return {
		{ DbError::SqliteError, QString::fromUtf8(sqlite3_errmsg(db)) },
		{},
	};
}

} // namespace

BlockPayloadCipher::BlockPayloadCipher(
	BlockTransform encryptBlock,
	BlockTransform decryptBlock)
: _encryptBlock(std::move(encryptBlock))
, _decryptBlock(std::move(decryptBlock)) {
}

std::optional<QByteArray> BlockPayloadCipher::encrypt(
		QByteArrayView plaintext) const {
	if (!_encryptBlock) {
		return std::nullopt;
	}
	const auto maxPayload = qsizetype(std::numeric_limits<uint32>::max())
		- kInnerFixedSize
		- kBlockSize;
	if (plaintext.size() < 0 || plaintext.size() > maxPayload) {
		return std::nullopt;
	}

	auto nonce = std::array<char, kNonceSize>{};
	FillRandomBytes(nonce.data(), kNonceSize);

	const auto rawInner = kInnerFixedSize + plaintext.size();
	const auto paddedInner = ((rawInner + kBlockSize - 1) / kBlockSize)
		* kBlockSize;
	const auto padLen = paddedInner - rawInner;

	auto inner = QByteArray(paddedInner, Qt::Uninitialized);
	std::memcpy(inner.data(), kMagic.data(), kMagic.size());
	WriteLe32(inner.data() + 4, uint32(plaintext.size()));
	std::memcpy(inner.data() + 8, nonce.data(), kNonceSize);
	if (!plaintext.isEmpty()) {
		std::memcpy(
			inner.data() + kInnerHeaderSize,
			plaintext.data(),
			size_t(plaintext.size()));
	}
	if (padLen > 0) {
		FillRandomBytes(
			inner.data() + kInnerHeaderSize + plaintext.size(),
			padLen);
	}
	const auto tag = ComputeEnvelopeTag(
		kEnvelopeVersion,
		QByteArrayView(inner.constData(), paddedInner - kTagSize));
	std::memcpy(
		inner.data() + paddedInner - kTagSize,
		tag.constData(),
		size_t(kTagSize));

	auto out = QByteArray(1 + kNonceSize + paddedInner, Qt::Uninitialized);
	out[0] = char(kEnvelopeVersion);
	std::memcpy(out.data() + 1, nonce.data(), kNonceSize);
	const auto ok = _encryptBlock(
		inner.constData(),
		out.data() + 1 + kNonceSize,
		uint32(paddedInner),
		nonce.data());
	if (!ok) {
		return std::nullopt;
	}
	return out;
}

std::optional<QByteArray> BlockPayloadCipher::decrypt(
		QByteArrayView ciphertext) const {
	if (!_decryptBlock || ciphertext.size() < kMinCiphertextSize) {
		return std::nullopt;
	}
	if (uint8(ciphertext[0]) != kEnvelopeVersion) {
		return std::nullopt;
	}
	const auto encryptedLen = ciphertext.size() - 1 - kNonceSize;
	if (encryptedLen < kMinInnerSize || (encryptedLen & 0x0F)) {
		return std::nullopt;
	}
	const auto nonce = ciphertext.sliced(1, kNonceSize);
	auto inner = QByteArray(encryptedLen, Qt::Uninitialized);
	const auto ok = _decryptBlock(
		ciphertext.data() + 1 + kNonceSize,
		inner.data(),
		uint32(encryptedLen),
		nonce.data());
	if (!ok) {
		return std::nullopt;
	}

	const auto expectedTag = ComputeEnvelopeTag(
		kEnvelopeVersion,
		QByteArrayView(inner.constData(), encryptedLen - kTagSize));
	const auto actualTag = QByteArrayView(
		inner.constData() + encryptedLen - kTagSize,
		kTagSize);
	if (!ConstantTimeEqual(actualTag, expectedTag)) {
		return std::nullopt;
	}
	if (std::memcmp(inner.constData(), kMagic.data(), kMagic.size()) != 0) {
		return std::nullopt;
	}
	const auto nonceEcho = QByteArrayView(inner.constData() + 8, kNonceSize);
	if (!ConstantTimeEqual(nonceEcho, nonce)) {
		return std::nullopt;
	}

	const auto payloadLen = qsizetype(ReadLe32(inner.constData() + 4));
	const auto rawInner = int64(kInnerFixedSize) + int64(payloadLen);
	const auto expectedPadded = ((rawInner + kBlockSize - 1) / kBlockSize)
		* kBlockSize;
	if (expectedPadded != int64(encryptedLen)) {
		return std::nullopt;
	}
	return QByteArray(inner.constData() + kInnerHeaderSize, payloadLen);
}

LocalDatabase::~LocalDatabase() {
	close();
}

DbStatus LocalDatabase::open(
		const QString &path,
		std::shared_ptr<const PayloadCipher> cipher) {
	auto lock = std::scoped_lock(_mutex);
	closeLocked();

	if (path.isEmpty() || !cipher) {
		return {
			DbError::InvalidArgument,
			u"Database path and payload cipher are required"_q,
		};
	}

	const auto parentDir = QFileInfo(path).dir();
	if (!parentDir.exists() && !parentDir.mkpath(u"."_q)) {
		return {
			DbError::IoError,
			u"Failed to create directory: "_q + parentDir.path(),
		};
	}

	const auto utf8Path = path.toUtf8();
	sqlite3 *raw = nullptr;
	const auto flags = SQLITE_OPEN_READWRITE
		| SQLITE_OPEN_CREATE
		| SQLITE_OPEN_FULLMUTEX;
	const auto rc = sqlite3_open_v2(utf8Path.constData(), &raw, flags, nullptr);
	if (rc != SQLITE_OK || !raw) {
		const auto message = raw
			? QString::fromUtf8(sqlite3_errmsg(raw))
			: u"sqlite3_open_v2 failed"_q;
		if (raw) {
			sqlite3_close(raw);
		}
		return { DbError::SqliteError, message };
	}

	_db = raw;
	_path = path;
	_cipher = std::move(cipher);

	if (const auto status = configurePragmasLocked(); !status) {
		closeLocked();
		return status;
	}
	if (const auto status = runMigrationsLocked(); !status) {
		closeLocked();
		return status;
	}
	return {};
}

void LocalDatabase::close() {
	auto lock = std::scoped_lock(_mutex);
	closeLocked();
}

void LocalDatabase::closeLocked() {
	if (_db) {
		sqlite3_close(_db);
		_db = nullptr;
	}
	_path.clear();
	_cipher.reset();
}

bool LocalDatabase::isOpen() const {
	auto lock = std::scoped_lock(_mutex);
	return _db != nullptr;
}

QString LocalDatabase::path() const {
	auto lock = std::scoped_lock(_mutex);
	return _path;
}

int LocalDatabase::schemaVersion() const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return 0;
	}
	const auto result = queryUserVersionLocked();
	return result ? result.value : 0;
}

QString LocalDatabase::journalMode() const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return {};
	}
	const auto result = QuerySingleText(_db, "PRAGMA journal_mode;");
	return result ? result.value : QString();
}

std::shared_ptr<const PayloadCipher> LocalDatabase::payloadCipher() const {
	auto lock = std::scoped_lock(_mutex);
	return _cipher;
}

DbStatus LocalDatabase::configurePragmasLocked() {
	if (sqlite3_busy_timeout(_db, kBusyTimeoutMs) != SQLITE_OK) {
		return {
			DbError::SqliteError,
			QString::fromUtf8(sqlite3_errmsg(_db)),
		};
	}
	const auto journal = QuerySingleText(_db, "PRAGMA journal_mode=WAL;");
	if (!journal) {
		return journal.status;
	}
	if (journal.value.compare(u"wal"_q, Qt::CaseInsensitive) != 0) {
		return {
			DbError::SqliteError,
			u"Failed to enable WAL journal mode, got: "_q + journal.value,
		};
	}
	if (const auto status = ExecSql(_db, "PRAGMA synchronous=NORMAL;"); !status) {
		return status;
	}
	if (const auto status = ExecSql(_db, "PRAGMA foreign_keys=ON;"); !status) {
		return status;
	}
	return {};
}

DbResult<int> LocalDatabase::queryUserVersionLocked() const {
	auto stmt = Statement();
	if (const auto status = stmt.prepare(_db, "PRAGMA user_version;"); !status) {
		return { status, 0 };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_ROW) {
		return { {}, sqlite3_column_int(stmt.get(), 0) };
	}
	return {
		{ DbError::SqliteError, QString::fromUtf8(sqlite3_errmsg(_db)) },
		0,
	};
}

DbStatus LocalDatabase::runMigrationsLocked() {
	const auto versionResult = queryUserVersionLocked();
	if (!versionResult) {
		return versionResult.status;
	}
	auto current = versionResult.value;
	if (current > kSchemaVersion) {
		return {
			DbError::SchemaVersionTooNew,
			u"Database schema version %1 is newer than supported version %2"_q
				.arg(current)
				.arg(kSchemaVersion),
		};
	}
	for (const auto &step : kMigrations) {
		if (step.version <= current) {
			continue;
		}
		if (const auto status = ExecSql(_db, "BEGIN IMMEDIATE;"); !status) {
			return status;
		}
		auto committed = false;
		const auto rollback = gsl::finally([&] {
			if (!committed) {
				RollbackSql(_db);
			}
		});
		if (const auto status = ExecSql(_db, step.sql); !status) {
			return status;
		}
		const auto pragmaSql = u"PRAGMA user_version = %1;"_q
			.arg(step.version)
			.toUtf8();
		if (const auto status = ExecSql(_db, pragmaSql.constData()); !status) {
			return status;
		}
		if (const auto status = ExecSql(_db, "COMMIT;"); !status) {
			return status;
		}
		committed = true;
		current = step.version;
	}
	return {};
}

DbResult<QByteArray> LocalDatabase::encryptLocked(
		QByteArrayView plaintext) const {
	if (!_cipher) {
		return { { DbError::NotOpen, u"Cipher unavailable"_q }, {} };
	}
	auto encrypted = _cipher->encrypt(plaintext);
	if (!encrypted) {
		return { { DbError::EncryptionFailed, u"Payload encryption failed"_q }, {} };
	}
	return { {}, std::move(*encrypted) };
}

DbResult<QByteArray> LocalDatabase::decryptLocked(
		QByteArrayView ciphertext) const {
	if (!_cipher) {
		return { { DbError::NotOpen, u"Cipher unavailable"_q }, {} };
	}
	auto decrypted = _cipher->decrypt(ciphertext);
	if (!decrypted) {
		return { { DbError::DecryptionFailed, u"Payload decryption failed"_q }, {} };
	}
	return { {}, std::move(*decrypted) };
}

DbStatus LocalDatabase::upsertArchivedMessage(
		const ArchivedMessageRecord &record) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	const auto encrypted = encryptLocked(record.payload);
	if (!encrypted) {
		return encrypted.status;
	}
	auto stmt = Statement();
	const auto sql = "INSERT INTO archived_messages "
		"(peer_id, topic_id, msg_id, sent_at, archived_at, payload) "
		"VALUES (?1, ?2, ?3, ?4, ?5, ?6) "
		"ON CONFLICT(peer_id, msg_id) DO UPDATE SET "
		"topic_id = excluded.topic_id, "
		"sent_at = excluded.sent_at, "
		"archived_at = excluded.archived_at, "
		"payload = excluded.payload;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(record.peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, record.topicId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 3, record.msgId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 4, record.sentAt) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 5, record.archivedAt) != SQLITE_OK
		|| !BindBlob(stmt.get(), 6, encrypted.value)) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbResult<ArchivedMessageRecord> LocalDatabase::findArchivedMessage(
		uint64 peerId,
		int64 msgId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, msg_id, sent_at, archived_at, payload "
		"FROM archived_messages "
		"WHERE peer_id = ?1 AND msg_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_DONE) {
		return { { DbError::NotFound, u"Archived message not found"_q }, {} };
	}
	if (rc != SQLITE_ROW) {
		return { SqliteError(_db), {} };
	}
	const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 5));
	if (!decrypted) {
		return { decrypted.status, {} };
	}
	return {
		{},
		ArchivedMessageRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.sentAt = sqlite3_column_int64(stmt.get(), 3),
			.archivedAt = sqlite3_column_int64(stmt.get(), 4),
			.payload = decrypted.value,
		},
	};
}

auto LocalDatabase::listArchivedMessages(
		const ArchivedMessageQuery &query) const
-> DbResult<std::vector<ArchivedMessageRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	if (query.limit <= 0) {
		return { {}, {} };
	}
	auto sql = QByteArray(
		"SELECT peer_id, topic_id, msg_id, sent_at, archived_at, payload "
		"FROM archived_messages WHERE peer_id = ?1");
	auto nextBind = 2;
	auto topicBind = 0;
	auto beforeBind = 0;
	auto afterBind = 0;
	if (query.topicId) {
		topicBind = nextBind++;
		sql.append(" AND topic_id = ?").append(QByteArray::number(topicBind));
	}
	if (query.beforeMsgId) {
		beforeBind = nextBind++;
		sql.append(" AND msg_id < ?").append(QByteArray::number(beforeBind));
	}
	if (query.afterMsgId) {
		afterBind = nextBind++;
		sql.append(" AND msg_id > ?").append(QByteArray::number(afterBind));
	}
	const auto limitBind = nextBind++;
	sql.append(query.ascending
		? " ORDER BY msg_id ASC LIMIT ?"
		: " ORDER BY msg_id DESC LIMIT ?");
	sql.append(QByteArray::number(limitBind));
	sql.append(';');

	auto stmt = Statement();
	if (const auto status = stmt.prepare(_db, sql.constData()); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(query.peerId)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (topicBind
		&& sqlite3_bind_int64(stmt.get(), topicBind, *query.topicId) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (beforeBind
		&& sqlite3_bind_int64(stmt.get(), beforeBind, *query.beforeMsgId) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (afterBind
		&& sqlite3_bind_int64(stmt.get(), afterBind, *query.afterMsgId) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (sqlite3_bind_int(stmt.get(), limitBind, query.limit) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}

	auto rows = std::vector<ArchivedMessageRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 5));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ArchivedMessageRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.sentAt = sqlite3_column_int64(stmt.get(), 3),
			.archivedAt = sqlite3_column_int64(stmt.get(), 4),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

DbStatus LocalDatabase::deleteArchivedMessage(uint64 peerId, int64 msgId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM archived_messages "
		"WHERE peer_id = ?1 AND msg_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteArchivedMessagesForPeer(uint64 peerId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM archived_messages WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteAllArchivedMessages() {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	return ExecSql(_db, "DELETE FROM archived_messages;");
}

DbResult<int> LocalDatabase::evictArchivedMessagesOlderThan(
		int64 archivedBefore) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM archived_messages WHERE archived_at < ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, archivedBefore) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_changes(_db) };
}

DbResult<int> LocalDatabase::evictArchivedMessagesToLimit(int maxRows) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	const auto keep = std::max(0, maxRows);
	auto stmt = Statement();
	const auto sql = "DELETE FROM archived_messages "
		"WHERE rowid IN ("
		"SELECT rowid FROM archived_messages "
		"ORDER BY archived_at DESC, peer_id DESC, msg_id DESC "
		"LIMIT -1 OFFSET ?1);";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_bind_int(stmt.get(), 1, keep) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_changes(_db) };
}

DbResult<int64> LocalDatabase::countArchivedMessages(
		std::optional<uint64> peerId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = peerId
		? "SELECT COUNT(*) FROM archived_messages WHERE peer_id = ?1;"
		: "SELECT COUNT(*) FROM archived_messages;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (peerId
		&& sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(*peerId)) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_column_int64(stmt.get(), 0) };
}

DbResult<int64> LocalDatabase::appendEditRevision(
		const EditRevisionRecord &record) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	const auto encrypted = encryptLocked(record.payload);
	if (!encrypted) {
		return { encrypted.status, 0 };
	}
	auto stmt = Statement();
	const auto sql = "INSERT INTO message_edit_revisions "
		"(peer_id, topic_id, msg_id, edit_date, captured_at, payload) "
		"VALUES (?1, ?2, ?3, ?4, ?5, ?6);";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(record.peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, record.topicId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 3, record.msgId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 4, record.editDate) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 5, record.capturedAt) != SQLITE_OK
		|| !BindBlob(stmt.get(), 6, encrypted.value)) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_last_insert_rowid(_db) };
}

auto LocalDatabase::listEditRevisions(
		uint64 peerId,
		int64 msgId,
		int limit,
		int offset) const
-> DbResult<std::vector<EditRevisionRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	if (limit <= 0) {
		return { {}, {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT id, peer_id, topic_id, msg_id, edit_date, captured_at, payload "
		"FROM message_edit_revisions "
		"WHERE peer_id = ?1 AND msg_id = ?2 "
		"ORDER BY edit_date DESC, id DESC "
		"LIMIT ?3 OFFSET ?4;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 3, limit) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 4, std::max(0, offset)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<EditRevisionRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(EditRevisionRecord{
			.id = sqlite3_column_int64(stmt.get(), 0),
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 1)),
			.topicId = sqlite3_column_int64(stmt.get(), 2),
			.msgId = sqlite3_column_int64(stmt.get(), 3),
			.editDate = sqlite3_column_int64(stmt.get(), 4),
			.capturedAt = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

DbStatus LocalDatabase::deleteEditRevision(int64 id) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM message_edit_revisions WHERE id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, id) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteEditRevisionsForMessage(
		uint64 peerId,
		int64 msgId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM message_edit_revisions "
		"WHERE peer_id = ?1 AND msg_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteEditRevisionsForPeer(uint64 peerId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM message_edit_revisions WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteAllEditRevisions() {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	return ExecSql(_db, "DELETE FROM message_edit_revisions;");
}

DbResult<int> LocalDatabase::evictEditRevisionsOlderThan(
		int64 capturedBefore) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM message_edit_revisions WHERE captured_at < ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, capturedBefore) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_changes(_db) };
}

DbResult<int> LocalDatabase::evictEditRevisionsToLimit(int maxRows) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	const auto keep = std::max(0, maxRows);
	auto stmt = Statement();
	const auto sql = "DELETE FROM message_edit_revisions "
		"WHERE id IN ("
		"SELECT id FROM message_edit_revisions "
		"ORDER BY captured_at DESC, id DESC "
		"LIMIT -1 OFFSET ?1);";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_bind_int(stmt.get(), 1, keep) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_changes(_db) };
}

auto LocalDatabase::listEditedMessageIdsForPeer(
		uint64 peerId,
		int64 minCapturedAt) const
-> DbResult<std::vector<int64>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = (minCapturedAt > 0)
		? "SELECT DISTINCT msg_id FROM message_edit_revisions "
			"WHERE peer_id = ?1 AND captured_at >= ?2;"
		: "SELECT DISTINCT msg_id FROM message_edit_revisions "
			"WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (minCapturedAt > 0
		&& sqlite3_bind_int64(stmt.get(), 2, minCapturedAt) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto ids = std::vector<int64>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		ids.push_back(sqlite3_column_int64(stmt.get(), 0));
	}
	return { {}, std::move(ids) };
}

DbResult<int64> LocalDatabase::countEditRevisions(
		std::optional<uint64> peerId,
		std::optional<int64> msgId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = (peerId && msgId)
		? "SELECT COUNT(*) FROM message_edit_revisions "
			"WHERE peer_id = ?1 AND msg_id = ?2;"
		: peerId
		? "SELECT COUNT(*) FROM message_edit_revisions WHERE peer_id = ?1;"
		: "SELECT COUNT(*) FROM message_edit_revisions;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (peerId
		&& sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(*peerId)) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (peerId && msgId
		&& sqlite3_bind_int64(stmt.get(), 2, *msgId) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_column_int64(stmt.get(), 0) };
}

DbStatus LocalDatabase::upsertGhostReadWatermark(
		const GhostReadWatermarkRecord &record) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	const auto encrypted = encryptLocked(record.payload);
	if (!encrypted) {
		return encrypted.status;
	}
	auto stmt = Statement();
	const auto sql = "INSERT INTO ghost_read_watermarks "
		"(peer_id, topic_id, updated_at, payload) "
		"VALUES (?1, ?2, ?3, ?4) "
		"ON CONFLICT(peer_id, topic_id) DO UPDATE SET "
		"updated_at = excluded.updated_at, "
		"payload = excluded.payload;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(record.peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, record.topicId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 3, record.updatedAt) != SQLITE_OK
		|| !BindBlob(stmt.get(), 4, encrypted.value)) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbResult<GhostReadWatermarkRecord> LocalDatabase::findGhostReadWatermark(
		uint64 peerId,
		int64 topicId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, updated_at, payload "
		"FROM ghost_read_watermarks "
		"WHERE peer_id = ?1 AND topic_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, topicId) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_DONE) {
		return { { DbError::NotFound, u"Ghost read watermark not found"_q }, {} };
	}
	if (rc != SQLITE_ROW) {
		return { SqliteError(_db), {} };
	}
	const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 3));
	if (!decrypted) {
		return { decrypted.status, {} };
	}
	return {
		{},
		GhostReadWatermarkRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.updatedAt = sqlite3_column_int64(stmt.get(), 2),
			.payload = decrypted.value,
		},
	};
}

auto LocalDatabase::listGhostReadWatermarks(int limit, int offset) const
-> DbResult<std::vector<GhostReadWatermarkRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	if (limit <= 0) {
		return { {}, {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, updated_at, payload "
		"FROM ghost_read_watermarks "
		"ORDER BY updated_at DESC, peer_id ASC, topic_id ASC "
		"LIMIT ?1 OFFSET ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int(stmt.get(), 1, limit) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 2, std::max(0, offset)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<GhostReadWatermarkRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 3));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(GhostReadWatermarkRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.updatedAt = sqlite3_column_int64(stmt.get(), 2),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

DbStatus LocalDatabase::deleteGhostReadWatermark(uint64 peerId, int64 topicId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM ghost_read_watermarks "
		"WHERE peer_id = ?1 AND topic_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, topicId) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteGhostReadWatermarksForPeer(uint64 peerId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM ghost_read_watermarks WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::upsertChatPrivacyRule(
		const ChatPrivacyRuleRecord &record) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	const auto encrypted = encryptLocked(record.payload);
	if (!encrypted) {
		return encrypted.status;
	}
	auto stmt = Statement();
	const auto sql = "INSERT INTO chat_privacy_rules "
		"(peer_id, updated_at, payload) "
		"VALUES (?1, ?2, ?3) "
		"ON CONFLICT(peer_id) DO UPDATE SET "
		"updated_at = excluded.updated_at, "
		"payload = excluded.payload;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(record.peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, record.updatedAt) != SQLITE_OK
		|| !BindBlob(stmt.get(), 3, encrypted.value)) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbResult<ChatPrivacyRuleRecord> LocalDatabase::findChatPrivacyRule(
		uint64 peerId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, updated_at, payload "
		"FROM chat_privacy_rules WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_DONE) {
		return { { DbError::NotFound, u"Chat privacy rule not found"_q }, {} };
	}
	if (rc != SQLITE_ROW) {
		return { SqliteError(_db), {} };
	}
	const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 2));
	if (!decrypted) {
		return { decrypted.status, {} };
	}
	return {
		{},
		ChatPrivacyRuleRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.updatedAt = sqlite3_column_int64(stmt.get(), 1),
			.payload = decrypted.value,
		},
	};
}

auto LocalDatabase::listChatPrivacyRules(int limit, int offset) const
-> DbResult<std::vector<ChatPrivacyRuleRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	if (limit <= 0) {
		return { {}, {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, updated_at, payload "
		"FROM chat_privacy_rules "
		"ORDER BY updated_at DESC, peer_id ASC "
		"LIMIT ?1 OFFSET ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int(stmt.get(), 1, limit) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 2, std::max(0, offset)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<ChatPrivacyRuleRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 2));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ChatPrivacyRuleRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.updatedAt = sqlite3_column_int64(stmt.get(), 1),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

DbStatus LocalDatabase::deleteChatPrivacyRule(uint64 peerId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM chat_privacy_rules WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::upsertHiddenParticipant(
		const HiddenParticipantRecord &record) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	const auto encrypted = encryptLocked(record.payload);
	if (!encrypted) {
		return encrypted.status;
	}
	auto stmt = Statement();
	const auto sql = "INSERT INTO hidden_participants "
		"(channel_id, user_id, last_seen_at, payload) "
		"VALUES (?1, ?2, ?3, ?4) "
		"ON CONFLICT(channel_id, user_id) DO UPDATE SET "
		"last_seen_at = excluded.last_seen_at, "
		"payload = excluded.payload;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(record.channelId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, ToSqlInt64(record.userId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 3, record.lastSeenAt) != SQLITE_OK
		|| !BindBlob(stmt.get(), 4, encrypted.value)) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbResult<HiddenParticipantRecord> LocalDatabase::findHiddenParticipant(
		uint64 channelId,
		uint64 userId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT channel_id, user_id, last_seen_at, payload "
		"FROM hidden_participants "
		"WHERE channel_id = ?1 AND user_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(channelId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, ToSqlInt64(userId)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_DONE) {
		return { { DbError::NotFound, u"Hidden participant not found"_q }, {} };
	}
	if (rc != SQLITE_ROW) {
		return { SqliteError(_db), {} };
	}
	const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 3));
	if (!decrypted) {
		return { decrypted.status, {} };
	}
	return {
		{},
		HiddenParticipantRecord{
			.channelId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.userId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 1)),
			.lastSeenAt = sqlite3_column_int64(stmt.get(), 2),
			.payload = decrypted.value,
		},
	};
}

auto LocalDatabase::listHiddenParticipants(
		const HiddenParticipantQuery &query) const
-> DbResult<std::vector<HiddenParticipantRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	if (query.limit <= 0) {
		return { {}, {} };
	}
	auto sql = QByteArray(
		"SELECT channel_id, user_id, last_seen_at, payload "
		"FROM hidden_participants WHERE channel_id = ?1");
	auto nextBind = 2;
	auto beforeBind = 0;
	if (query.beforeLastSeenAt) {
		beforeBind = nextBind++;
		sql.append(" AND last_seen_at < ?").append(QByteArray::number(beforeBind));
	}
	const auto limitBind = nextBind++;
	const auto offsetBind = nextBind++;
	sql.append(" ORDER BY last_seen_at DESC, user_id DESC LIMIT ?")
		.append(QByteArray::number(limitBind))
		.append(" OFFSET ?")
		.append(QByteArray::number(offsetBind))
		.append(';');

	auto stmt = Statement();
	if (const auto status = stmt.prepare(_db, sql.constData()); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(query.channelId)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (beforeBind
		&& sqlite3_bind_int64(
			stmt.get(),
			beforeBind,
			*query.beforeLastSeenAt) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	if (sqlite3_bind_int(stmt.get(), limitBind, query.limit) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), offsetBind, std::max(0, query.offset)) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<HiddenParticipantRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 3));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(HiddenParticipantRecord{
			.channelId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.userId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 1)),
			.lastSeenAt = sqlite3_column_int64(stmt.get(), 2),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

auto LocalDatabase::listHiddenParticipantChannelIds() const
-> DbResult<std::vector<uint64>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT DISTINCT channel_id "
		"FROM hidden_participants "
		"ORDER BY channel_id ASC;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	auto ids = std::vector<uint64>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		ids.push_back(FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)));
	}
	return { {}, std::move(ids) };
}

DbStatus LocalDatabase::deleteHiddenParticipant(
		uint64 channelId,
		uint64 userId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM hidden_participants "
		"WHERE channel_id = ?1 AND user_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(channelId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, ToSqlInt64(userId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteHiddenParticipantsForChannel(uint64 channelId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM hidden_participants WHERE channel_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(channelId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteAllHiddenParticipants() {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	return ExecSql(_db, "DELETE FROM hidden_participants;");
}

DbResult<int> LocalDatabase::evictHiddenParticipantsToLimit(
		uint64 channelId,
		int maxPerChannel) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	const auto keep = std::max(0, maxPerChannel);
	auto stmt = Statement();
	const auto sql = "DELETE FROM hidden_participants "
		"WHERE rowid IN ("
		"SELECT rowid FROM hidden_participants "
		"WHERE channel_id = ?1 "
		"ORDER BY last_seen_at DESC, user_id DESC "
		"LIMIT -1 OFFSET ?2);";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(channelId)) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 2, keep) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_changes(_db) };
}

DbResult<int64> LocalDatabase::countHiddenParticipants(
		std::optional<uint64> channelId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = channelId
		? "SELECT COUNT(*) FROM hidden_participants WHERE channel_id = ?1;"
		: "SELECT COUNT(*) FROM hidden_participants;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (channelId
		&& sqlite3_bind_int64(
			stmt.get(),
			1,
			ToSqlInt64(*channelId)) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_column_int64(stmt.get(), 0) };
}

DbStatus LocalDatabase::upsertExpiringMedia(
		const ExpiringMediaRecord &record) {
	if (!record.peerId || record.msgId <= 0 || record.byteSize < 0) {
		return {
			DbError::InvalidArgument,
			u"Invalid expiring media key or size"_q,
		};
	}
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	const auto encrypted = encryptLocked(record.payload);
	if (!encrypted) {
		return encrypted.status;
	}
	auto stmt = Statement();
	const auto sql = "INSERT INTO expiring_media "
		"(peer_id, topic_id, msg_id, stored_at, last_accessed_at, byte_size, payload) "
		"VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7) "
		"ON CONFLICT(peer_id, msg_id) DO UPDATE SET "
		"topic_id = excluded.topic_id, "
		"stored_at = excluded.stored_at, "
		"last_accessed_at = excluded.last_accessed_at, "
		"byte_size = excluded.byte_size, "
		"payload = excluded.payload;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(record.peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, record.topicId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 3, record.msgId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 4, record.storedAt) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 5, record.lastAccessedAt) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 6, record.byteSize) != SQLITE_OK
		|| !BindBlob(stmt.get(), 7, encrypted.value)) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbResult<ExpiringMediaRecord> LocalDatabase::findExpiringMedia(
		uint64 peerId,
		int64 msgId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, msg_id, stored_at, "
		"last_accessed_at, byte_size, payload "
		"FROM expiring_media WHERE peer_id = ?1 AND msg_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	const auto rc = sqlite3_step(stmt.get());
	if (rc == SQLITE_DONE) {
		return { { DbError::NotFound, u"Expiring media not found"_q }, {} };
	}
	if (rc != SQLITE_ROW) {
		return { SqliteError(_db), {} };
	}
	const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
	if (!decrypted) {
		return { decrypted.status, {} };
	}
	return {
		{},
		ExpiringMediaRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.storedAt = sqlite3_column_int64(stmt.get(), 3),
			.lastAccessedAt = sqlite3_column_int64(stmt.get(), 4),
			.byteSize = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		},
	};
}

DbStatus LocalDatabase::touchExpiringMedia(
		uint64 peerId,
		int64 msgId,
		int64 lastAccessedAt) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "UPDATE expiring_media SET last_accessed_at = ?3 "
		"WHERE peer_id = ?1 AND msg_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 3, lastAccessedAt) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

auto LocalDatabase::listExpiringMediaOldest(int limit) const
-> DbResult<std::vector<ExpiringMediaRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	const auto safeLimit = std::max(1, limit);
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, msg_id, stored_at, "
		"last_accessed_at, byte_size, payload "
		"FROM expiring_media WHERE byte_size > 0 "
		"ORDER BY last_accessed_at ASC, stored_at ASC, peer_id ASC, msg_id ASC "
		"LIMIT ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int(stmt.get(), 1, safeLimit) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<ExpiringMediaRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ExpiringMediaRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.storedAt = sqlite3_column_int64(stmt.get(), 3),
			.lastAccessedAt = sqlite3_column_int64(stmt.get(), 4),
			.byteSize = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

auto LocalDatabase::listExpiringMediaForPeer(uint64 peerId, int limit) const
-> DbResult<std::vector<ExpiringMediaRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	const auto safeLimit = std::max(1, limit);
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, msg_id, stored_at, "
		"last_accessed_at, byte_size, payload "
		"FROM expiring_media "
		"WHERE peer_id = ?1 "
		"ORDER BY msg_id DESC LIMIT ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 2, safeLimit) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<ExpiringMediaRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ExpiringMediaRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.storedAt = sqlite3_column_int64(stmt.get(), 3),
			.lastAccessedAt = sqlite3_column_int64(stmt.get(), 4),
			.byteSize = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

auto LocalDatabase::listAllExpiringMedia(int limit) const
-> DbResult<std::vector<ExpiringMediaRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	const auto safeLimit = std::max(1, limit);
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, msg_id, stored_at, "
		"last_accessed_at, byte_size, payload "
		"FROM expiring_media "
		"ORDER BY last_accessed_at DESC, stored_at DESC "
		"LIMIT ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int(stmt.get(), 1, safeLimit) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<ExpiringMediaRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ExpiringMediaRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.storedAt = sqlite3_column_int64(stmt.get(), 3),
			.lastAccessedAt = sqlite3_column_int64(stmt.get(), 4),
			.byteSize = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

auto LocalDatabase::listExpiringMediaPage(
		std::optional<std::pair<uint64, int64>> afterKey,
		int limit) const
-> DbResult<std::vector<ExpiringMediaRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	const auto safeLimit = std::max(1, limit);
	auto stmt = Statement();
	const auto sql = afterKey
		? "SELECT peer_id, topic_id, msg_id, stored_at, "
			"last_accessed_at, byte_size, payload "
			"FROM expiring_media "
			"WHERE (peer_id > ?1) OR (peer_id = ?1 AND msg_id > ?2) "
			"ORDER BY peer_id ASC, msg_id ASC "
			"LIMIT ?3;"
		: "SELECT peer_id, topic_id, msg_id, stored_at, "
			"last_accessed_at, byte_size, payload "
			"FROM expiring_media "
			"ORDER BY peer_id ASC, msg_id ASC "
			"LIMIT ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (afterKey) {
		if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(afterKey->first)) != SQLITE_OK
			|| sqlite3_bind_int64(stmt.get(), 2, afterKey->second) != SQLITE_OK
			|| sqlite3_bind_int(stmt.get(), 3, safeLimit) != SQLITE_OK) {
			return { SqliteError(_db), {} };
		}
	} else if (sqlite3_bind_int(stmt.get(), 1, safeLimit) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<ExpiringMediaRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ExpiringMediaRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.storedAt = sqlite3_column_int64(stmt.get(), 3),
			.lastAccessedAt = sqlite3_column_int64(stmt.get(), 4),
			.byteSize = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

auto LocalDatabase::listExpiringMediaOlderThan(
		int64 storedBefore,
		int limit) const
-> DbResult<std::vector<ExpiringMediaRecord>> {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), {} };
	}
	const auto safeLimit = std::max(1, limit);
	auto stmt = Statement();
	const auto sql = "SELECT peer_id, topic_id, msg_id, stored_at, "
		"last_accessed_at, byte_size, payload "
		"FROM expiring_media "
		"WHERE stored_at < ?1 "
		"ORDER BY stored_at ASC, peer_id ASC, msg_id ASC "
		"LIMIT ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, {} };
	}
	if (sqlite3_bind_int64(stmt.get(), 1, storedBefore) != SQLITE_OK
		|| sqlite3_bind_int(stmt.get(), 2, safeLimit) != SQLITE_OK) {
		return { SqliteError(_db), {} };
	}
	auto rows = std::vector<ExpiringMediaRecord>();
	while (true) {
		const auto rc = sqlite3_step(stmt.get());
		if (rc == SQLITE_DONE) {
			break;
		}
		if (rc != SQLITE_ROW) {
			return { SqliteError(_db), {} };
		}
		const auto decrypted = decryptLocked(ReadBlobColumn(stmt.get(), 6));
		if (!decrypted) {
			return { decrypted.status, {} };
		}
		rows.push_back(ExpiringMediaRecord{
			.peerId = FromSqlUint64(sqlite3_column_int64(stmt.get(), 0)),
			.topicId = sqlite3_column_int64(stmt.get(), 1),
			.msgId = sqlite3_column_int64(stmt.get(), 2),
			.storedAt = sqlite3_column_int64(stmt.get(), 3),
			.lastAccessedAt = sqlite3_column_int64(stmt.get(), 4),
			.byteSize = sqlite3_column_int64(stmt.get(), 5),
			.payload = decrypted.value,
		});
	}
	return { {}, std::move(rows) };
}

DbStatus LocalDatabase::deleteExpiringMedia(uint64 peerId, int64 msgId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM expiring_media "
		"WHERE peer_id = ?1 AND msg_id = ?2;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK
		|| sqlite3_bind_int64(stmt.get(), 2, msgId) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteExpiringMediaForPeer(uint64 peerId) {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	auto stmt = Statement();
	const auto sql = "DELETE FROM expiring_media WHERE peer_id = ?1;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return status;
	}
	if (sqlite3_bind_int64(stmt.get(), 1, ToSqlInt64(peerId)) != SQLITE_OK) {
		return SqliteError(_db);
	}
	if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
		return SqliteError(_db);
	}
	return {};
}

DbStatus LocalDatabase::deleteAllExpiringMedia() {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	return ExecSql(_db, "DELETE FROM expiring_media;");
}

DbResult<int64> LocalDatabase::totalExpiringMediaBytes() const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = "SELECT COALESCE(SUM(byte_size), 0) FROM expiring_media;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_column_int64(stmt.get(), 0) };
}

DbResult<int64> LocalDatabase::countExpiringMedia(
		std::optional<uint64> peerId) const {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return { NotOpenError(), 0 };
	}
	auto stmt = Statement();
	const auto sql = peerId
		? "SELECT COUNT(*) FROM expiring_media WHERE peer_id = ?1;"
		: "SELECT COUNT(*) FROM expiring_media;";
	if (const auto status = stmt.prepare(_db, sql); !status) {
		return { status, 0 };
	}
	if (peerId
		&& sqlite3_bind_int64(
			stmt.get(),
			1,
			ToSqlInt64(*peerId)) != SQLITE_OK) {
		return { SqliteError(_db), 0 };
	}
	if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
		return { SqliteError(_db), 0 };
	}
	return { {}, sqlite3_column_int64(stmt.get(), 0) };
}

DbStatus LocalDatabase::reclaimSpace() {
	auto lock = std::scoped_lock(_mutex);
	if (!_db) {
		return NotOpenError();
	}
	if (const auto status = ExecSql(_db, "VACUUM;"); !status) {
		return status;
	}
	return ExecSql(_db, "PRAGMA wal_checkpoint(TRUNCATE);");
}

int64 LocalDatabase::diskUsageBytes() const {
	auto pathCopy = QString();
	{
		auto lock = std::scoped_lock(_mutex);
		pathCopy = _path;
	}
	return DatabaseDiskUsageBytes(pathCopy);
}

int64 LocalDatabase::DatabaseDiskUsageBytes(const QString &dbPath) {
	if (dbPath.isEmpty()) {
		return 0;
	}
	const auto targets = std::array<QString, 3>{
		dbPath,
		dbPath + u"-wal"_q,
		dbPath + u"-shm"_q,
	};
	auto total = int64(0);
	for (const auto &target : targets) {
		const auto info = QFileInfo(target);
		if (info.exists() && info.isFile()) {
			total += std::max(int64(0), int64(info.size()));
		}
	}
	return total;
}

DbStatus LocalDatabase::RemoveFiles(const QString &dbPath) {
	if (dbPath.isEmpty()) {
		return { DbError::InvalidArgument, u"Empty database path"_q };
	}
	const auto targets = std::array<QString, 3>{
		dbPath,
		dbPath + u"-wal"_q,
		dbPath + u"-shm"_q,
	};
	for (const auto &target : targets) {
		if (QFileInfo::exists(target) && !QFile::remove(target)) {
			return {
				DbError::IoError,
				u"Failed to remove database file: "_q + target,
			};
		}
	}
	return {};
}

DbStatus LocalDatabase::RemoveDomainDatabases(
		const QString &tdataDir,
		const QString &domainDataName) {
	if (tdataDir.isEmpty() || domainDataName.isEmpty()) {
		return { DbError::InvalidArgument, u"Empty tdata directory or domain name"_q };
	}
	auto cleanName = domainDataName;
	cleanName.replace(QChar('#'), QString());
	const auto basePrefix = u"user_"_q + cleanName;
	const auto numberedPrefix = basePrefix + QChar('#');

	const auto dir = QDir(tdataDir);
	auto status = RemoveFiles(dir.filePath(basePrefix + u"/wiredgram.db"_q));
	if (!status) {
		return status;
	}
	if (!dir.exists()) {
		return {};
	}
	const auto entries = dir.entryList(
		QDir::Dirs | QDir::NoDotAndDotDot);
	for (const auto &entry : entries) {
		if (entry == basePrefix || entry.startsWith(numberedPrefix)) {
			const auto removed = RemoveFiles(
				dir.filePath(entry + u"/wiredgram.db"_q));
			if (!removed) {
				return removed;
			}
		}
	}
	return {};
}

} // namespace WiredGram
