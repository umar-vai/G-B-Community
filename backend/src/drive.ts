// G&B Drive: every user's shared files live in their own private Telegram
// channel ("G&B Drive"), which the GB app creates and where it makes our bot
// an admin. Nothing is stored by us except metadata:
//  - my_chat_member: the bot was made admin of a channel -> that user's drive.
//  - channel_post with a file -> a cloud_files row (name/size from Telegram).
//  - fetch: the bot copies the file message into the downloader's own chat
//    with the bot (copyMessage re-uses Telegram's file, nothing is uploaded),
//    and the downloader's GB app downloads it from there with MTProto.
// If the owner deletes the message, copyMessage fails and the file is marked
// removed. See docs/FEED-V2-PLAN.md §4.
import { Me } from './auth';
import { Env, VISIBLE, body, fail, int, isAdmin, json, now, str } from './util';

export const LIBRARY_TITLE = 'G&B Library';

const UPDATES = ['message', 'my_chat_member', 'channel_post'];
const DELIVERY_LIFETIME = 30 * 24 * 60 * 60;
let webhookChecked = false;

async function botApi(env: Env, method: string, params: Record<string, unknown>): Promise<any> {
  if (!env.TG_BOT_TOKEN) fail(503, 'bot_not_configured');
  const res = await fetch(`https://api.telegram.org/bot${env.TG_BOT_TOKEN}/${method}`, {
    method: 'POST',
    headers: { 'content-type': 'application/json' },
    body: JSON.stringify(params),
  });
  return res.json().catch(() => ({ ok: false, description: 'bad_response' }));
}

// The webhook was first registered for 'message' only. Make sure Telegram
// also sends the drive updates, without anyone re-running a script.
export async function ensureWebhookUpdates(env: Env, publicUrl: string): Promise<void> {
  if (webhookChecked || !env.TG_BOT_TOKEN || !env.TG_WEBHOOK_SECRET) return;
  const info = await botApi(env, 'getWebhookInfo', {});
  const allowed: string[] = info?.result?.allowed_updates ?? [];
  const url: string = info?.result?.url ?? '';
  if (url && UPDATES.every((u) => allowed.includes(u))) {
    webhookChecked = true;
    return;
  }
  const r = await botApi(env, 'setWebhook', {
    url: url || `${publicUrl}/v1/tg/webhook`,
    secret_token: env.TG_WEBHOOK_SECRET,
    allowed_updates: UPDATES,
  });
  webhookChecked = !!r?.ok;
}

function fileOf(post: any): { file: any; type: string; name: string; mime: string } | null {
  const pick = (type: string, file: any, name: string, mime: string) => ({ file, type, name, mime });
  if (post.document) return pick('document', post.document, post.document.file_name ?? 'file', post.document.mime_type ?? '');
  if (post.video) return pick('video', post.video, post.video.file_name ?? 'video.mp4', post.video.mime_type ?? 'video/mp4');
  if (post.audio) return pick('audio', post.audio, post.audio.file_name ?? 'audio', post.audio.mime_type ?? '');
  if (post.animation) return pick('animation', post.animation, post.animation.file_name ?? 'animation.mp4', post.animation.mime_type ?? '');
  if (post.voice) return pick('voice', post.voice, 'voice.ogg', post.voice.mime_type ?? 'audio/ogg');
  if (Array.isArray(post.photo) && post.photo.length) {
    return pick('photo', post.photo[post.photo.length - 1], `photo_${post.message_id}.jpg`, 'image/jpeg');
  }
  return null;
}

