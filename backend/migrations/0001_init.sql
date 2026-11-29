-- GB backend, first schema: accounts, sessions, Feed, file requests, moderation.
-- Every table keys on Telegram user ids (users.id) so it can later move to a
-- separate D1 database (accounts vs. Feed) without changing ids.

CREATE TABLE users (
  id INTEGER PRIMARY KEY,            -- Telegram user id
  username TEXT,                     -- Telegram @username (may be null)
  name TEXT NOT NULL DEFAULT '',
  bio TEXT NOT NULL DEFAULT '',
  avatar TEXT,                       -- R2 key under m/
  cover TEXT,
  created_at INTEGER NOT NULL,
  last_seen INTEGER NOT NULL DEFAULT 0,
  banned INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX users_username ON users(username);

CREATE TABLE sessions (
  token_hash TEXT PRIMARY KEY,       -- hex SHA-256 of the bearer token
  user_id INTEGER NOT NULL,
  created_at INTEGER NOT NULL,
  last_used INTEGER NOT NULL,
  device TEXT NOT NULL DEFAULT ''
);
CREATE INDEX sessions_user ON sessions(user_id);

CREATE TABLE login_nonces (
  nonce TEXT PRIMARY KEY,
  created_at INTEGER NOT NULL,
  device TEXT NOT NULL DEFAULT '',
  user_id INTEGER,                   -- set by the bot webhook
  token TEXT                         -- handed out once by /auth/poll, then cleared
);

CREATE TABLE follows (
  follower_id INTEGER NOT NULL,
  followee_id INTEGER NOT NULL,
  created_at INTEGER NOT NULL,
  PRIMARY KEY (follower_id, followee_id)
);
CREATE INDEX follows_followee ON follows(followee_id);

-- One row per pair, a < b.
CREATE TABLE friendships (
  a INTEGER NOT NULL,
  b INTEGER NOT NULL,
  status TEXT NOT NULL,              -- pending | accepted
  requested_by INTEGER NOT NULL,
  created_at INTEGER NOT NULL,
  PRIMARY KEY (a, b)
);
CREATE INDEX friendships_b ON friendships(b);

CREATE TABLE blocks (
  blocker_id INTEGER NOT NULL,
  blocked_id INTEGER NOT NULL,
  created_at INTEGER NOT NULL,
  PRIMARY KEY (blocker_id, blocked_id)
);
CREATE INDEX blocks_blocked ON blocks(blocked_id);

CREATE TABLE mutes (
  muter_id INTEGER NOT NULL,
  muted_id INTEGER NOT NULL,
  created_at INTEGER NOT NULL,
  PRIMARY KEY (muter_id, muted_id)
);

CREATE TABLE communities (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  kind TEXT NOT NULL,                -- group | page
  name TEXT NOT NULL,
  handle TEXT UNIQUE,
  description TEXT NOT NULL DEFAULT '',
  rules TEXT NOT NULL DEFAULT '',
  privacy TEXT NOT NULL,             -- public | private
  avatar TEXT,
  telegram_link TEXT,                -- t.me link of the group chat
  owner_id INTEGER NOT NULL,
  member_count INTEGER NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL,
  hidden INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE community_members (
  community_id INTEGER NOT NULL,
  user_id INTEGER NOT NULL,
  role TEXT NOT NULL,                -- owner | admin | moderator | member | pending
  created_at INTEGER NOT NULL,
  PRIMARY KEY (community_id, user_id)
);
CREATE INDEX community_members_user ON community_members(user_id);

CREATE TABLE posts (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  author_id INTEGER NOT NULL,
  community_id INTEGER,
  kind TEXT NOT NULL,                -- text | need | have | poll | share
  text TEXT NOT NULL DEFAULT '',
  privacy TEXT NOT NULL,             -- public | friends | only_me | community
  file_name TEXT,
  file_size INTEGER,
  file_category TEXT,
  file_sha256 TEXT,
  tags TEXT NOT NULL DEFAULT '',     -- space separated, lower case, no '#'
  media TEXT NOT NULL DEFAULT '[]',  -- JSON array of R2 keys
  link_url TEXT,
  shared_post_id INTEGER,
  created_at INTEGER NOT NULL,
  edited_at INTEGER,
  deleted INTEGER NOT NULL DEFAULT 0,
  hidden INTEGER NOT NULL DEFAULT 0, -- moderation
  reaction_count INTEGER NOT NULL DEFAULT 0,
  comment_count INTEGER NOT NULL DEFAULT 0,
  share_count INTEGER NOT NULL DEFAULT 0,
  request_count INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX posts_author ON posts(author_id, id);
CREATE INDEX posts_community ON posts(community_id, id);
CREATE INDEX posts_kind ON posts(kind, id);
CREATE INDEX posts_created ON posts(created_at);
CREATE INDEX posts_sha ON posts(file_sha256);

CREATE VIRTUAL TABLE posts_fts USING fts5(text, file_name, tags, tokenize = 'unicode61');

CREATE TABLE poll_options (
  post_id INTEGER NOT NULL,
  idx INTEGER NOT NULL,
  text TEXT NOT NULL,
  votes INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (post_id, idx)
);

CREATE TABLE poll_votes (
  post_id INTEGER NOT NULL,
  user_id INTEGER NOT NULL,
  idx INTEGER NOT NULL,
  PRIMARY KEY (post_id, user_id)
);

CREATE TABLE reactions (
  post_id INTEGER NOT NULL,
  user_id INTEGER NOT NULL,
  emoji TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  PRIMARY KEY (post_id, user_id)
);

CREATE TABLE comments (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  post_id INTEGER NOT NULL,
  author_id INTEGER NOT NULL,
  parent_id INTEGER,
  text TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  deleted INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX comments_post ON comments(post_id, id);

CREATE TABLE saves (
  user_id INTEGER NOT NULL,
  post_id INTEGER NOT NULL,
  created_at INTEGER NOT NULL,
  PRIMARY KEY (user_id, post_id)
);

CREATE TABLE file_requests (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  post_id INTEGER NOT NULL,
  requester_id INTEGER NOT NULL,
  owner_id INTEGER NOT NULL,
  note TEXT NOT NULL DEFAULT '',
  status TEXT NOT NULL,              -- pending | approved | declined | cancelled
  invite TEXT,                       -- gb://transfer/... set on approve
  created_at INTEGER NOT NULL,
  updated_at INTEGER NOT NULL
);
CREATE INDEX file_requests_owner ON file_requests(owner_id, id);
CREATE INDEX file_requests_requester ON file_requests(requester_id, id);
CREATE INDEX file_requests_post ON file_requests(post_id, requester_id);

CREATE TABLE notifications (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  user_id INTEGER NOT NULL,
  type TEXT NOT NULL,
  actor_id INTEGER,
  post_id INTEGER,
  comment_id INTEGER,
  request_id INTEGER,
  community_id INTEGER,
  text TEXT NOT NULL DEFAULT '',
  created_at INTEGER NOT NULL,
  read INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX notifications_user ON notifications(user_id, id);

CREATE TABLE reports (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  reporter_id INTEGER NOT NULL,
  target_type TEXT NOT NULL,         -- post | comment | user | community
  target_id INTEGER NOT NULL,
  reason TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  status TEXT NOT NULL DEFAULT 'open'
);
CREATE INDEX reports_status ON reports(status, id);
