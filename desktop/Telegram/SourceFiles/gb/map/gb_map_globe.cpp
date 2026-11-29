/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/map/gb_map_globe.h"

#include "gb/downloader/gb_dl_common.h"
#include "gb/feed/gb_feed_api.h"
#include "gb/map/gb_map_tiles.h"
#include "gb/shell/gb_hud.h"
#include "base/random.h"
#include "base/unixtime.h"
#include "ui/effects/animation_value.h"
#include "ui/effects/animations.h"
#include "ui/painter.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainterPath>
#include <QtGui/QRadialGradient>
#include <QtGui/QWheelEvent>

namespace GB::Map {
namespace {

constexpr auto kMoveFrame = crl::time(16);
constexpr auto kIdleFrame = crl::time(40);
constexpr auto kSpin = 0.002; // degrees per ms
constexpr auto kThreads = 4;
constexpr auto kWantDelay = crl::time(90);
constexpr auto kFresh = 10 * 60; // seconds a transfer counts as live
constexpr auto kMaxArcs = 24;
constexpr auto kListRows = 8;
constexpr auto kMercatorZoomStep = 360.; // wheel units per factor of e

enum Action {
	ActionIn = 1,
	ActionOut,
	ActionHome,
	ActionExpand,
};

[[nodiscard]] QColor WithAlpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(alpha, 0., 1.));
	return color;
}

[[nodiscard]] Vec3 World(double lat, double lon) {
	const auto la = lat * kPi / 180., lo = lon * kPi / 180.;
	return {
		std::cos(la) * std::cos(lo),
		std::cos(la) * std::sin(lo),
		std::sin(la),
	};
}

[[nodiscard]] double AngleBetween(QPointF a, QPointF b) {
	const auto u = World(a.y(), a.x()), v = World(b.y(), b.x());
	const auto x = u.x - v.x, y = u.y - v.y, z = u.z - v.z;
	// Exact for points a few meters apart too, unlike acos of the product.
	return 2. * std::asin(std::min(std::sqrt(x * x + y * y + z * z) / 2., 1.));
}

// Great circle between two points, t 0..1 (lon, lat).
[[nodiscard]] QPointF Between(QPointF a, QPointF b, double angle, double t) {
	if (angle < 1e-3) {
		const auto dx = WrapLongitude(b.x() - a.x());
		return { WrapLongitude(a.x() + dx * t), a.y() + (b.y() - a.y()) * t };
	}
	const auto u = World(a.y(), a.x()), v = World(b.y(), b.x());
	const auto s = std::sin(angle);
	const auto p = std::sin((1. - t) * angle) / s, q = std::sin(t * angle) / s;
	const auto x = u.x * p + v.x * q;
	const auto y = u.y * p + v.y * q;
	const auto z = u.z * p + v.z * q;
	return {
		std::atan2(y, x) * 180. / kPi,
		std::atan2(z, std::sqrt(x * x + y * y)) * 180. / kPi,
	};
}

struct Sun {
	double lat = 0.;
	double lon = 0.;
};

// Good to about a degree: enough for the day and night side.
[[nodiscard]] Sun SunNow() {
	const auto now = QDateTime::currentDateTimeUtc();
	const auto day = now.date().dayOfYear();
	const auto seconds = QTime(0, 0).secsTo(now.time());
	return {
		.lat = -23.44 * std::cos(2. * kPi * (day + 10) / 365.25),
		.lon = WrapLongitude(180. - seconds / 240.),
	};
}

} // namespace

Globe::Globe(QWidget *parent, not_null<Activity*> activity, Mode mode)
: RpWidget(parent)
, _activity(activity)
, _mode(mode)
, _timer([=] { step(); })
, _started(crl::now()) {
	setMouseTracking(true);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setCursor(Qt::OpenHandCursor);
	Tiles::Instance().updated() | rpl::on_next([=] {
		_frameValid = false;
		update();
	}, lifetime());
	_activity->updates() | rpl::on_next([=] {
		update();
	}, lifetime());
	_autoRotate = (mode != Mode::Pick);
}