// Called from the webhook for updates that are not private messages.
export async function driveUpdate(env: Env, update: any): Promise<boolean> {
  const member = update.my_chat_member;
  if (member) {
    if (member.chat?.type !== 'channel' || !member.from || member.from.is_bot) return true;
    const status: string = member.new_chat_member?.status ?? 'left';
    // A project admin's "G&B Library" channel is a library, not a drive.
    if (String(member.chat.title ?? '').startsWith(LIBRARY_TITLE) && isAdmin(env, member.from.id)) {
      await env.DB.prepare(
        `INSERT INTO libraries (chat_id, bot_status, created_at) VALUES (?1, ?2, ?3)
         ON CONFLICT(chat_id) DO UPDATE SET bot_status = excluded.bot_status`,
      ).bind(member.chat.id, status, now()).run();
      return true;
    }
    const known = await env.DB.prepare('SELECT 1 AS x FROM users WHERE id = ?1').bind(member.from.id).first('x');
    if (status === 'administrator' && known) {
      await env.DB.batch([
        env.DB.prepare('DELETE FROM drives WHERE chat_id = ?1 AND user_id != ?2').bind(member.chat.id, member.from.id),
        env.DB.prepare(
          `INSERT INTO drives (user_id, chat_id, title, bot_status, updated_at) VALUES (?1, ?2, ?3, ?4, ?5)
           ON CONFLICT(user_id) DO UPDATE SET chat_id = excluded.chat_id, title = excluded.title,
             bot_status = excluded.bot_status, updated_at = excluded.updated_at`,
        ).bind(member.from.id, member.chat.id, String(member.chat.title ?? '').slice(0, 128), status, now()),
      ]);
    } else {
      await env.DB.prepare('UPDATE drives SET bot_status = ?1, updated_at = ?2 WHERE chat_id = ?3')
        .bind(status, now(), member.chat.id).run();
    }
    return true;
  }
  const post = update.channel_post;
  if (post) {
    // Our own copies in a library also arrive here; nothing to do.
    const lib = await env.DB.prepare('SELECT 1 AS x FROM libraries WHERE chat_id = ?1').bind(post.chat?.id).first('x');
    if (lib) return true;
    const drive = await env.DB.prepare('SELECT user_id FROM drives WHERE chat_id = ?1').bind(post.chat?.id).first<number>('user_id');
    const f = drive ? fileOf(post) : null;
    if (drive && f) {
      await env.DB.prepare(
        `INSERT OR IGNORE INTO cloud_files (owner_id, chat_id, message_id, file_id, file_unique_id, name, size, mime,
           media_type, created_at) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10)`,
      ).bind(drive, post.chat.id, post.message_id, f.file.file_id, f.file.file_unique_id ?? '',
        String(f.name).slice(0, 300), Number(f.file.file_size ?? 0), String(f.mime).slice(0, 100), f.type, now()).run();
    }
    return true;
  }
  return false;
}

export async function getDrive(env: Env, me: Me): Promise<Response> {
  await ensureWebhookUpdates(env, env.PUBLIC_URL);
  const d = await env.DB.prepare('SELECT chat_id, title, bot_status FROM drives WHERE user_id = ?1')
    .bind(me.id).first<{ chat_id: number; title: string; bot_status: string }>();
  return json({
    bot: env.BOT_USERNAME,
    drive: d ? { chat_id: d.chat_id, title: d.title, ready: d.bot_status === 'administrator' } : null,
  });
}

// My drive files. ?message_id=N finds the file a just-finished upload made.
export async function listDriveFiles(url: URL, env: Env, me: Me): Promise<Response> {
  const msg = Number(url.searchParams.get('message_id') ?? '0') || 0;
  const res = msg
    ? await env.DB.prepare(
      `SELECT f.* FROM cloud_files f JOIN drives d ON d.chat_id = f.chat_id AND d.user_id = ?1
        WHERE f.owner_id = ?1 AND f.message_id = ?2`,
    ).bind(me.id, msg).all()
    : await env.DB.prepare('SELECT * FROM cloud_files WHERE owner_id = ?1 AND removed = 0 ORDER BY id DESC LIMIT 100')
      .bind(me.id).all();
  return json({
    files: (res.results as any[]).map((f) => ({
      id: f.id, name: f.name, size: f.size, mime: f.mime, media_type: f.media_type,
      message_id: f.message_id, downloads: f.downloads, created_at: f.created_at,
    })),
  });
}

