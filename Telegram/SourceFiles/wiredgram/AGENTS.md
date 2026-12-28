# WiredGram Core Module Map

UI-free core logic for **WiredGram** lives under `Telegram/SourceFiles/wiredgram/` in the `WiredGram` C++ namespace.

## Boundary Invariant

- Code in `wiredgram_core` must stay free of UI widgets (`lib_ui`, `Qt::Widgets`), `Core::Application` singletons, and `Storage::Domain` / `Main::Session` dependencies so every module compiles and runs natively on headless Linux with C++20 and `Qt6::Core`.
- Allowed core dependencies: C++20 STL, `Qt6::Core`, header-only `lib_rpl` (`rpl/*`), header-only `base/basic_types.h` / `base/assertion.h` / `base/optional.h` / `base/variant.h` / `base/flat_map.h`, `gsl`, and the vendored static SQLite target `tdesktop::wiredgram_sqlite` (`Telegram/cmake/wiredgram_sqlite.cmake`, built from `Telegram/ThirdParty/sqlite/`).
- Modules that need extra libraries (such as `Qt6::Gui` for color math or `zlib`/`minizip` for `.icons` archives) keep their own small target or pass `EXTRA_LIBS` / `STANDALONE_LIBS` / `FULL_LIBS` when registering tests.

## Local Database

`wiredgram/wiredgram_local_database.{h,cpp}` provides `WiredGram::LocalDatabase` and the injectable `WiredGram::PayloadCipher` (`WiredGram::BlockPayloadCipher`) over vendored SQLite in WAL mode with transactional `PRAGMA user_version` migrations and no FTS5 over sensitive payloads. Production binds it inside `Storage::Account` (`wiredgramDatabase()` / `closeWiredGramDatabase()` / `reset()`) and wipes all domain account databases on `Storage::Domain::startFromScratch()`.

## Adding Core Sources

Register new UI-free `.h` and `.cpp` files once in `Telegram/cmake/wiredgram_core.cmake` (`wiredgram_core_sources`). Both the standalone host test build and the main `Telegram` build graph pick them up automatically.

## Adding Native Unit Tests

1. Add a test source under `Telegram/SourceFiles/wiredgram/tests/` using `tests/test_named_checks.hpp` (`Test::NamedChecks::Check` and `Test::NamedChecks::Run`).
2. Register the executable once in `Telegram/cmake/wiredgram_tests.cmake` via `wiredgram_add_unit_test(<target_name> SOURCES wiredgram/tests/<file>.cpp [EXTRA_LIBS ...] [STANDALONE_LIBS ...] [FULL_LIBS ...] [DEFINITIONS ...])`.
3. Every registered suite is automatically included in the umbrella `wiredgram_tests` and `run_wiredgram_tests` targets (opt-in `EXCLUDE_FROM_ALL` in the full `Telegram` build graph) and in CTest for standalone builds.

## Running Standalone Tests Locally

```bash
cmake -S Telegram/SourceFiles/wiredgram/tests -B /tmp/wg-tests -G Ninja
cmake --build /tmp/wg-tests --target run_wiredgram_tests
ctest --test-dir /tmp/wg-tests --output-on-failure
```
