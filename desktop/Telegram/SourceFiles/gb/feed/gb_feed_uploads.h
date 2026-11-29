/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/rp_widget.h"

#include <QtCore/QJsonObject>

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Feed {

// Posts with a file upload in the background: the compose box closes at
// once, the Feed shows a progress bar on top, and a toast (plus a taskbar
// flash) says when the post is live.
struct BackgroundUpload {
	enum class State {
		Uploading,
		Posting,
		Done,
		Failed,
	};
	int id = 0;
	QString name;
	int64 sent = 0;
	int64 total = 0;
	State state = State::Uploading;
	QString error;
};

class Uploads final {
public:
	[[nodiscard]] static Uploads &Instance();

	// Uploads `path` to the G&B Drive, then POSTs `body` (with
	// cloud_file_id added) to `/v1/posts`.
	void start(
		not_null<Window::SessionController*> controller,
		const QString &path,
		QJsonObject body);
	void cancel(int id);
	void retry(int id);
	void dismiss(int id);

	[[nodiscard]] const std::vector<BackgroundUpload> &list() const;
	[[nodiscard]] rpl::producer<> changes() const;
	[[nodiscard]] bool busy() const;

private:
	struct Entry {
		BackgroundUpload data;
		base::weak_ptr<Window::SessionController> controller;
		QString path;
		QJsonObject body;
		Fn<void()> cancel;
	};

	void run(int id);
	Entry *find(int id);
	void refresh();

	std::vector<Entry> _entries;
	std::vector<BackgroundUpload> _list;
	rpl::event_stream<> _changes;
	int _lastId = 0;

};

// The progress card at the top of the Feed (hidden when nothing uploads).
class UploadsBar final : public Ui::RpWidget {
public:
	explicit UploadsBar(QWidget *parent);

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	struct Button {
		QRect rect;
		int id = 0;
		int action = 0; // 1 cancel, 2 retry, 3 dismiss
		QString text;
	};
	std::vector<Button> _buttons;
	int _over = -1;

};

} // namespace GB::Feed
