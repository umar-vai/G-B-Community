CREATE TABLE download_deliveries (
  user_id INTEGER NOT NULL,
  tag TEXT NOT NULL,
  file_id INTEGER NOT NULL,
  post_id INTEGER,
  created_at INTEGER NOT NULL,
  delivered_at INTEGER,
  completed_at INTEGER,
  PRIMARY KEY (user_id, tag)
);

CREATE TRIGGER cloud_download_completed AFTER UPDATE OF completed_at ON download_deliveries
WHEN OLD.completed_at IS NULL AND NEW.completed_at IS NOT NULL
BEGIN
  UPDATE cloud_files SET downloads = downloads + 1 WHERE id = NEW.file_id;
  INSERT INTO downloads (user_id, file_id, post_id, created_at)
  VALUES (NEW.user_id, NEW.file_id, NEW.post_id, NEW.completed_at);
  UPDATE posts SET download_count = download_count + 1
  WHERE id = NEW.post_id AND cloud_file_id = NEW.file_id;
END;
