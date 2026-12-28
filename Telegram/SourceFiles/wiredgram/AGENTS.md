# WiredGram Core Module Map

UI-free core logic for **WiredGram** lives under `Telegram/SourceFiles/wiredgram/` in the `WiredGram` C++ namespace.

## Boundary Invariant

- Code in `wiredgram_core` must stay free of UI widgets (`lib_ui`, `Qt::Widgets`), `Core::Application` singletons, and `Storage::Domain` / `Main::Session` dependencies so every module compiles and runs natively on headless Linux with C++20 and `Qt6::Core`.
- Allowed core dependencies: C++20 STL, `Qt6::Core`, headless `Qt6::Gui` raster image utilities (`QImage` / `QImageReader`), header-only `lib_rpl` (`rpl/*`), header-only `base/basic_types.h` / `base/assertion.h` / `base/optional.h` / `base/variant.h` / `base/flat_map.h`, `gsl`, `zlib` (`ZLIB::ZLIB` in standalone tests, `desktop-app::external_zlib` in full builds), and the vendored static SQLite target `tdesktop::wiredgram_sqlite` (`Telegram/cmake/wiredgram_sqlite.cmake`, built from `Telegram/ThirdParty/sqlite/`).
- Modules that need extra libraries (such as `Qt6::Gui` for image/color tests) keep their own small target or pass `EXTRA_LIBS` / `STANDALONE_LIBS` / `FULL_LIBS` when registering tests.

## Icon Packs Engine

- `wiredgram/wiredgram_icon_pack_bridge.{h,cpp}` holds desktop/Lottie key normalization and the embedded sorted Android-to-Desktop key bridge tables.
- `wiredgram/wiredgram_icon_pack_archive.{h,cpp}` implements the in-memory `.icons` ZIP reader over `zlib`, archive/decompression/path-safety caps, `metadata.json` validation (including optional CC BY 4.0 `license`/`licenseUrl`/`attribution` metadata and optional in-archive `LICENSE.txt`), built-in static/Lottie asset validation with silent per-asset skip, and single-pack resolution (`desktop` > slash-qualified `icons` > Android bridge).
- `wiredgram/wiredgram_icon_pack_manager.{h,cpp}` manages bundled packs (including `LoadBundledSolarIconPackBytes()` and `registerBundledSolarPack()` reading `:/gui/icon_packs/solar.icons` from `Telegram/Resources/qrc/telegram/wiredgram_icon_packs.qrc` before `loadFromDisk()`), atomic on-disk storage in `<workingDir>/tdata/wiredgram_icon_packs/`, top-wins stacking, in-place updates, `.icons` export, user-pack deletion, `WiredGram::Settings` (`Section::IconPacks`) persistence with startup missing-pack pruning, `rpl::producer<>` change notifications, and thread-safe resolver factories for `style::SetIconOverrideResolver` and UI `Lottie` overrides.
- The deterministic prebuilt Solar pack lives at `Telegram/Resources/icon_packs/solar.icons` and is packaged/verified by `Telegram/build/wiredgram/package_solar_icon_pack.py` (Python stdlib only; standard builds consume the committed archive with zero network or Node.js dependencies; CC BY 4.0 attribution for Damir Tuarshev / 480 Design `@r4in80w` is preserved in `metadata.json`, archive `LICENSE.txt`, `THIRD_PARTY_LICENSES`, `README.md`, and `README_RU.md`).

## Local Database

`wiredgram/wiredgram_local_database.{h,cpp}` provides `WiredGram::LocalDatabase` and the injectable `WiredGram::PayloadCipher` (`WiredGram::BlockPayloadCipher`) over vendored SQLite in WAL mode with transactional `PRAGMA user_version` migrations and no FTS5 over sensitive payloads. Production binds it inside `Storage::Account` (`wiredgramDatabase()` / `closeWiredGramDatabase()` / `reset()`) and wipes all domain account databases on `Storage::Domain::startFromScratch()`.

## Deleted Message Archive

