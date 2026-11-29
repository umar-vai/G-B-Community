import { Me } from './auth';
import { Env, fail, json, randomToken } from './util';

const TYPES: Record<string, string> = {
  'image/jpeg': 'jpg',
  'image/png': 'png',
  'image/webp': 'webp',
  'image/gif': 'gif',
  'video/mp4': 'mp4', // GIFs from Telegram's GIF panel are silent mp4s
};
const MAX_IMAGE = 8 * 1024 * 1024;

function sniff(bytes: Uint8Array): string | null {
  const h = (i: number) => bytes[i];
  if (h(0) === 0xff && h(1) === 0xd8 && h(2) === 0xff) return 'image/jpeg';
  if (h(0) === 0x89 && h(1) === 0x50 && h(2) === 0x4e && h(3) === 0x47) return 'image/png';
  if (h(0) === 0x47 && h(1) === 0x49 && h(2) === 0x46) return 'image/gif';
  if (h(0) === 0x52 && h(1) === 0x49 && h(2) === 0x46 && h(3) === 0x46 && h(8) === 0x57 && h(9) === 0x45) return 'image/webp';
  if (h(4) === 0x66 && h(5) === 0x74 && h(6) === 0x79 && h(7) === 0x70) return 'video/mp4'; // "ftyp"
  return null;
}

// Body is the raw image. Its real type is checked from the bytes.
export async function upload(req: Request, env: Env, me: Me): Promise<Response> {
  const len = Number(req.headers.get('content-length') ?? '0');
  if (len > MAX_IMAGE) fail(413, 'too_large');
  const buf = new Uint8Array(await req.arrayBuffer());
  if (buf.length > MAX_IMAGE) fail(413, 'too_large');
  if (buf.length < 16) fail(400, 'empty');
  const type = sniff(buf);
  if (!type) fail(415, 'unsupported_type');
  const key = `m/${randomToken(16)}.${TYPES[type]}`;
  await env.MEDIA.put(key, buf, {
    httpMetadata: { contentType: type, cacheControl: 'public, max-age=31536000, immutable' },
    customMetadata: { owner: String(me.id) },
  });
  return json({ key, url: `${env.PUBLIC_URL}/${key}` });
}

// Public objects: m/* (images) and dl/* (app downloads). Range requests are supported.
export async function serveObject(req: Request, env: Env, key: string): Promise<Response> {
  if (!/^(m\/[A-Za-z0-9_-]+\.(jpg|png|webp|gif|mp4)|dl\/[A-Za-z0-9._\/-]+)$/.test(key) || key.includes('..')) {
    fail(404, 'not_found');
  }
  const obj = await env.MEDIA.get(key, { range: req.headers, onlyIf: req.headers });
  if (!obj) fail(404, 'not_found');
  const headers = new Headers();
  obj.writeHttpMetadata(headers);
  headers.set('etag', obj.httpEtag);
  headers.set('accept-ranges', 'bytes');
  if (!('body' in obj)) return new Response(null, { status: 304, headers });
  const body = (obj as R2ObjectBody).body;
  if (req.headers.has('range') && obj.range && 'offset' in obj.range) {
    const offset = obj.range.offset ?? 0;
    const length = obj.range.length ?? obj.size - offset;
    headers.set('content-range', `bytes ${offset}-${offset + length - 1}/${obj.size}`);
    headers.set('content-length', String(length));
    return new Response(body, { status: 206, headers });
  }
  headers.set('content-length', String(obj.size));
  return new Response(body, { headers });
}

// Signed update manifest written by installer/publish-update.ps1.
export async function latestRelease(url: URL, env: Env): Promise<Response> {
  const channel = (url.searchParams.get('channel') ?? 'beta').replace(/[^a-z]/g, '') || 'beta';
  const platform = (url.searchParams.get('platform') ?? 'win64').replace(/[^a-z0-9]/g, '') || 'win64';
  const obj = await env.MEDIA.get(`updates/${platform}-${channel}.json`);
  if (!obj) return json({ available: false });
  return new Response(obj.body, {
    headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-cache' },
  });
}