Globe::~Globe() {
	Tiles::Instance().forget(this);
}

double Globe::overviewRadius() const {
	return std::max(std::min(width(), height()) * 0.39, 20.);
}

double Globe::maxRadius() const {
	return MaxRadius(_camera.lat, devicePixelRatioF());
}

QPointF Globe::globeCenter() const {
	return { width() / 2., height() / 2. };
}

double Globe::deep() const {
	const auto shown = std::hypot(width(), height()) / 2.;
	return std::clamp((_camera.radius / shown - 1.) / 2.5, 0., 1.);
}

void Globe::resizeEvent(QResizeEvent *e) {
	_camera.center = globeCenter();
	if (!_positioned && width() > 0 && height() > 0) {
		_positioned = true;
		_camera.radius = overviewRadius();
		if (const auto &home = _activity->home()) {
			_camera.lon = home->point.x();
			_camera.lat = home->point.y();
		}
		_targetRadius = _camera.radius;
	} else if (_autoRotate) {
		_camera.radius = _targetRadius = overviewRadius();
	}
	layoutButtons();
	viewChanged();
}

void Globe::layoutButtons() {
	_buttons.clear();
	const auto size = style::ConvertScale(26);
	const auto skip = style::ConvertScale(4);
	const auto right = width() - size - skip * 2;
	auto y = skip * 2;
	const auto add = [&](const QString &text, int action) {
		_buttons.push_back({ QRect(right, y, size, size), text, action });
		y += size + skip;
	};
	if (_mode == Mode::Small) {
		add(QString(QChar(0x2922)), ActionExpand);
	} else {
		y += size + skip * 4; // under the window's close button
	}
	add(u"+"_q, ActionIn);
	add(QString(QChar(0x2212)), ActionOut);
	add(QString(QChar(0x2302)), ActionHome);
}

void Globe::viewChanged() {
	_frameValid = false;
	refreshTimer();
	update();
}

void Globe::touched() {
	_autoRotate = false;
	_flight = std::nullopt;
	_lastTouch = crl::now();
}

void Globe::refreshTimer() {
	if (!isVisible()) {
		_timer.cancel();
		return;
	}
	const auto moving = _flight
		|| _dragging
		|| !_velocity.isNull()
		|| std::abs(_targetRadius / _camera.radius - 1.) > 0.001;
	const auto delay = moving ? kMoveFrame : kIdleFrame;
	if (!_timer.isActive() || _timerDelay != delay) {
		_timerDelay = delay;
		_lastStep = crl::now();
		_timer.callEach(delay);
	}
}

void Globe::step() {
	const auto now = crl::now();
	const auto passed = std::clamp(now - _lastStep, crl::time(1), crl::time(100));
	_lastStep = now;
	auto changed = false;
	if (_flight) {
		const auto progress = std::clamp(
			(now - _flight->started) / double(_flight->duration),
			0.,
			1.);
		const auto t = progress * progress * (3. - 2. * progress);
		const auto &from = _flight->from;
		const auto &to = _flight->to;
		const auto a = QPointF(from.lon, from.lat);
		const auto b = QPointF(to.lon, to.lat);
		const auto angle = AngleBetween(a, b);
		const auto at = Between(a, b, angle, t);
		_camera.lon = at.x();
		_camera.lat = std::clamp(at.y(), -kMaxLatitude, kMaxLatitude);
		// Rise over the planet on the way, like a real flight.
		const auto high = std::min(from.radius, to.radius);
		const auto reach = overviewRadius() * 1.1 / std::max(angle, 1e-6);
		const auto dip = std::min(std::log(std::max(reach, overviewRadius()) / high), 0.);
		_camera.radius = std::exp(
			std::log(from.radius) * (1. - t)
			+ std::log(to.radius) * t
			+ dip * std::sin(kPi * t));
		_targetRadius = _camera.radius;
		if (progress >= 1.) {
			_flight = std::nullopt;
		}
		changed = true;
	} else {
		const auto ratio = _targetRadius / _camera.radius;
		if (std::abs(ratio - 1.) > 0.001) {
			const auto part = 1. - std::exp(-passed / 70.);
			ZoomAt(
				_camera,
				_zoomAnchor,
				_camera.radius * std::pow(ratio, part));
			changed = true;
		}
		if (!_dragging && !_velocity.isNull()) {
			Drag(_camera, _velocity * passed);
			_velocity *= std::exp(-passed / 240.);
			if (std::hypot(_velocity.x(), _velocity.y()) < 0.01) {
				_velocity = QPointF();
			}
			changed = true;
		}
		if (_autoRotate && !_dragging) {
			_camera.lon = WrapLongitude(_camera.lon + kSpin * passed);
			changed = true;
		}
	}
	if (changed) {
		_frameValid = false;
	}
	refreshTimer();
	update();
}

