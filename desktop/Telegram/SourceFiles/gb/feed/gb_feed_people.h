/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/rp_widget.h"
#include "ui/userpic_view.h"

class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Feed {

// The row of people on top of the Feed ("GnB Uplink" design): your recent
// Telegram chats as big pictures with a red frame when online. A click
// opens the chat.
class PeopleStrip final : public Ui::RpWidget {
public:
	PeopleStrip(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	struct Person {
		not_null<PeerData*> peer;
		mutable Ui::PeerUserpicView view;
		QString label;
		bool online = false;
	};

	void refresh();
	[[nodiscard]] int indexAt(QPoint point) const;
	[[nodiscard]] int visibleCount() const;

	const not_null<Window::SessionController*> _controller;
	std::vector<Person> _people;
	int _over = -1;
	bool _refreshQueued = false;

};

} // namespace GB::Feed
