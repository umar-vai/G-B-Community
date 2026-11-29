-- Keep the latest pending request when upgrading a database with duplicates.
UPDATE file_requests
SET status = 'cancelled', invite = NULL
WHERE status = 'pending' AND id NOT IN (
  SELECT MAX(id) FROM file_requests WHERE status = 'pending' GROUP BY post_id, requester_id
);

CREATE UNIQUE INDEX file_requests_one_pending
ON file_requests(post_id, requester_id) WHERE status = 'pending';

CREATE TRIGGER file_request_created AFTER INSERT ON file_requests
WHEN NEW.status = 'pending'
BEGIN
  UPDATE posts SET request_count = request_count + 1 WHERE id = NEW.post_id;
  INSERT INTO notifications (user_id, type, actor_id, post_id, request_id, text, created_at)
  VALUES (NEW.owner_id, 'file_request', NEW.requester_id, NEW.post_id, NEW.id,
    COALESCE(substr((SELECT file_name FROM posts WHERE id = NEW.post_id), 1, 140), ''), NEW.created_at);
END;

CREATE TRIGGER file_request_answered AFTER UPDATE OF status ON file_requests
WHEN OLD.status = 'pending' AND NEW.status IN ('approved', 'declined')
BEGIN
  INSERT INTO notifications (user_id, type, actor_id, post_id, request_id, created_at)
  VALUES (NEW.requester_id,
    CASE NEW.status WHEN 'approved' THEN 'file_approved' ELSE 'file_declined' END,
    NEW.owner_id, NEW.post_id, NEW.id, NEW.updated_at);
END;
