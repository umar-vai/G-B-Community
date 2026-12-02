// GB backend: one Worker for login, Feed, file requests, media and app updates.
// API reference: backend/README.md.
import { authPoll, authStart, authenticate, logout, telegramWebhook } from './auth';
import {
  createCommunity, getCommunity, join, listCommunities, members, report, setMember, updateCommunity, admin,
} from './communities';
import {
  CATEGORIES, REACTIONS, addComment, answerFileRequest, communityPosts, createPost, deleteComment, deletePost, editComment, editPost,
  getFeed, getPost, listComments, listFileRequests, listNotifications, listReactions, markRead, requestFile, savedPosts,
  search, setReaction, setSaved, unreadCount, userPosts, votePoll,
} from './feed';
import { completeFile, fetchFile, getDrive, listDriveFiles, listLibraries, setLibraryInvite } from './drive';
import { mapActivity } from './map';
import { latestRelease, serveObject, upload } from './media';
import { block, follow, friend, friendRequests, getProfile, listPeople, mute, suggestions, updateMe, userDownloads } from './social';
import { Env, HttpError, fail, isAdmin, json } from './util';

const API_VERSION = 1;

async function route(req: Request, env: Env): Promise<Response> {
  const url = new URL(req.url);
  const path = url.pathname.replace(/\/+$/, '') || '/';
  const m = req.method;

  // Public routes.
  if (path === '/' || path === '/v1/health') {
    return json({ name: 'gb-api', api: API_VERSION, ok: true });
  }
  if (path.startsWith('/m/') || path.startsWith('/dl/')) {
    if (m !== 'GET' && m !== 'HEAD') fail(405, 'method_not_allowed');
    return serveObject(req, env, path.slice(1));
  }
  if (path === '/v1/app/latest' && m === 'GET') return latestRelease(url, env);
  if (path === '/v1/auth/start' && m === 'POST') return authStart(req, env);
  if (path === '/v1/auth/poll' && m === 'GET') return authPoll(url, env);
  if (path === '/v1/tg/webhook' && m === 'POST') return telegramWebhook(req, env);
  if (path === '/v1/meta' && m === 'GET') {
    return json({ reactions: REACTIONS, categories: CATEGORIES, bot: env.BOT_USERNAME, api: API_VERSION });
  }

  if (!path.startsWith('/v1/')) fail(404, 'not_found');
  const me = await authenticate(req, env);
  const p = path.slice(4).split('/'); // after "/v1/"
  const id = (s: string | undefined) => {
    const n = Number(s);
    if (!s || !Number.isSafeInteger(n) || n <= 0) fail(400, 'bad_id');
    return n;
  };

  switch (p[0]) {
    case 'auth':
      if (p[1] === 'logout' && m === 'POST') return logout(req, env);
      break;
    case 'me':
      if (p.length === 1 && m === 'GET') return getProfile(env, me, me.id);
      if (p.length === 1 && m === 'PATCH') return updateMe(req, env, me);
      if (p[1] === 'unread' && m === 'GET') return unreadCount(env, me);
      if (p[1] === 'saved' && m === 'GET') return savedPosts(url, env, me);
      if (p[1] === 'friend-requests' && m === 'GET') return friendRequests(env, me);
      break;
    case 'media':
      if (p.length === 1 && m === 'POST') return upload(req, env, me);
      break;
    case 'feed':
      if (m === 'GET') return getFeed(url, env, me);
      break;
    case 'map':
      if (p.length === 1 && m === 'GET') return mapActivity(req, env, me);
      break;
    case 'drive':
      if (p.length === 1 && m === 'GET') return getDrive(env, me);
      if (p[1] === 'files' && m === 'GET') return listDriveFiles(url, env, me);
      break;
    case 'library':
      if (p.length === 1 && m === 'GET') return listLibraries(env, me);
      if (p.length === 1 && m === 'PUT') return setLibraryInvite(req, env, me);
      break;
    case 'files':
      if (p.length === 3 && p[2] === 'fetch' && m === 'POST') return fetchFile(req, env, me, id(p[1]));
      if (p.length === 3 && p[2] === 'complete' && m === 'POST') return completeFile(req, env, me, id(p[1]));
      break;
    case 'search':
      if (m === 'GET') return search(url, env, me);
      break;
    case 'suggestions':
      if (m === 'GET') return suggestions(env, me);
      break;
    case 'notifications':
      if (p.length === 1 && m === 'GET') return listNotifications(url, env, me);
      if (p[1] === 'read' && m === 'POST') return markRead(req, env, me);
      break;
    case 'reports':
      if (m === 'POST') return report(req, env, me);
      break;
    case 'admin':
      return admin(req, url, env, me, p.slice(1));
    case 'posts': {
      if (p.length === 1 && m === 'POST') return createPost(req, env, me);
      const postId = id(p[1]);
      if (p.length === 2) {
        if (m === 'GET') return getPost(env, me, postId);
        if (m === 'PATCH') return editPost(req, env, me, postId);
        if (m === 'DELETE') return deletePost(env, me, postId, isAdmin(env, me.id));
      }
      if (p[2] === 'reaction' && (m === 'PUT' || m === 'DELETE')) return setReaction(req, env, me, postId);
      if (p[2] === 'reactions' && m === 'GET') return listReactions(env, me, postId);
      if (p[2] === 'save' && (m === 'PUT' || m === 'DELETE')) return setSaved(req, env, me, postId);
      if (p[2] === 'vote' && m === 'POST') return votePoll(req, env, me, postId);
      if (p[2] === 'comments' && m === 'GET') return listComments(url, env, me, postId);
      if (p[2] === 'comments' && m === 'POST') return addComment(req, env, me, postId);
      if (p[2] === 'request' && m === 'POST') return requestFile(req, env, me, postId);
      break;
    }
    case 'comments':
      if (p.length === 2 && m === 'DELETE') return deleteComment(env, me, id(p[1]), isAdmin(env, me.id));
      if (p.length === 2 && m === 'PATCH') return editComment(req, env, me, id(p[1]));
      break;
    case 'requests':
      if (p.length === 1 && m === 'GET') return listFileRequests(url, env, me);
      if (p.length === 3 && m === 'POST' && ['approve', 'decline', 'cancel'].includes(p[2])) {
        return answerFileRequest(req, env, me, id(p[1]), p[2]);
      }
      break;
    case 'users': {
      const userId = id(p[1]);
      if (p.length === 2 && m === 'GET') return getProfile(env, me, userId);
      switch (p[2]) {
        case 'posts': if (m === 'GET') return userPosts(url, env, me, userId, false); break;
        case 'have': if (m === 'GET') return userPosts(url, env, me, userId, true); break;
        case 'followers':
        case 'following':
        case 'friends': if (m === 'GET') return listPeople(url, env, me, userId, p[2]); break;
        case 'downloads': if (m === 'GET') return userDownloads(url, env, me, userId); break;
        case 'follow': if (m === 'POST' || m === 'DELETE') return follow(req, env, me, userId); break;
        case 'friend': if (m === 'POST' || m === 'DELETE') return friend(req, env, me, userId); break;
        case 'block': if (m === 'POST' || m === 'DELETE') return block(req, env, me, userId); break;
        case 'mute': if (m === 'POST' || m === 'DELETE') return mute(req, env, me, userId); break;
      }
      break;
    }
    case 'communities': {
      if (p.length === 1 && m === 'POST') return createCommunity(req, env, me);
      if (p.length === 1 && m === 'GET') return listCommunities(url, env, me);
      const cId = id(p[1]);
      if (p.length === 2 && m === 'GET') return getCommunity(env, me, cId);
      if (p.length === 2 && m === 'PATCH') return updateCommunity(req, env, me, cId);
      if (p[2] === 'join' && (m === 'POST' || m === 'DELETE')) return join(req, env, me, cId);
      if (p[2] === 'posts' && m === 'GET') return communityPosts(url, env, me, cId);
      if (p[2] === 'members' && p.length === 3 && m === 'GET') return members(url, env, me, cId);
      if (p[2] === 'members' && p.length === 4 && (m === 'POST' || m === 'DELETE')) {
        return setMember(req, env, me, cId, id(p[3]));
      }
      break;
    }
  }
  fail(404, 'not_found');
}

export default {
  async fetch(req: Request, env: Env): Promise<Response> {
    try {
      return await route(req, env);
    } catch (e) {
      if (e instanceof HttpError) return json({ error: e.code, message: e.message }, e.status);
      console.error('unhandled', e instanceof Error ? e.stack : String(e));
      return json({ error: 'internal' }, 500);
    }
  },
} satisfies ExportedHandler<Env>;