void Globe::zoomBy(double factor, QPointF anchor) {
	touched();
	_velocity = QPointF();
	_zoomAnchor = anchor;
	_targetRadius = std::clamp(
		_targetRadius * factor,
		overviewRadius() * 0.8,
		maxRadius());
	refreshTimer();
}

void Globe::flyTo(QPointF lonLat, double radius) {
	touched();
	_velocity = QPointF();
	auto to = _camera;
	to.lon = lonLat.x();
	to.lat = std::clamp(lonLat.y(), -kMaxLatitude, kMaxLatitude);
	to.radius = std::clamp(
		radius,
		overviewRadius(),
		MaxRadius(to.lat, devicePixelRatioF()));
	_flight = Flight{ _camera, to, crl::now(), crl::time(1500) };
	refreshTimer();
}

void Globe::focusOn(const Transfer &transfer) {
	_selected = transfer;
	const auto a = transfer.from.point, b = transfer.to.point;
	const auto angle = AngleBetween(a, b);
	const auto fit = std::min(width(), height()) * 0.5
		/ std::max(angle, 1e-9);
	// Two people in one area: show its streets, not one roof.
	const auto closest = MaxRadius(a.y(), devicePixelRatioF()) / 24.;
	flyTo(Between(a, b, angle, 0.5), std::min(fit, closest));
}

void Globe::home() {
	const auto &home = _activity->home();
	flyTo(home ? home->point : QPointF(90.4, 23.75), overviewRadius());
	_selected = std::nullopt;
	if (_mode != Mode::Pick) {
		_autoRotate = true;
	}
}

void Globe::act(int action) {
	switch (action) {
	case ActionIn: zoomBy(2., globeCenter()); break;
	case ActionOut: zoomBy(0.5, globeCenter()); break;
	case ActionHome: home(); break;
	case ActionExpand: _expandRequests.fire({}); break;
	}
}

void Globe::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto now = crl::now();
	if (!_frameValid) {
		_frameValid = true;
		auto &tiles = Tiles::Instance();
		const auto sun = SunNow();
		// Street level is always bright, the planet has day and night.
		const auto night = 0.8 * (1. - deep());
		const auto moving = _dragging || _flight || !_velocity.isNull();
		const auto ratio = moving && (width() * height() > 600000)
			? std::min(devicePixelRatioF(), 1.)
			: devicePixelRatioF();
		auto frame = Render(
			_camera,
			size(),
			ratio,
			tiles.root(),
			[&](TileId id) { return tiles.find(id); },
			sun.lat,
			sun.lon,
			night,
			kThreads);
		_frame = std::move(frame.image);
		_wanted = std::move(frame.wanted);
		if (_wanted.size() > 160) {
			_wanted.resize(160);
		}
		if (!_wantAt) {
			_wantAt = now + (_flight ? 4 : 1) * kWantDelay;
		}
	}
	if (_wantAt && now >= _wantAt) {
		_wantAt = 0;
		Tiles::Instance().want(this, _wanted);
	}
	paintSky(p);
	p.drawImage(0, 0, _frame);
	{
		auto hq = PainterHighQualityEnabler(p);
		paintTransfers(p, now);
		paintPlaces(p, now);
	}
	paintList(p);
	paintChrome(p);
}

