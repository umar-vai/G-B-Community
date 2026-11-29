-- G&B Library (docs/FEED-V2-PLAN.md §4a): private channels owned by the
-- project, where the bot copies every shared file once. Every GB app joins
-- them silently and reads files straight from Telegram, so downloads need
-- no bot call and nothing is stored on Cloudflare.
CREATE TABLE libraries (
  chat_id INTEGER PRIMARY KEY,          -- Bot API id (-100...)
  invite_link TEXT,                     -- set by the owner's GB app
  active INTEGER NOT NULL DEFAULT 1,    -- new copies go to the newest active one
  bot_status TEXT NOT NULL,
  created_at INTEGER NOT NULL
);

ALTER TABLE cloud_files ADD COLUMN lib_chat_id INTEGER;
ALTER TABLE cloud_files ADD COLUMN lib_message_id INTEGER;
