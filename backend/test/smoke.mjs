// End-to-end smoke test against a deployed (or `wrangler dev`) Worker.
// Simulates Telegram's webhook for two fake users, so no real bot is needed.
// Usage: node test/smoke.mjs <base-url> <webhook-secret-file>
// Fake user ids 900000001/900000002 are removed again by test/cleanup.sql.
import { readFileSync } from 'node:fs';

const BASE = process.argv[2];
const SECRET = readFileSync(process.argv[3], 'utf8').trim();
let failures = 0;

async function call(method, path, token, body) {
  const r = await fetch(BASE + path, {
    method,
    headers: { 'content-type': 'application/json', ...(token ? { authorization: 'Bearer ' + token } : {}) },
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  const text = await r.text();
  let data;
  try { data = JSON.parse(text); } catch { data = text; }
  return { status: r.status, data };
}

function check(name, cond, extra) {
  console.log((cond ? 'ok   ' : 'FAIL ') + name + (cond ? '' : ' ' + JSON.stringify(extra)));
  if (!cond) failures++;
}

async function login(id, first, username) {
  const s = await call('POST', '/v1/auth/start', null, { device: 'smoke-test' });
  check('auth/start ' + id, s.status === 200 && s.data.start_param, s);
  const w = await fetch(BASE + '/v1/tg/webhook', {
    method: 'POST',
    headers: { 'content-type': 'application/json', 'X-Telegram-Bot-Api-Secret-Token': SECRET },
    body: JSON.stringify({ message: { from: { id, first_name: first, username, is_bot: false }, chat: { id, type: 'private' }, text: '/start ' + s.data.start_param } }),
  });
  check('webhook ' + id, w.status === 200, await w.text());
  const p = await call('GET', '/v1/auth/poll?nonce=' + s.data.nonce);
  check('auth/poll ' + id, p.data.status === 'ok' && p.data.user_id === id, p);
  const again = await call('GET', '/v1/auth/poll?nonce=' + s.data.nonce);
  check('nonce single-use', again.status === 404, again);
  return p.data.token;
}

const bad = await fetch(BASE + '/v1/tg/webhook', { method: 'POST', headers: { 'X-Telegram-Bot-Api-Secret-Token': 'nope' }, body: '{}' });
check('webhook rejects bad secret', bad.status === 401);
check('unauthenticated feed is 401', (await call('GET', '/v1/feed')).status === 401);

const A = await login(900000001, 'Smoke A', 'smoke_a');
const B = await login(900000002, 'Smoke B', 'smoke_b');

const me = await call('PATCH', '/v1/me', A, { bio: 'I share Linux ISOs' });
check('PATCH /me', me.data.user?.bio === 'I share Linux ISOs', me);

const have = await call('POST', '/v1/posts', A, {
  kind: 'have', text: 'Ubuntu 26.04 desktop ISO, ask me', tags: '#linux iso',
  file: { name: 'ubuntu-26.04-desktop-amd64.iso', size: 6400000000, category: 'software' },
});
check('create have post', have.status === 200 && have.data.post.file.name.startsWith('ubuntu'), have);
const postId = have.data.post.id;
const priv = await call('POST', '/v1/posts', A, { text: 'friends only secret', privacy: 'friends' });
const poll = await call('POST', '/v1/posts', A, { kind: 'poll', text: 'Best distro?', options: ['Ubuntu', 'Fedora'] });
check('create poll', poll.data.post?.poll?.options?.length === 2, poll);

let feedB = await call('GET', '/v1/feed?tab=all', B);
check('B sees public post', feedB.data.posts.some((p) => p.id === postId), feedB);
check('B does not see friends-only post', !feedB.data.posts.some((p) => p.id === priv.data.post.id));

await call('POST', '/v1/users/900000001/friend', B);
const acc = await call('POST', '/v1/users/900000002/friend', A);
check('friend accepted', acc.data.relationship?.friend === 'friends', acc);
feedB = await call('GET', '/v1/feed?tab=following', B);
check('friend sees friends-only post', feedB.data.posts.some((p) => p.id === priv.data.post.id), feedB);

const r = await call('PUT', `/v1/posts/${postId}/reaction`, B, { emoji: '🔥' });
check('reaction', r.data.post?.my_reaction === '🔥' && r.data.post.counts.reactions === 1, r);
const v = await call('POST', `/v1/posts/${poll.data.post.id}/vote`, B, { option: 1 });
check('poll vote', v.data.post?.poll?.my_vote === 1 && v.data.post.poll.options[1].votes === 1, v);
const c = await call('POST', `/v1/posts/${postId}/comments`, B, { text: 'Can I get it?' });
const c2 = await call('POST', `/v1/posts/${postId}/comments`, A, { text: 'Sure', parent_id: c.data.id });
const cl = await call('GET', `/v1/posts/${postId}/comments`, A);
check('comments + reply', cl.data.comments?.length === 2 && cl.data.comments[1].parent_id === c.data.id, cl);
const ce = await call('PATCH', `/v1/comments/${c.data.id}`, B, { text: 'Can I get it, please?' });
const ceBad = await call('PATCH', `/v1/comments/${c.data.id}`, A, { text: 'hijack' });
const cl2 = await call('GET', `/v1/posts/${postId}/comments`, A);
check('edit own comment', ce.status === 200 && cl2.data.comments?.[0]?.text === 'Can I get it, please?' && cl2.data.comments[0].edited_at, cl2);
check("cannot edit someone else's comment", ceBad.status === 403, ceBad);
const prof = await call('GET', '/v1/users/900000001', B);
check('profile stats', prof.data.user?.stats && prof.data.user.stats.downloaded === null, prof);
// R17 location: division always, area unless hidden, exact only when on.
const badDiv = await call('PATCH', '/v1/me', A, { division: 'atlantis' });
check('location: bad division refused', badDiv.status === 400, badDiv);
const badGeo = await call('PATCH', '/v1/me', A, { geo: { lat: 'x', lon: 500 } });
check('location: impossible geo refused', badGeo.status === 400, badGeo);
const loc = await call('PATCH', '/v1/me', A, { division: 'Dhaka', area: 'Jatrabari', geo: { lat: 23.71, lon: 90.43 } });
check('location: own profile sees all', loc.data.user?.location?.division === 'dhaka' && loc.data.user.location.area === 'Jatrabari' && loc.data.user.location.exact?.lat === 23.71, loc);
let locB = await call('GET', '/v1/users/900000001', B);
check('location: others see division + area, no exact by default', locB.data.user?.location?.division === 'dhaka' && locB.data.user.location.area === 'Jatrabari' && locB.data.user.location.exact === null, locB);
await call('PATCH', '/v1/me', A, { area_visible: false });
locB = await call('GET', '/v1/users/900000001', B);
check('location: hidden area not sent', locB.data.user?.location?.area === null && locB.data.user.location.division === 'dhaka' && !JSON.stringify(locB.data).includes('Jatrabari'), locB);
await call('PATCH', '/v1/me', A, { exact_visible: true, area_visible: true });
locB = await call('GET', '/v1/users/900000001', B);
check('location: exact shown when turned on', locB.data.user?.location?.exact?.lon === 90.43, locB);
await call('PATCH', '/v1/me', A, { exact_visible: false });
locB = await call('GET', '/v1/users/900000001', B);
check('location: exact hidden again', locB.data.user?.location?.exact === null && !JSON.stringify(locB.data).includes('90.43'), locB);
const dlPriv = await call('GET', '/v1/users/900000001/downloads', B);
const dlMine = await call('GET', '/v1/users/900000002/downloads', B);
check('downloads private by default', dlPriv.status === 403 && dlMine.status === 200, { dlPriv, dlMine });
const kindTab = await call('GET', '/v1/users/900000001/posts?kind=files', B);
check('profile kind tab', kindTab.status === 200 && Array.isArray(kindTab.data.posts), kindTab);
await call('PUT', `/v1/posts/${postId}/save`, B);
check('saved', (await call('GET', '/v1/me/saved', B)).data.posts.some((p) => p.id === postId));

const [req, duplicate] = await Promise.all([
  call('POST', `/v1/posts/${postId}/request`, B, { note: 'please' }),
  call('POST', `/v1/posts/${postId}/request`, B, { note: 'please' }),
]);
check('file request', req.status === 200 && req.data.id, req);
check('parallel file requests retain a single pending request', duplicate.data.id === req.data.id, duplicate);
const inc = await call('GET', '/v1/requests?box=incoming', A);
check('owner sees request', inc.data.requests?.[0]?.id === req.data.id, inc);
const appr = await call('POST', `/v1/requests/${req.data.id}/approve`, A, { invite: 'gb://transfer/eyJ0ZXN0IjoxfQ' });
check('approve', appr.status === 200, appr);
const out = await call('GET', '/v1/requests?box=outgoing', B);
check('requester gets invite', out.data.requests?.[0]?.invite === 'gb://transfer/eyJ0ZXN0IjoxfQ', out);

const n = await call('GET', '/v1/notifications', A);
check('A notifications', n.data.notifications?.some((x) => x.type === 'file_request') && n.data.unread > 0, n);
const nb = await call('GET', '/v1/me/unread', B);
check('B unread', nb.data.notifications >= 1 && nb.data.approved_requests === 1, nb);
const withdrawn = await call('POST', `/v1/posts/${postId}/request`, B);
await call('POST', `/v1/requests/${withdrawn.data.id}/cancel`, B, {});
check('withdrawn requests cannot be approved', (await call('POST',
  `/v1/requests/${withdrawn.data.id}/approve`, A, { invite: 'gb://transfer/eyJ0ZXN0IjoxfQ' })).status === 409);

const s1 = await call('GET', '/v1/search?q=ubuntu', B);
check('search posts (FTS)', s1.data.posts?.some((p) => p.id === postId), s1);
const s2 = await call('GET', '/v1/search?q=smoke&type=people', B);
check('search people', s2.data.people?.length >= 2, s2);

const g = await call('POST', '/v1/communities', A, { name: 'Smoke Linux Group', privacy: 'private', telegram_link: 'https://t.me/smoketest' });
check('create community', g.data.community?.my_role === 'owner', g);
const gid = g.data.community.id;
const j = await call('POST', `/v1/communities/${gid}/join`, B);
check('private join is pending', j.data.community?.my_role === 'pending', j);
check('pending cannot post', (await call('POST', '/v1/posts', B, { text: 'hi', community_id: gid })).status === 403);
await call('POST', `/v1/communities/${gid}/members/900000002`, A, { role: 'member' });
const gp = await call('POST', '/v1/posts', B, { text: 'hello group', community_id: gid });
check('member posts in community', gp.status === 200, gp);
check('community feed', (await call('GET', `/v1/communities/${gid}/posts`, A)).data.posts?.length === 1);

const sh = await call('POST', '/v1/posts', B, { shared_post_id: postId, text: 'look' });
check('share', sh.data.post?.shared?.id === postId, sh);
check('report', (await call('POST', '/v1/reports', B, { target_type: 'post', target_id: postId, reason: 'test' })).status === 200);

// Feed v2: Telegram reactions, GIF comments, comment preview, G&B Drive.
check('telegram reaction accepted', (await call('PUT', `/v1/posts/${postId}/reaction`, B, { emoji: '🤩' })).status === 200);
check('non-emoji reaction refused', (await call('PUT', `/v1/posts/${postId}/reaction`, B, { emoji: 'abc' })).status === 400);
const gc = await call('POST', `/v1/posts/${postId}/comments`, B, { gif: 'm/abcdefghijklmnop.mp4' });
check('gif-only comment', gc.status === 200, gc);
const pv = await call('GET', `/v1/posts/${postId}`, A);
check('top reactions + comment preview',
  pv.data.post?.top_reactions?.includes('🤩') && pv.data.post?.comment_preview?.some((c) => c.gif?.endsWith('.mp4')), pv);

async function hook(update) {
  const r = await fetch(BASE + '/v1/tg/webhook', {
    method: 'POST',
    headers: { 'content-type': 'application/json', 'X-Telegram-Bot-Api-Secret-Token': SECRET },
    body: JSON.stringify(update),
  });
  return r.status;
}
const DRIVE = -1009990000001;
check('drive: bot made admin', await hook({ update_id: 1, my_chat_member: {
  chat: { id: DRIVE, type: 'channel', title: 'G&B Drive' }, from: { id: 900000001, is_bot: false, first_name: 'Smoke A' },
  new_chat_member: { status: 'administrator', user: { id: 1, is_bot: true } } } }) === 200);
const dv = await call('GET', '/v1/drive', A);
check('drive: ready', dv.data.drive?.chat_id === DRIVE && dv.data.drive?.ready, dv);
check('drive: file post arrives', await hook({ update_id: 2, channel_post: {
  message_id: 77, chat: { id: DRIVE, type: 'channel' }, date: 1,
  document: { file_id: 'FAKEID', file_unique_id: 'FAKEUNIQ', file_name: 'smoke-file.zip', mime_type: 'application/zip', file_size: 123456 } } }) === 200);
const df = await call('GET', '/v1/drive/files?message_id=77', A);
check('drive: file listed', df.data.files?.[0]?.name === 'smoke-file.zip' && df.data.files[0].size === 123456, df);
const cfid = df.data.files?.[0]?.id;
check('drive: others cannot post my file', (await call('POST', '/v1/posts', B, { kind: 'file', cloud_file_id: cfid })).status === 404);
const privateFile = await call('POST', '/v1/posts', A, {
  kind: 'file', cloud_file_id: cfid, text: 'private zip', privacy: 'only_me',
});
check('drive: private post cannot deliver an attachment', (await call('POST', `/v1/files/${cfid}/fetch`, B, {
  tag: 'private123', post_id: privateFile.data.post?.id,
})).status === 404);
check('drive: private attachment is also restricted without a post id', (await call('POST',
  `/v1/files/${cfid}/fetch`, B, { tag: 'private125' })).status === 404);
const fp = await call('POST', '/v1/posts', A, { kind: 'file', cloud_file_id: cfid, text: 'my zip' });
check('drive: file post', fp.data.post?.cloud_file?.name === 'smoke-file.zip' && fp.data.post.kind === 'file', fp);
const fetched = await call('POST', `/v1/files/${cfid}/fetch`, B, { tag: 'smoketag123', post_id: fp.data.post?.id });
// Fake users never started the real bot, so Telegram refuses; it must not crash or mark the file removed.
check('drive: fetch reaches Telegram', [200, 409, 410, 502, 503].includes(fetched.status), fetched);
const after = await call('GET', `/v1/posts/${fp.data.post?.id}`, B);
check('drive: file not marked removed by a chat error', after.data.post?.cloud_file?.removed === false, after);
await call('PATCH', `/v1/posts/${fp.data.post?.id}`, A, { privacy: 'only_me' });
check('drive: edited post privacy applies to later fetches', (await call('POST', `/v1/files/${cfid}/fetch`, B, {
  tag: 'private124', post_id: fp.data.post?.id,
})).status === 404);
check('drive: completion needs a delivery receipt', (await call('POST',
  `/v1/files/${cfid}/complete`, B, { tag: 'noDelivery123' })).status === 404);

// Map: A is an exact pin shown to nobody, B is abroad.
await call('PATCH', '/v1/me', A, { division: 'dhaka', area: 'Jatrabari', area_visible: true, exact_visible: false, geo: { lat: 23.70748, lon: 90.43198 } });
const abroad = await call('PATCH', '/v1/me', B, { division: null, area: 'Dubai', geo: { lat: 25.2048, lon: 55.2708 } });
check('map: a pin outside Bangladesh is accepted', abroad.status === 200 && abroad.data.user.location.division === null, abroad);
check('map: impossible pin refused', (await call('PATCH', '/v1/me', B, { geo: { lat: 95, lon: 0 } })).status === 400);
check('map: division cannot be removed without such a pin', (await call('PATCH', '/v1/me', A, { division: null })).status === 400);
const mapB = await call('GET', '/v1/map', B);
check('map: needs sign in', (await call('GET', '/v1/map')).status === 401);
check('map: own pin', mapB.data.me?.lat === 25.2048 && mapB.data.me.label === 'Dubai', mapB);
const seenA = mapB.data.people?.find((p) => p.label === 'Jatrabari');
check('map: others are never at a hidden pin', seenA && seenA.lat === 23.71 && seenA.lon === 90.43, mapB);
check('map: transfers list', Array.isArray(mapB.data.transfers), mapB);

const libs = await call('GET', '/v1/library', A);
check('library list', Array.isArray(libs.data.libraries), libs);
check('library invite needs admin', (await call('PUT', '/v1/library', A, { chat_id: 1, invite_link: 'https://t.me/+abc' })).status === 403);

await call('POST', '/v1/users/900000001/block', B);
feedB = await call('GET', '/v1/feed?tab=all', B);
check('block hides posts', !feedB.data.posts.some((p) => p.author.id === 900000001), feedB);
check('latest release endpoint', (await call('GET', '/v1/app/latest?channel=beta')).status === 200);

console.log(failures ? `\n${failures} FAILED` : '\nALL PASSED');
process.exit(failures ? 1 : 0);