void Globe::paintSky(QPainter &p) {
	p.fillRect(rect(), QColor(4, 7, 10));
	const auto shown = 1. - deep();
	if (shown <= 0.) {
		return;
	}
	p.setPen(Qt::NoPen);
	auto seed = uint32(20261129);
	const auto next = [&] {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		return seed;
	};
	const auto count = std::min(width() * height() / 2200, 600);
	for (auto i = 0; i != count; ++i) {
		const auto x = int(next() % 10000) * width() / 10000;
		const auto y = int(next() % 10000) * height() / 10000;
		const auto light = 0.1 + (next() % 100) / 160.;
		p.fillRect(x, y, 1, 1, QColor(225, 235, 255, int(255 * light * shown)));
	}
	// The thin blue air around the Earth.
	const auto r = _camera.radius;
	auto air = QRadialGradient(_camera.center, r * 1.12);
	const auto edge = 1. / 1.12;
	air.setColorAt(0., Qt::transparent);
	air.setColorAt(edge * 0.985, QColor(90, 160, 255, 0));
	air.setColorAt(edge, QColor(120, 185, 255, int(150 * shown)));
	air.setColorAt(edge + (1. - edge) * 0.25, QColor(80, 150, 255, int(60 * shown)));
	air.setColorAt(1., QColor(60, 130, 255, 0));
	auto hq = PainterHighQualityEnabler(p);
	p.setBrush(air);
	p.drawEllipse(_camera.center, r * 1.12, r * 1.12);
	p.setBrush(Qt::NoBrush);
}

void Globe::paintTransfers(QPainter &p, crl::time now) {
	const auto &list = _activity->transfers();
	const auto count = std::min(int(list.size()), kMaxArcs);
	for (auto i = count; i != 0;) {
		--i;
		if (!_selected || _selected->id != list[i].id) {
			paintArc(p, list[i], now, false);
		}
	}
	if (_selected) {
		paintArc(p, *_selected, now, true);
	}
}

