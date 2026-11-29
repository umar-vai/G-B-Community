import { Me } from './auth';
import { notify, userBrief } from './feed';
import { Env, body, fail, int, isAdmin, json, mediaUrl, now, oneOf, str } from './util';

const STAFF = ['owner', 'admin', 'moderator'];

async function roleOf(env: Env, communityId: number, userId: number): Promise<string | null> {
  return env.DB.prepare('SELECT role FROM community_members WHERE community_id = ?1 AND user_id = ?2')
    .bind(communityId, userId).first<string>('role');
}

function shape(env: Env, c: any, myRole: string | null) {
  return {
    id: c.id,
    kind: c.kind,
    name: c.name,
    handle: c.handle,
    description: c.description,
    rules: c.rules,
    privacy: c.privacy,
    avatar: mediaUrl(env, c.avatar),
    telegram_link: c.telegram_link,
    owner_id: c.owner_id,
    member_count: c.member_count,
    created_at: c.created_at,
    my_role: myRole,
  };
}

function checkTelegramLink(v: string): string | null {
  if (!v) return null;
  if (!/^https:\/\/t\.me\/[A-Za-z0-9_+\/-]{3,100}$/.test(v)) fail(400, 'bad_telegram_link');
  return v;
}

export async function createCommunity(req: Request, env: Env, me: Me): Promise<Response> {
  const b = await body(req);
  const kind = oneOf(b.kind, ['group', 'page'] as const, 'kind', 'group');
  const name = str(b.name, 80, 'name', true);
  const handle = str(b.handle, 32, 'handle').toLowerCase() || null;
  if (handle && !/^[a-z0-9_]{3,32}$/.test(handle)) fail(400, 'bad_handle');
  const privacy = kind === 'page' ? 'public' : oneOf(b.privacy, ['public', 'private'] as const, 'privacy', 'public');
  const description = str(b.description, 1000, 'description');
  const rules = str(b.rules, 2000, 'rules');
  const telegramLink = checkTelegramLink(str(b.telegram_link, 120, 'telegram_link'));
  const t = now();
  let id: number;
  try {
    const r = await env.DB.prepare(
      `INSERT INTO communities (kind, name, handle, description, rules, privacy, telegram_link, owner_id, member_count, created_at)
       VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, 1, ?9) RETURNING id`,
    ).bind(kind, name, handle, description, rules, privacy, telegramLink, me.id, t).first<{ id: number }>();
    id = r!.id;
  } catch (e) {
    if (String(e).includes('UNIQUE')) fail(409, 'handle_taken');
    throw e;
  }
  await env.DB.prepare("INSERT INTO community_members (community_id, user_id, role, created_at) VALUES (?1, ?2, 'owner', ?3)")
    .bind(id, me.id, t).run();
  return getCommunity(env, me, id);
}

export async function getCommunity(env: Env, me: Me, id: number): Promise<Response> {
  const c = await env.DB.prepare('SELECT * FROM communities WHERE id = ?1 AND hidden = 0').bind(id).first<any>();
  if (!c) fail(404, 'community_not_found');
  return json({ community: shape(env, c, await roleOf(env, id, me.id)) });
}

export async function updateCommunity(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const role = await roleOf(env, id, me.id);
  if (role !== 'owner' && role !== 'admin') fail(403, 'not_allowed');
  const b = await body(req);
  const sets: string[] = [];
  const binds: unknown[] = [];
  const add = (col: string, v: unknown) => {
    binds.push(v);
    sets.push(`${col} = ?${binds.length}`);
  };
  if (b.name !== undefined) add('name', str(b.name, 80, 'name', true));
  if (b.description !== undefined) add('description', str(b.description, 1000, 'description'));
  if (b.rules !== undefined) add('rules', str(b.rules, 2000, 'rules'));
  if (b.telegram_link !== undefined) add('telegram_link', checkTelegramLink(str(b.telegram_link, 120, 'telegram_link')));
  if (b.privacy !== undefined) add('privacy', oneOf(b.privacy, ['public', 'private'] as const, 'privacy'));
  if (b.avatar !== undefined) {
    const v = b.avatar === null ? null : str(b.avatar, 100, 'avatar');
    if (v && !/^m\/[A-Za-z0-9_-]+\.(jpg|png|webp|gif)$/.test(v)) fail(400, 'bad_avatar');
    add('avatar', v);
  }
  if (sets.length) {
    binds.push(id);
    await env.DB.prepare(`UPDATE communities SET ${sets.join(', ')} WHERE id = ?${binds.length}`).bind(...binds).run();
  }
  return getCommunity(env, me, id);
}

