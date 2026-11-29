-- Feed v3: editable comments, a private download history and profile stats.

ALTER TABLE comments ADD COLUMN edited_at INTEGER;

-- Who downloaded which shared file. Only the downloader sees their own list,
-- unless they turn on users.show_downloads.
CREATE TABLE downloads (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  user_id INTEGER NOT NULL,
  file_id INTEGER NOT NULL,
  post_id INTEGER,
  created_at INTEGER NOT NULL
);
CREATE INDEX downloads_user ON downloads(user_id, id);

ALTER TABLE users ADD COLUMN show_downloads INTEGER NOT NULL DEFAULT 0;
