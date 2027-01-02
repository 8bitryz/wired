# WiredGram

A custom fork of Telegram Desktop maintained as a clean feature-commit branch over upstream `tdesktop`, targeting Linux, Windows, and macOS.

## Language

**WiredGram**:
This custom Telegram Desktop fork with its own application identity, separate data directory, and `inugram`-style icon featuring katakana `ワ/` on a Material You green background.
_Avoid_: patchset, mod, custom client

**Materialgram Appearance**:
The visual style of **WiredGram** that matches Materialgram across the interface, including typography, scale, spacing, rounded corners, icons and message shapes.
_Avoid_: recolor, palette swap

**Material You Theme**:
Either of the two built-in Materialgram color schemes, Day and Tinted, with a preset, custom or system accent. Switching themes preserves the typography and shapes of **Materialgram Appearance**.
_Avoid_: wallpaper generator, Material widgets

**Ghost Mode**:
A client-side privacy mode that suppresses outgoing read receipts, typing/online presence, and story views, with optional send-read-on-action behavior.
_Avoid_: stealth mode, invisible mode

**Cross-Device Notification Delay**:
The extra time Telegram waits before showing a notification on this device when the same account is active on another device. This excludes the time used to group incoming messages.
_Avoid_: notification lag, notification grouping

**Local Read**:
A message marked as read only in this installation of **WiredGram**, without sending a read receipt to Telegram.
_Avoid_: silent read, offline read

**Server Read**:
A read acknowledgement sent to Telegram that updates the account across devices and can be visible to others.
_Avoid_: real read, global read

**Message Archive**:
Persistent local storage that preserves deleted messages and prior versions of edited messages for display in chat history.
_Avoid_: spy log, message backup

**Local Premium**:
Client-side unlocking of Telegram Premium UI and behavioral features that do not require server-side enforcement (such as hiding sponsored messages and relaxing client-enforced limits).
_Avoid_: fake premium, cracked premium

**Peer ID**:
The numeric Telegram identifier for a user, bot, group or channel. The plain form uses the identifier within its peer type. The Bot API form distinguishes groups and channels with negative numbers.
_Avoid_: username, phone number

**Registration Date Estimate**:
The month and year a user created their Telegram account, taken from Telegram when available or estimated from the user's **Peer ID**.
_Avoid_: join date, lookup date

**Hidden Participant**:
A member of a group whose full participant list is hidden by the server, discovered passively from messages, service actions, and local cache.
_Avoid_: leaked member, scraped member

**Icon Pack**:
A stackable `.icons` bundle containing `metadata.json` together with SVG, PNG, or WebP icon overrides and Lottie animation overrides, installable from a local file or directly from a chat message.
_Avoid_: theme icons, skin pack
