/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/map/gb_map_activity.h"

#include "gb/feed/gb_feed_api.h"
#include "gb/transfers/gb_tr_daemon.h"
#include "base/unixtime.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>

namespace GB::Map {
namespace {

constexpr auto kPoll = crl::time(20 * 1000);
constexpr auto kGiveUp = crl::time(60 * 1000);

[[nodiscard]] std::optional<Place> ParsePlace(const QJsonValue &value) {
	const auto object = value.toObject();
	const auto lat = object.value(u"lat"_q);
	const auto lon = object.value(u"lon"_q);
	if (!lat.isDouble()
		|| !lon.isDouble()
		|| std::abs(lat.toDouble()) > 85.
		|| std::abs(lon.toDouble()) > 180.) {
		return std::nullopt;
	}
	return Place{
		.point = QPointF(lon.toDouble(), lat.toDouble()),
		.label = object.value(u"label"_q).toString().left(64),
		.userId = object.value(u"id"_q).toVariant().toULongLong(),
		.name = object.value(u"name"_q).toString().left(64),
	};
}

} // namespace

Activity::Activity(not_null<Window::SessionController*> controller)
: _controller(controller)
, _timer([=] { load(); }) {
	Feed::Api::For(controller).signedInValue(
	) | rpl::filter([](bool signedIn) {
		return signedIn;
	}) | rpl::on_next([=] {
		if (_active) {
			load();
		}
	}, _lifetime);
	Transfers::Daemon::Instance().updates() | rpl::on_next([=] {
		if (_active) {
			updateTransfers();
		}
	}, _lifetime);
}

void Activity::updateTransfers() {
	auto active = std::vector<Transfer>();
	const auto &daemon = Transfers::Daemon::Instance();
	if (_home) {
		for (const auto &peer : daemon.mapPeers()) {
			if (peer.account != _controller->session().userId().bare) {
				continue;
			}
			const auto place = ranges::find(_people, peer.user, &Place::userId);
			if (place == end(_people)) {
				continue;
			}
			const auto add = [&](const QString &name, int64 size) {
				const auto id = peer.inviteId.toULongLong(nullptr, 16);
				active.push_back({
					.id = int64(id),
					.from = peer.sending ? *_home : *place,
					.to = peer.sending ? *place : *_home,
					.file = name,
					.size = size,
					.date = base::unixtime::now(),
				});
			};
			if (peer.sending) {
				const auto &rows = daemon.sending();
				const auto row = ranges::find(rows, peer.inviteId, &Transfers::SendRow::id);
				if (row != end(rows) && row->speed > 0. && row->served < row->size) {
					add(row->name, row->size);
				}
			} else {
				const auto &rows = daemon.receiving();
				const auto row = ranges::find(rows, peer.inviteId, &Transfers::ReceiveRow::inviteId);
				if (row != end(rows) && row->state == u"running"_q && !row->route.isEmpty()) {
					add(row->name, row->size);
				}
			}
		}
	}
	if (_transfers != active) {
		_transfers = std::move(active);
		_updates.fire({});
	}
}

void Activity::setActive(bool active) {
	if (_active == active) {
		return;
	}
	_active = active;
	if (active) {
		_timer.callEach(kPoll);
		load();
	} else {
		_timer.cancel();
	}
}

void Activity::load() {
	auto &api = Feed::Api::For(_controller);
	if (!api.signedIn()
		|| (_loading && crl::now() - _loading < kGiveUp)) {
		return;
	}
	_loading = crl::now();
	api.get(u"/v1/map"_q, crl::guard(this, [=](
			const QJsonObject &result) {
		_loading = 0;
		auto people = std::vector<Place>();
		for (const auto value : result.value(u"people"_q).toArray()) {
			if (const auto place = ParsePlace(value)) {
				people.push_back(*place);
			}
		}
		const auto home = ParsePlace(result.value(u"me"_q));
		if (_people != people || _home != home) {
			_people = std::move(people);
			_home = home;
			_updates.fire({});
		}
		updateTransfers();
	}), crl::guard(this, [=](const QString &) {
		_loading = 0;
	}));
}

} // namespace GB::Map
