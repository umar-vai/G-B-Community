# G&B Community for the web

The browser version of G&B Community. It is an unofficial app that uses the Telegram API; Telegram
does not make it or endorse it.

It is a fork of [Telegram Web A](https://github.com/Ajaxy/telegram-tt) by Alexander Zinchuk,
taken at commit `4566a14` (version 13.0.2, November 2026), and licensed under GPL-3 like the
original ([LICENSE](LICENSE)). The original notes are in [README.upstream.md](README.upstream.md).

## State

Stage 1: chats work as in Web A, with the G&B name, logo, colors and fonts. It is not published
yet. The Feed, the globe home screen, the mini chat window and file transfer between computers are
only in the Windows app.

## Build it

You need Node 26 (see `.node-version`) and your own API id and hash from my.telegram.org.

```powershell
npm ci
```

```powershell
node gb/build.mjs
```

The second command reads `TELEGRAM_API_ID` and `TELEGRAM_API_HASH` from the environment, or from
`../../.keys/telegram-api.txt` (two lines, `TELEGRAM_API_ID=…` and `TELEGRAM_API_HASH=…`). The
result is in `dist/`.

**A web build cannot hide the API id and hash.** The browser needs them, so they are readable in the
published JavaScript by anyone who visits. Never commit them or share a build you do not mean to
publish.

## Publish it

The site Worker (`site/`) serves this app at `/` and keeps `/download`. Publishing is off until the
repository variable `GB_WEB_LIVE` is set to `true`; then **Actions → Website** builds the app with
the `TDESKTOP_API_ID` and `TDESKTOP_API_HASH` secrets and deploys both. Without the variable the
site keeps its "web version is not here yet" page.

## Checks

`npm run check` runs the type check and both linters, as the **Web app** workflow does. The upstream
unit tests do not run: the setup file they load (`tests/init.ts`) is not part of the published source.

## What differs from Web A

Changed lines in upstream files are small; search for `GB` to find the ones with a comment.

| Where | Change |
|---|---|
| name, title, manifest, icons, login logo, QR codes | G&B instead of Telegram |
| `src/components/auth/GbNotice.tsx` | says the app is unofficial, links the source |
| `src/styles/gb.scss`, `themes.json` | Uplink fonts and dark colors, dark by default |
| `src/util/websync.ts` | does nothing: the original reports to Telegram's websites |
| service worker, media downloads | the app uses `/gb-dl/`, so `/download` stays a website page |
| `tauri/`, `deploy/`, `public/get/`, upstream workflows | removed |

To take a newer upstream version, compare the upstream commit above with the new one and apply that
difference here.
