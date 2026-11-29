/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "ui/rp_widget.h"
#include "ui/userpic_view.h"

class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Map {
class Activity;
class Globe;
} // namespace GB::Map

namespace GB::Feed {

// The "intel" column beside the Feed ("GnB Uplink" design): a rotating
// globe of the GB network, then the people from your recent Telegram
// chats with their online state. A click on a person opens the chat.
class Intel final : public Ui::RpWidget {
public:
	Intel(
		QWidget *parent,
		not_null<Window::SessionController*> controller);
	~Intel();

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	struct Person {
		not_null<PeerData*> peer;
		mutable Ui::PeerUserpicView view;
		bool online = false;
	};

	void refreshPeople();
	void paintPeople(QPainter &p, int top) const;
	[[nodiscard]] QRect friendRequestsRect() const;
	[[nodiscard]] int peopleTop() const;
	[[nodiscard]] int personAt(QPoint point) const;

	const not_null<Window::SessionController*> _controller;
	std::vector<Person> _people;
	const std::unique_ptr<Map::Activity> _activity;
	Map::Globe *_globe = nullptr;
	base::Timer _refresh;
	int _requests = 0;
	int _over = -1;
	bool _refreshQueued = false;

};

} // namespace GB::Feed