export async function listCommunities(url: URL, env: Env, me: Me): Promise<Response> {
  const mine = url.searchParams.get('mine') === '1';
  const res = mine
    ? await env.DB.prepare(
        `SELECT c.*, cm.role AS my_role FROM communities c JOIN community_members cm ON cm.community_id = c.id
          WHERE cm.user_id = ?1 AND c.hidden = 0 ORDER BY c.name LIMIT 200`,
      ).bind(me.id).all()
    : await env.DB.prepare(
        `SELECT c.*, cm.role AS my_role FROM communities c LEFT JOIN community_members cm
           ON cm.community_id = c.id AND cm.user_id = ?1
          WHERE c.hidden = 0 ORDER BY c.member_count DESC, c.id DESC LIMIT 50`,
      ).bind(me.id).all();
  return json({ communities: (res.results as any[]).map((c) => shape(env, c, c.my_role ?? null)) });
}

export async function join(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  const c = await env.DB.prepare('SELECT * FROM communities WHERE id = ?1 AND hidden = 0').bind(id).first<any>();
  if (!c) fail(404, 'community_not_found');
  const role = await roleOf(env, id, me.id);
  if (req.method === 'DELETE') {
    if (role === 'owner') fail(400, 'owner_cannot_leave');
    if (role) {
      await env.DB.batch([
        env.DB.prepare('DELETE FROM community_members WHERE community_id = ?1 AND user_id = ?2').bind(id, me.id),
        ...(role !== 'pending'
          ? [env.DB.prepare('UPDATE communities SET member_count = MAX(member_count - 1, 0) WHERE id = ?1').bind(id)]
          : []),
      ]);
    }
    return getCommunity(env, me, id);
  }
  if (role) return getCommunity(env, me, id);
  if (c.privacy === 'private') {
    await env.DB.prepare("INSERT INTO community_members (community_id, user_id, role, created_at) VALUES (?1, ?2, 'pending', ?3)")
      .bind(id, me.id, now()).run();
    const staff = await env.DB.prepare(
      "SELECT user_id FROM community_members WHERE community_id = ?1 AND role IN ('owner', 'admin')",
    ).bind(id).all();
    for (const s of staff.results as any[]) await notify(env, s.user_id, 'join_request', me.id, { community_id: id });
  } else {
    await env.DB.batch([
      env.DB.prepare("INSERT INTO community_members (community_id, user_id, role, created_at) VALUES (?1, ?2, 'member', ?3)")
        .bind(id, me.id, now()),
      env.DB.prepare('UPDATE communities SET member_count = member_count + 1 WHERE id = ?1').bind(id),
    ]);
  }
  return getCommunity(env, me, id);
}

export async function members(url: URL, env: Env, me: Me, id: number): Promise<Response> {
  const want = url.searchParams.get('role');
  if (want === 'pending') {
    const role = await roleOf(env, id, me.id);
    if (!STAFF.includes(role ?? '')) fail(403, 'not_allowed');
  }
  const c = await env.DB.prepare('SELECT privacy FROM communities WHERE id = ?1').bind(id).first<string>('privacy');
  if (!c) fail(404, 'community_not_found');
  if (c === 'private' && want !== 'pending') {
    const role = await roleOf(env, id, me.id);
    if (!role || role === 'pending') fail(403, 'not_allowed');
  }
  const res = await env.DB.prepare(
    `SELECT u.id, u.name, u.username, u.avatar, cm.role FROM community_members cm JOIN users u ON u.id = cm.user_id
      WHERE cm.community_id = ?1 AND ${want === 'pending' ? "cm.role = 'pending'" : "cm.role != 'pending'"}
      ORDER BY CASE cm.role WHEN 'owner' THEN 0 WHEN 'admin' THEN 1 WHEN 'moderator' THEN 2 ELSE 3 END, cm.created_at
      LIMIT 500`,
  ).bind(id).all();
  return json({
    members: (res.results as any[]).map((m) => ({ ...userBrief(env, m.id, m.name, m.username, m.avatar), role: m.role })),
  });
}