void Globe::paintArc(
		QPainter &p,
		const Transfer &transfer,
		crl::time now,
		bool active) {
	const auto a = transfer.from.point, b = transfer.to.point;
	const auto angle = AngleBetween(a, b);
	const auto fresh = active
		|| (base::unixtime::now() - transfer.date < kFresh);
	const auto steps = 48;
	const auto length = angle * _camera.radius; // px
	if (length < 3.) {
		return; // the place's own pulse is enough
	}
	const auto bounds = QRectF(rect()).marginsAdded({ 60., 60., 60., 60. });
	struct Point {
		QPointF at;
		bool shown = false;
	};
	auto points = std::vector<Point>();
	points.reserve(steps + 1);
	const auto first = ToScreen(_camera, ToCamera(_camera, a.y(), a.x()));
	const auto last = ToScreen(_camera, ToCamera(_camera, b.y(), b.x()));
	const auto chord = last - first;
	const auto size = std::hypot(chord.x(), chord.y());
	// Far places: the arc rises over the Earth. Near places, seen from
	// above, it bows sideways instead, or it would be a straight line.
	const auto side = (size > 0.) && (angle < 0.6)
		? QPointF(chord.y(), -chord.x()) * 0.16 * (1. - angle / 0.6)
		: QPointF();
	auto visible = false;
	for (auto i = 0; i <= steps; ++i) {
		const auto t = i / double(steps);
		const auto at = Between(a, b, angle, t);
		const auto lift = 1. + std::sin(kPi * t) * std::min(angle * 0.22, 0.35);
		auto v = ToCamera(_camera, at.y(), at.x());
		v = { v.x * lift, v.y * lift, v.z * lift };
		const auto behind = (v.z < 0.) && (v.x * v.x + v.y * v.y < 1.);
		const auto point = ToScreen(_camera, v)
			+ side * std::sin(kPi * t);
		points.push_back({ point, !behind });
		visible = visible || (!behind && bounds.contains(point));
	}
	if (!visible) {
		return;
	}
	const auto signal = Hud::Signal();
	const auto base = active ? 0.95 : fresh ? 0.7 : 0.35;
	auto path = QPainterPath();
	auto pen = false;
	for (const auto &point : points) {
		if (!point.shown) {
			pen = false;
		} else if (pen) {
			path.lineTo(point.at);
		} else {
			path.moveTo(point.at);
			pen = true;
		}
	}
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(0, 0, 0, int(90 * base)), active ? 4.5 : 3.));
	p.drawPath(path);
	p.setPen(QPen(WithAlpha(signal, base), active ? 2. : 1.3));
	p.drawPath(path);

	// The file itself: a bright packet with a tail.
	const auto period = fresh ? 2200 : 4200;
	const auto shift = (transfer.id * 977) % period;
	const auto head = ((now - _started + shift) % period) / double(period);
	const auto tail = fresh ? 0.22 : 0.12;
	const auto at = [&](double t) {
		const auto place = std::clamp(t, 0., 1.) * steps;
		const auto i = std::min(int(place), steps - 1);
		const auto part = place - i;
		return Point{
			points[i].at * (1. - part) + points[i + 1].at * part,
			points[i].shown && points[i + 1].shown,
		};
	};
	const auto parts = 14;
	for (auto i = 0; i != parts; ++i) {
		const auto from = at(head - tail * (i + 1) / parts);
		const auto till = at(head - tail * i / parts);
		if (!from.shown || !till.shown) {
			continue;
		}
		const auto light = 1. - i / double(parts);
		p.setPen(QPen(
			QColor(255, 235, 220, int(230 * light * light)),
			(active ? 3.4 : 2.4) * light + 0.6,
			Qt::SolidLine,
			Qt::RoundCap));
		p.drawLine(from.at, till.at);
	}
	const auto front = at(head);
	if (front.shown) {
		p.setPen(Qt::NoPen);
		p.setBrush(WithAlpha(signal, 0.35));
		p.drawEllipse(front.at, 6., 6.);
		p.setBrush(QColor(255, 250, 245));
		p.drawEllipse(front.at, 2.4, 2.4);
	}
	// The packet lands.
	if (head > 0.86 && points.back().shown) {
		const auto wave = (head - 0.86) / 0.14;
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(WithAlpha(signal, 1. - wave), 1.6));
		p.drawEllipse(points.back().at, 4. + wave * 16., 4. + wave * 16.);
	}
}

