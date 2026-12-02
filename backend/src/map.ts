// Profile locations use each person's sharing choices. GeoIP is only a
// coarse fallback for the viewer, and is never persisted or shared.
import { Me } from './auth';
import { Env, json } from './util';

const CENTERS: Record<string, [number, number]> = {
  barishal: [22.70, 90.35], chattogram: [22.36, 91.83], dhaka: [23.81, 90.41], khulna: [22.85, 89.55],
  mymensingh: [24.75, 90.40], rajshahi: [24.37, 88.60], rangpur: [25.75, 89.25], sylhet: [24.90, 91.87],
};

type ProfilePlace = {
  id: number;
  name: string;
  division: string | null;
  area: string | null;
  area_visible: number;
  geo_lat: number | null;
  geo_lon: number | null;
  exact_visible: number;
  friend?: number;
};
const columns = 'u.id, u.name, u.division, u.area, u.area_visible, u.geo_lat, u.geo_lon, u.exact_visible';
const round = (v: number, scale: number) => Math.round(v * scale) / scale;

function profilePlace(u: ProfilePlace, own: boolean) {
  const division = u.division ?? '';
  const area = (own || u.area_visible) ? u.area : null;
  const label = area ?? (division ? division[0].toUpperCase() + division.slice(1) : '');
  const name = !own && u.friend ? u.name : '';
  if (u.geo_lat !== null && u.geo_lon !== null) {
    if (own || (u.friend && u.exact_visible)) {
      return { lat: u.geo_lat, lon: u.geo_lon, label, name };
    }
    if (area) {
      return { lat: round(u.geo_lat, 100), lon: round(u.geo_lon, 100), label, name };
    }
  }
  const center = CENTERS[division];
  return center ? { lat: center[0], lon: center[1], label, name } : null;
}

function approximateNetworkPlace(req: Request) {
  const cf = req.cf;
  if (!cf?.latitude || !cf.longitude) return null;
  const lat = Number(cf.latitude);
  const lon = Number(cf.longitude);
  if (!Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 85 || Math.abs(lon) > 180) {
    return null;
  }
  const city = typeof cf.city === 'string' ? cf.city : '';
  return {
    lat: round(lat, 10),
    lon: round(lon, 10),
    label: city ? `${city} (approximate)` : 'Approximate network location',
    name: '',
  };
}

export async function mapActivity(req: Request, env: Env, me: Me): Promise<Response> {
  const [people, mine] = await env.DB.batch<ProfilePlace>([
    env.DB.prepare(
      `SELECT ${columns}, EXISTS (SELECT 1 FROM friendships f WHERE f.status = 'accepted'
             AND ((f.a = ?1 AND f.b = u.id) OR (f.b = ?1 AND f.a = u.id))) AS friend
         FROM users u
        WHERE u.banned = 0 AND u.id != ?1 AND (u.division IS NOT NULL OR u.geo_lat IS NOT NULL)
          AND NOT EXISTS (SELECT 1 FROM blocks x WHERE (x.blocker_id = ?1 AND x.blocked_id = u.id)
                                                    OR (x.blocker_id = u.id AND x.blocked_id = ?1))
        ORDER BY u.last_seen DESC LIMIT 200`,
    ).bind(me.id),
    env.DB.prepare(`SELECT ${columns} FROM users u WHERE u.id = ?1`).bind(me.id),
  ]);
  const own = mine.results[0];
  return json({
    // Active P2P paths belong to the participants. Historical cloud download
    // records are not live transfers and must not be drawn as such.
    transfers: [],
    people: people.results.flatMap((u) => {
      const place = profilePlace(u, false);
      return place ? [{ ...place, ...(u.friend ? { id: u.id } : {}) }] : [];
    }),
    me: (own ? profilePlace(own, true) : null) ?? approximateNetworkPlace(req),
  });
}