`wiredgram/wiredgram_deleted_archive.{h,cpp}` provides the UI-free `WiredGram::DeletedMessageArchive` (settings under `Settings::Section::Archive`, both toggles default OFF), the 50,000-entry `RawMessageBuffer` LRU, the versioned encrypted payload codec (`SerializeArchivedPayload` / `DeserializeArchivedPayload`), `MergeInlineSlice` (message-id ordering, stale-tracker purge ids, raw/fallback/skip resurrection kinds), `FormatDeletedReplyQuote`, `EvaluateDeletionAction` and per-peer Keep locally (stored in the ghost-mode privacy rules). Rows live in `LocalDatabase` archived messages, so logout and forgotten-passcode wipes already remove them. `wiredgram/wiredgram_deleted_archive_bridge.{h,cpp}` is the only part that touches `History`, `HistoryItem` and the MTP layer; upstream hooks stay one-line calls into it.

## Local Premium

`wiredgram/wiredgram_local_premium.{h,cpp}` implements the UI-free **Local Premium** policy engine per ADR-0006, backed by `WiredGram::Settings::Section::LocalPremium` (`hideAdsAndPromos`, default `false`) with reactive `rpl::producer` streams (`LocalPremiumConfigValue`, `HideAdsAndPromosEnabledValue`). Authentic server Premium status (`UserData::isPremiumReal()`, `PeerData::isPremiumReal()`, `Main::Session::isPremiumReal()`) is never spoofed so profile/message star badges (`data/data_peer_values.cpp`, `history/view/history_view_message.cpp`, `info/profile/info_profile_values.cpp`) and server-enforced limits (`data/data_premium_limits.cpp`) always reflect real server status, and real Premium accounts retain authentic native server behavior regardless of Local Premium toggles (`RetainNativeServerPremiumBehavior`, `ShouldApplyLocalPremiumGate`). Production wires all six ad/promo suppression surfaces and ad-fetch RPC short-circuits through `Data::SponsoredMessages` (channel/bot inline sponsored messages, bot top-bar banners, video-player overlays), `Api::NewsFeed` (News Feed sponsored posts), `Api::PeerSearch` (global search sponsored peers), `Data::PromoSuggestions` (proxy/PSA promoted chats), and `Settings -> WiredGram -> General` (`settings/sections/settings_wiredgram_general.cpp`).

## Material You Core & OS Appearance

- `wiredgram/wiredgram_material_you_palette.{h,cpp}` provides the UI-free Material 3 `SchemeTonalSpot` palette generator, protected semantic key list, WCAG contrast ratio helper, and wallpaper pixel quantizer (`QuantizeCelebi` + `RankedSuggestions`).
- `wiredgram/wiredgram_material_you_settings.{h,cpp}` persists app-wide Material You configuration (`enabled`, `source`, `customSeed`, `cachedSeed`) under `WiredGram::Settings::Section::MaterialYou` with safe recovery from malformed JSON values and reactive `rpl::producer` streams.
- `wiredgram/wiredgram_os_appearance.{h,cpp}` provides the `OsAppearanceProvider` interface, deterministic seed fallback chain (`active source -> OS accent -> Qt highlight -> #66C28B`) with structured status labels, startup cached-seed resolution, platform color/contrast parsers, and `AppearanceService`. Native platform adapters live in `wiredgram_os_appearance_win.cpp` (WinRT `UISettings`/`AccessibilitySettings` + DWM/`SPI_GETHIGHCONTRAST`), `wiredgram_os_appearance_mac.mm` (AppKit `controlAccentColor` + `NSWorkspace` increased contrast), and `wiredgram_os_appearance_linux.cpp` (all-other-Unix XDG Desktop Portal `org.freedesktop.appearance` via `base::Platform::XDP` and `cppgir`); standalone test builds link `wiredgram_os_appearance_stub.cpp` and inject fake providers.
- `wiredgram/wiredgram_material_you_controller.{h,cpp}` provides the UI-free `ThemeHost` bridge and `MaterialYouController` coordinating synchronous flicker-free cached-seed startup, silent background wallpaper revalidation, live enable/disable with Day/Night polarity preservation, `disableForExternalTheme()` precedence hook, live Night Mode / OS accent / high-contrast / Qt highlight / wallpaper seed sync, manual wallpaper refresh, activation recheck, and `cachedSeedArgb` persistence. Production binds it in `Core::Application` (`core/application.{h,cpp}`) through `Window::Theme::ApplyMaterialYouPalette` / `RestoreEmbeddedThemeForCurrentPolarity` (`window/themes/window_theme.{h,cpp}`) and exposes opt-in controls in `Settings -> WiredGram -> Appearance` (`settings/sections/settings_wiredgram_appearance.cpp`).
- `wiredgram/wiredgram_wallpaper_seed.{h,cpp}` provides best-effort desktop wallpaper URI/KDE Plasma config parsing, KDE wallpaper package directory resolution, 128×128 `QImageReader` downscaling + Material color quantization, in-memory `(path, mtime)` caching (`WallpaperSeedCache`), debounced/generation-guarded asynchronous extraction (`WallpaperSeedService`), and the `DesktopWallpaperProvider` / `WallpaperAsyncScheduler` interfaces. Native platform adapters live in `wiredgram_wallpaper_seed_linux.cpp` (GNOME `org.gnome.desktop.background` GSettings via `cppgir` + KDE Plasma `plasma-org.kde.plasma.desktop-appletsrc` with `QFileSystemWatcher`), `wiredgram_wallpaper_seed_win.cpp` (`IDesktopWallpaper` COM + `SPI_GETDESKWALLPAPER` fallback + `SPI_SETDESKWALLPAPER` watch), `wiredgram_wallpaper_seed_mac.mm` (`NSWorkspace` active-screen URL re-checked on activation/space change), and `wiredgram_wallpaper_seed_crl.cpp` (`crl::async` / `crl::on_main` + `QTimer`); standalone tests link `wiredgram_wallpaper_seed_stub.cpp` and inject fake providers/schedulers.

