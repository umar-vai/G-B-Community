# G&B Community

**Got it? Share it.** Telegram chats, a downloader, a feed for files and direct PC-to-PC transfer in one Windows app.

Download: https://gnb.abdullahfahad.com/download

An independent, unofficial app with no affiliation to Telegram. The desktop app is a fork of
[Telegram Desktop](https://github.com/telegramdesktop/tdesktop), licensed under GPL-3.

## Layout

| Folder | What it is | State | What a push to `main` does |
|---|---|---|---|
| `desktop/` | Windows app (C++/Qt) | beta | builds on GitHub; ships an update if `kVersion` rose |
| `p2pd/` | file transfer engine (Go) | beta | built with the app |
| `installer/` | installer and update publishing | working | runs with the app build |
| `backend/` | API (Cloudflare Worker, D1, R2) | live | type check, then deploy |
| `site/` | gnb.abdullahfahad.com (`/` and `/download`) | live | deploy |
| `web/` | web app, a fork of Telegram Web A ([notes](web/README.md)) | builds, not published | build check; published with the site when `GB_WEB_LIVE` is `true` |
| `design/` | sources for the theme, icons and logo | | |
| mobile app | | not started | |

## Shipping an update

1. Change something in `desktop/` or `p2pd/`.
2. To send it to users, raise `kVersion` by one and update `kVersionString` in
   `desktop/Telegram/SourceFiles/gb/gb_version.h`.
3. Commit and push to `main`. The first line of the commit message becomes the update note.
4. **Actions → Desktop** builds the app, then publishes the installer and the update.
5. Running apps show "Update GB" within 4 hours, or at their next start.

Without a higher `kVersion` the app is only built and nobody receives anything.

The first build compiles the libraries (Qt, FFmpeg, WebRTC and more) and takes hours. Later builds
reuse them from the cache. GitHub drops a cache after 7 days without use, and then they are built again.

## One-time setup: secrets

Run this on your own computer:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\set-github-secrets.ps1
```

| Secret | Used for |
|---|---|
| `TDESKTOP_API_ID`, `TDESKTOP_API_HASH` | the project's own credentials from my.telegram.org |
| `GB_UPDATE_KEY` | Ed25519 private key that signs updates |
| `CLOUDFLARE_API_TOKEN` | uploading to R2 and deploying |

Without them you get test builds, and nothing is published or deployed. Never commit a key.
Anyone who can push to `main` can send an update to every user, so give out write access carefully
and keep two-factor authentication on.
