import { Me } from './auth';
import { notify, userBrief } from './feed';
import { Env, body, cursorOf, fail, isAdmin, json, mediaUrl, now, pairOf, str } from './util';

async function relationship(env: Env, me: Me, id: number) {
  const [a, b] = pairOf(me.id, id);
  const [fol, folBack, fr, blk, blkBy, mute] = await env.DB.batch([
    env.DB.prepare('SELECT 1 AS x FROM follows WHERE follower_id = ?1 AND followee_id = ?2').bind(me.id, id),
    env.DB.prepare('SELECT 1 AS x FROM follows WHERE follower_id = ?1 AND followee_id = ?2').bind(id, me.id),
    env.DB.prepare('SELECT status, requested_by FROM friendships WHERE a = ?1 AND b = ?2').bind(a, b),
    env.DB.prepare('SELECT 1 AS x FROM blocks WHERE blocker_id = ?1 AND blocked_id = ?2').bind(me.id, id),
    env.DB.prepare('SELECT 1 AS x FROM blocks WHERE blocker_id = ?1 AND blocked_id = ?2').bind(id, me.id),
    env.DB.prepare('SELECT 1 AS x FROM mutes WHERE muter_id = ?1 AND muted_id = ?2').bind(me.id, id),
  ]);
  const f = fr.results[0] as any;
  return {
    following: fol.results.length > 0,
    followed_by: folBack.results.length > 0,
    friend: !f ? 'none' : f.status === 'accepted' ? 'friends' : f.requested_by === me.id ? 'outgoing' : 'incoming',
    blocked: blk.results.length > 0,
    blocked_by: blkBy.results.length > 0,
    muted: mute.results.length > 0,
  };
}

export async function getProfile(env: Env, me: Me, id: number): Promise<Response> {
  const u = await env.DB.prepare('SELECT * FROM users WHERE id = ?1').bind(id).first<any>();
  if (!u || (u.banned && id !== me.id)) fail(404, 'user_not_found');
  const rel = id === me.id ? null : await relationship(env, me, id);
  if (rel?.blocked_by) fail(404, 'user_not_found');
  const [followers, following, friends, posts, have, stats, fulfilled, downloaded] = await env.DB.batch([
    env.DB.prepare('SELECT COUNT(*) AS n FROM follows WHERE followee_id = ?1').bind(id),
    env.DB.prepare('SELECT COUNT(*) AS n FROM follows WHERE follower_id = ?1').bind(id),
    env.DB.prepare("SELECT COUNT(*) AS n FROM friendships WHERE (a = ?1 OR b = ?1) AND status = 'accepted'").bind(id),
    env.DB.prepare('SELECT COUNT(*) AS n FROM posts WHERE author_id = ?1 AND deleted = 0 AND hidden = 0').bind(id),
    env.DB.prepare("SELECT COUNT(*) AS n FROM posts WHERE author_id = ?1 AND kind = 'have' AND deleted = 0 AND hidden = 0").bind(id),
    env.DB.prepare(
      `SELECT SUM(CASE WHEN kind IN ('have', 'file') THEN 1 ELSE 0 END) AS files,
              SUM(CASE WHEN kind = 'need' THEN 1 ELSE 0 END) AS needs,
              COALESCE(SUM(download_count), 0) AS downloads,
              COALESCE(SUM(reaction_count), 0) AS reactions
         FROM posts WHERE author_id = ?1 AND deleted = 0 AND hidden = 0`,
    ).bind(id),
    env.DB.prepare("SELECT COUNT(*) AS n FROM file_requests WHERE owner_id = ?1 AND status = 'approved'").bind(id),
    env.DB.prepare('SELECT COUNT(*) AS n FROM downloads WHERE user_id = ?1').bind(id),
  ]);
  const n = (r: D1Result) => (r.results[0] as any).n as number;
  const st = (stats.results[0] ?? {}) as any;
  const showDownloads = id === me.id || !!u.show_downloads;
  return json({
    user: {
      ...userBrief(env, u.id, u.name, u.username, u.avatar),
      bio: u.bio,
      cover: mediaUrl(env, u.cover),
      created_at: u.created_at,
      last_seen: u.last_seen,
      is_me: id === me.id,
      is_admin: id === me.id ? isAdmin(env, id) : undefined,
      counts: { followers: n(followers), following: n(following), friends: n(friends), posts: n(posts), have: n(have) },
      // Facebook-like "progress" on the profile: what this person gave the community.
      stats: {
        files_shared: st.files ?? 0,
        needs: st.needs ?? 0,
        downloads_given: st.downloads ?? 0,
        reactions_received: st.reactions ?? 0,
        requests_fulfilled: n(fulfilled),
        downloaded: showDownloads ? n(downloaded) : null,
      },
      show_downloads: !!u.show_downloads,
      location: locationOf(u, id === me.id),
      relationship: rel,
    },
  });
}

