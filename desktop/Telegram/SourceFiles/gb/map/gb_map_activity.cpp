/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/map/gb_map_activity.h"

#include "gb/feed/gb_feed_api.h"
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
		auto transfers = std::vector<Transfer>();
		for (const auto value : result.value(u"transfers"_q).toArray()) {
			const auto object = value.toObject();
			const auto from = ParsePlace(object.value(u"from"_q));
			const auto to = ParsePlace(object.value(u"to"_q));
			if (!from || !to) {
				continue;
			}
			transfers.push_back({
				.id = object.value(u"id"_q).toVariant().toLongLong(),
				.from = *from,
				.to = *to,
				.file = object.value(u"file"_q).toString().left(200),
				.size = object.value(u"size"_q).toVariant().toLongLong(),
				.date = TimeId(object.value(u"created_at"_q).toVariant().toLongLong()),
			});
		}
		auto people = std::vector<Place>();
		for (const auto value : result.value(u"people"_q).toArray()) {
			if (const auto place = ParsePlace(value)) {
				people.push_back(*place);
			}
		}
		const auto home = ParsePlace(result.value(u"me"_q));
		if (_transfers != transfers || _people != people || _home != home) {
			_transfers = std::move(transfers);
			_people = std::move(people);
			_home = home;
			_updates.fire({});
		}
	}), crl::guard(this, [=](const QString &) {
		_loading = 0;
	}));
}

} // namespace GB::Map
