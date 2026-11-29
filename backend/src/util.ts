// SQL condition for the authenticated viewer ?1 and a post aliased as p.
export const VISIBLE = `p.deleted = 0 AND p.hidden = 0
  AND NOT EXISTS (SELECT 1 FROM blocks b WHERE (b.blocker_id = ?1 AND b.blocked_id = p.author_id)
                                         OR (b.blocker_id = p.author_id AND b.blocked_id = ?1))
  AND (p.author_id = ?1
    OR (p.community_id IS NULL AND (p.privacy = 'public'
        OR (p.privacy = 'friends' AND EXISTS (SELECT 1 FROM friendships f WHERE f.status = 'accepted'
              AND ((f.a = ?1 AND f.b = p.author_id) OR (f.b = ?1 AND f.a = p.author_id))))))
    OR (p.community_id IS NOT NULL AND EXISTS (SELECT 1 FROM communities c WHERE c.id = p.community_id
          AND c.hidden = 0 AND (c.privacy = 'public' OR EXISTS (SELECT 1 FROM community_members cm
              WHERE cm.community_id = c.id AND cm.user_id = ?1 AND cm.role != 'pending')))))`;

export interface Env {
  DB: D1Database;
  MEDIA: R2Bucket;
  BOT_USERNAME: string;        // var: login bot @username without '@'
  ADMIN_IDS: string;           // var: comma separated Telegram ids
  PUBLIC_URL: string;          // var: base URL of this Worker (no trailing slash)
  TG_BOT_TOKEN?: string;       // secret
  TG_WEBHOOK_SECRET?: string;  // secret
}

export class HttpError extends Error {
  constructor(public status: number, public code: string, message?: string) {
    super(message ?? code);
  }
}

export const now = () => Math.floor(Date.now() / 1000);

export function json(data: unknown, status = 200, headers: HeadersInit = {}): Response {
  return new Response(JSON.stringify(data), {
    status,
    headers: { 'content-type': 'application/json; charset=utf-8', ...headers },
  });
}

export function fail(status: number, code: string, message?: string): never {
  throw new HttpError(status, code, message);
}

export async function body<T = any>(req: Request): Promise<T> {
  const text = await req.text();
  if (text.length > 64 * 1024) fail(413, 'too_large');
  if (!text) return {} as T;
  try {
    return JSON.parse(text) as T;
  } catch {
    fail(400, 'bad_json');
  }
}

export function str(v: unknown, max: number, field: string, required = false): string {
  if (v === undefined || v === null) {
    if (required) fail(400, 'missing_' + field);
    return '';
  }
  if (typeof v !== 'string') fail(400, 'bad_' + field);
  const s = v.trim();
  if (required && !s) fail(400, 'missing_' + field);
  if ([...s].length > max) fail(400, field + '_too_long');
  return s;
}

export function int(v: unknown, field: string): number | null {
  if (v === undefined || v === null || v === '') return null;
  const n = typeof v === 'number' ? v : Number(v);
  if (!Number.isSafeInteger(n)) fail(400, 'bad_' + field);
  return n;
}

export function oneOf<T extends string>(v: unknown, values: readonly T[], field: string, def?: T): T {
  if ((v === undefined || v === null || v === '') && def !== undefined) return def;
  if (typeof v !== 'string' || !values.includes(v as T)) fail(400, 'bad_' + field);
  return v as T;
}

export function randomToken(bytes = 32): string {
  const a = new Uint8Array(bytes);
  crypto.getRandomValues(a);
  return b64url(a);
}

export function b64url(a: Uint8Array): string {
  let s = '';
  for (const c of a) s += String.fromCharCode(c);
  return btoa(s).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

export async function sha256hex(text: string): Promise<string> {
  const d = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text));
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

export function cursorOf(url: URL): number {
  const c = Number(url.searchParams.get('cursor') ?? '0');
  return Number.isSafeInteger(c) && c > 0 ? c : Number.MAX_SAFE_INTEGER;
}

export function limitOf(url: URL, def = 20, max = 50): number {
  const l = Number(url.searchParams.get('limit') ?? def);
  return Number.isSafeInteger(l) && l > 0 ? Math.min(l, max) : def;
}

export function pairOf(x: number, y: number): [number, number] {
  return x < y ? [x, y] : [y, x];
}

export function normalizeTags(v: unknown): string {
  let list: string[] = [];
  if (Array.isArray(v)) list = v.filter((t) => typeof t === 'string');
  else if (typeof v === 'string') list = v.split(/[\s,]+/);
  const out = new Set<string>();
  for (const t of list) {
    const s = t.replace(/^#+/, '').toLowerCase().trim();
    if (s && [...s].length <= 32) out.add(s);
    if (out.size >= 10) break;
  }
  return [...out].join(' ');
}

export function isAdmin(env: Env, userId: number): boolean {
  return (env.ADMIN_IDS || '')
    .split(',')
    .map((s) => s.trim())
    .filter(Boolean)
    .includes(String(userId));
}

export function mediaUrl(env: Env, key: string | null | undefined): string | null {
  return key ? `${env.PUBLIC_URL}/${key}` : null;
}

export function inList(ids: readonly number[]): string {
  // Ids are integers from our own database, never user strings.
  return ids.length ? ids.map((i) => Math.trunc(i)).join(',') : 'NULL';
}
