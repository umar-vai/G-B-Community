-- Feed v2 (docs/FEED-V2-PLAN.md): G&B Drive (files kept in each user's own
-- private Telegram channel, read by the bot), GIFs in comments, download counts.

-- One private "G&B Drive" channel per user. The bot is an admin there, so it
-- receives channel_post updates and can copy files out with copyMessage.
CREATE TABLE drives (
  user_id INTEGER PRIMARY KEY,
  chat_id INTEGER NOT NULL UNIQUE,      -- Bot API id of the channel (-100...)
  title TEXT NOT NULL DEFAULT '',
  bot_status TEXT NOT NULL,             -- administrator | left | kicked | member
  updated_at INTEGER NOT NULL
);

-- A file message in someone's drive. Metadata comes from Telegram itself
-- (the bot's channel_post update), so a client cannot fake name or size.
CREATE TABLE cloud_files (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  owner_id INTEGER NOT NULL,
  chat_id INTEGER NOT NULL,
  message_id INTEGER NOT NULL,
  file_id TEXT NOT NULL,
  file_unique_id TEXT NOT NULL,
  name TEXT NOT NULL,
  size INTEGER NOT NULL,
  mime TEXT NOT NULL DEFAULT '',
  media_type TEXT NOT NULL,             -- document | video | audio | photo | animation | voice
  created_at INTEGER NOT NULL,
  removed INTEGER NOT NULL DEFAULT 0,   -- set when copyMessage says the message is gone
  downloads INTEGER NOT NULL DEFAULT 0,
  UNIQUE (chat_id, message_id)
);
CREATE INDEX cloud_files_owner ON cloud_files(owner_id, id);

ALTER TABLE posts ADD COLUMN cloud_file_id INTEGER;
ALTER TABLE posts ADD COLUMN download_count INTEGER NOT NULL DEFAULT 0;
ALTER TABLE comments ADD COLUMN gif TEXT;  -- R2 key of an mp4/gif picked from Telegram's GIF panel
