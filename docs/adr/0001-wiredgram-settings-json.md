# Persist WiredGram settings in a standalone JSON file

**WiredGram** stores its configuration in a dedicated, schema-versioned UTF-8 JSON file at `cWorkingDir() + "tdata/wiredgram_settings.json"` (top-level app-wide settings plus an optional `"accounts"` object keyed by bare `UserId`) managed by `WiredGram::Settings` via `QJsonDocument`, `QSaveFile`, and `rpl::variable`. Appending fork fields to upstream `Core::Settings` or `Main::SessionSettings` `QDataStream` streams would collide with future upstream `tdesktop` releases that append their own fields at the stream tail, corrupting existing profiles on upgrade; limiting `tdata/wiredgram_settings.json` strictly to non-sensitive flags and toggles also keeps the config module unit-testable on `Qt::Core` alone.

## Considered Options

- **`Core::Settings` / `Main::SessionSettings` (`QDataStream`)**: Rejected because sequential stream tails collide on upstream rebases.
- **`Core::Settings::writePref<T>`**: Rejected because it lacks `QString` support and is wiped by `Core::Settings::resetOnLastLogout()`.
- **`base::options` (`tdata/experimental_options.json`)**: Rejected because it couples **WiredGram** feature UI to upstream `Settings::Experimental`.
- **`Storage::Account::writePref<T>`**: Reserved only for small, private, account-bound ephemeral state (such as local ghost-read watermarks) that must remain passcode-encrypted and be cleared on logout.
