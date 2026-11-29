/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_cover.h"

#include "gb/shell/gb_hud.h"
#include "ui/painter.h"
#include "styles/style_gb.h"

#include <QtGui/QPainterPath>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtGui/QPolygonF>
#include <cmath>

namespace GB::Feed {
namespace {

constexpr auto kPi = 3.14159265358979;
constexpr auto kTilt = 18. * kPi / 180.;
constexpr auto kPulsePeriod = crl::time(2200);
constexpr auto kPulseFrame = crl::time(50);

struct Division {
	const char *key;
	double lon;
	double lat;
};
constexpr auto kDivisions = std::array<Division, 8>{ {
	{ "dhaka", 90.41, 23.81 },
	{ "chattogram", 91.83, 22.36 },
	{ "rajshahi", 88.60, 24.37 },
	{ "khulna", 89.55, 22.85 },
	{ "barishal", 90.35, 22.70 },
	{ "sylhet", 91.87, 24.90 },
	{ "rangpur", 89.25, 25.75 },
	{ "mymensingh", 90.40, 24.75 },
} };

[[nodiscard]] std::array<double, 3> Vec(double lat, double lon) {
	const auto la = lat * kPi / 180., lo = lon * kPi / 180.;
	return { std::cos(la) * std::sin(lo), std::sin(la), std::cos(la) * std::cos(lo) };
}

[[nodiscard]] std::array<double, 3> Project(
		const std::array<double, 3> &v,
		double rotation) {
	const auto cr = std::cos(rotation), sr = std::sin(rotation);
	const auto x = v[0] * cr + v[2] * sr;
	const auto z1 = -v[0] * sr + v[2] * cr;
	const auto y = v[1] * std::cos(kTilt) - z1 * std::sin(kTilt);
	const auto z = v[1] * std::sin(kTilt) + z1 * std::cos(kTilt);
	return { x, y, z };
}

[[nodiscard]] QColor Alpha(QColor color, double alpha) {
	color.setAlphaF(std::clamp(alpha, 0., 1.));
	return color;
}

} // namespace

std::optional<QPointF> DivisionCenter(const QString &division) {
	const auto key = division.toLower().toLatin1();
	for (const auto &d : kDivisions) {
		if (key == d.key) {
			return QPointF(d.lon, d.lat);
		}
	}
	return std::nullopt;
}

QString DivisionAt(QPointF lonLat) {
	struct Region {
		QString name;
		std::vector<std::vector<QPolygonF>> polygons;
	};
	static const auto regions = [] {
		auto file = QFile(u":/gb/maps/divisions.json"_q);
		auto result = std::vector<Region>();
		if (!file.open(QIODevice::ReadOnly)) {
			return result;
		}
		const auto data = QJsonDocument::fromJson(file.readAll()).object();
		for (auto i = data.begin(); i != data.end(); ++i) {
			auto region = Region{ i.key() };
			for (const auto polygon : i.value().toArray()) {
				auto rings = std::vector<QPolygonF>();
				for (const auto ring : polygon.toArray()) {
					auto points = QPolygonF();
					for (const auto item : ring.toArray()) {
						const auto pair = item.toArray();
						points.push_back(QPointF(pair[0].toDouble(), pair[1].toDouble()));
					}
					rings.push_back(std::move(points));
				}
				region.polygons.push_back(std::move(rings));
			}
			result.push_back(std::move(region));
		}
		return result;
	}();
	for (const auto &region : regions) {
		for (const auto &rings : region.polygons) {
			auto inside = false;
			for (const auto &ring : rings) {
				inside ^= ring.containsPoint(lonLat, Qt::OddEvenFill);
			}
			if (inside) {
				return region.name;
			}
		}
	}
	return {};
}

MapCover::MapCover(QWidget *parent, Location location, QStringList hud)
: RpWidget(parent)
, _location(std::move(location))
, _hud(std::move(hud))
, _pulse([=] { update(QRect(_marker.toPoint(), QSize()).marginsAdded({ 60, 60, 60, 60 })); })
, _started(crl::now()) {
	while (_hud.size() < 4) {
		_hud.push_back(QString());
	}
	resize(width(), st::gbCoverHeight);
}

QPointF MapCover::marker() const {
	if (_location.exact) {
		return *_location.exact;
	} else if (const auto center = DivisionCenter(_location.division)) {
		return *center;
	}
	return QPointF(90.41, 23.81); // Initial map view, without a marker.
}

void MapCover::resizeEvent(QResizeEvent *e) {
	_cache = QImage();
}

void MapCover::showEvent(QShowEvent *e) {
	_pulse.callEach(kPulseFrame);
	RpWidget::showEvent(e);
}

void MapCover::hideEvent(QHideEvent *e) {
	_pulse.cancel();
	RpWidget::hideEvent(e);
}

void MapCover::paintStatic() {
	const auto ratio = devicePixelRatioF();
	_cache = QImage(size() * ratio, QImage::Format_ARGB32_Premultiplied);
	_cache.setDevicePixelRatio(ratio);
	_cache.fill(QColor(0, 0, 0));
	auto p = QPainter(&_cache);
	auto hq = PainterHighQualityEnabler(p);
	const auto w = double(width()), h = double(height());
	const auto ink = Hud::Ink();
	const auto signal = Hud::Signal();
	const auto home = marker();

	const auto local = home.x() >= 87.9 && home.x() <= 92.8
		&& home.y() >= 20.5 && home.y() <= 26.8;
	const auto lon0 = local ? 87.9 : -180., lon1 = local ? 92.8 : 180.;
	const auto lat0 = local ? 20.5 : -90., lat1 = local ? 26.8 : 90.;
	const auto mh = h - 40.;
	const auto mw = std::min(w * 0.53, mh * (lon1 - lon0) / (lat1 - lat0));
	const auto mx = w - mw - 24.;
	const auto my = 20.;
	const auto X = [&](double lon) { return mx + (lon - lon0) / (lon1 - lon0) * mw; };
	const auto Y = [&](double lat) { return my + (lat1 - lat) / (lat1 - lat0) * mh; };
	static const auto bd = QImage(u":/gb/maps/bangladesh.jpg"_q);
	static const auto world = QImage(u":/gb/maps/world.jpg"_q);
	p.drawImage(QRectF(mx, my, mw, mh), local ? bd : world);
	const auto hx = X(home.x()), hy = Y(home.y());
	_marker = QPointF(hx, hy);
	_hasMarker = _location.exact.has_value() || DivisionCenter(_location.division).has_value();
	auto mono = QFont(st::gbHomeLogFont->f);
	mono.setPixelSize(9);
	p.setFont(mono);
	p.setPen(Alpha(ink, 0.6));
	p.drawText(QPointF(mx, my + mh + 12), local
		? u"NASA BLUE MARBLE / GEOBOUNDARIES"_q
		: u"NASA BLUE MARBLE / NATURAL EARTH"_q);

	if (_hasMarker) {

		// Bracket marker.
		const auto b = 14.;
		p.setPen(QPen(signal, 1.));
		auto bracket = QPainterPath();
		bracket.moveTo(hx - b, hy - b + 5); bracket.lineTo(hx - b, hy - b); bracket.lineTo(hx - b + 5, hy - b);
		bracket.moveTo(hx + b - 5, hy - b); bracket.lineTo(hx + b, hy - b); bracket.lineTo(hx + b, hy - b + 5);
		bracket.moveTo(hx - b, hy + b - 5); bracket.lineTo(hx - b, hy + b); bracket.lineTo(hx - b + 5, hy + b);
		bracket.moveTo(hx + b - 5, hy + b); bracket.lineTo(hx + b, hy + b); bracket.lineTo(hx + b, hy + b - 5);
		p.drawPath(bracket);
		const auto lx = std::max(16., hx - 150.);
		p.setPen(Alpha(signal, 0.8));
		p.drawLine(QPointF(hx - b, hy), QPointF(lx + 118, hy));
		auto title = QFont(st::gbShellDisplay->f);
		title.setPixelSize(12);
		p.setFont(title);
		p.setPen(ink);
		const auto label = _location.exact && !_location.area.isEmpty()
			? _location.area.toUpper()
			: _location.division.isEmpty()
			? u"DEVICE LOCATION"_q
			: _location.division.toUpper() + u" DIVISION"_q;
		p.drawText(QPointF(lx, hy - 6), label);
		p.setFont(mono);
		p.setPen(Alpha(ink, 0.8));
		p.drawText(QPointF(lx, hy + 12), _location.exact
			? u"%1, %2"_q.arg(home.y(), 0, 'f', 3).arg(home.x(), 0, 'f', 3)
			: u"DIVISION CENTRE"_q);
	}

	// Small globe on the left, turned to face Bangladesh.
	const auto R = std::min(h * 0.36, w * 0.14);
	const auto cx = R + 28., cy = h / 2. + 6.;
	const auto rotation = -home.x() * kPi / 180.;
	p.setBrush(Qt::NoBrush);
	p.setPen(Alpha(ink, 0.18));
	p.drawEllipse(QPointF(cx, cy), R, R);
	const auto golden = kPi * (3. - std::sqrt(5.));
	p.setPen(Qt::NoPen);
	for (auto i = 0; i != 900; ++i) {
		const auto y = 1. - (i / 899.) * 2.;
		const auto r = std::sqrt(1. - y * y);
		const auto t = golden * i;
		const auto v = Project({ std::cos(t) * r, y, std::sin(t) * r }, rotation);
		if (v[2] < 0) {
			continue;
		}
		p.setBrush(Alpha(ink, 0.08 + v[2] * 0.4));
		p.drawRect(QRectF(cx + v[0] * R, cy - v[1] * R, 1.1, 1.1));
	}
	p.setBrush(Qt::NoBrush);
	p.setPen(Alpha(ink, 0.08));
	for (auto lat = -60; lat <= 60; lat += 30) {
		auto path = QPainterPath();
		auto started = false;
		for (auto lo = -180; lo <= 180; lo += 8) {
			const auto v = Project(Vec(lat, lo), rotation);
			if (v[2] < 0) {
				started = false;
				continue;
			}
			const auto pt = QPointF(cx + v[0] * R, cy - v[1] * R);
			started ? path.lineTo(pt) : path.moveTo(pt);
			started = true;
		}
		p.drawPath(path);
	}
	const auto dot = Project(Vec(home.y(), home.x()), rotation);
	const auto dotPoint = QPointF(cx + dot[0] * R, cy - dot[1] * R);
	if (_hasMarker) {
		p.fillRect(QRectF(dotPoint.x() - 2.5, dotPoint.y() - 2.5, 5, 5), signal);
	}
	// Zoom lines from the globe dot to the map box.
	p.setPen(Alpha(signal, 0.22));
	p.drawLine(dotPoint, QPointF(mx - 6, my));
	p.drawLine(dotPoint, QPointF(mx - 6, my + mh));
	mono.setPixelSize(9);
	p.setFont(mono);
	p.setPen(Alpha(ink, 0.45));
	p.drawText(QPointF(cx - R, cy + R + 16), u"BANGLADESH · ASIA"_q);

	// HUD lines.
	const auto hud = Hud::Tracked(st::gbHomeLabelFont, 0.14);
	p.setPen(Hud::InkDim());
	const auto pad = 16;
	const auto line = 14;
	Hud::DrawTextIn(p, hud, QRect(pad, 12, width() - 2 * pad, line), _hud[0], style::al_left);
	Hud::DrawTextIn(p, hud, QRect(pad, 12, width() - 2 * pad, line), _hud[1], style::al_right);
	Hud::DrawTextIn(p, hud, QRect(pad, height() - 12 - line, width() - 2 * pad, line), _hud[2], style::al_left);
	Hud::DrawTextIn(p, hud, QRect(pad, height() - 12 - line, width() - 2 * pad, line), _hud[3], style::al_right);
}

void MapCover::paintEvent(QPaintEvent *e) {
	if (_cache.isNull() && width() > 0 && height() > 0) {
		paintStatic();
	}
	auto p = QPainter(this);
	p.drawImage(0, 0, _cache);
	p.setPen(Hud::Line());
	p.setBrush(Qt::NoBrush);
	p.drawRect(rect().marginsRemoved({ 0, 0, 1, 1 }));

	if (!_hasMarker) {
		return;
	}
	// The pulse ring around the marker.
	const auto phase = ((crl::now() - _started) % kPulsePeriod)
		/ double(kPulsePeriod);
	auto hq = PainterHighQualityEnabler(p);
	auto ring = Hud::Signal();
	ring.setAlphaF(1. - phase);
	p.setPen(QPen(ring, 1.));
	const auto radius = 5. * (1. + 4. * phase);
	p.drawEllipse(_marker, radius, radius);
}

} // namespace GB::Feed
