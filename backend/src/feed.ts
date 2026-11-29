import { Me } from './auth';
import {
  Env, VISIBLE, body, cursorOf, fail, inList, int, json, limitOf, mediaUrl, normalizeTags, now, oneOf, str,
} from './util';

// The default strip the client shows first. Any single emoji from Telegram's
// reaction list is accepted (isReaction), so new Telegram reactions just work.
export const REACTIONS = ['👍', '❤', '😁', '😮', '😢', '😡', '🔥', '🙏'] as const;

export function isReaction(v: unknown): v is string {
  if (typeof v !== 'string' || !v || v.length > 16) return false;
  if (/[\sA-Za-z0-9<>"'&]/.test(v)) return false;
  return /\p{Extended_Pictographic}|\p{Emoji_Presentation}/u.test(v);
}

export const MEDIA_KEY = /^m\/[A-Za-z0-9_-]+\.(jpg|png|webp|gif|mp4)$/;
export const CATEGORIES = [
  'video', 'movie', 'series', 'music', 'software', 'game', 'book', 'course', 'document', 'image', 'archive', 'other',
] as const;
const KINDS = ['text', 'need', 'have', 'poll', 'file'] as const;
const PRIVACY = ['public', 'friends', 'only_me'] as const;

const NOT_MUTED = `NOT EXISTS (SELECT 1 FROM mutes mu WHERE mu.muter_id = ?1 AND mu.muted_id = p.author_id)`;

const POST_COLUMNS = `p.*, u.name AS a_name, u.username AS a_username, u.avatar AS a_avatar,
  c.name AS c_name, c.kind AS c_kind`;
const POST_FROM = `posts p JOIN users u ON u.id = p.author_id LEFT JOIN communities c ON c.id = p.community_id`;

export function userBrief(env: Env, id: number, name: string, username: string | null, avatar: string | null) {
  return { id, name, username, avatar: mediaUrl(env, avatar) };
}

export async function hydratePosts(env: Env, me: Me, rows: any[], withShared = true): Promise<any[]> {
  if (!rows.length) return [];
  const ids = rows.map((r) => r.id);
  const list = inList(ids);
  const [mine, saved, reqs, opts, votes, tops, previews, files] = await env.DB.batch([
    env.DB.prepare(`SELECT post_id, emoji FROM reactions WHERE user_id = ?1 AND post_id IN (${list})`).bind(me.id),
    env.DB.prepare(`SELECT post_id FROM saves WHERE user_id = ?1 AND post_id IN (${list})`).bind(me.id),
    env.DB.prepare(
      `SELECT post_id, id, status, CASE WHEN status = 'approved' THEN invite END AS invite
       FROM file_requests WHERE requester_id = ?1 AND post_id IN (${list})
       AND status != 'cancelled' ORDER BY id`,
    ).bind(me.id),
    env.DB.prepare(`SELECT post_id, idx, text, votes FROM poll_options WHERE post_id IN (${list}) ORDER BY idx`),
    env.DB.prepare(`SELECT post_id, idx FROM poll_votes WHERE user_id = ?1 AND post_id IN (${list})`).bind(me.id),
    env.DB.prepare(
      `SELECT post_id, emoji, COUNT(*) AS n FROM reactions WHERE post_id IN (${list})
        GROUP BY post_id, emoji ORDER BY n DESC`,
    ),
    // The two newest comments of each post, shown under it like Facebook does.
    env.DB.prepare(
      `SELECT * FROM (SELECT cm.id, cm.post_id, cm.parent_id, cm.text, cm.gif, cm.created_at, cm.author_id,
              u.name, u.username, u.avatar,
              ROW_NUMBER() OVER (PARTITION BY cm.post_id ORDER BY cm.id DESC) AS rn
         FROM comments cm JOIN users u ON u.id = cm.author_id
        WHERE cm.post_id IN (${list}) AND cm.deleted = 0
          AND NOT EXISTS (SELECT 1 FROM blocks b WHERE (b.blocker_id = ?1 AND b.blocked_id = cm.author_id)
                                                 OR (b.blocker_id = cm.author_id AND b.blocked_id = ?1)))
        WHERE rn <= 2 ORDER BY id`,
    ).bind(me.id),
    env.DB.prepare(
      `SELECT f.* FROM cloud_files f JOIN posts p ON p.cloud_file_id = f.id WHERE p.id IN (${list})`,
    ),
  ]);
  const topReactions = new Map<number, string[]>();
  for (const t of tops.results as any[]) {
    const top = topReactions.get(t.post_id) ?? [];
    if (top.length < 3) top.push(t.emoji);
    topReactions.set(t.post_id, top);
  }
  const commentPreviews = new Map<number, any[]>();
  for (const c of previews.results as any[]) {
    const preview = commentPreviews.get(c.post_id) ?? [];
    preview.push(commentJson(env, me, c));
    commentPreviews.set(c.post_id, preview);
  }
  const cloudFiles = new Map((files.results as any[]).map((f) => [f.id, f]));
  const myReaction = new Map((mine.results as any[]).map((r) => [r.post_id, r.emoji]));
  const savedSet = new Set((saved.results as any[]).map((r) => r.post_id));
  const myRequest = new Map((reqs.results as any[]).map((r) => [r.post_id, r]));
  const myVote = new Map((votes.results as any[]).map((r) => [r.post_id, r.idx]));
  const options = new Map<number, any[]>();
  for (const o of opts.results as any[]) {
    if (!options.has(o.post_id)) options.set(o.post_id, []);
    options.get(o.post_id)!.push({ idx: o.idx, text: o.text, votes: o.votes });
  }
  const sharedIds = withShared ? [...new Set(rows.map((r) => r.shared_post_id).filter(Boolean))] : [];
  const shared = new Map<number, any>();
  if (sharedIds.length) {
    const res = await env.DB.prepare(
      `SELECT ${POST_COLUMNS} FROM ${POST_FROM} WHERE p.id IN (${inList(sharedIds)}) AND ${VISIBLE}`,
    ).bind(me.id).all();
    for (const p of await hydratePosts(env, me, res.results as any[], false)) shared.set(p.id, p);
  }
  return rows.map((r) => {
    const req = myRequest.get(r.id);
    return {
      id: r.id,
      kind: r.kind,
      text: r.text,
      privacy: r.privacy,
      author: userBrief(env, r.author_id, r.a_name, r.a_username, r.a_avatar),
      community: r.community_id ? { id: r.community_id, name: r.c_name, kind: r.c_kind } : null,
      file: r.file_name
        ? { name: r.file_name, size: r.file_size, category: r.file_category, sha256: r.file_sha256 }
        : null,
      cloud_file: r.cloud_file_id ? cloudFileJson(cloudFiles.get(r.cloud_file_id)) : null,
      tags: r.tags ? String(r.tags).split(' ') : [],
      media: (JSON.parse(r.media || '[]') as string[]).map((k) => mediaUrl(env, k)),
      link_url: r.link_url,
      poll: r.kind === 'poll' ? { options: options.get(r.id) ?? [], my_vote: myVote.get(r.id) ?? null } : null,
      shared: r.shared_post_id ? (shared.get(r.shared_post_id) ?? { id: r.shared_post_id, unavailable: true }) : null,
      created_at: r.created_at,
      edited_at: r.edited_at,
      counts: {
        reactions: r.reaction_count,
        comments: r.comment_count,
        shares: r.share_count,
        requests: r.request_count,
        downloads: r.download_count ?? 0,
      },
      top_reactions: topReactions.get(r.id) ?? [],
      comment_preview: commentPreviews.get(r.id) ?? [],
      my_reaction: myReaction.get(r.id) ?? null,
      saved: savedSet.has(r.id),
      my_request: req ? { id: req.id, status: req.status, invite: req.invite } : null,
      mine: r.author_id === me.id,
    };
  });
}

export function commentJson(env: Env, me: Me, c: any) {
  return {
    id: c.id,
    post_id: c.post_id,
    parent_id: c.parent_id,
    text: c.text,
    gif: mediaUrl(env, c.gif),
    created_at: c.created_at,
    edited_at: c.edited_at ?? null,
    author: userBrief(env, c.author_id, c.name, c.username, c.avatar),
    mine: c.author_id === me.id,
  };
}

export function cloudFileJson(f: any) {
  if (!f) return { removed: true };
  return {
    id: f.id,
    name: f.name,
    size: f.size,
    mime: f.mime,
    media_type: f.media_type,
    removed: !!f.removed,
    downloads: f.downloads,
  };
}

async function page(env: Env, me: Me, where: string, binds: unknown[], url: URL, order = 'p.id DESC') {
  const limit = limitOf(url);
  const cursor = cursorOf(url);
  const res = await env.DB.prepare(
    `SELECT ${POST_COLUMNS} FROM ${POST_FROM}
      WHERE ${VISIBLE} AND p.id < ?2 AND ${where} ORDER BY ${order} LIMIT ${limit}`,
  )
    .bind(me.id, cursor, ...binds)
    .all();
  const rows = res.results as any[];
  const posts = await hydratePosts(env, me, rows);
  return { posts, next_cursor: rows.length === limit ? rows[rows.length - 1].id : null };
}

export async function getFeed(url: URL, env: Env, me: Me): Promise<Response> {
  const tab = oneOf(url.searchParams.get('tab'), ['all', 'following', 'need', 'have', 'trending'] as const, 'tab', 'all');
  const category = url.searchParams.get('category');
  const catWhere = category ? ' AND p.file_category = ?3' : '';
  const catBind = category ? [category] : [];
  switch (tab) {
    case 'all':
      return json(await page(env, me, NOT_MUTED, [], url));
    case 'following':
      return json(await page(env, me, `(p.author_id = ?1
        OR p.author_id IN (SELECT followee_id FROM follows WHERE follower_id = ?1)
        OR p.author_id IN (SELECT b FROM friendships WHERE a = ?1 AND status = 'accepted')
        OR p.author_id IN (SELECT a FROM friendships WHERE b = ?1 AND status = 'accepted')
        OR p.community_id IN (SELECT community_id FROM community_members WHERE user_id = ?1 AND role != 'pending'))
        AND ${NOT_MUTED}`, [], url));
    case 'need':
    case 'have':
      return json(await page(env, me, `p.kind = '${tab}' AND ${NOT_MUTED}${catWhere}`, catBind, url));
    case 'trending': {
      // Engagement over the last 7 days, decayed by age. One page only.
      const res = await env.DB.prepare(
        `SELECT ${POST_COLUMNS} FROM ${POST_FROM}
          WHERE ${VISIBLE} AND ${NOT_MUTED} AND p.created_at > ?2
          ORDER BY (p.reaction_count + 2 * p.comment_count + 3 * p.request_count + 2 * p.share_count + 1)
                   * 1.0 / ((?3 - p.created_at) + 7200) DESC LIMIT 30`,
      )
        .bind(me.id, now() - 7 * 86400, now())
        .all();
      return json({ posts: await hydratePosts(env, me, res.results as any[]), next_cursor: null });
    }
  }
}

export async function userPosts(url: URL, env: Env, me: Me, userId: number, onlyHave: boolean) {
  // ?kind=need|have|file|files|photos narrows a profile tab ("files" = have + file).
  const kind = onlyHave ? 'have' : url.searchParams.get('kind');
  let extra = '';
  if (kind === 'need' || kind === 'have' || kind === 'file' || kind === 'poll') extra = ` AND p.kind = '${kind}'`;
  else if (kind === 'files') extra = " AND p.kind IN ('have', 'file')";
  else if (kind === 'photos') extra = " AND p.media != '[]'";
  return json(await page(env, me, `p.author_id = ?3 AND p.community_id IS NULL${extra}`, [userId], url));
}

export async function communityPosts(url: URL, env: Env, me: Me, communityId: number) {
  return json(await page(env, me, 'p.community_id = ?3', [communityId], url));
}

export async function savedPosts(url: URL, env: Env, me: Me) {
  return json(await page(env, me, 'p.id IN (SELECT post_id FROM saves WHERE user_id = ?1)', [], url));
}

export async function loadPost(env: Env, me: Me, id: number): Promise<any> {
  const row = await env.DB.prepare(`SELECT ${POST_COLUMNS} FROM ${POST_FROM} WHERE p.id = ?2 AND ${VISIBLE}`)
    .bind(me.id, id)
    .first();
  if (!row) fail(404, 'post_not_found');
  return row;
}

export async function getPost(env: Env, me: Me, id: number): Promise<Response> {
  const [post] = await hydratePosts(env, me, [await loadPost(env, me, id)]);
  return json({ post });
}

export async function notify(
  env: Env,
  userId: number,
  type: string,
  actorId: number,
  extra: { post_id?: number; comment_id?: number; request_id?: number; community_id?: number; text?: string } = {},
) {
  if (userId === actorId) return;
  await env.DB.prepare(
    `INSERT INTO notifications (user_id, type, actor_id, post_id, comment_id, request_id, community_id, text, created_at)
     VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)`,
  )
    .bind(userId, type, actorId, extra.post_id ?? null, extra.comment_id ?? null, extra.request_id ?? null,
      extra.community_id ?? null, (extra.text ?? '').slice(0, 140), now())
    .run();
}

export async function createPost(req: Request, env: Env, me: Me): Promise<Response> {
  const b = await body(req);
  const sharedId = int(b.shared_post_id, 'shared_post_id');
  const kind = sharedId ? 'share' : oneOf(b.kind, KINDS, 'kind', 'text');
  const text = str(b.text, 5000, 'text');
  const communityId = int(b.community_id, 'community_id');
  let privacy: string = communityId ? 'community' : oneOf(b.privacy, PRIVACY, 'privacy', 'public');
  const tags = normalizeTags(b.tags);
  const linkUrl = str(b.link_url, 1000, 'link_url') || null;
  if (linkUrl && !/^https?:\/\//i.test(linkUrl)) fail(400, 'bad_link_url');
  const media: string[] = Array.isArray(b.media) ? b.media : [];
  if (media.length > 10 || media.some((k) => typeof k !== 'string' || !MEDIA_KEY.test(k))) {
    fail(400, 'bad_media');
  }
  let fileName: string | null = null, fileSize: number | null = null, fileCategory: string | null = null, fileSha: string | null = null;
  if (kind === 'need' || kind === 'have') {
    const f = b.file ?? {};
    fileName = str(f.name, 300, 'file_name', true);
    fileSize = int(f.size, 'file_size');
    if (fileSize !== null && fileSize < 0) fail(400, 'bad_file_size');
    fileCategory = oneOf(f.category, CATEGORIES, 'file_category', 'other');
    fileSha = str(f.sha256, 64, 'file_sha256').toLowerCase() || null;
    if (fileSha && !/^[0-9a-f]{64}$/.test(fileSha)) fail(400, 'bad_file_sha256');
  }
  // A "file" post shares a file from the author's own G&B Drive.
  let cloudFileId: number | null = null;
  if (kind === 'file') {
    cloudFileId = int(b.cloud_file_id, 'cloud_file_id');
    const f = await env.DB.prepare('SELECT name, size, removed FROM cloud_files WHERE id = ?1 AND owner_id = ?2')
      .bind(cloudFileId, me.id).first<{ name: string; size: number; removed: number }>();
    if (!f || f.removed) fail(404, 'cloud_file_not_found');
    fileName = f.name;
    fileSize = f.size;
    fileCategory = oneOf(b.file?.category, CATEGORIES, 'file_category', 'other');
  } else if (kind === 'text' && !text && !media.length && !linkUrl) {
    fail(400, 'empty_post');
  }
  let pollOptions: string[] = [];
  if (kind === 'poll') {
    if (!text) fail(400, 'missing_text');
    pollOptions = (Array.isArray(b.options) ? b.options : []).map((o: unknown, i: number) => str(o, 100, 'option' + i, true));
    if (pollOptions.length < 2 || pollOptions.length > 10) fail(400, 'bad_options');
  }
  if (communityId) {
    const c = await env.DB.prepare(
      `SELECT c.kind, cm.role FROM communities c LEFT JOIN community_members cm
         ON cm.community_id = c.id AND cm.user_id = ?2 WHERE c.id = ?1 AND c.hidden = 0`,
    ).bind(communityId, me.id).first<{ kind: string; role: string | null }>();
    if (!c) fail(404, 'community_not_found');
    const role = c.role ?? '';
    const isStaff = ['owner', 'admin', 'moderator'].includes(role);
    if (!role || role === 'pending' || (c.kind === 'page' && !isStaff)) fail(403, 'not_allowed');
  }
  if (sharedId) {
    const orig = await loadPost(env, me, sharedId);
    if (orig.privacy !== 'public' && orig.author_id !== me.id && orig.community_id === null) fail(403, 'not_shareable');
  }
  const t = now();
  const res = await env.DB.prepare(
    `INSERT INTO posts (author_id, community_id, kind, text, privacy, file_name, file_size, file_category, file_sha256,
       tags, media, link_url, shared_post_id, created_at, cloud_file_id)
     VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15) RETURNING id`,
  )
    .bind(me.id, communityId, kind, text, privacy, fileName, fileSize, fileCategory, fileSha, tags,
      JSON.stringify(media), linkUrl, sharedId, t, cloudFileId)
    .first<{ id: number }>();
  const id = res!.id;
  const stmts = [
    env.DB.prepare('INSERT INTO posts_fts (rowid, text, file_name, tags) VALUES (?1, ?2, ?3, ?4)')
      .bind(id, text, fileName ?? '', tags),
    ...pollOptions.map((o, i) => env.DB.prepare('INSERT INTO poll_options (post_id, idx, text) VALUES (?1, ?2, ?3)').bind(id, i, o)),
  ];
  if (sharedId) stmts.push(env.DB.prepare('UPDATE posts SET share_count = share_count + 1 WHERE id = ?1').bind(sharedId));
  await env.DB.batch(stmts);
  if (sharedId) {
    const orig = await env.DB.prepare('SELECT author_id FROM posts WHERE id = ?1').bind(sharedId).first<number>('author_id');
    if (orig) await notify(env, orig, 'share', me.id, { post_id: sharedId });
  }
  return getPost(env, me, id);
}

export async function editPost(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const b = await body(req);
  const row = await loadPost(env, me, id);
  if (row.author_id !== me.id) fail(403, 'not_author');
  const text = b.text !== undefined ? str(b.text, 5000, 'text') : row.text;
  const tags = b.tags !== undefined ? normalizeTags(b.tags) : row.tags;
  const privacy = b.privacy !== undefined && row.community_id === null ? oneOf(b.privacy, PRIVACY, 'privacy') : row.privacy;
  await env.DB.batch([
    env.DB.prepare('UPDATE posts SET text = ?1, tags = ?2, privacy = ?3, edited_at = ?4 WHERE id = ?5')
      .bind(text, tags, privacy, now(), id),
    env.DB.prepare('UPDATE posts_fts SET text = ?1, tags = ?2 WHERE rowid = ?3').bind(text, tags, id),
  ]);
  return getPost(env, me, id);
}

export async function deletePost(env: Env, me: Me, id: number, asAdmin: boolean): Promise<Response> {
  const row = await env.DB.prepare('SELECT author_id, community_id, cloud_file_id FROM posts WHERE id = ?1 AND deleted = 0')
    .bind(id).first<{ author_id: number; community_id: number | null; cloud_file_id: number | null }>();
  if (!row) fail(404, 'post_not_found');
  let allowed = asAdmin || row.author_id === me.id;
  if (!allowed && row.community_id) {
    const role = await env.DB.prepare('SELECT role FROM community_members WHERE community_id = ?1 AND user_id = ?2')
      .bind(row.community_id, me.id).first<string>('role');
    allowed = ['owner', 'admin', 'moderator'].includes(role ?? '');
  }
  if (!allowed) fail(403, 'not_allowed');
  await env.DB.batch([
    env.DB.prepare('UPDATE posts SET deleted = 1 WHERE id = ?1').bind(id),
    env.DB.prepare('DELETE FROM posts_fts WHERE rowid = ?1').bind(id),
  ]);
  return json({ ok: true });
}

export async function setReaction(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const b = await body(req);
  const row = await loadPost(env, me, id);
  const prev = await env.DB.prepare('SELECT emoji FROM reactions WHERE post_id = ?1 AND user_id = ?2')
    .bind(id, me.id).first<string>('emoji');
  if (req.method === 'DELETE') {
    if (prev) {
      await env.DB.batch([
        env.DB.prepare('DELETE FROM reactions WHERE post_id = ?1 AND user_id = ?2').bind(id, me.id),
        env.DB.prepare('UPDATE posts SET reaction_count = MAX(reaction_count - 1, 0) WHERE id = ?1').bind(id),
      ]);
    }
  } else {
    const emoji = b.emoji === undefined ? '👍' : b.emoji;
    if (!isReaction(emoji)) fail(400, 'bad_emoji');
    const stmts = [
      env.DB.prepare(
        `INSERT INTO reactions (post_id, user_id, emoji, created_at) VALUES (?1, ?2, ?3, ?4)
         ON CONFLICT(post_id, user_id) DO UPDATE SET emoji = excluded.emoji`,
      ).bind(id, me.id, emoji, now()),
    ];
    if (!prev) stmts.push(env.DB.prepare('UPDATE posts SET reaction_count = reaction_count + 1 WHERE id = ?1').bind(id));
    await env.DB.batch(stmts);
    if (!prev) await notify(env, row.author_id, 'reaction', me.id, { post_id: id, text: emoji });
  }
  return getPost(env, me, id);
}

export async function listReactions(env: Env, me: Me, id: number): Promise<Response> {
  await loadPost(env, me, id);
  const res = await env.DB.prepare(
    `SELECT r.emoji, u.id, u.name, u.username, u.avatar FROM reactions r JOIN users u ON u.id = r.user_id
      WHERE r.post_id = ?1 ORDER BY r.created_at DESC LIMIT 200`,
  ).bind(id).all();
  return json({
    reactions: (res.results as any[]).map((r) => ({ emoji: r.emoji, user: userBrief(env, r.id, r.name, r.username, r.avatar) })),
  });
}

export async function setSaved(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  await loadPost(env, me, id);
  if (req.method === 'DELETE') {
    await env.DB.prepare('DELETE FROM saves WHERE user_id = ?1 AND post_id = ?2').bind(me.id, id).run();
  } else {
    await env.DB.prepare('INSERT OR IGNORE INTO saves (user_id, post_id, created_at) VALUES (?1, ?2, ?3)')
      .bind(me.id, id, now()).run();
  }
  return json({ ok: true, saved: req.method !== 'DELETE' });
}

export async function votePoll(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const b = await body(req);
  const row = await loadPost(env, me, id);
  if (row.kind !== 'poll') fail(400, 'not_a_poll');
  const idx = int(b.option, 'option');
  const exists = await env.DB.prepare('SELECT 1 AS x FROM poll_options WHERE post_id = ?1 AND idx = ?2')
    .bind(id, idx).first('x');
  if (!exists) fail(400, 'bad_option');
  const prev = await env.DB.prepare('SELECT idx FROM poll_votes WHERE post_id = ?1 AND user_id = ?2')
    .bind(id, me.id).first<number>('idx');
  if (prev === idx) return getPost(env, me, id);
  const stmts = [
    env.DB.prepare(
      `INSERT INTO poll_votes (post_id, user_id, idx) VALUES (?1, ?2, ?3)
       ON CONFLICT(post_id, user_id) DO UPDATE SET idx = excluded.idx`,
    ).bind(id, me.id, idx),
    env.DB.prepare('UPDATE poll_options SET votes = votes + 1 WHERE post_id = ?1 AND idx = ?2').bind(id, idx),
  ];
  if (prev !== null && prev !== undefined) {
    stmts.push(env.DB.prepare('UPDATE poll_options SET votes = MAX(votes - 1, 0) WHERE post_id = ?1 AND idx = ?2').bind(id, prev));
  }
  await env.DB.batch(stmts);
  return getPost(env, me, id);
}

// Comments: flat list ordered by id; parent_id gives the reply thread.
export async function listComments(url: URL, env: Env, me: Me, id: number): Promise<Response> {
  await loadPost(env, me, id);
  const after = Number(url.searchParams.get('after') ?? '0') || 0;
  const res = await env.DB.prepare(
    `SELECT cm.*, u.name, u.username, u.avatar FROM comments cm JOIN users u ON u.id = cm.author_id
      WHERE cm.post_id = ?1 AND cm.id > ?2 AND cm.deleted = 0
        AND NOT EXISTS (SELECT 1 FROM blocks b WHERE (b.blocker_id = ?3 AND b.blocked_id = cm.author_id)
                                               OR (b.blocker_id = cm.author_id AND b.blocked_id = ?3))
      ORDER BY cm.id LIMIT 200`,
  ).bind(id, after, me.id).all();
  return json({
    comments: (res.results as any[]).map((c) => commentJson(env, me, c)),
  });
}

export async function addComment(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const b = await body(req);
  const row = await loadPost(env, me, id);
  const gif = b.gif === undefined || b.gif === null ? null : str(b.gif, 100, 'gif');
  if (gif && !MEDIA_KEY.test(gif)) fail(400, 'bad_gif');
  const text = str(b.text, 2000, 'text', !gif);
  const parentId = int(b.parent_id, 'parent_id');
  let parentAuthor: number | null = null;
  if (parentId) {
    parentAuthor = await env.DB.prepare('SELECT author_id FROM comments WHERE id = ?1 AND post_id = ?2 AND deleted = 0')
      .bind(parentId, id).first<number>('author_id');
    if (!parentAuthor) fail(404, 'comment_not_found');
  }
  const c = await env.DB.prepare(
    'INSERT INTO comments (post_id, author_id, parent_id, text, created_at, gif) VALUES (?1, ?2, ?3, ?4, ?5, ?6) RETURNING id',
  ).bind(id, me.id, parentId, text, now(), gif).first<{ id: number }>();
  await env.DB.prepare('UPDATE posts SET comment_count = comment_count + 1 WHERE id = ?1').bind(id).run();
  await notify(env, row.author_id, 'comment', me.id, { post_id: id, comment_id: c!.id, text });
  if (parentAuthor && parentAuthor !== row.author_id) {
    await notify(env, parentAuthor, 'reply', me.id, { post_id: id, comment_id: c!.id, text });
  }
  return json({ ok: true, id: c!.id });
}

export async function editComment(req: Request, env: Env, me: Me, commentId: number): Promise<Response> {
  const b = await body(req);
  const c = await env.DB.prepare('SELECT author_id, gif FROM comments WHERE id = ?1 AND deleted = 0')
    .bind(commentId).first<{ author_id: number; gif: string | null }>();
  if (!c) fail(404, 'comment_not_found');
  if (c.author_id !== me.id) fail(403, 'not_allowed');
  const text = str(b.text, 2000, 'text', !c.gif);
  await env.DB.prepare('UPDATE comments SET text = ?1, edited_at = ?2 WHERE id = ?3').bind(text, now(), commentId).run();
  return json({ ok: true });
}

export async function deleteComment(env: Env, me: Me, commentId: number, asAdmin: boolean): Promise<Response> {
  const c = await env.DB.prepare(
    'SELECT cm.author_id, cm.post_id, p.author_id AS post_author FROM comments cm JOIN posts p ON p.id = cm.post_id WHERE cm.id = ?1 AND cm.deleted = 0',
  ).bind(commentId).first<{ author_id: number; post_id: number; post_author: number }>();
  if (!c) fail(404, 'comment_not_found');
  if (!asAdmin && c.author_id !== me.id && c.post_author !== me.id) fail(403, 'not_allowed');
  await env.DB.batch([
    env.DB.prepare('UPDATE comments SET deleted = 1 WHERE id = ?1').bind(commentId),
    env.DB.prepare('UPDATE posts SET comment_count = MAX(comment_count - 1, 0) WHERE id = ?1').bind(c.post_id),
  ]);
  return json({ ok: true });
}

// "I want this file": requester asks, owner approves with a gb://transfer/ invite
// produced by their own p2pd; the requester's app then receives it.
export async function requestFile(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const b = await body(req);
  const row = await loadPost(env, me, id);
  if (row.kind !== 'have') fail(400, 'not_a_have_post');
  if (row.author_id === me.id) fail(400, 'own_post');
  const note = str(b.note, 500, 'note');
  const [insert, existing] = await env.DB.batch<{ id: number }>([
    env.DB.prepare(
      `INSERT INTO file_requests (post_id, requester_id, owner_id, note, status, created_at, updated_at)
       VALUES (?1, ?2, ?3, ?4, 'pending', ?5, ?5)
       ON CONFLICT (post_id, requester_id) WHERE status = 'pending' DO NOTHING RETURNING id`,
    ).bind(id, me.id, row.author_id, note, now()),
    env.DB.prepare("SELECT id FROM file_requests WHERE post_id = ?1 AND requester_id = ?2 AND status = 'pending'")
      .bind(id, me.id),
  ]);
  const requestId = insert.results[0]?.id ?? existing.results[0]?.id;
  if (!requestId) fail(409, 'file_request_changed');
  return json({ ok: true, id: requestId });
}

export async function answerFileRequest(req: Request, env: Env, me: Me, requestId: number, action: string): Promise<Response> {
  const b = await body(req);
  const r = await env.DB.prepare('SELECT * FROM file_requests WHERE id = ?1').bind(requestId).first<any>();
  if (!r) fail(404, 'request_not_found');
  if ((action === 'cancel' ? r.requester_id : r.owner_id) !== me.id) fail(403, 'not_allowed');
  const status = action === 'cancel' ? 'cancelled' : action === 'approve' ? 'approved' : 'declined';
  let invite: string | null = null;
  if (action === 'approve') {
    invite = str(b.invite, 4000, 'invite', true);
    if (!invite.startsWith('gb://transfer/')) fail(400, 'bad_invite');
  }
  const changed = await env.DB.prepare(
    "UPDATE file_requests SET status = ?1, invite = ?2, updated_at = ?3 WHERE id = ?4 AND status = 'pending' RETURNING id",
  ).bind(status, invite, now(), requestId).first<number>('id');
  if (!changed) {
    const current = await env.DB.prepare('SELECT status, invite FROM file_requests WHERE id = ?1')
      .bind(requestId).first<{ status: string; invite: string | null }>();
    if (current?.status !== status || current.invite !== invite) fail(409, 'file_request_changed');
  }
  return json({ ok: true });
}

export async function listFileRequests(url: URL, env: Env, me: Me): Promise<Response> {
  const box = oneOf(url.searchParams.get('box'), ['incoming', 'outgoing'] as const, 'box', 'incoming');
  const col = box === 'incoming' ? 'owner_id' : 'requester_id';
  const other = box === 'incoming' ? 'requester_id' : 'owner_id';
  const res = await env.DB.prepare(
    `SELECT r.*, p.file_name, p.file_size, u.name, u.username, u.avatar
       FROM file_requests r JOIN posts p ON p.id = r.post_id JOIN users u ON u.id = r.${other}
      WHERE r.${col} = ?1 AND r.status != 'cancelled' AND r.id < ?2 ORDER BY r.id DESC LIMIT 50`,
  ).bind(me.id, cursorOf(url)).all();
  return json({
    requests: (res.results as any[]).map((r) => ({
      id: r.id,
      post_id: r.post_id,
      status: r.status,
      note: r.note,
      invite: box === 'outgoing' && r.status === 'approved' ? r.invite : null,
      file: { name: r.file_name, size: r.file_size },
      user: userBrief(env, r[other], r.name, r.username, r.avatar),
      created_at: r.created_at,
      updated_at: r.updated_at,
    })),
  });
}

export async function search(url: URL, env: Env, me: Me): Promise<Response> {
  const q = (url.searchParams.get('q') ?? '').trim().slice(0, 100);
  const type = oneOf(url.searchParams.get('type'), ['all', 'people', 'posts', 'communities'] as const, 'type', 'all');
  if (!q) return json({ people: [], posts: [], communities: [] });
  const like = '%' + q.replace(/[%_\\]/g, (c) => '\\' + c).toLowerCase() + '%';
  const out: any = { people: [], posts: [], communities: [] };
  if (type === 'all' || type === 'people') {
    const res = await env.DB.prepare(
      `SELECT id, name, username, avatar, bio FROM users u WHERE banned = 0
         AND (lower(name) LIKE ?1 ESCAPE '\\' OR lower(username) LIKE ?1 ESCAPE '\\')
         AND NOT EXISTS (SELECT 1 FROM blocks b WHERE b.blocker_id = u.id AND b.blocked_id = ?2)
       ORDER BY last_seen DESC LIMIT 20`,
    ).bind(like, me.id).all();
    out.people = (res.results as any[]).map((u) => ({ ...userBrief(env, u.id, u.name, u.username, u.avatar), bio: u.bio }));
  }
  if (type === 'all' || type === 'communities') {
    const res = await env.DB.prepare(
      `SELECT id, kind, name, handle, description, privacy, avatar, member_count FROM communities
        WHERE hidden = 0 AND (lower(name) LIKE ?1 ESCAPE '\\' OR lower(handle) LIKE ?1 ESCAPE '\\'
          OR lower(description) LIKE ?1 ESCAPE '\\') ORDER BY member_count DESC LIMIT 20`,
    ).bind(like).all();
    out.communities = (res.results as any[]).map((c) => ({ ...c, avatar: mediaUrl(env, c.avatar) }));
  }
  if (type === 'all' || type === 'posts') {
    const isHash = /^[0-9a-f]{64}$/i.test(q);
    // FTS5 query: every word as a quoted prefix term.
    const fts = q.split(/\s+/).filter(Boolean).slice(0, 8).map((w) => '"' + w.replace(/"/g, '""') + '"*').join(' ');
    const where = isHash
      ? 'p.file_sha256 = ?2'
      : 'p.id IN (SELECT rowid FROM posts_fts WHERE posts_fts MATCH ?2 ORDER BY rank LIMIT 200)';
    const res = await env.DB.prepare(
      `SELECT ${POST_COLUMNS} FROM ${POST_FROM} WHERE ${VISIBLE} AND ${where} ORDER BY p.id DESC LIMIT 30`,
    ).bind(me.id, isHash ? q.toLowerCase() : fts).all();
    out.posts = await hydratePosts(env, me, res.results as any[]);
  }
  return json(out);
}

export async function listNotifications(url: URL, env: Env, me: Me): Promise<Response> {
  const res = await env.DB.prepare(
    `SELECT n.*, u.name, u.username, u.avatar, c.name AS c_name, p.file_name AS p_file
       FROM notifications n LEFT JOIN users u ON u.id = n.actor_id
       LEFT JOIN communities c ON c.id = n.community_id LEFT JOIN posts p ON p.id = n.post_id
      WHERE n.user_id = ?1 AND n.id < ?2 ORDER BY n.id DESC LIMIT ${limitOf(url, 30, 100)}`,
  ).bind(me.id, cursorOf(url)).all();
  const unread = await env.DB.prepare('SELECT COUNT(*) AS n FROM notifications WHERE user_id = ?1 AND read = 0')
    .bind(me.id).first<number>('n');
  return json({
    unread,
    notifications: (res.results as any[]).map((n) => ({
      id: n.id,
      type: n.type,
      actor: n.actor_id ? userBrief(env, n.actor_id, n.name ?? '', n.username, n.avatar) : null,
      post_id: n.post_id,
      comment_id: n.comment_id,
      request_id: n.request_id,
      community: n.community_id ? { id: n.community_id, name: n.c_name } : null,
      file_name: n.p_file,
      text: n.text,
      created_at: n.created_at,
      read: !!n.read,
    })),
  });
}

export async function unreadCount(env: Env, me: Me): Promise<Response> {
  const [n, fr, req] = await env.DB.batch([
    env.DB.prepare('SELECT COUNT(*) AS n FROM notifications WHERE user_id = ?1 AND read = 0').bind(me.id),
    env.DB.prepare(
      "SELECT COUNT(*) AS n FROM friendships WHERE (a = ?1 OR b = ?1) AND status = 'pending' AND requested_by != ?1",
    ).bind(me.id),
    env.DB.prepare(
      `SELECT COUNT(*) AS n FROM file_requests WHERE requester_id = ?1 AND status = 'approved'`,
    ).bind(me.id),
  ]);
  return json({
    notifications: (n.results[0] as any).n,
    friend_requests: (fr.results[0] as any).n,
    approved_requests: (req.results[0] as any).n,
    server_time: now(),
  });
}

export async function markRead(req: Request, env: Env, me: Me): Promise<Response> {
  const b = await body(req);
  const upTo = int(b.up_to, 'up_to') ?? Number.MAX_SAFE_INTEGER;
  await env.DB.prepare('UPDATE notifications SET read = 1 WHERE user_id = ?1 AND id <= ?2 AND read = 0')
    .bind(me.id, upTo).run();
  return json({ ok: true });
}