void Globe::paintPlaces(QPainter &p, crl::time now) {
	struct Spot {
		QPointF at;
		QString label;
		int count = 0;
		bool home = false;
	};
	auto spots = std::vector<Spot>();
	const auto bounds = QRectF(rect()).marginsAdded({ 30., 30., 30., 30. });
	const auto add = [&](const Place &place, bool home) {
		const auto v = ToCamera(_camera, place.point.y(), place.point.x());
		const auto at = ToScreen(_camera, v);
		if (v.z <= 0.02 || !bounds.contains(at)) {
			return;
		}
		const auto label = place.name.isEmpty()
			? place.label
			: place.label.isEmpty()
			? place.name
			: (place.name + u" · "_q + place.label);
		for (auto &spot : spots) {
			const auto delta = spot.at - at;
			if (std::hypot(delta.x(), delta.y()) < 12.) {
				++spot.count;
				spot.home = spot.home || home;
				return;
			}
		}
		spots.push_back({ at, label, 1, home });
	};
	for (const auto &transfer : _activity->transfers()) {
		add(transfer.from, false);
		add(transfer.to, false);
	}
	for (const auto &place : _activity->people()) {
		add(place, false);
	}
	if (const auto &home = _activity->home()) {
		add(*home, true);
	}
	const auto names = (_mode != Mode::Small) || deep() > 0.;
	for (const auto &spot : spots) {
		const auto color = spot.home ? Hud::Ok() : Hud::Signal();
		const auto wave = ((now - _started) % 2000) / 2000.;
		p.setBrush(Qt::NoBrush);
		p.setPen(QPen(WithAlpha(color, 0.8 * (1. - wave)), 1.4));
		p.drawEllipse(spot.at, 4. + wave * 12., 4. + wave * 12.);
		p.setPen(QPen(QColor(255, 255, 255, 230), 1.3));
		p.setBrush(color);
		p.drawEllipse(spot.at, 4., 4.);
		if (names) {
			auto text = spot.home ? u"YOU"_q : spot.label;
			if (spot.count > 1) {
				text += u" · %1"_q.arg(spot.count);
			}
			paintLabel(p, spot.at, text);
		}
	}
}

void Globe::paintLabel(QPainter &p, QPointF at, const QString &text) {
	if (text.isEmpty()) {
		return;
	}
	const auto font = Hud::Tracked(st::gbShellMonoBold, 0.04);
	const auto textWidth = Hud::TextWidth(font, text);
	const auto h = style::ConvertScale(18);
	const auto pad = style::ConvertScale(6);
	auto left = at.x() + 10.;
	if (left + textWidth + 2 * pad > width()) {
		left = at.x() - 10. - textWidth - 2 * pad;
	}
	const auto box = QRect(int(left), int(at.y()) - h / 2, textWidth + 2 * pad, h);
	p.fillRect(box, QColor(4, 7, 10, 190));
	p.setPen(QColor(240, 244, 248));
	Hud::DrawTextIn(p, font, box, text, style::al_center);
}

void Globe::paintList(QPainter &p) {
	_rows.clear();
	if (_mode != Mode::Full || width() < style::ConvertScale(640)) {
		return;
	}
	const auto &list = _activity->transfers();
	const auto pad = style::ConvertScale(12);
	const auto rowHeight = style::ConvertScale(44);
	const auto head = style::ConvertScale(34);
	const auto w = style::ConvertScale(300);
	const auto left = style::ConvertScale(16);
	const auto top = style::ConvertScale(16);
	const auto count = std::min({
		int(list.size()),
		kListRows,
		(height() - top * 2 - head) / rowHeight });
	const auto box = QRect(left, top, w, head + std::max(count, 1) * rowHeight);
	p.fillRect(box, QColor(4, 7, 10, 205));
	Hud::PaintTicks(p, box, Hud::InkDim());
	const auto mono = Hud::Tracked(st::gbShellMono, 0.1);
	const auto title = Hud::Tracked(st::gbShellMonoBold, 0.);
	p.setPen(Hud::InkDim());
	Hud::DrawTextIn(
		p,
		mono,
		QRect(left + pad, top, w - 2 * pad, head),
		u"LIVE TRANSFERS"_q,
		style::al_left);
	if (!count) {
		p.setPen(QColor(200, 206, 212));
		Hud::DrawTextIn(
			p,
			title,
			QRect(left + pad, top + head, w - 2 * pad, rowHeight),
			u"No shared files on the map yet"_q,
			style::al_left);
		return;
	}
	const auto titleMetrics = QFontMetrics(title);
	const auto monoMetrics = QFontMetrics(Hud::Tracked(st::gbShellMono, 0.));
	for (auto i = 0; i != count; ++i) {
		const auto &transfer = list[i];
		const auto row = QRect(left, top + head + i * rowHeight, w, rowHeight);
		if (i == _overRow || (_selected && _selected->id == transfer.id)) {
			p.fillRect(row, QColor(255, 255, 255, 24));
			p.fillRect(row.x(), row.y(), 2, row.height(), Hud::Signal());
		}
		p.setPen(QColor(240, 244, 248));
		Hud::DrawTextIn(
			p,
			title,
			QRect(left + pad, row.y() + 4, w - 2 * pad, rowHeight / 2 - 4),
			titleMetrics.elidedText(transfer.file, Qt::ElideMiddle, w - 2 * pad),
			style::al_left);
		p.setPen(QColor(168, 178, 188));
		const auto route = transfer.from.label
			+ u" → "_q
			+ transfer.to.label
			+ u" · "_q
			+ Downloader::FormatSize(transfer.size)
			+ u" · "_q
			+ Feed::RelativeTime(transfer.date);
		Hud::DrawTextIn(
			p,
			Hud::Tracked(st::gbShellMono, 0.),
			QRect(left + pad, row.y() + rowHeight / 2, w - 2 * pad, rowHeight / 2 - 4),
			monoMetrics.elidedText(route, Qt::ElideRight, w - 2 * pad),
			style::al_left);
		_rows.push_back({ row, transfer });
	}
}

