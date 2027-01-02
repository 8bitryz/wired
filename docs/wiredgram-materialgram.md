# WiredGram profile, read actions and Materialgram features

The [Materialgram feature list](https://github.com/kukuruzka165/materialgram/blob/3ef122528812833765a3edd35d1d5f590fafa902/README.md#features) defines the reference scope. Preserve broader WiredGram capabilities and reuse existing controls. Group settings by topic in WiredGram and provide English and Russian labels.

## Profile

Show Peer ID by default for users, bots, groups and channels. Move the visibility control out of Experimental. Support plain and Bot API formats. Clicking the ID opens a menu with Copy ID and Show JSON, following [Inugram](https://github.com/teidesu/inugram/blob/HEAD/src/fork/helpers/profile/ProfileHelper.kt).

Remove the separate registration row. When enabled, show the registration month in the menu for eligible users. Prefer Telegram's month and label local estimates as approximate. Show creation or join dates for groups and channels when the meaning of the date is known.

## Read actions

Show both actions in the main menu by default. Each covers the current account, including archived dialogs and dialogs that have not loaded yet.

- Read All Locally changes read state on this installation without sending read receipts.
- Read All on Server requires confirmation and synchronizes reads across devices even in Ghost Mode.

## Ads and notifications

Hide ads and promotions by default for non-Premium accounts. Preserve an explicit preference and native behavior for Premium accounts. Disable Cross-Device Notification Delay by default with a switch to restore it. Preserve notification grouping.

## Materialgram coverage

- Preserve Material You Day and Tinted themes, accent controls, Google Sans and Vazirmatn for Arabic script, Material icons, bubble padding, tailless bubbles and large emoji without outlines. Keep support for 100 accounts.
- Match spoiler animation, sounds, smaller window and brush minimums, reduced uppercase use and shorter waits such as chat previews.
- Support copying usernames with @, right-click multi-mentions, and shortcuts to administration and the action log above the member list.
- Preload media while scrolling. Start voice recording immediately and use 256 kbps voice encoding. Use JPEG quality 94 for photos and 100 for wallpapers.
- Increase upload speed, accelerate export downloads and allow 10,000 messages per HTML file.
- Expand recent stickers. Show pack counts near Add, put Remove in the place of Share and allow copying the sticker set author's ID and increment.
- Hide the account phone number outside My Account in profiles and settings. Hide non-contact phone numbers in the top bar. Show mutual contacts.
- Offer profile datacenter details. Show media datacenter and original date, photo platform in the viewer and additional unique gift information.
- Make experimental features opt-in, including round video seeking, deleting more than 100 messages at once, @gamee profile photos and large-group online counts. Also keep Android WebView identification off by default.

## Defaults and edge cases

- Default to Bot API IDs. In a separate searchable JSON viewer, highlight syntax and offer copying. Exclude credentials. Profile DC is optional and off by default. Keep registration enabled by default.
- Cover muted chats, forum topics, manual unread marks, mentions and reactions in both read actions. Server Read must include earlier Local Reads. Warn that confirmation overrides Ghost Mode.
- Respect automatic download preferences while preloading. Default to faster transfers and all available recent stickers. Prefer Materialgram sounds where licensing permits and offer the standard Telegram sounds.
- Group experimental controls together. Limit bulk deletion to 10,000 messages. Explain that enabling @gamee involves an external service and the user's ID.
- Apply new defaults only where no explicit choice exists. Keep accounts, themes, Ghost Mode settings, the Message Archive and other personalized preferences intact.

## Interpreting profile and media details

The profile menu derives DC from the profile photo. The menu and JSON omit the DC when the setting is off or the photo has no storage location. The JSON window includes a selection of public profile fields and omits authorization data. Search with Enter and press Enter again for the next match.

The viewer compares JPEG headers with known encoder signatures. A match suggests a platform. Re-encoding a photo can change the result. The original date in a message tooltip comes from Telegram's media record.

With @gamee enabled, WiredGram requests a Telegram web preview of an external URL derived from the user ID. Leave the option off to avoid those requests.

## Read actions on slow connections

Both actions can load missing dialogs and forum topics. If loading stalls for a minute, retry the action when connectivity returns. A server read can reach some chats before a connection fails. A local read sends no read acknowledgement. Local overrides for manual marks, mentions and reactions last for the current session. Telegram can restore them on restart.