// Approve a join request or change a role ({role}), or remove someone (DELETE).
export async function setMember(req: Request, env: Env, me: Me, id: number, userId: number): Promise<Response> {
  const myRole = await roleOf(env, id, me.id);
  const theirRole = await roleOf(env, id, userId);
  if (!theirRole) fail(404, 'not_a_member');
  if (!STAFF.includes(myRole ?? '') || theirRole === 'owner') fail(403, 'not_allowed');
  if (req.method === 'DELETE') {
    await env.DB.batch([
      env.DB.prepare('DELETE FROM community_members WHERE community_id = ?1 AND user_id = ?2').bind(id, userId),
      ...(theirRole !== 'pending'
        ? [env.DB.prepare('UPDATE communities SET member_count = MAX(member_count - 1, 0) WHERE id = ?1').bind(id)]
        : []),
    ]);
    return json({ ok: true });
  }
  const b = await body(req);
  const role = oneOf(b.role, ['admin', 'moderator', 'member'] as const, 'role', 'member');
  if (role !== 'member' && myRole !== 'owner' && myRole !== 'admin') fail(403, 'not_allowed');
  const stmts = [
    env.DB.prepare('UPDATE community_members SET role = ?1 WHERE community_id = ?2 AND user_id = ?3').bind(role, id, userId),
  ];
  if (theirRole === 'pending') {
    stmts.push(env.DB.prepare('UPDATE communities SET member_count = member_count + 1 WHERE id = ?1').bind(id));
  }
  await env.DB.batch(stmts);
  if (theirRole === 'pending') await notify(env, userId, 'join_approved', me.id, { community_id: id });
  return json({ ok: true });
}

export async function report(req: Request, env: Env, me: Me): Promise<Response> {
  const b = await body(req);
  const targetType = oneOf(b.target_type, ['post', 'comment', 'user', 'community'] as const, 'target_type');
  const targetId = int(b.target_id, 'target_id');
  if (!targetId) fail(400, 'missing_target_id');
  const reason = str(b.reason, 1000, 'reason', true);
  await env.DB.prepare(
    'INSERT INTO reports (reporter_id, target_type, target_id, reason, created_at) VALUES (?1, ?2, ?3, ?4, ?5)',
  ).bind(me.id, targetType, targetId, reason, now()).run();
  return json({ ok: true });
}

// Moderators (ADMIN_IDS): review reports, hide posts/communities, ban users.
export async function admin(req: Request, url: URL, env: Env, me: Me, parts: string[]): Promise<Response> {
  if (!isAdmin(env, me.id)) fail(403, 'not_admin');
  const [what, idStr, action] = parts;
  if (what === 'reports' && req.method === 'GET') {
    const res = await env.DB.prepare(
      'SELECT * FROM reports WHERE status = ?1 ORDER BY id DESC LIMIT 200',
    ).bind(url.searchParams.get('status') ?? 'open').all();
    return json({ reports: res.results });
  }
  const id = Number(idStr);
  if (!Number.isSafeInteger(id)) fail(400, 'bad_id');
  const on = action !== 'restore' && action !== 'unban' ? 1 : 0;
  switch (what) {
    case 'reports':
      await env.DB.prepare('UPDATE reports SET status = ?1 WHERE id = ?2').bind(action === 'reopen' ? 'open' : 'closed', id).run();
      break;
    case 'posts':
      await env.DB.prepare('UPDATE posts SET hidden = ?1 WHERE id = ?2').bind(on, id).run();
      break;
    case 'communities':
      await env.DB.prepare('UPDATE communities SET hidden = ?1 WHERE id = ?2').bind(on, id).run();
      break;
    case 'users':
      await env.DB.batch([
        env.DB.prepare('UPDATE users SET banned = ?1 WHERE id = ?2').bind(on, id),
        ...(on ? [env.DB.prepare('DELETE FROM sessions WHERE user_id = ?1').bind(id)] : []),
      ]);
      break;
    default:
      fail(404, 'not_found');
  }
  return json({ ok: true });
}
