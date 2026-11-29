/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/map/gb_map_render.h"

#include <QtCore/QSemaphore>
#include <QtCore/QThreadPool>

#include <algorithm>
#include <cmath>

namespace GB::Map {
namespace {

constexpr auto kCell = 8; // exact projection every 8 px, linear between
constexpr auto kLimb = 0.86; // exact per pixel near the edge of the globe

// Where one cell of the tile window takes its pixels from.
struct Source {
	const uchar *bits = nullptr;
	qsizetype stride = 0;
	int limit = 0; // last pixel index
	qint64 x = 0; // origin, 8 fractional bits
	qint64 y = 0;
	int up = 0;
	int down = 0;
};

struct Node {
	double u = 0.;
	double v = 0.;
	double light = 1.;
	bool limb = false;
};

[[nodiscard]] double Radians(double degrees) {
	return degrees * kPi / 180.;
}

struct Projector {
	Projector(const Camera &camera, double sunLat, double sunLon, double night)
	: radius(camera.radius)
	, cx(camera.center.x())
	, cy(camera.center.y())
	, st(std::sin(Radians(camera.lat)))
	, ct(std::cos(Radians(camera.lat)))
	, lon(Radians(camera.lon))
	, night(night)
	, sun(ToCamera(camera, sunLat, sunLon)) {
	}

	[[nodiscard]] Node at(double px, double py) const {
		auto x = (px - cx) / radius;
		auto y = (cy - py) / radius;
		auto squared = x * x + y * y;
		auto result = Node();
		result.limb = (squared > kLimb);
		if (squared >= 1.) {
			const auto k = 0.999999 / std::sqrt(squared);
			x *= k;
			y *= k;
			squared = x * x + y * y;
		}
		const auto z = std::sqrt(1. - squared);
		const auto sine = std::clamp(y * ct + z * st, -1., 1.);
		const auto east = std::atan2(x, z * ct - y * st);
		result.u = (lon + east) / (2. * kPi) + 0.5;
		const auto limited = std::clamp(sine, -0.99627207622, 0.99627207622);
		result.v = 0.5 - std::atanh(limited) / (2. * kPi);
		if (night > 0.) {
			const auto day = x * sun.x + y * sun.y + z * sun.z;
			const auto lit = std::clamp((day + 0.12) / 0.3, 0., 1.);
			const auto edge = 0.72 + 0.28 * std::min(z * 2.2, 1.);
			const auto dark = 0.5 + 0.5 * lit * lit * (3. - 2. * lit);
			result.light = 1. - night * (1. - dark * edge);
		}
		return result;
	}