## Registration Date Estimate

`wiredgram/wiredgram_registration_date.{h,cpp}` provides the UI-free, zero-RPC registration date engine: a compile-time strictly monotonic 155-point 2013-2026 User ID calibration table with piecewise-linear interpolation and future-month clamping, server `MM.YYYY` parsing (`ParseServerRegistrationMonth`) with exact server-first precedence, peer eligibility filtering (`IsRegistrationDateEligible`), localized month-year formatting hooks (`FormatRegistrationDate`), and reactive General settings helpers (`RegistrationDateEstimateEnabled*` under `Settings::Section::General` key `showRegistrationDate`, default enabled). Production wires it through `PeerData` bar-details retention/reactivity (`data/data_peer.cpp`), `Info::Profile::RegistrationDateValue` (`info/profile/info_profile_values.{h,cpp}`), the profile info row below Username (`info/profile/info_profile_actions.cpp`), and `Settings -> WiredGram -> General` (`settings/sections/settings_wiredgram_general.cpp`).

## Hidden Participants

`wiredgram/wiredgram_hidden_participants.{h,cpp}` provides the UI-free `WiredGram::HiddenParticipantsStore` (owned by `Main::Session::wiredgramHiddenParticipants()`): a zero-RPC per-megagroup index of non-admin members discovered from message authors, loaded-history sweeps, join/invite/boost service actions, same-group reply headers, self-membership and already-received recent reactions, with eligibility exclusions (anonymous channel/group senders, guest senders, cross-chat forwards and external replies), per-channel LRU cap (`kHiddenParticipantsMaxPerChannel`), leave/kick eviction with tombstones, channel purge when the current user leaves, `MergeHiddenParticipants` admin merge and dedup, live `changes()` / `channelChanges()` streams, an optional `HiddenParticipantsPersistence` seam, and the `HiddenParticipantsEnabled*` toggle (`Settings::Section::General` key `hiddenParticipantsEnabled`, default enabled). Production hooks are thin: `History::createItem` / `addNewItem` / `applyServiceChanges` / `collectLoadedHiddenParticipants` (`history/history.cpp`), `MessageReactions::change` (`data/data_message_reactions.cpp`), `ChannelData::setFlags` purge (`data/data_channel.cpp`), `Info::Profile::CanViewParticipantsValue` (`info/profile/info_profile_values.cpp`), the admins-only merged list in `ParticipantsBoxController` (`boxes/peers/edit_participants_box.cpp`), and `Settings -> WiredGram -> General`. `ChannelData::canViewMembers()` stays untouched.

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
