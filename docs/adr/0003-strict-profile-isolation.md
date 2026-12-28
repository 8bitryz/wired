# Enforce strict app identity and profile isolation from official Telegram Desktop

**WiredGram** uses distinct cross-platform identifiers (`AppName = "WiredGram"`, `AppFile = "WiredGram"`, executable `WiredGram`, reverse-DNS ID `io.github.batyka2001.wiredgram` on Linux and macOS, `WiredGram.WiredGram` AUMID and `wiredgram` URL ProgID on Windows, fresh GUIDs for `AppId`/`cGUIDStr()`/`ToastActivator`, `WG` WebKitGTK socket prefix, `WiredGramForcePortable` portable folder, and `DESKTOP_APP_DISABLE_AUTOUPDATE=ON` by default) and separate data directories (`~/.local/share/WiredGram/tdata`, `%APPDATA%\WiredGram\tdata`, `~/Library/Application Support/WiredGram/tdata`). It deliberately provides no automatic `tdata` migration from official Telegram Desktop and removes upstream legacy fallback paths (`~/.TelegramDesktop`, `MoveOldDataFiles`, `MoveLegacyAlphaFolder`) and launcher cleanup deletions (`org.telegram.desktop.*`, `telegram.png`).

## Considered Options

- **Opt-in first-run `tdata` import wizard**: Rejected because copying a live official `tdata` and running both clients concurrently causes MTProto `AUTH_KEY_DUPLICATED` session invalidation on both clients, and reading an active profile risks corrupting in-flight writes.

## Consequences

- Users sign in cleanly when setting up **WiredGram** and can run it side-by-side with official Telegram Desktop without lockfile, IPC, shortcut, `.desktop`, or session interference.