// R17: the division always shows; the area unless hidden; the exact spot
// only when its owner turned it on. Others never get hidden values, not even
// as null-but-present fields that could leak through caches.
export const DIVISIONS = ['barishal', 'chattogram', 'dhaka', 'khulna', 'mymensingh', 'rajshahi', 'rangpur', 'sylhet'];

// Bangladesh with a margin.
function inBangladesh(geo: any): boolean {
  const lat = Number(geo?.lat), lon = Number(geo?.lon);
  return lat >= 20 && lat <= 27 && lon >= 87.5 && lon <= 93;
}

function locationOf(u: any, isMe: boolean) {
  const areaShown = isMe || !!u.area_visible;
  const exactShown = (isMe || !!u.exact_visible) && u.geo_lat !== null && u.geo_lat !== undefined;
  return {
    division: u.division ?? null,
    area: areaShown ? (u.area ?? null) : null,
    area_visible: !!u.area_visible,
    exact: exactShown ? { lat: u.geo_lat, lon: u.geo_lon } : null,
    exact_visible: !!u.exact_visible,
  };
}

export async function updateMe(req: Request, env: Env, me: Me): Promise<Response> {
  const b = await body(req);
  const sets: string[] = [];
  const binds: unknown[] = [];
  const add = (col: string, v: unknown) => {
    binds.push(v);
    sets.push(`${col} = ?${binds.length}`);
  };
  if (b.name !== undefined) add('name', str(b.name, 64, 'name', true));
  if (b.bio !== undefined) add('bio', str(b.bio, 500, 'bio'));
  if (b.show_downloads !== undefined) add('show_downloads', b.show_downloads ? 1 : 0);
  if (b.division !== undefined) {
    // The division cannot be removed, only changed to another one; a pin
    // outside Bangladesh replaces it.
    const d = b.division === null && b.geo && !inBangladesh(b.geo) ? null : typeof b.division === 'string' ? b.division.toLowerCase() : '';
    if (d !== null && !DIVISIONS.includes(d)) fail(400, 'bad_division');
    add('division', d);
  }
  if (b.area !== undefined) add('area', b.area === null ? null : str(b.area, 64, 'area', true));
  if (b.area_visible !== undefined) add('area_visible', b.area_visible ? 1 : 0);
  if (b.exact_visible !== undefined) add('exact_visible', b.exact_visible ? 1 : 0);
  if (b.geo !== undefined) {
    if (b.geo === null) {
      add('geo_lat', null);
      add('geo_lon', null);
    } else {
      const lat = Number(b.geo?.lat), lon = Number(b.geo?.lon);
      if (!Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 85 || Math.abs(lon) > 180) fail(400, 'bad_geo');
      add('geo_lat', Math.round(lat * 1e5) / 1e5);
      add('geo_lon', Math.round(lon * 1e5) / 1e5);
    }
  }
  for (const k of ['avatar', 'cover'] as const) {
    if (b[k] !== undefined) {
      const v = b[k] === null ? null : str(b[k], 100, k);
      if (v && !/^m\/[A-Za-z0-9_-]+\.(jpg|png|webp|gif)$/.test(v)) fail(400, 'bad_' + k);
      add(k, v);
    }
  }
  if (sets.length) {
    binds.push(me.id);
    await env.DB.prepare(`UPDATE users SET ${sets.join(', ')} WHERE id = ?${binds.length}`).bind(...binds).run();
  }
  return getProfile(env, me, me.id);
}

