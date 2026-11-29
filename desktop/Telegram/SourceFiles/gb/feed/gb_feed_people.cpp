/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_people.h"
#include "gb/feed/gb_feed_boxes.h"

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

namespace GB::Feed {
namespace {

constexpr auto kLimit = 16;

} // namespace

PeopleStrip::PeopleStrip(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller) {
	setMouseTracking(true);
	refresh();
	const auto data = &controller->session().data();
	rpl::merge(
		data->chatsListLoadedEvents() | rpl::to_empty,
		data->chatsListChanges() | rpl::to_empty
	) | rpl::on_next([=] {
		if (!_refreshQueued) {
			_refreshQueued = true;
			crl::on_main(this, [=] {
				_refreshQueued = false;
				refresh();
				resizeToWidth(width());
				update();
			});
		}
	}, lifetime());
	controller->session().downloaderTaskFinished(
	) | rpl::on_next([=] {
		update();
	}, lifetime());
}

void PeopleStrip::refresh() {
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
		auto label = user->firstName.isEmpty() ? user->name() : user->firstName;
		_people.push_back({
			.peer = user,
			.label = label.toUpper(),
			.online = user->lastseen().isOnline(now),
		});
		if (_people.size() == kLimit) {
			break;
		}
	}
	std::stable_partition(begin(_people), end(_people), [](const Person &p) {
		return p.online;
	});
}

int PeopleStrip::resizeGetHeight(int newWidth) {
	return st::gbPeopleHeight;
}

int PeopleStrip::visibleCount() const {
	const auto available = width() - st::gbPeoplePad * 2;
	const auto fit = (available + st::gbPeopleSkip)
		/ (st::gbPeopleCell + st::gbPeopleSkip);
	return std::min(int(_people.size()) + 1, std::max(fit, 0));
}

void PeopleStrip::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(rect(), st::windowBg);

	// Corner ticks like every panel of the design.
	const auto t = st::gbHudTick;
	const auto line = std::max(1, style::ConvertScale(1));
	const auto tick = st::windowSubTextFg->c;
	const auto r = width(), b = height();
	p.fillRect(0, 0, t, line, tick);
	p.fillRect(0, 0, line, t, tick);
	p.fillRect(r - t, 0, t, line, tick);
	p.fillRect(r - line, 0, line, t, tick);
	p.fillRect(0, b - line, t, line, tick);
	p.fillRect(0, b - t, line, t, tick);
	p.fillRect(r - t, b - line, t, line, tick);
	p.fillRect(r - line, b - t, line, t, tick);

	const auto cell = st::gbPeopleCell;
	const auto photo = st::gbPeoplePhoto;
	const auto ring = st::gbPeopleRing;
	const auto font = st::gbStatusFont->monospace();
	p.setFont(font);
	const auto count = visibleCount();
	for (auto i = 0; i != count; ++i) {
		const auto person = i ? &_people[i - 1] : nullptr;
		const auto x = st::gbPeoplePad + i * (cell + st::gbPeopleSkip);
		const auto frame = QRect(
			x + (cell - photo) / 2 - ring,
			st::gbPeoplePad,
			photo + ring * 2,
			photo + ring * 2);
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(
			person && person->online ? st::activeButtonBg->c : st::windowBgRipple->c,
			line));
		p.drawRect(frame.adjusted(0, 0, -1, -1));
		if (person) {
			person->peer->paintUserpic(
				p, person->view, frame.x() + ring, frame.y() + ring, photo);
		} else {
			p.setPen(st::windowFg);
			p.drawText(frame, Qt::AlignCenter, u"+"_q);
		}
		p.setPen((i == _over) ? st::windowFg : st::windowSubTextFg);
		const auto label = font->elided(person ? person->label : u"NEW POST"_q, cell);
		p.drawText(
			x + (cell - font->width(label)) / 2,
			frame.y() + frame.height() + st::gbPeopleLabelSkip + font->ascent,
			label);
	}
}

int PeopleStrip::indexAt(QPoint point) const {
	const auto step = st::gbPeopleCell + st::gbPeopleSkip;
	const auto x = point.x() - st::gbPeoplePad;
	if (x < 0 || point.y() < 0 || point.y() >= height()) {
		return -1;
	}
	const auto index = x / step;
	if (x - index * step >= st::gbPeopleCell) {
		return -1;
	}
	return (index < visibleCount()) ? index : -1;
}

void PeopleStrip::mouseMoveEvent(QMouseEvent *e) {
	const auto over = indexAt(e->pos());
	if (_over != over) {
		_over = over;
		setCursor((over >= 0) ? style::cur_pointer : style::cur_default);
		update();
	}
}

void PeopleStrip::leaveEventHook(QEvent *e) {
	if (_over >= 0) {
		_over = -1;
		setCursor(style::cur_default);
		update();
	}
}

void PeopleStrip::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto index = indexAt(e->pos());
	if (!index) {
		ShowComposeBox(_controller);
	} else if (index > 0) {
		Shell::OpenMiniChat(_controller, _people[index - 1].peer);
	}
}

} // namespace GB::Feed
