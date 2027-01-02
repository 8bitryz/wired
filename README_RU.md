<p align="center">
  <img src="Telegram/Resources/art/logo_256.png" width="112" height="112" alt="Иконка WiredGram" />
</p>

# WiredGram

[English](README.md) · [Русский](README_RU.md)

> форков tdesktop много, но этот — мой

чистый форк [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) в виде аккуратных фича-коммитов для Linux, Windows и macOS.

## основные цели

wiredgram сделан для тех, кто пользуется Telegram Desktop каждый день и хочет контроль приватности, гибкую кастомизацию и снятые искусственные ограничения клиента — без визуального мусора и перегруженного интерфейса.

что внутри:
- **изолированное приложение** — собственное имя `WiredGram`, отдельный идентификатор и независимая папка `tdata` для совместной работы рядом с официальным Telegram Desktop
- **без лимита аккаунтов** — добавляйте нужное количество аккаунтов без ограничения 3/6 и назойливых окон подписки
- **Material You Theme** — шрифты, скругления и иконки Materialgram. Светлая и тёмная темы доступны в разделе «Настройки → Настройки чатов → Темы». Можно выбрать готовый цвет, свой оттенок или системный акцент.
- **Ghost Mode и Message Archive** — скрытие статуса прочтения, набора текста/онлайна и просмотров историй (с опцией отправки прочтения при ответе), а также локальное сохранение удалённых сообщений и истории редактирований
- **Local Premium** — клиентские возможности Telegram Premium (скрытие спонсорских сообщений, снятие клиентских ограничений) без затрагивания серверных функций
- **Registration Date Estimate и Hidden Participants** — нажмите на ID в профиле, чтобы скопировать его, посмотреть JSON или узнать месяц регистрации. Знак `~` обозначает оценку. В группах со скрытым списком клиент запоминает замеченных участников.
- **стековые Icon Packs** — установка наборов `.icons` из файла или прямо из чата, со встроенным набором **Solar**

В боковом меню **«Прочитать всё»** позволяет отметить диалоги прочитанными локально или подтвердить отправку отчётов в Telegram даже в Ghost Mode. Дополнительная задержка уведомлений при активности на другом устройстве отключена. Вернуть её можно в разделе **WiredGram → Основные**.

## зачем ещё один форк?

большинство форков Telegram Desktop либо навязывают полный редизайн интерфейса, либо привязывают функции к сторонним серверам, либо настолько расходятся с upstream, что каждое обновление ломает половину клиента.

wiredgram хранит все изменения в виде чистых, независимых фича-коммитов поверх upstream `tdesktop` — их легко проверять, легко перебазировать на свежие релизы и легко забрать по частям в свою сборку.

## платформы

| платформа | статус | примечания |
| --- | --- | --- |
| **Linux** | основная | Wayland/X11, извлечение акцента и обоев через XDG Portal |
| **Windows** | поддерживается | системный акцент через WinRT/DWM, отдельные `AppUserModelID` и `tdata` |
| **macOS** | поддерживается | системный акцент через AppKit, отдельный Bundle ID и каталог данных |

## сборка

WiredGram собирается по стандартной [инструкции сборки Telegram Desktop](https://github.com/telegramdesktop/tdesktop#build-instructions) ([Linux](docs/building-linux.md), [Windows](docs/building-win.md), [macOS](docs/building-mac.md)) и не требует сторонних сервисов.

```bash
git clone --recursive https://github.com/8bitryz/wired.git wiredgram
cd wiredgram
# далее следуйте инструкции сборки для Linux / Windows / macOS
```

## благодарности

- [Telegram Desktop](https://github.com/telegramdesktop/tdesktop) (GPL-3.0 + OpenSSL) — оригинальная кодовая база
- [Inugram](https://github.com/teidesu/inugram) (MIT) — вдохновение для стиля README, минималистичной иконки `ワ/` и архитектуры стековых `.icons`-паков (Icon Pack)
- [materialgram](https://github.com/kukuruzka165/materialgram) (GPL-3.0) — источник встроенных тем Day и Tinted, иконок Material, стилей, эффектов, звуков уведомлений и звонков, а также [других функций](docs/wiredgram-materialgram.md)
- [exDesktop](https://github.com/metawka/exDesktop) (GPL-3.0 + Section 7 Additional Terms / дополнительные условия раздела 7) — вдохновение и референс для функций приватности, архива сообщений и интеграции Icon Pack; указан в соответствии с разделом 7, без брендинга и сервисов exDesktop
- набор иконок **Solar** (Icon Pack) от Damir Tuarshev ([@r4in80w](https://t.me/r4in80w), [480 Design](https://github.com/480-Design/Solar-Icon-Set)), лицензия [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) (адаптирован и встроен как десктопный `.icons`-пак; см. [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES))

этот проект разрабатывается с использованием AI: часть дизайна, кода и документации создаётся при помощи LLM под ревью мейнтейнера. AI-assisted пулл-реквесты приветствуются, если это явно указано и изменения проверены.

## лицензия

Распространяется под лицензией **GNU General Public License v3.0** (GPL-3.0) с исключением для линковки с OpenSSL, как и оригинальный `tdesktop` — см. [LICENSE](LICENSE) и [LEGAL](LEGAL).
Встроенный набор иконок **Solar** (Icon Pack) распространяется под лицензией [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) — см. [THIRD_PARTY_LICENSES](THIRD_PARTY_LICENSES).
