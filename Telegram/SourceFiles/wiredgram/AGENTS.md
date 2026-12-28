# WiredGram Core Module Map

UI-free core logic for **WiredGram** lives under `Telegram/SourceFiles/wiredgram/` in the `WiredGram` C++ namespace.

## Boundary Invariant

- Code in `wiredgram_core` must stay free of UI widgets (`lib_ui`, `Qt::Widgets`), `Core::Application` singletons, and `Storage::Domain` / `Main::Session` dependencies so every module compiles and runs natively on headless Linux with C++20 and `Qt6::Core`.
- Allowed core dependencies: C++20 STL, `Qt6::Core`, header-only `lib_rpl` (`rpl/*`), header-only `base/basic_types.h` / `base/assertion.h` / `base/optional.h` / `base/variant.h` / `base/flat_map.h`, `gsl`, and the vendored static SQLite target `tdesktop::wiredgram_sqlite` (`Telegram/cmake/wiredgram_sqlite.cmake`, built from `Telegram/ThirdParty/sqlite/`).
- Modules that need extra libraries (such as `Qt6::Gui` for color math or `zlib`/`minizip` for `.icons` archives) keep their own small target or pass `EXTRA_LIBS` / `STANDALONE_LIBS` / `FULL_LIBS` when registering tests.

## Local Database

`wiredgram/wiredgram_local_database.{h,cpp}` provides `WiredGram::LocalDatabase` and the injectable `WiredGram::PayloadCipher` (`WiredGram::BlockPayloadCipher`) over vendored SQLite in WAL mode with transactional `PRAGMA user_version` migrations and no FTS5 over sensitive payloads. Production binds it inside `Storage::Account` (`wiredgramDatabase()` / `closeWiredGramDatabase()` / `reset()`) and wipes all domain account databases on `Storage::Domain::startFromScratch()`.

## Material You Core & OS Appearance

- `wiredgram/wiredgram_material_you_palette.{h,cpp}` provides the UI-free Material 3 `SchemeTonalSpot` palette generator, protected semantic key list, WCAG contrast ratio helper, and wallpaper pixel quantizer (`QuantizeCelebi` + `RankedSuggestions`).
- `wiredgram/wiredgram_material_you_settings.{h,cpp}` persists app-wide Material You configuration (`enabled`, `source`, `customSeed`, `cachedSeed`) under `WiredGram::Settings::Section::MaterialYou` with safe recovery from malformed JSON values and reactive `rpl::producer` streams.
- `wiredgram/wiredgram_os_appearance.{h,cpp}` provides the `OsAppearanceProvider` interface, deterministic seed fallback chain (`active source -> OS accent -> Qt highlight -> #66C28B`) with structured status labels, startup cached-seed resolution, platform color/contrast parsers, and `AppearanceService`. Native platform adapters live in `wiredgram_os_appearance_win.cpp` (WinRT `UISettings`/`AccessibilitySettings` + DWM/`SPI_GETHIGHCONTRAST`), `wiredgram_os_appearance_mac.mm` (AppKit `controlAccentColor` + `NSWorkspace` increased contrast), and `wiredgram_os_appearance_linux.cpp` (all-other-Unix XDG Desktop Portal `org.freedesktop.appearance` via `base::Platform::XDP` and `cppgir`); standalone test builds link `wiredgram_os_appearance_stub.cpp` and inject fake providers.

## Registration Date Estimate

`wiredgram/wiredgram_registration_date.{h,cpp}` provides the UI-free, zero-RPC registration date engine: a compile-time strictly monotonic 155-point 2013-2026 User ID calibration table with piecewise-linear interpolation and future-month clamping, server `MM.YYYY` parsing (`ParseServerRegistrationMonth`) with exact server-first precedence, peer eligibility filtering (`IsRegistrationDateEligible`), localized month-year formatting hooks (`FormatRegistrationDate`), and reactive General settings helpers (`RegistrationDateEstimateEnabled*` under `Settings::Section::General` key `showRegistrationDate`, default enabled). Production wires it through `PeerData` bar-details retention/reactivity (`data/data_peer.cpp`), `Info::Profile::RegistrationDateValue` (`info/profile/info_profile_values.{h,cpp}`), the profile info row below Username (`info/profile/info_profile_actions.cpp`), and `Settings -> WiredGram -> General` (`settings/sections/settings_wiredgram_general.cpp`).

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