// Copies a shared file into the caller's chat with the bot. The caption ends
// with "#gnb_<tag>" so the caller's app can find exactly that message.
export async function fetchFile(req: Request, env: Env, me: Me, fileId: number): Promise<Response> {
  const b = await body(req);
  const tag = deliveryTag(b.tag);
  const postId = int(b.post_id, 'post_id');
  const f = await env.DB.prepare(
    `SELECT f.*, (SELECT p.id FROM posts p WHERE p.cloud_file_id = f.id
        AND (?3 IS NULL OR p.id = ?3) AND ${VISIBLE} ORDER BY p.id DESC LIMIT 1) AS visible_post_id
       FROM cloud_files f WHERE f.id = ?2`,
  ).bind(me.id, fileId, postId).first<{
    visible_post_id: number | null; owner_id: number; removed: number;
    chat_id: number; message_id: number; name: string; size: number;
  }>();
  if (!f || (!f.visible_post_id && (postId || f.owner_id !== me.id))) fail(404, 'file_not_found');
  if (f.removed) fail(410, 'file_removed');
  const receipt = b.confirm_completion === true;
  if (receipt) {
    const started = now();
    const added = await env.DB.prepare(
      `INSERT INTO download_deliveries (user_id, tag, file_id, post_id, created_at)
       VALUES (?1, ?2, ?3, ?4, ?5) ON CONFLICT DO NOTHING RETURNING tag`,
    ).bind(me.id, tag, fileId, f.visible_post_id, started).first('tag');
    if (!added) {
      const delivery = await env.DB.prepare(
        'SELECT file_id, post_id, delivered_at FROM download_deliveries WHERE user_id = ?1 AND tag = ?2',
      ).bind(me.id, tag).first<{ file_id: number; post_id: number | null; delivered_at: number | null }>();
      if (delivery?.file_id !== fileId || delivery.post_id !== f.visible_post_id) fail(409, 'tag_in_use');
      if (!delivery.delivered_at) fail(409, 'delivery_pending');
      return json({ ok: true, tag, name: f.name, size: f.size, confirm_completion: true });
    }
  }
  try {
    const r = await botApi(env, 'copyMessage', {
      chat_id: me.id,
      from_chat_id: f.chat_id,
      message_id: f.message_id,
      caption: `📦 ${f.name}\n#gnb_${tag}`,
      disable_notification: true,
    });
    if (!r?.ok) {
      const why = String(r?.description ?? '');
      // Only a missing message confirms that the file has been removed.
      if (/message to copy not found|message_id_invalid/i.test(why)) {
        await env.DB.prepare('UPDATE cloud_files SET removed = 1 WHERE id = ?1').bind(fileId).run();
        fail(410, 'file_removed');
      }
      if (/chat not found|not enough rights|bot is not a member/i.test(why)) fail(410, 'drive_unavailable', why);
      if (/bot was blocked|can't initiate/i.test(why)) fail(409, 'start_bot', why);
      fail(502, 'telegram_error', why);
    }
  } catch (error) {
    if (receipt) {
      await env.DB.prepare('DELETE FROM download_deliveries WHERE user_id = ?1 AND tag = ?2 AND delivered_at IS NULL')
        .bind(me.id, tag).run();
    }
    throw error;
  }
  if (receipt) {
    await env.DB.prepare('UPDATE download_deliveries SET delivered_at = ?1 WHERE user_id = ?2 AND tag = ?3')
      .bind(now(), me.id, tag).run();
  } else {
    await countDownload(env, me, fileId, f.visible_post_id ?? 0);
  }
  return json({ ok: true, tag, name: f.name, size: f.size, confirm_completion: receipt });
}

function deliveryTag(value: unknown): string {
  const tag = str(value, 40, 'tag', true);
  if (!/^[A-Za-z0-9]{8,40}$/.test(tag)) fail(400, 'bad_tag');
  return tag;
}

export async function completeFile(req: Request, env: Env, me: Me, fileId: number): Promise<Response> {
  const tag = deliveryTag((await body(req)).tag);
  const time = now();
  const delivery = await env.DB.prepare(
    `UPDATE download_deliveries SET completed_at = COALESCE(completed_at, ?1)
      WHERE user_id = ?2 AND tag = ?3 AND file_id = ?4 AND delivered_at IS NOT NULL
      AND (completed_at IS NOT NULL OR delivered_at >= ?5) RETURNING completed_at`,
  ).bind(time, me.id, tag, fileId, time - DELIVERY_LIFETIME).first('completed_at');
  if (!delivery) fail(404, 'delivery_not_found');
  return json({ ok: true });
}

async function countDownload(env: Env, me: Me, fileId: number, postId: number): Promise<void> {
  const stmts = [
    env.DB.prepare('UPDATE cloud_files SET downloads = downloads + 1 WHERE id = ?1').bind(fileId),
    env.DB.prepare('INSERT INTO downloads (user_id, file_id, post_id, created_at) VALUES (?1, ?2, ?3, ?4)')
      .bind(me.id, fileId, postId || null, now()),
  ];
  if (postId) {
    stmts.push(env.DB.prepare('UPDATE posts SET download_count = download_count + 1 WHERE id = ?1 AND cloud_file_id = ?2')
      .bind(postId, fileId));
  }
  await env.DB.batch(stmts);
}

// Legacy library information for operators.
export async function listLibraries(env: Env, me: Me): Promise<Response> {
  // Legacy channel administration remains available to operators.
  if (!isAdmin(env, me.id)) return json({ libraries: [], title: LIBRARY_TITLE });
  const res = await env.DB.prepare(
    "SELECT chat_id, invite_link FROM libraries WHERE bot_status = 'administrator' AND invite_link IS NOT NULL",
  ).all();
  return json({ libraries: res.results, title: LIBRARY_TITLE });
}

// The owner's GB app registers the invite link of a library it created.
export async function setLibraryInvite(req: Request, env: Env, me: Me): Promise<Response> {
  if (!isAdmin(env, me.id)) fail(403, 'not_admin');
  const b = await body(req);
  const chatId = Number(b.chat_id);
  const link = str(b.invite_link, 200, 'invite_link', true);
  if (!/^https:\/\/t\.me\/\+[A-Za-z0-9_-]+$/.test(link)) fail(400, 'bad_invite_link');
  const row = await env.DB.prepare('SELECT 1 AS x FROM libraries WHERE chat_id = ?1').bind(chatId).first('x');
  if (!row) fail(404, 'library_not_found');
  await env.DB.prepare('UPDATE libraries SET invite_link = ?1 WHERE chat_id = ?2').bind(link, chatId).run();
  return json({ ok: true });
}