export async function follow(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  if (id === me.id) fail(400, 'self');
  if (req.method === 'DELETE') {
    await env.DB.prepare('DELETE FROM follows WHERE follower_id = ?1 AND followee_id = ?2').bind(me.id, id).run();
  } else {
    const rel = await relationship(env, me, id);
    if (rel.blocked || rel.blocked_by) fail(403, 'blocked');
    const exists = await env.DB.prepare('SELECT 1 AS x FROM users WHERE id = ?1 AND banned = 0').bind(id).first('x');
    if (!exists) fail(404, 'user_not_found');
    const r = await env.DB.prepare('INSERT OR IGNORE INTO follows (follower_id, followee_id, created_at) VALUES (?1, ?2, ?3)')
      .bind(me.id, id, now()).run();
    if (r.meta.changes) await notify(env, id, 'follow', me.id);
  }
  return json({ ok: true, relationship: await relationship(env, me, id) });
}

// POST: send a request, or accept an incoming one. DELETE: cancel, decline or unfriend.
export async function friend(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  if (id === me.id) fail(400, 'self');
  const [a, b] = pairOf(me.id, id);
  const row = await env.DB.prepare('SELECT status, requested_by FROM friendships WHERE a = ?1 AND b = ?2')
    .bind(a, b).first<{ status: string; requested_by: number }>();
  if (req.method === 'DELETE') {
    await env.DB.prepare('DELETE FROM friendships WHERE a = ?1 AND b = ?2').bind(a, b).run();
  } else if (!row) {
    const rel = await relationship(env, me, id);
    if (rel.blocked || rel.blocked_by) fail(403, 'blocked');
    const exists = await env.DB.prepare('SELECT 1 AS x FROM users WHERE id = ?1 AND banned = 0').bind(id).first('x');
    if (!exists) fail(404, 'user_not_found');
    await env.DB.batch([
      env.DB.prepare("INSERT INTO friendships (a, b, status, requested_by, created_at) VALUES (?1, ?2, 'pending', ?3, ?4)")
        .bind(a, b, me.id, now()),
      env.DB.prepare('INSERT OR IGNORE INTO follows (follower_id, followee_id, created_at) VALUES (?1, ?2, ?3)').bind(me.id, id, now()),
    ]);
    await notify(env, id, 'friend_request', me.id);
  } else if (row.status === 'pending' && row.requested_by !== me.id) {
    await env.DB.batch([
      env.DB.prepare("UPDATE friendships SET status = 'accepted' WHERE a = ?1 AND b = ?2").bind(a, b),
      env.DB.prepare('INSERT OR IGNORE INTO follows (follower_id, followee_id, created_at) VALUES (?1, ?2, ?3)').bind(me.id, id, now()),
    ]);
    await notify(env, id, 'friend_accepted', me.id);
  }
  return json({ ok: true, relationship: await relationship(env, me, id) });
}

export async function block(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  if (id === me.id) fail(400, 'self');
  if (req.method === 'DELETE') {
    await env.DB.prepare('DELETE FROM blocks WHERE blocker_id = ?1 AND blocked_id = ?2').bind(me.id, id).run();
  } else {
    const [a, b] = pairOf(me.id, id);
    await env.DB.batch([
      env.DB.prepare('INSERT OR IGNORE INTO blocks (blocker_id, blocked_id, created_at) VALUES (?1, ?2, ?3)').bind(me.id, id, now()),
      env.DB.prepare('DELETE FROM follows WHERE (follower_id = ?1 AND followee_id = ?2) OR (follower_id = ?2 AND followee_id = ?1)').bind(me.id, id),
      env.DB.prepare('DELETE FROM friendships WHERE a = ?1 AND b = ?2').bind(a, b),
    ]);
  }
  return json({ ok: true, relationship: await relationship(env, me, id) });
}

export async function mute(req: Request, env: Env, me: Me, id: number): Promise<Response> {
  if (id === me.id) fail(400, 'self');
  if (req.method === 'DELETE') {
    await env.DB.prepare('DELETE FROM mutes WHERE muter_id = ?1 AND muted_id = ?2').bind(me.id, id).run();
  } else {
    await env.DB.prepare('INSERT OR IGNORE INTO mutes (muter_id, muted_id, created_at) VALUES (?1, ?2, ?3)').bind(me.id, id, now()).run();
  }
  return json({ ok: true, relationship: await relationship(env, me, id) });
}

function users(env: Env, rows: any[]) {
  return rows.map((u) => ({ ...userBrief(env, u.id, u.name, u.username, u.avatar), bio: u.bio ?? '' }));
}

