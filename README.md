<p align="center">
  <img src="Telegram/Resources/art/logo_256.png" width="112" height="112" alt="WiredGram icon" />
</p>

# WiredGram

[English](README.md) · [Русский](README_RU.md)

> there are many tdesktop forks, but this one is mine

a clean, feature-commit fork of [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) targeting Linux, Windows, and macOS.

## primary goals

wiredgram is built for daily Telegram Desktop users who want privacy controls, visual customization, and removed artificial client limits without UI bloat or tangled fork history.

what you get:
- **isolated identity** — separate `WiredGram` app identity and isolated `tdata` directory so it runs cleanly side-by-side with official Telegram Desktop
- **no account ceiling** — sign in to as many accounts as you need without the 3/6 account cap or upsell prompts
- **Material You Theme** — Materialgram typography, rounded controls and icons with Day and Tinted themes in Settings → Chat Settings → Themes. Choose a preset, custom color or the system accent.
- **Ghost Mode & Message Archive** — suppress read receipts, typing/online presence, and story views (with optional send-read-on-reply), and preserve deleted messages and edit history locally
- **Local Premium** — client-side Premium UI unlocks (no sponsored messages, relaxed client-enforced limits) without touching server-enforced features
- **Registration Date Estimate & Hidden Participants** — click a profile ID to copy it, view JSON or see the registration month. A `~` marks an estimate. In groups with hidden members, the client remembers participants it encounters.
- **stackable Icon Packs** — install `.icons` bundles from disk or directly from chat messages, with the **Solar** pack pre-bundled

Use **Read All** in the side menu to mark dialogs read locally or confirm sending read receipts to Telegram, even in Ghost Mode. Notifications skip the extra delay when another device is active. Restore the delay in **WiredGram → General**.

## why another fork?

most Telegram Desktop forks either pile on visual redesigns you can't turn off, lock features behind custom services, or drift so far from upstream that rebasing breaks half the app.

wiredgram keeps its changes as clean, reviewable feature commits directly on top of upstream `tdesktop` — easy to audit, easy to rebase, and easy to cherry-pick into your own build if you only want a few pieces.

## platforms

| platform | status | notes |
| --- | --- | --- |
| **Linux** | primary | Wayland/X11, XDG Portal accent & wallpaper extraction |
| **Windows** | supported | WinRT/DWM accent extraction, isolated `AppUserModelID` & `tdata` |
| **macOS** | supported | AppKit accent extraction, standalone bundle ID & data folder |

## building

WiredGram uses the standard upstream [Telegram Desktop build instructions](https://github.com/telegramdesktop/tdesktop#build-instructions) ([Linux](docs/building-linux.md), [Windows](docs/building-win.md), [macOS](docs/building-mac.md)) with no extra external services required.

```bash
git clone --recursive https://github.com/8bitryz/wired.git wiredgram
cd wiredgram
# follow the platform build steps for Linux / Windows / macOS
```

## acknowledgements

- [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) (GPL-3.0 + OpenSSL) — upstream codebase
- [Inugram](https://github.com/teidesu/inugram) (MIT) — inspiration for the README tone, minimalist `ワ/` icon grammar, and stackable `.icons` Icon Pack architecture
- [materialgram](https://github.com/kukuruzka165/materialgram) (GPL-3.0) — source of the built-in Day and Tinted themes, Material icons, styles, effects, notification and call sounds, and [additional features](docs/wiredgram-materialgram.md)
- [exDesktop](https://github.com/metawka/exDesktop) (GPL-3.0 + Section 7 Additional Terms) — inspiration and reference for desktop privacy, archive, and Icon Pack integrations; credited per Section 7 with no exDesktop branding or services
- **Solar** Icon Pack by Damir Tuarshev ([@r4in80w](https://t.me/r4in80w), [480 Design](https://github.com/480-Design/Solar-Icon-Set)), licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) (adapted and bundled as a desktop `.icons` pack; see [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES))

this project is AI-assisted: parts of the design, code, and documentation are written with LLM assistance and reviewed by the maintainer. AI-assisted contributions are welcome as long as they are disclosed and tested.

## license

Distributed under the **GNU General Public License v3.0** (GPL-3.0) with the OpenSSL linking exception, matching upstream `tdesktop` — see [LICENSE](LICENSE) and [LEGAL](LEGAL).
The bundled **Solar** Icon Pack remains licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) — see [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES).