void Globe::paintChrome(QPainter &p) {
	if (_mode == Mode::Small) {
		Hud::PaintTicks(p, rect(), Hud::InkDim());
	}
	for (auto i = 0; i != int(_buttons.size()); ++i) {
		const auto &button = _buttons[i];
		p.fillRect(button.rect, QColor(4, 7, 10, 190));
		p.setBrush(Qt::NoBrush);
		p.setPen(QColor(255, 255, 255, (i == _overButton) ? 160 : 60));
		p.drawRect(button.rect.marginsRemoved({ 0, 0, 1, 1 }));
		p.setPen(QColor(240, 244, 248));
		auto font = st::normalFont->f;
		font.setPixelSize(style::ConvertScale(15));
		Hud::DrawTextIn(p, font, button.rect, button.text, style::al_center);
	}
	if (_mode == Mode::Pick) {
		const auto c = globeCenter();
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(QPen(QColor(0, 0, 0, 160), 4.));
		p.drawEllipse(c, 12., 12.);
		p.setPen(QPen(Hud::Signal(), 2.));
		p.drawEllipse(c, 12., 12.);
		p.drawLine(c - QPointF(20., 0.), c - QPointF(5., 0.));
		p.drawLine(c + QPointF(5., 0.), c + QPointF(20., 0.));
		p.drawLine(c - QPointF(0., 20.), c - QPointF(0., 5.));
		p.drawLine(c + QPointF(0., 5.), c + QPointF(0., 20.));
	}
	// Scale bar and the attribution the imagery asks for.
	const auto font = Hud::Tracked(st::gbStatusFont, 0.);
	const auto line = style::ConvertScale(14);
	const auto pad = style::ConvertScale(6);
	auto text = Tiles::Instance().offline()
		? u"OFFLINE · "_q
		: QString();
	text += (_mode == Mode::Small)
		? u"© Esri, Maxar"_q
		: (u"Imagery © "_q + Tiles::Attribution());
	const auto textWidth = Hud::TextWidth(font, text);
	const auto box = QRect(
		width() - textWidth - 2 * pad,
		height() - line,
		textWidth + 2 * pad,
		line);
	p.fillRect(box, QColor(4, 7, 10, 150));
	p.setPen(QColor(190, 198, 206));
	Hud::DrawTextIn(p, font, box, text, style::al_center);
	if (deep() > 0.3) {
		const auto meters = 6371008.8 / _camera.radius; // per px
		const auto target = meters * style::ConvertScale(70);
		const auto power = std::pow(10., std::floor(std::log10(target)));
		const auto nice = (target / power >= 5.)
			? 5. * power
			: (target / power >= 2.)
			? 2. * power
			: power;
		const auto w = int(nice / meters);
		const auto label = (nice >= 1000.)
			? (QString::number(nice / 1000.) + u" km"_q)
			: (QString::number(nice) + u" m"_q);
		const auto y = height() - pad;
		p.fillRect(pad, y - line - pad, w + 2 * pad, line + pad, QColor(4, 7, 10, 150));
		p.fillRect(2 * pad, y - 3, w, 2, QColor(240, 244, 248));
		p.setPen(QColor(240, 244, 248));
		Hud::DrawTextIn(
			p,
			font,
			QRect(pad, y - line - pad, w + 2 * pad, line),
			label,
			style::al_center);
	}
}

