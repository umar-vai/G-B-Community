/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_intel.h"

#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_boxes.h"
#include "gb/map/gb_map_activity.h"
#include "gb/map/gb_map_globe.h"
#include "gb/map/gb_map_window.h"
#include "gb/shell/gb_mini_chat.h"

#include "base/unixtime.h"
#include "data/data_lastseen_status.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "main/main_session.h"
#include "ui/painter.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"

#include <QtGui/QMouseEvent>

namespace GB::Feed {
namespace {

constexpr auto kPeopleLimit = 12;
constexpr auto kRefreshDelay = crl::time(30 * 1000);
} // namespace

Intel::Intel(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _activity(std::make_unique<Map::Activity>(controller))
, _refresh([=] { refreshPeople(); update(); }) {
	setMouseTracking(true);
	_globe = Ui::CreateChild<Map::Globe>(
		this,
		_activity.get(),
		Map::Globe::Mode::Small);
	_globe->expandRequests() | rpl::on_next([=] {
		Map::OpenMap(_controller, _activity.get());
	}, _globe->lifetime());
	_globe->show();
	refreshPeople();
	// The Feed opens before the chat list has loaded: fill in when it does.
	const auto data = &controller->session().data();
	rpl::merge(
		data->chatsListLoadedEvents() | rpl::to_empty,
		data->chatsListChanges() | rpl::to_empty
	) | rpl::on_next([=] {
		if (!_refreshQueued) {
			_refreshQueued = true;
			crl::on_main(this, [=] {
				_refreshQueued = false;
				refreshPeople();
				update();
			});
		}
	}, lifetime());
	controller->session().downloaderTaskFinished(
	) | rpl::on_next([=] {
		update();
	}, lifetime());
	Api::For(_controller).unreadValue() | rpl::on_next([=](const Unread &unread) {
		_requests = unread.friendRequests;
		update(friendRequestsRect());
	}, lifetime());
}

Intel::~Intel() {
	delete _globe; // Before the data it shows.
}

void Intel::refreshPeople() {
	_people.clear();
	const auto now = base::unixtime::now();
	const auto list = _controller->session().data().chatsList()->indexed();
	for (const auto &row : list->all()) {
		const auto history = row->history();
		if (!history) {
			continue;
		}
		const auto user = history->peer->asUser();
		if (!user || user->isSelf() || user->isBot() || user->isServiceUser()) {
			continue;
		}
		_people.push_back({
			.peer = user,
			.online = user->lastseen().isOnline(now),
		});
		if (_people.size() == kPeopleLimit) {
			break;
		}
	}
	// Online people first, the rest keep the chat list order.
	std::stable_partition(begin(_people), end(_people), [](const Person &p) {
		return p.online;
	});
	resizeToWidth(width());
}

int Intel::peopleTop() const {
	return friendRequestsRect().bottom() + 1 + st::gbIntelSkip + st::gbIntelLabelHeight;
}

QRect Intel::friendRequestsRect() const {
	return QRect(0, width() + st::gbIntelSkip, width(), st::gbIntelRowHeight);
}

int Intel::resizeGetHeight(int newWidth) {
	_globe->setGeometry(0, 0, newWidth, newWidth);
	return newWidth
		+ st::gbIntelSkip
		+ st::gbIntelRowHeight
		+ st::gbIntelSkip
		+ st::gbIntelLabelHeight
		+ int(_people.size()) * st::gbIntelRowHeight
		+ st::gbIntelSkip;
}

void Intel::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto clip = e->rect();
	p.fillRect(clip, st::sideBarBg);
	const auto requests = friendRequestsRect();
	if (clip.intersects(requests)) {
		p.fillRect(requests, st::sideBarBg);
		p.setPen(st::windowBgRipple);
		p.setBrush(Qt::NoBrush);
		p.drawRect(requests.adjusted(0, 0, -1, -1));
		p.setFont(st::normalFont->monospace());
		p.setPen(st::windowFg);
		p.drawText(requests.adjusted(st::gbIntelPad, 0, -st::gbIntelPad, 0),
			Qt::AlignVCenter | Qt::AlignLeft, _requests
				? u"FRIEND REQUESTS · %1"_q.arg(_requests)
				: u"FRIEND REQUESTS"_q);
	}
	paintPeople(p, peopleTop());
}

void Intel::paintPeople(QPainter &p, int top) const {
	p.setFont(st::normalFont->monospace());
	p.setPen(st::windowSubTextFg);
	const auto online = ranges::count_if(_people, &Person::online);
	p.drawText(
		0,
		top - st::gbIntelLabelHeight + st::normalFont->ascent,
		u"CONTACTS · %1 ONLINE"_q.arg(online));

	const auto size = st::gbIntelUserpic;
	const auto rowHeight = st::gbIntelRowHeight;
	for (auto i = 0; i != int(_people.size()); ++i) {
		const auto &person = _people[i];
		const auto y = top + i * rowHeight;
		if (i == _over) {
			p.fillRect(0, y, width(), rowHeight, st::windowBgOver);
		}
		const auto userpicTop = y + (rowHeight - size) / 2;
		person.peer->paintUserpicLeft(
			p,
			person.view,
			st::gbIntelPad,
			userpicTop,
			width(),
			size);
		if (person.online) {
			const auto dot = st::gbIntelOnlineDot;
			p.setPen(Qt::NoPen);
			p.setBrush(st::dialogsOnlineBadgeFg);
			p.drawRect(
				st::gbIntelPad + size - dot + 1,
				userpicTop + size - dot + 1,
				dot,
				dot);
		}
		const auto left = st::gbIntelPad + size + st::gbIntelPad;
		const auto status = person.online ? u"ONLINE"_q : QString();
		const auto statusWidth = status.isEmpty()
			? 0
			: st::normalFont->monospace()->width(status);
		p.setFont(st::normalFont);
		p.setPen(st::windowFg);
		const auto nameWidth = width() - left - statusWidth - st::gbIntelPad * 2;
		p.drawText(
			left,
			y + (rowHeight - st::normalFont->height) / 2 + st::normalFont->ascent,
			st::normalFont->elided(person.peer->name(), nameWidth));
		if (!status.isEmpty()) {
			p.setFont(st::normalFont->monospace());
			p.setPen(st::dialogsOnlineBadgeFg);
			p.drawText(
				width() - st::gbIntelPad - statusWidth,
				y + (rowHeight - st::normalFont->height) / 2 + st::normalFont->ascent,
				status);
		}
	}
}

int Intel::personAt(QPoint point) const {
	const auto top = peopleTop();
	if (point.y() < top || point.x() < 0 || point.x() >= width()) {
		return -1;
	}
	const auto index = (point.y() - top) / st::gbIntelRowHeight;
	return (index < int(_people.size())) ? index : -1;
}

void Intel::mouseMoveEvent(QMouseEvent *e) {
	const auto over = personAt(e->pos());
	setCursor((over >= 0 || friendRequestsRect().contains(e->pos()))
		? Qt::PointingHandCursor
		: Qt::ArrowCursor);
	if (_over != over) {
		_over = over;
		update(0, peopleTop(), width(), height() - peopleTop());
	}
}

void Intel::leaveEventHook(QEvent *e) {
	if (_over >= 0) {
		_over = -1;
		setCursor(style::cur_default);
		update();
	}
}

void Intel::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	if (friendRequestsRect().contains(e->pos())) {
		auto &api = Api::For(_controller);
		if (api.signedIn() && api.session() == &_controller->session()) {
			ShowFriendRequestsBox(_controller);
		} else {
			_controller->showToast(u"Sign in to GB Feed to see friend requests."_q);
		}
		return;
	}
	const auto index = personAt(e->pos());
	if (index >= 0) {
		Shell::OpenMiniChat(_controller, _people[index].peer);
	}
}

void Intel::showEvent(QShowEvent *e) {
	_activity->setActive(true);
	_refresh.callEach(kRefreshDelay);
	RpWidget::showEvent(e);
}

void Intel::hideEvent(QHideEvent *e) {
	_activity->setActive(false);
	_refresh.cancel();
	RpWidget::hideEvent(e);
}

} // namespace GB::Feed
