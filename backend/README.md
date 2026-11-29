# GB backend (Cloudflare Worker)

One Worker, `gb-api`, serves login, the Feed, file requests, pictures and app
updates. It runs in the **Muhammadabdullahfahad5** Cloudflare account
(`1fdb3252722874771d6dc733d7cd6cb4`).

| Piece | Name |
|---|---|
| Worker | `gb-api` → https://gb-api.muhammadabdullahfahad5.workers.dev |
| D1 | `gb-db` (APAC), schema in `migrations/` |
| R2 | `gb-media`: `m/*` pictures, `dl/*` app downloads, `updates/*.json` signed manifests |
| Secrets | `TG_WEBHOOK_SECRET` (set), `TG_BOT_TOKEN` (set by `scripts/connect-bot.ps1`) |
| Vars | `BOT_USERNAME` = `GnBfeedBot`, `ADMIN_IDS` (moderator Telegram ids), `PUBLIC_URL` |

Local secrets (never commit): `D:\GB\.keys\tg-webhook-secret.txt`,
`D:\GB\.keys\gb-update-ed25519.pem`.

## Commands

All from `backend/`, with `CLOUDFLARE_ACCOUNT_ID` set (the account id is also
in `wrangler.jsonc`) and npm's cache on D: (`npm_config_cache=D:\GB\.cache\npm`).

```powershell
npm install                 # once
npm run check               # TypeScript
npx wrangler deploy         # publish the Worker
npx wrangler d1 migrations apply gb-db --remote   # new files in migrations/
node test/smoke.mjs https://gb-api.muhammadabdullahfahad5.workers.dev D:\GB\.keys\tg-webhook-secret.txt
npx wrangler d1 execute gb-db --remote --file test/cleanup.sql   # remove smoke-test data
```

The smoke test fakes Telegram's webhook for two users (ids 900000001/2), so it
needs no real bot. 38 checks passed on 2026-11-27.

## Login (no password)

1. App: `POST /v1/auth/start {device}` → `{nonce, bot, start_param}`.
2. App makes the user's own Telegram account call `messages.startBot` on
   @GnBfeedBot with `start_param` (`login_<nonce>`).
3. Telegram posts the `/start login_<nonce>` message to `/v1/tg/webhook`
   (checked with `X-Telegram-Bot-Api-Secret-Token`). The Worker now knows the
   real Telegram user id, creates the user and a session.
4. App polls `GET /v1/auth/poll?nonce=` → `{token}` (handed out once).
   Every other call sends `Authorization: Bearer gb1.…`. Tokens are stored as
   SHA-256 only.

## API (all JSON, `/v1`)

Public: `GET /health`, `GET /meta`, `GET /app/latest?platform=win64&channel=beta`,
`GET /m/<key>`, `GET /dl/<path>` (Range supported).

| Area | Endpoints |
|---|---|
| Me | `GET /me`, `PATCH /me {name,bio,avatar,cover}`, `GET /me/unread`, `GET /me/saved`, `GET /me/friend-requests`, `POST /auth/logout` |
| Media | `POST /media` (raw JPG/PNG/WebP/GIF ≤ 8 MB) → `{key,url}` |
| Feed | `GET /feed?tab=all|following|need|have|trending[&category=]&cursor=` |
| Posts | `POST /posts {kind:text|need|have|poll, text, privacy, file{name,size,category,sha256}, tags, media[], link_url, options[], community_id, shared_post_id}`, `GET/PATCH/DELETE /posts/:id`, `PUT/DELETE /posts/:id/reaction {emoji}`, `GET /posts/:id/reactions`, `PUT/DELETE /posts/:id/save`, `POST /posts/:id/vote {option}`, `GET/POST /posts/:id/comments {text,parent_id}`, `PATCH /comments/:id {text}` (author), `DELETE /comments/:id` |
| File requests | `POST /posts/:id/request {note}`, `GET /requests?box=incoming|outgoing`, `POST /requests/:id/approve {invite}`, `/decline`, `/cancel` |
| Cloud attachments | `POST /files/:id/fetch {tag,post_id?,confirm_completion?}`, then `POST /files/:id/complete {tag}` when the app has finished saving the file |
| People | `GET /users/:id`, `GET /users/:id/posts[?kind=need|have|file|files|photos|poll]|have|followers|following|friends`, `GET /users/:id/downloads` (own, or when `show_downloads`), `POST/DELETE /users/:id/follow|friend|block|mute`, `GET /suggestions` |
| Communities | `POST/GET /communities`, `GET/PATCH /communities/:id`, `POST/DELETE /communities/:id/join`, `GET /communities/:id/posts|members[?role=pending]`, `POST/DELETE /communities/:id/members/:uid {role}` |
| Search | `GET /search?q=&type=all|people|posts|communities` (posts via FTS5; a 64-hex query matches `file_sha256`) |
| Notifications | `GET /notifications`, `POST /notifications/read {up_to}` |
| Moderation | `POST /reports`; admins (`ADMIN_IDS`): `GET /admin/reports`, `POST /admin/posts|users|communities|reports/:id/<action>` (`restore`/`unban` undo) |

"I want this file": the requester calls `/posts/:id/request`; the owner's app
picks the file, creates a p2pd offer and calls `/requests/:id/approve` with
the `gb://transfer/` invite; the requester's app sees `approved_requests` in
`/me/unread` and pops the usual Receive / Later / Decline box.

Cloud attachments follow the post visibility rules and are delivered through
the caller's chat with the bot. Current clients send `confirm_completion: true`
and report completion once the file lands on disk. Repeated completion calls
with the same tag count once. Older clients use the delivery count.

Apply migrations 0006 and 0007 before serving the updated API. Shared library
channels from older deployments require operator review. Remove restricted
copies and revoke obsolete channel invites in Telegram before relying on an
updated post audience. Existing members may already have saved those copies.

## Not built yet

- Live push (Durable Object WebSocket). The app polls `/me/unread` every 60 s.
- Link previews, video uploads, Queues fan-out, plans/quotas/payments (phase 8),
  theme gallery (R12), Headscale key minting (phase 2).