export async function listPeople(url: URL, env: Env, me: Me, id: number, which: string): Promise<Response> {
  const cursor = cursorOf(url);
  let sql: string;
  switch (which) {
    case 'followers':
      sql = 'SELECT u.* FROM follows f JOIN users u ON u.id = f.follower_id WHERE f.followee_id = ?1 AND u.id < ?2';
      break;
    case 'following':
      sql = 'SELECT u.* FROM follows f JOIN users u ON u.id = f.followee_id WHERE f.follower_id = ?1 AND u.id < ?2';
      break;
    default:
      sql = `SELECT u.* FROM friendships f JOIN users u ON u.id = (CASE WHEN f.a = ?1 THEN f.b ELSE f.a END)
              WHERE (f.a = ?1 OR f.b = ?1) AND f.status = 'accepted' AND u.id < ?2`;
  }
  const res = await env.DB.prepare(sql + ' AND u.banned = 0 ORDER BY u.id DESC LIMIT 100').bind(id, cursor).all();
  return json({ users: users(env, res.results as any[]) });
}

export async function friendRequests(env: Env, me: Me): Promise<Response> {
  const res = await env.DB.prepare(
    `SELECT u.*, f.requested_by FROM friendships f JOIN users u ON u.id = (CASE WHEN f.a = ?1 THEN f.b ELSE f.a END)
      WHERE (f.a = ?1 OR f.b = ?1) AND f.status = 'pending' ORDER BY f.created_at DESC LIMIT 200`,
  ).bind(me.id).all();
  const rows = res.results as any[];
  return json({
    incoming: users(env, rows.filter((r) => r.requested_by !== me.id)),
    outgoing: users(env, rows.filter((r) => r.requested_by === me.id)),
  });
}

// "People you may know": friends of friends, then people who follow me, then active users.
export async function suggestions(env: Env, me: Me): Promise<Response> {
  const res = await env.DB.prepare(
    `WITH my_friends AS (
       SELECT CASE WHEN a = ?1 THEN b ELSE a END AS id FROM friendships WHERE (a = ?1 OR b = ?1) AND status = 'accepted'),
     known AS (
       SELECT id FROM my_friends UNION SELECT followee_id FROM follows WHERE follower_id = ?1
       UNION SELECT blocked_id FROM blocks WHERE blocker_id = ?1 UNION SELECT blocker_id FROM blocks WHERE blocked_id = ?1
       UNION SELECT ?1),
     cand AS (
       SELECT CASE WHEN f.a = mf.id THEN f.b ELSE f.a END AS id, 3 AS w
         FROM friendships f JOIN my_friends mf ON (f.a = mf.id OR f.b = mf.id) WHERE f.status = 'accepted'
       UNION ALL SELECT follower_id, 2 FROM follows WHERE followee_id = ?1
       UNION ALL SELECT id, 0 FROM (SELECT id FROM users ORDER BY last_seen DESC LIMIT 50))
     SELECT u.*, SUM(c.w) AS score FROM cand c JOIN users u ON u.id = c.id
      WHERE c.id NOT IN (SELECT id FROM known) AND u.banned = 0
      GROUP BY u.id ORDER BY score DESC, u.last_seen DESC LIMIT 20`,
  ).bind(me.id).all();
  return json({ users: users(env, res.results as any[]) });
}

// Files this person downloaded through the Feed. Private unless they turned
// on show_downloads in Edit profile.
export async function userDownloads(url: URL, env: Env, me: Me, id: number): Promise<Response> {
  if (id !== me.id) {
    const u = await env.DB.prepare('SELECT show_downloads FROM users WHERE id = ?1').bind(id).first<number>('show_downloads');
    if (!u) fail(403, 'private');
  }
  const cursor = cursorOf(url);
  const res = await env.DB.prepare(
    `SELECT d.id, d.post_id, d.created_at, f.name, f.size, f.media_type, f.owner_id, u.name AS owner_name, u.username, u.avatar
       FROM downloads d JOIN cloud_files f ON f.id = d.file_id JOIN users u ON u.id = f.owner_id
      WHERE d.user_id = ?1 AND d.id < ?2 ORDER BY d.id DESC LIMIT 50`,
  ).bind(id, cursor).all();
  const rows = res.results as any[];
  return json({
    downloads: rows.map((r) => ({
      id: r.id,
      post_id: r.post_id,
      created_at: r.created_at,
      file: { name: r.name, size: r.size, media_type: r.media_type },
      owner: userBrief(env, r.owner_id, r.owner_name, r.username, r.avatar),
    })),
    next_cursor: rows.length === 50 ? rows[rows.length - 1].id : null,
  });
}