int Globe::buttonAt(QPoint point) const {
	for (auto i = 0; i != int(_buttons.size()); ++i) {
		if (_buttons[i].rect.contains(point)) {
			return i;
		}
	}
	return -1;
}

int Globe::rowAt(QPoint point) const {
	for (auto i = 0; i != int(_rows.size()); ++i) {
		if (_rows[i].rect.contains(point)) {
			return i;
		}
	}
	return -1;
}

void Globe::mouseMoveEvent(QMouseEvent *e) {
	const auto at = e->position();
	if (_dragging) {
		const auto delta = at - _lastMouse;
		const auto now = crl::now();
		const auto passed = std::max(now - _lastMove, crl::time(1));
		_lastMouse = at;
		_lastMove = now;
		_velocity = _velocity * 0.4 + (delta / double(passed)) * 0.6;
		_moved = _moved || !delta.isNull();
		Drag(_camera, delta);
		viewChanged();
		return;
	}
	const auto button = buttonAt(e->pos());
	const auto row = rowAt(e->pos());
	if (_overButton != button || _overRow != row) {
		_overButton = button;
		_overRow = row;
		update();
	}
	setCursor((button >= 0 || row >= 0)
		? Qt::PointingHandCursor
		: Qt::OpenHandCursor);
}

void Globe::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto button = buttonAt(e->pos());
	if (button >= 0) {
		act(_buttons[button].action);
		return;
	}
	const auto row = rowAt(e->pos());
	if (row >= 0) {
		focusOn(Transfer(_rows[row].transfer));
		return;
	}
	touched();
	_targetRadius = _camera.radius;
	_velocity = QPointF();
	_dragging = true;
	_moved = false;
	_lastMouse = e->position();
	_lastMove = crl::now();
	setCursor(Qt::ClosedHandCursor);
	refreshTimer();
}

void Globe::mouseReleaseEvent(QMouseEvent *e) {
	if (!_dragging || e->button() != Qt::LeftButton) {
		return;
	}
	_dragging = false;
	if (crl::now() - _lastMove > 60 || anim::Disabled()) {
		_velocity = QPointF(); // held still before letting go
	}
	setCursor(Qt::OpenHandCursor);
	viewChanged();
}

void Globe::mouseDoubleClickEvent(QMouseEvent *e) {
	if (buttonAt(e->pos()) >= 0) {
		act(_buttons[buttonAt(e->pos())].action);
	} else if (e->button() == Qt::LeftButton && rowAt(e->pos()) < 0) {
		zoomBy(2.5, e->position());
	}
}

void Globe::wheelEvent(QWheelEvent *e) {
	const auto delta = e->angleDelta().y();
	if (delta) {
		zoomBy(std::exp(delta / kMercatorZoomStep), e->position());
	}
	e->accept();
}

void Globe::leaveEventHook(QEvent *e) {
	if (_overButton >= 0 || _overRow >= 0) {
		_overButton = _overRow = -1;
		update();
	}
}

void Globe::showEvent(QShowEvent *e) {
	_frameValid = false;
	refreshTimer();
	RpWidget::showEvent(e);
}

void Globe::hideEvent(QHideEvent *e) {
	_timer.cancel();
	_dragging = false;
	_velocity = QPointF();
	Tiles::Instance().forget(this);
	RpWidget::hideEvent(e);
}

} // namespace GB::Map
