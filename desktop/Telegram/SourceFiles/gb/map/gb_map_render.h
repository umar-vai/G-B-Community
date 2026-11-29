/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QPointF>
#include <QtCore/QRect>
#include <QtGui/QImage>

#include <functional>
#include <optional>
#include <vector>

// The globe renderer. Plain Qt, no widgets: one function draws everything
// from the whole Earth down to single streets, so there is no jump between a
// "globe" and a "map". It samples Web Mercator tiles (256 px, XYZ).
namespace GB::Map {

constexpr auto kPi = 3.14159265358979323846;
constexpr auto kTile = 256;
constexpr auto kMaxTileZoom = 18;
constexpr auto kMaxLatitude = 85.05112878;

struct Camera {
	double lat = 23.75; // degrees, the point in the middle of the view
	double lon = 90.4;
	double radius = 100.; // Earth radius in pixels
	QPointF center; // of the globe in the view, pixels
};

// Unit vector of a point in camera space: x right, y up, z to the viewer.
struct Vec3 {
	double x = 0.;
	double y = 0.;
	double z = 0.;
};
[[nodiscard]] Vec3 ToCamera(const Camera &camera, double lat, double lon);
[[nodiscard]] QPointF ToScreen(const Camera &camera, const Vec3 &v);

// (lon, lat) under a pixel, nothing outside of the Earth.
[[nodiscard]] std::optional<QPointF> Unproject(
	const Camera &camera,
	QPointF point);

// Moves the camera like a hand on the globe: the ground follows the mouse.
void Drag(Camera &camera, QPointF delta);

// Changes the radius and keeps the ground under `anchor` in its place.
void ZoomAt(Camera &camera, QPointF anchor, double radius);

[[nodiscard]] double MaxRadius(double lat, double ratio);
[[nodiscard]] double WrapLongitude(double lon);

// Tile level for the camera, `ratio` is the device pixel ratio.
[[nodiscard]] int TileZoom(const Camera &camera, double ratio);

struct TileId {
	int z = 0;
	int x = 0;
	int y = 0;
};

struct Frame {
	QImage image; // premultiplied, transparent outside of the Earth
	std::vector<TileId> wanted; // visible tiles, nearest to the center first
};

// `find` returns a 256x256 RGB32 tile or null. It is called only from the
// calling thread. `root` is a square RGB32 Mercator picture of the whole
// world, shown where no tile is ready. `sunLat`, `sunLon`: where the Sun is
// overhead, `night` 0..1 is how dark the other side gets.
[[nodiscard]] Frame Render(
	Camera camera,
	QSize size,
	double ratio,
	const QImage &root,
	const std::function<const QImage*(TileId)> &find,
	double sunLat,
	double sunLon,
	double night,
	int threads);

// Equirectangular world picture -> square Mercator picture.
[[nodiscard]] QImage ToMercator(const QImage &world, int side);

} // namespace GB::Map
