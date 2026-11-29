// The globe: where shared files travelled lately, and who is where.
//
// Follows R17 and the network-view rules (CLAUDE.md), with the area level the
// user asked for on 2026-11-29:
//  - only files of posts the viewer may see; other people's transfers appear
//    a minute late and never at an exact pin, only area (~1 km) or division
//  - names only when the downloader shares their download list
//  - a downloader who does not is placed in an area only when at least three
//    people are there, otherwise in the division's centre
//  - people: the level of their own profile, names for friends only
import { Me } from './auth';
import { Env, VISIBLE, json, now } from './util';

const CENTERS: Record<string, [number, number]> = {
  barishal: [22.70, 90.35], chattogram: [22.36, 91.83], dhaka: [23.81, 90.41], khulna: [22.85, 89.55],
  mymensingh: [24.75, 90.40], rajshahi: [24.37, 88.60], rangpur: [25.75, 89.25], sylhet: [24.90, 91.87],
};
const DAYS = 30;
const LIMIT = 60;
const DELAY = 60;
const CROWD = 3;

// own: my saved pin; profile: what my profile shows; area / division: at most that.
type Level = 'own' | 'profile' | 'area' | 'division';

const round = (v: number) => Math.round(v * 100) / 100;

function place(u: any, prefix: string, level: Level, name: string) {
  const f = (k: string) => u[prefix + k];
  const division: string = f('division') ?? '';
  const title = division ? division[0].toUpperCase() + division.slice(1) : '';
  const pin = f('geo_lat') !== null && f('geo_lat') !== undefined;
  const area: string = level !== 'division' && f('area') && (level === 'own' || f('area_visible')) ? f('area') : '';
  if (pin && (level === 'own' || (level === 'profile' && f('exact_visible')))) {
    return { lat: f('geo_lat'), lon: f('geo_lon'), label: area || title, name };
  }
  if (pin && area) return { lat: round(f('geo_lat')), lon: round(f('geo_lon')), label: area, name };
  const center = CENTERS[division];
  // Abroad there is no division: about 100 km instead.
  if (!center && pin) return { lat: Math.round(f('geo_lat')), lon: Math.round(f('geo_lon')), label: '', name };
  return center ? { lat: center[0], lon: center[1], label: area || title, name } : null;
}

const COLS = ['name', 'division', 'area', 'area_visible', 'geo_lat', 'geo_lon', 'exact_visible'];
const cols = (table: string, prefix: string) => COLS.map((c) => `${table}.${c} AS ${prefix}${c}`).join(', ');

export async function mapActivity(env: Env, me: Me): Promise<Response> {
  const [moved, people, mine] = await env.DB.batch<any>([
    env.DB.prepare(
      `SELECT d.id, d.user_id, d.created_at, cf.name AS file, cf.size, cf.owner_id, t.show_downloads,
              ${cols('o', 'o_')}, ${cols('t', 't_')},
              (SELECT COUNT(*) FROM users c WHERE c.area = t.area AND c.area_visible = 1 AND c.banned = 0) AS crowd
         FROM downloads d
         JOIN cloud_files cf ON cf.id = d.file_id
         JOIN posts p ON p.id = d.post_id
         JOIN users o ON o.id = cf.owner_id
         JOIN users t ON t.id = d.user_id
        WHERE d.id > (SELECT COALESCE(MAX(id), 0) - 400 FROM downloads)
          AND d.created_at > ?2 AND (d.user_id = ?1 OR cf.owner_id = ?1 OR d.created_at < ?3)
          AND cf.owner_id != d.user_id AND o.banned = 0 AND t.banned = 0
          AND NOT EXISTS (SELECT 1 FROM blocks x WHERE (x.blocker_id = ?1 AND x.blocked_id = d.user_id)
                                                    OR (x.blocker_id = d.user_id AND x.blocked_id = ?1))
          AND ${VISIBLE}
        ORDER BY d.id DESC LIMIT ${LIMIT}`,
    ).bind(me.id, now() - DAYS * 86400, now() - DELAY),
    env.DB.prepare(
      `SELECT u.id, ${cols('u', 'u_')}, EXISTS (SELECT 1 FROM friendships f WHERE f.status = 'accepted'
              AND ((f.a = ?1 AND f.b = u.id) OR (f.b = ?1 AND f.a = u.id))) AS friend
         FROM users u
        WHERE u.banned = 0 AND u.id != ?1 AND (u.division IS NOT NULL OR u.geo_lat IS NOT NULL)
          AND NOT EXISTS (SELECT 1 FROM blocks x WHERE (x.blocker_id = ?1 AND x.blocked_id = u.id)
                                                    OR (x.blocker_id = u.id AND x.blocked_id = ?1))
        ORDER BY u.last_seen DESC LIMIT 200`,
    ).bind(me.id),
    env.DB.prepare(`SELECT ${cols('u', 'u_')} FROM users u WHERE u.id = ?1`).bind(me.id),
  ]);
  const transfers = (moved.results as any[]).flatMap((r) => {
    const open = !!r.show_downloads;
    const own = r.user_id === me.id;
    const from = place(r, 'o_', r.owner_id === me.id ? 'own' : 'area', open || own ? r.o_name : '');
    const level: Level = own ? 'own' : open || r.crowd >= CROWD ? 'area' : 'division';
    const to = place(r, 't_', level, open ? r.t_name : '');
    return from && to ? [{ id: r.id, from, to, file: r.file, size: r.size, created_at: r.created_at }] : [];
  });
  return json({
    transfers,
    people: (people.results as any[]).flatMap((u) =>
      place(u, 'u_', u.friend ? 'profile' : 'area', u.friend ? u.u_name : '') ?? []),
    me: mine.results.length ? place(mine.results[0], 'u_', 'own', '') : null,
  });
}
