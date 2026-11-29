import { driveUpdate } from './drive';
import { Env, body, fail, json, now, randomToken, sha256hex, str } from './util';

const NONCE_TTL = 10 * 60;

export interface Me {
  id: number;
  banned: boolean;
}

// The client asks for a nonce, then makes the user's own Telegram account
// start our bot with "login_<nonce>" (messages.startBot). Telegram tells the
// bot (webhook) which user id sent it, which is what we trust.
export async function authStart(req: Request, env: Env): Promise<Response> {
  const b = await body(req);
  const device = str(b.device, 64, 'device');
  const nonce = randomToken(18);
  await env.DB.prepare('DELETE FROM login_nonces WHERE created_at < ?1')
    .bind(now() - NONCE_TTL)
    .run();
  await env.DB.prepare('INSERT INTO login_nonces (nonce, created_at, device) VALUES (?1, ?2, ?3)')
    .bind(nonce, now(), device)
    .run();
  return json({ nonce, bot: env.BOT_USERNAME, start_param: 'login_' + nonce, expires_in: NONCE_TTL });
}

export async function authPoll(url: URL, env: Env): Promise<Response> {
  const nonce = url.searchParams.get('nonce') ?? '';
  const row = await env.DB.prepare('SELECT created_at, user_id, token FROM login_nonces WHERE nonce = ?1')
    .bind(nonce)
    .first<{ created_at: number; user_id: number | null; token: string | null }>();
  if (!row || row.created_at < now() - NONCE_TTL) fail(404, 'unknown_nonce');
  if (!row.user_id || !row.token) return json({ status: 'waiting' });
  await env.DB.prepare('DELETE FROM login_nonces WHERE nonce = ?1').bind(nonce).run();
  return json({ status: 'ok', token: row.token, user_id: row.user_id });
}

async function issueSession(env: Env, userId: number, device: string): Promise<string> {
  const token = 'gb1.' + randomToken(32);
  await env.DB.prepare(
    'INSERT INTO sessions (token_hash, user_id, created_at, last_used, device) VALUES (?1, ?2, ?3, ?3, ?4)',
  )
    .bind(await sha256hex(token), userId, now(), device)
    .run();
  return token;
}

async function upsertTelegramUser(env: Env, from: any): Promise<void> {
  const name = [from.first_name, from.last_name].filter(Boolean).join(' ').slice(0, 128);
  await env.DB.prepare(
    `INSERT INTO users (id, username, name, created_at, last_seen) VALUES (?1, ?2, ?3, ?4, ?4)
     ON CONFLICT(id) DO UPDATE SET username = excluded.username, last_seen = excluded.last_seen,
       name = CASE WHEN users.name = '' THEN excluded.name ELSE users.name END`,
  )
    .bind(from.id, from.username ?? null, name, now())
    .run();
}

async function botReply(env: Env, chatId: number, text: string): Promise<void> {
  if (!env.TG_BOT_TOKEN) return;
  await fetch(`https://api.telegram.org/bot${env.TG_BOT_TOKEN}/sendMessage`, {
    method: 'POST',
    headers: { 'content-type': 'application/json' },
    body: JSON.stringify({ chat_id: chatId, text }),
  }).catch(() => {});
}

export async function telegramWebhook(req: Request, env: Env): Promise<Response> {
  const secret = req.headers.get('X-Telegram-Bot-Api-Secret-Token');
  if (!env.TG_WEBHOOK_SECRET || secret !== env.TG_WEBHOOK_SECRET) fail(401, 'bad_secret');
  const update = await body(req);
  if (await driveUpdate(env, update)) return json({ ok: true });
  const msg = update.message;
  if (!msg || !msg.from || msg.from.is_bot || msg.chat?.type !== 'private') return json({ ok: true });
  const text: string = typeof msg.text === 'string' ? msg.text : '';
  const m = /^\/start\s+login_([A-Za-z0-9_-]{16,64})$/.exec(text.trim());
  if (!m) {
    await botReply(env, msg.chat.id, 'This bot signs you in to GB. Open the GB app and go to Feed.');
    return json({ ok: true });
  }
  const nonce = m[1];
  const row = await env.DB.prepare('SELECT created_at, user_id, device FROM login_nonces WHERE nonce = ?1')
    .bind(nonce)
    .first<{ created_at: number; user_id: number | null; device: string }>();
  if (!row || row.created_at < now() - NONCE_TTL || row.user_id) {
    await botReply(env, msg.chat.id, 'This sign-in request has expired. Try again from the GB app.');
    return json({ ok: true });
  }
  const banned = await env.DB.prepare('SELECT banned FROM users WHERE id = ?1').bind(msg.from.id).first<number>('banned');
  if (banned) {
    await botReply(env, msg.chat.id, 'This account is suspended from GB.');
    return json({ ok: true });
  }
  await upsertTelegramUser(env, msg.from);
  const token = await issueSession(env, msg.from.id, row.device);
  await env.DB.prepare('UPDATE login_nonces SET user_id = ?1, token = ?2 WHERE nonce = ?3')
    .bind(msg.from.id, token, nonce)
    .run();
  await botReply(env, msg.chat.id, 'You are signed in to GB on ' + (row.device || 'a new device') + '.');
  return json({ ok: true });
}

export async function authenticate(req: Request, env: Env): Promise<Me> {
  const h = req.headers.get('Authorization') ?? '';
  const m = /^Bearer\s+(gb1\.[A-Za-z0-9_-]{20,})$/.exec(h);
  if (!m) fail(401, 'unauthorized');
  const hash = await sha256hex(m[1]);
  const row = await env.DB.prepare(
    `SELECT s.user_id AS id, s.last_used AS last_used, u.banned AS banned
       FROM sessions s JOIN users u ON u.id = s.user_id WHERE s.token_hash = ?1`,
  )
    .bind(hash)
    .first<{ id: number; last_used: number; banned: number }>();
  if (!row) fail(401, 'unauthorized');
  if (row.banned) fail(403, 'banned');
  if (row.last_used < now() - 300) {
    await env.DB.batch([
      env.DB.prepare('UPDATE sessions SET last_used = ?1 WHERE token_hash = ?2').bind(now(), hash),
      env.DB.prepare('UPDATE users SET last_seen = ?1 WHERE id = ?2').bind(now(), row.id),
    ]);
  }
  return { id: row.id, banned: !!row.banned };
}

export async function logout(req: Request, env: Env): Promise<Response> {
  const h = req.headers.get('Authorization') ?? '';
  const token = h.replace(/^Bearer\s+/, '');
  await env.DB.prepare('DELETE FROM sessions WHERE token_hash = ?1').bind(await sha256hex(token)).run();
  return json({ ok: true });
}
