/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "base/weak_ptr.h"

#include <QtCore/QPointF>

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Map {

struct Place {
	QPointF point; // lon, lat
	QString label; // area or division
	uint64 userId = 0;
	QString name; // empty when this person keeps it private

	friend inline bool operator==(const Place &, const Place &) = default;
};

// One shared file that travelled from one place to another.
struct Transfer {
	int64 id = 0;
	Place from;
	Place to;
	QString file;
	int64 size = 0;
	TimeId date = 0;

	friend inline bool operator==(const Transfer &, const Transfer &) = default;
};

// The community's latest file transfers, polled from GB's backend while a
// globe is on the screen. The backend only sends places people chose to show.
class Activity final : public base::has_weak_ptr {
public:
	explicit Activity(not_null<Window::SessionController*> controller);

	[[nodiscard]] const std::vector<Transfer> &transfers() const {
		return _transfers;
	}
	[[nodiscard]] const std::vector<Place> &people() const {
		return _people;
	}
	[[nodiscard]] const std::optional<Place> &home() const {
		return _home;
	}
	[[nodiscard]] rpl::producer<> updates() const {
		return _updates.events();
	}

	void setActive(bool active);

private:
	void load();
	void updateTransfers();

	const not_null<Window::SessionController*> _controller;
	std::vector<Transfer> _transfers;
	std::vector<Place> _people;
	std::optional<Place> _home;
	base::Timer _timer;
	rpl::event_stream<> _updates;
	bool _active = false;
	crl::time _loading = 0;
	rpl::lifetime _lifetime;

};

} // namespace GB::Map
