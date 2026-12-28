# Use vendored SQLite with per-account encrypted payloads for local archives

**WiredGram** vendors the public-domain SQLite amalgamation (`sqlite3.c` and `sqlite3.h`) under `Telegram/ThirdParty/sqlite/` as a standalone static CMake target (`Telegram/cmake/wiredgram_sqlite.cmake`) and stores **Message Archive** data (raw serialized `MTPMessage` blobs for inline resurrection plus `TextWithEntities` edit revisions) and **Hidden Participant** records in a per-account WAL database at `tdata/user_<dataName>/wiredgram.db`. Structural lookup columns (`peer_id`, `topic_id`, `msg_id`, `date`) stay indexed for fast pagination and O(1) deletion, while sensitive payload columns (`raw_mtp`, revision text/entities, discovered participant profile fields) are encrypted using the account's existing `_localKey` (`Storage::Account::encrypt()` / `decrypt()`). Because `Storage::Domain` uses key-wrapping (`WrapLocalKey`), enabling, changing, or clearing the Telegram local passcode never changes `_localKey` and requires no database re-encryption; the database is deleted on account logout (`Storage::Account::reset()`) and forgotten-passcode reset (`Storage::Domain::startFromScratch()`).

## Considered Options

- **`Qt::Sql` (`QSQLITE`)**: Rejected because upstream `tdesktop` does not request or link `Qt::Sql`, requiring invasive patches to `cmake/external/qt/` and extra runtime plugin dependencies on packaged Linux builds.
- **`Telegram/lib_storage` (`Storage::Cache::Database`)**: Rejected because it is a 64-bit-keyed binlog blob cache without secondary indexes, range queries, or relational lookups.
- **Plaintext SQLite + FTS5**: Rejected because **Message Archive** and **Hidden Participant** contents would sit unencrypted on disk even when the user enables Telegram's local passcode.
- **Encrypted per-peer `.bin` files (`QDataStream`)**: Rejected because opening a chat loads its entire peer log into memory, pruning a single message rewrites the whole file, and **Hidden Participant** indexing would require a second bespoke file format.

## Consequences

- Full-text search inside a chat's archived messages decrypts that chat's rows in memory rather than using plaintext SQLite FTS5 across the database.