	double radius = 0.;
	double cx = 0.;
	double cy = 0.;
	double st = 0.;
	double ct = 0.;
	double lon = 0.;
	double night = 0.;
	Vec3 sun;
};

} // namespace

double WrapLongitude(double lon) {
	return lon - 360. * std::floor((lon + 180.) / 360.);
}

Vec3 ToCamera(const Camera &camera, double lat, double lon) {
	const auto la = Radians(lat);
	const auto lo = Radians(lon - camera.lon);
	const auto st = std::sin(Radians(camera.lat));
	const auto ct = std::cos(Radians(camera.lat));
	const auto x = std::cos(la) * std::sin(lo);
	const auto y = std::sin(la);
	const auto z = std::cos(la) * std::cos(lo);
	return { x, y * ct - z * st, y * st + z * ct };
}

QPointF ToScreen(const Camera &camera, const Vec3 &v) {
	return camera.center + QPointF(v.x, -v.y) * camera.radius;
}

std::optional<QPointF> Unproject(const Camera &camera, QPointF point) {
	const auto x = (point.x() - camera.center.x()) / camera.radius;
	const auto y = (camera.center.y() - point.y()) / camera.radius;
	const auto squared = x * x + y * y;
	if (squared >= 1.) {
		return std::nullopt;
	}
	const auto z = std::sqrt(1. - squared);
	const auto st = std::sin(Radians(camera.lat));
	const auto ct = std::cos(Radians(camera.lat));
	const auto lat = std::asin(std::clamp(y * ct + z * st, -1., 1.));
	const auto east = std::atan2(x, z * ct - y * st);
	return QPointF(
		WrapLongitude(camera.lon + east * 180. / kPi),
		lat * 180. / kPi);
}

void Drag(Camera &camera, QPointF delta) {
	const auto cosine = std::max(std::cos(Radians(camera.lat)), 0.25);
	const auto degrees = 180. / (kPi * camera.radius);
	camera.lon = WrapLongitude(
		camera.lon - delta.x() * degrees / cosine);
	camera.lat = std::clamp(
		camera.lat + delta.y() * degrees,
		-kMaxLatitude,
		kMaxLatitude);
}

void ZoomAt(Camera &camera, QPointF anchor, double radius) {
	const auto before = Unproject(camera, anchor);
	camera.radius = radius;
	if (!before) {
		return;
	}
	// A few steps are enough: every step removes most of what is left.
	for (auto i = 0; i != 3; ++i) {
		const auto v = ToCamera(camera, before->y(), before->x());
		if (v.z < 0.2) {
			return;
		}
		Drag(camera, anchor - ToScreen(camera, v));
	}
}

double MaxRadius(double lat, double ratio) {
	// One imagery pixel of the last level is shown as two pixels at most.
	return double(kTile) * (1 << kMaxTileZoom) * 2.
		/ (2. * kPi * ratio * std::max(std::cos(Radians(lat)), 0.1));
}

int TileZoom(const Camera &camera, double ratio) {
	const auto world = 2. * kPi * camera.radius * ratio
		* std::max(std::cos(Radians(camera.lat)), 0.35);
	return std::clamp(
		int(std::floor(std::log2(std::max(world / kTile, 1.)) + 0.65)),
		0,
		kMaxTileZoom);
}

Frame Render(
		Camera camera,
		QSize size,
		double ratio,
		const QImage &root,
		const std::function<const QImage*(TileId)> &find,
		double sunLat,
		double sunLon,
		double night,
		int threads) {
	auto result = Frame();
	const auto zoom = TileZoom(camera, ratio);
	camera.radius *= ratio;
	camera.center *= ratio;
	const auto full = QSize(
		int(std::ceil(size.width() * ratio)),
		int(std::ceil(size.height() * ratio)));
	result.image = QImage(full, QImage::Format_ARGB32_Premultiplied);
	result.image.setDevicePixelRatio(ratio);
	result.image.fill(0);

	const auto r = camera.radius + 1.;
	const auto area = QRect(QPoint(), full).intersected(QRectF(
		camera.center - QPointF(r, r),
		QSizeF(2. * r, 2. * r)).toAlignedRect());
	if (area.isEmpty() || root.isNull()) {
		return result;
	}

	const auto projector = Projector(camera, sunLat, sunLon, night);
	const auto cols = (area.width() + kCell - 1) / kCell;
	const auto rows = (area.height() + kCell - 1) / kCell;
	auto nodes = std::vector<Node>((cols + 1) * (rows + 1));
	auto minU = 1e9, maxU = -1e9, minV = 1e9, maxV = -1e9;
	for (auto y = 0; y <= rows; ++y) {
		for (auto x = 0; x <= cols; ++x) {
			auto &node = nodes[y * (cols + 1) + x];
			node = projector.at(
				area.x() + x * kCell + 0.5,
				area.y() + y * kCell + 0.5);
			minU = std::min(minU, node.u);
			maxU = std::max(maxU, node.u);
			minV = std::min(minV, node.v);
			maxV = std::max(maxV, node.v);
		}
	}

	// The window of tiles under the view.
	const auto count = 1 << zoom;
	const auto marginU = 1.5 / (double(count) * kTile);
	const auto fromX = int(std::floor((minU - marginU) * count));
	const auto tillX = int(std::floor((maxU + marginU) * count)) + 1;
	const auto fromY = std::clamp(int(std::floor((minV - marginU) * count)), 0, count - 1);
	const auto tillY = std::clamp(int(std::floor((maxV + marginU) * count)), 0, count - 1) + 1;
	const auto width = tillX - fromX;
	const auto height = tillY - fromY;
	auto sources = std::vector<Source>(width * height);
	const auto rootUp = int(std::lround(std::log2(root.width() / double(kTile))));
	const auto middle = projector.at(camera.center.x(), camera.center.y());
	auto order = std::vector<std::pair<double, TileId>>();
	for (auto y = fromY; y != tillY; ++y) {
		for (auto x = fromX; x != tillX; ++x) {
			const auto id = TileId{ zoom, ((x % count) + count) % count, y };
			const auto dx = (x + 0.5) - middle.u * count;
			const auto dy = (y + 0.5) - middle.v * count;
			if (x < fromX + count) {
				order.emplace_back(dx * dx + dy * dy, id);
			}
			auto &source = sources[(y - fromY) * width + (x - fromX)];
			for (auto down = 0; down <= zoom; ++down) {
				const auto image = find({ zoom - down, id.x >> down, id.y >> down });
				if (!image) {
					continue;
				}
				const auto mask = (1 << down) - 1;
				source.bits = image->constBits();
				source.stride = image->bytesPerLine();
				source.limit = kTile - 1;
				source.x = (qint64(id.x & mask) * (kTile << 8)) >> down;
				source.y = (qint64(id.y & mask) * (kTile << 8)) >> down;
				source.down = down;
				break;
			}
			if (!source.bits) {
				source.bits = root.constBits();
				source.stride = root.bytesPerLine();
				source.limit = root.width() - 1;
				source.up = rootUp;
				source.down = zoom;
				source.x = ((qint64(id.x) * (kTile << 8)) << rootUp) >> zoom;
				source.y = ((qint64(id.y) * (kTile << 8)) << rootUp) >> zoom;
			}
		}
	}
	std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) {
		return a.first < b.first;
	});
	for (const auto &[distance, id] : order) {
		result.wanted.push_back(id);
	}

	const auto scale = double(count) * kTile * 256.;
	const auto baseX = double(fromX) * kTile * 256.;
	const auto baseY = double(fromY) * kTile * 256.;
	const auto maxX = qint64(width) * (kTile << 8) - 1;
	const auto maxY = qint64(height) * (kTile << 8) - 1;
	const auto sample = [&](qint64 sx, qint64 sy, int light) -> QRgb {
		sx = std::clamp(sx, qint64(0), maxX);
		sy = std::clamp(sy, qint64(0), maxY);
		const auto &source = sources[(sy >> 16) * width + (sx >> 16)];
		const auto px = source.x + (((sx & 0xFFFF) << source.up) >> source.down) - 128;
		const auto py = source.y + (((sy & 0xFFFF) << source.up) >> source.down) - 128;
		const auto x0 = std::clamp(int(px >> 8), 0, source.limit);
		const auto y0 = std::clamp(int(py >> 8), 0, source.limit);
		const auto x1 = std::min(x0 + 1, source.limit);
		const auto y1 = std::min(y0 + 1, source.limit);
		const auto fx = (px < 0) ? 0U : uint(px & 0xFF);
		const auto fy = (py < 0) ? 0U : uint(py & 0xFF);
		const auto top = reinterpret_cast<const QRgb*>(source.bits + y0 * source.stride);
		const auto bottom = reinterpret_cast<const QRgb*>(source.bits + y1 * source.stride);
		const auto mix = [](QRgb a, QRgb b, uint f) {
			const auto rb = ((a & 0xFF00FFU) * (256 - f) + (b & 0xFF00FFU) * f) >> 8;
			const auto g = ((a & 0x00FF00U) * (256 - f) + (b & 0x00FF00U) * f) >> 8;
			return (rb & 0xFF00FFU) | (g & 0x00FF00U);
		};
		auto color = mix(
			mix(top[x0], top[x1], fx),
			mix(bottom[x0], bottom[x1], fx),
			fy);
		if (light < 256) {
			color = ((((color & 0xFF00FFU) * light) >> 8) & 0xFF00FFU)
				| ((((color & 0x00FF00U) * light) >> 8) & 0x00FF00U);
		}
		return color | 0xFF000000U;
	};

	const auto bits = result.image.bits();
	const auto stride = result.image.bytesPerLine();
	const auto paintRows = [&](int fromRow, int tillRow) {
		for (auto row = fromRow; row != tillRow; ++row) {
			const auto y0 = area.y() + row * kCell;
			const auto h = std::min(kCell, area.y() + area.height() - y0);
			for (auto col = 0; col != cols; ++col) {
				const auto x0 = area.x() + col * kCell;
				const auto w = std::min(kCell, area.x() + area.width() - x0);
				const auto &a = nodes[row * (cols + 1) + col];
				const auto &b = nodes[row * (cols + 1) + col + 1];
				const auto &c = nodes[(row + 1) * (cols + 1) + col];
				const auto &d = nodes[(row + 1) * (cols + 1) + col + 1];
				const auto jump = std::max({ a.u, b.u, c.u, d.u })
					- std::min({ a.u, b.u, c.u, d.u });
				const auto limb = a.limb || b.limb || c.limb || d.limb;
				for (auto j = 0; j != h; ++j) {
					auto to = reinterpret_cast<QRgb*>(bits + (y0 + j) * stride) + x0;
					if (limb || jump > 0.1) {
						for (auto i = 0; i != w; ++i, ++to) {
							const auto px = x0 + i + 0.5, py = y0 + j + 0.5;
							const auto dx = px - projector.cx, dy = py - projector.cy;
							const auto inside = projector.radius
								- std::sqrt(dx * dx + dy * dy) + 0.5;
							if (inside <= 0.) {
								continue;
							}
							const auto node = projector.at(px, py);
							const auto color = sample(
								qint64(node.u * scale - baseX),
								qint64(node.v * scale - baseY),
								int(node.light * 256.));
							*to = (inside >= 1.)
								? color
								: qPremultiply((color & 0xFFFFFFU)
									| (uint(inside * 255.) << 24));
						}
						continue;
					}
					const auto t = j / double(kCell);
					const auto lu = a.u + (c.u - a.u) * t;
					const auto ru = b.u + (d.u - b.u) * t;
					const auto lv = a.v + (c.v - a.v) * t;
					const auto rv = b.v + (d.v - b.v) * t;
					const auto light = int(256. * 0.25
						* (a.light + b.light + c.light + d.light));
					const auto smooth = (light < 254) || night > 0.;
					const auto ll = a.light + (c.light - a.light) * t;
					const auto rl = b.light + (d.light - b.light) * t;
					auto sx = qint64(lu * scale - baseX);
					auto sy = qint64(lv * scale - baseY);
					const auto stepX = qint64((ru - lu) * scale / kCell);
					const auto stepY = qint64((rv - lv) * scale / kCell);
					for (auto i = 0; i != w; ++i, ++to) {
						*to = sample(sx, sy, smooth
							? int(256. * (ll + (rl - ll) * i / kCell))
							: 256);
						sx += stepX;
						sy += stepY;
					}
				}
			}
		}
	};
	const auto parts = std::clamp(
		std::min(threads, area.width() * area.height() / 40000),
		1,
		std::max(rows, 1));
	auto done = QSemaphore();
	for (auto i = 1; i < parts; ++i) {
		QThreadPool::globalInstance()->start([&, i] {
			paintRows(rows * i / parts, rows * (i + 1) / parts);
			done.release();
		});
	}
	paintRows(0, rows / parts);
	done.acquire(parts - 1);
	return result;
}

QImage ToMercator(const QImage &world, int side) {
	const auto source = world.convertToFormat(QImage::Format_RGB32).scaled(
		side,
		side / 2,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation);
	if (source.isNull()) {
		return {};
	}
	auto result = QImage(side, side, QImage::Format_RGB32);
	for (auto y = 0; y != side; ++y) {
		const auto v = (y + 0.5) / side;
		const auto lat = std::atan(std::sinh(kPi * (1. - 2. * v)));
		const auto row = std::clamp(
			int((0.5 - lat / kPi) * source.height()),
			0,
			source.height() - 1);
		memcpy(result.scanLine(y), source.constScanLine(row), side * 4);
	}
	return result;
}

} // namespace GB::Map
