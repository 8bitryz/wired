# Gate Local Premium features explicitly via isPremiumReal() instead of global spoofing

**WiredGram** splits `UserData::isPremiumReal()` (the authentic server-provided `UserDataFlag::Premium` bit) from explicit per-feature client gates for **Local Premium** instead of globally returning `true` from `UserData::isPremium()`, `Main::Session::premium()`, and `Data::AmPremiumValue()`. Global spoofing tricks upstream `Data::PremiumLimits` and `Storage::Uploader` into advertising server-enforced caps (4 GiB uploads, 2048-character captions, extra pinned chats, server folder-tag sync) that fail late with Telegram RPC errors, and paints a misleading Premium star badge on the user's own profile and messages.

## Considered Options

- **Global `Session::premium()` / `UserData::isPremium()` spoofing (as in `AyuGramDesktop`)**: Rejected because it leaks false Premium capabilities into server-checked limits (`Data::PremiumLimits`, `Storage::Uploader`, `messages.toggleDialogFilterTags`) and obscures real Premium status needed to keep native custom emoji and authentic profile badges intact.

## Consequences

- Each client-side **Local Premium** capability (ad/promo suppression across all six surfaces, local `All Chats` folder reordering, local folder tags, increased recent stickers cap, opt-in transfer concurrency tuning, and opt-in `tg://emoji?id=` custom emoji emulation) is gated explicitly, while real Premium accounts retain native server behavior via `isPremiumReal()`.
