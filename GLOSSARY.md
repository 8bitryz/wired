# WiredGram

A custom fork of Telegram Desktop maintained as a clean feature-commit branch over upstream `tdesktop`, targeting Linux, Windows, and macOS.

## Language

**WiredGram**:
This custom Telegram Desktop fork with its own application identity, separate data directory, and `inugram`-style icon featuring katakana `ワ/` on a Material You green background.
_Avoid_: patchset, mod, custom client

**Material You Theme**:
A dynamic light or dark color palette derived from the operating system accent or wallpaper, or from a user-chosen seed color, with a graceful fallback where platform accent extraction is unavailable.
_Avoid_: Material redesign, Material widgets

**Ghost Mode**:
A client-side privacy mode that suppresses outgoing read receipts, typing/online presence, and story views, with optional send-read-on-action behavior.
_Avoid_: stealth mode, invisible mode

**Message Archive**:
Persistent local storage that preserves deleted messages and prior versions of edited messages for display in chat history.
_Avoid_: spy log, message backup

**Local Premium**:
Client-side unlocking of Telegram Premium UI and behavioral features that do not require server-side enforcement (such as hiding sponsored messages and relaxing client-enforced limits).
_Avoid_: fake premium, cracked premium

**Registration Date Estimate**:
A user's account creation date shown in their profile, combining Telegram's server-provided registration month when available with a local User ID range estimate.
_Avoid_: join date, lookup date

**Hidden Participant**:
A member of a group whose full participant list is hidden by the server, discovered passively from messages, service actions, and local cache.
_Avoid_: leaked member, scraped member

**Icon Pack**:
A stackable `.icons` bundle containing `metadata.json` together with SVG, PNG, or WebP icon overrides and Lottie animation overrides, installable from a local file or directly from a chat message.
_Avoid_: theme icons, skin pack
