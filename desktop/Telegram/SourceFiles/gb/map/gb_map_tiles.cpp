/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/map/gb_map_tiles.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QStandardPaths>
#include <QtCore/QTimer>
#include <QtGui/QPainter>
#include <QtNetwork/QNetworkDiskCache>
#include <QtNetwork/QNetworkReply>

namespace GB::Map {
namespace {

constexpr auto kMaxLoads = 10;
constexpr auto kMaxTiles = 288; // about 72 MB
constexpr auto kDiskCache = qint64(256) * 1024 * 1024;
constexpr auto kRootSide = 1024;
constexpr auto kRetryDelay = crl::time(12 * 1000);
constexpr auto kMaxTileBytes = qint64(1024 * 1024);

// The overlays only start where they carry something readable.
[[nodiscard]] bool LayerUsed(int layer, int zoom) {
	return (layer == 0)
		|| (layer == 1 && zoom >= 9)
		|| (layer == 2 && zoom >= 4);
}

[[nodiscard]] QString LayerUrl(int layer, TileId id) {
	const auto name = (layer == 0)
		? u"World_Imagery"_q
		: (layer == 1)
		? u"Reference/World_Transportation"_q
		: u"Reference/World_Boundaries_and_Places"_q;
	return u"https://server.arcgisonline.com/ArcGIS/rest/services/%1/MapServer"
		"/tile/%2/%3/%4?blankTile=false"_q.arg(
			name,
			QString::number(id.z),
			QString::number(id.y),
			QString::number(id.x));
}

} // namespace

Tiles &Tiles::Instance() {
	static const auto result = new Tiles(); // Lives until the process ends.
	return *result;
}

QString Tiles::Attribution() {
	return u"Esri, Maxar, Earthstar Geographics, OpenStreetMap"_q;
}

Tiles::Tiles()
: _network(std::make_unique<QNetworkAccessManager>()) {
	const auto cache = new QNetworkDiskCache(_network.get());
	cache->setCacheDirectory(QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation) + u"/GB/map"_q);
	cache->setMaximumCacheSize(kDiskCache);
	_network->setCache(cache);
	QObject::connect(qApp, &QCoreApplication::aboutToQuit, this, [=] {
		for (const auto &load : base::take(_loads)) {
			load.reply->disconnect(this);
			load.reply->abort();
		}
		_network = nullptr;
	});
	crl::async([=] {
		auto image = ToMercator(QImage(u":/gb/maps/world.jpg"_q), kRootSide);
		crl::on_main([=, image = std::move(image)]() mutable {
			_root = std::move(image);
			_updated.fire({});
		});
	});
}

Tiles::Key Tiles::KeyOf(TileId id) {
	return (Key(id.z) << 56) | (Key(uint32(id.x)) << 28) | Key(uint32(id.y));
}

TileId Tiles::IdOf(Key key) {
	return {
		int(key >> 56),
		int((key >> 28) & 0xFFFFFFF),
		int(key & 0xFFFFFFF),
	};
}

const QImage *Tiles::find(TileId id) {
	const auto i = _tiles.find(KeyOf(id));
	if (i == end(_tiles) || i->second.image.isNull()) {
		return nullptr;
	}
	i->second.used = ++_counter;
	return &i->second.image;
}

bool Tiles::wanted(Key key) const {
	for (const auto &[who, keys] : _wanted) {
		if (ranges::contains(keys, key)) {
			return true;
		}
	}
	return false;
}

void Tiles::want(const void *who, std::vector<TileId> list) {
	auto keys = std::vector<Key>();
	// A rough picture first: three levels up is far less to load.
	for (const auto &id : list) {
		if (id.z > 3 && !find(id)) {
			const auto parent = KeyOf({ id.z - 3, id.x >> 3, id.y >> 3 });
			if (!ranges::contains(keys, parent)) {
				keys.push_back(parent);
			}
		}
	}
	for (const auto &id : list) {
		keys.push_back(KeyOf(id));
	}
	_wanted[who] = std::move(keys);
	// Drop the loads of places the user already moved away from.
	for (auto i = begin(_loads); i != end(_loads);) {
		if (wanted(i->key)) {
			++i;
			continue;
		}
		const auto reply = i->reply;
		i = _loads.erase(i);
		reply->disconnect(this);
		reply->abort();
		reply->deleteLater();
	}
	pump();
}

void Tiles::forget(const void *who) {
	_wanted.erase(who);
}

void Tiles::pump() {
	if (!_network) {
		return;
	}
	const auto now = crl::now();
	// First the pictures of everything, then roads and names.
	for (const auto overlays : { false, true }) {
		for (const auto &[who, keys] : _wanted) {
			for (const auto key : keys) {
				const auto zoom = IdOf(key).z;
				const auto till = overlays ? int(LayerCount) : 1;
				for (auto l = overlays ? 1 : 0; l != till; ++l) {
					if (int(_loads.size()) >= kMaxLoads) {
						return;
					}
					auto &tile = _tiles[key];
					const auto loading = [&](const Load &load) {
						return (load.key == key) && (load.layer == l);
					};
					if (!(tile.got & (1 << l))
						&& LayerUsed(l, zoom)
						&& tile.retryAt <= now
						&& !ranges::any_of(_loads, loading)) {
						start(key, Layer(l));
					}
				}
			}
		}
	}
}

void Tiles::start(Key key, Layer layer) {
	auto request = QNetworkRequest(QUrl(LayerUrl(layer, IdOf(key))));
	request.setTransferTimeout(15000);
	request.setAttribute(
		QNetworkRequest::CacheLoadControlAttribute,
		QNetworkRequest::PreferCache);
	request.setAttribute(
		QNetworkRequest::CookieLoadControlAttribute,
		QNetworkRequest::Manual);
	request.setAttribute(
		QNetworkRequest::CookieSaveControlAttribute,
		QNetworkRequest::Manual);
	const auto reply = _network->get(request);
	_loads.push_back({ reply, key, layer });
	QObject::connect(reply, &QNetworkReply::finished, this, [=] {
		finished(reply, key, layer);
	});
}

void Tiles::finished(QNetworkReply *reply, Key key, Layer layer) {
	reply->deleteLater();
	_loads.erase(
		ranges::remove(_loads, reply, &Load::reply),
		end(_loads));
	const auto status = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const auto guard = gsl::finally([&] { pump(); });
	auto &tile = _tiles[key];
	if (status == 404) { // No such detail here: the level above is used.
		_failures = 0;
		tile.got |= uchar(1 << layer);
		decoded(key, layer, QImage());
		return;
	} else if (reply->error() != QNetworkReply::NoError
		|| reply->bytesAvailable() > kMaxTileBytes) {
		++_failures;
		tile.retryAt = crl::now() + kRetryDelay;
		QTimer::singleShot(int(kRetryDelay) + 100, this, [=] { pump(); });
		return;
	}
	_failures = 0;
	tile.got |= uchar(1 << layer);
	auto bytes = reply->readAll();
	crl::async([=, bytes = std::move(bytes)] {
		auto image = QImage::fromData(bytes);
		if (image.size() != QSize(kTile, kTile)) {
			image = QImage();
		} else {
			image = std::move(image).convertToFormat((layer == Imagery)
				? QImage::Format_RGB32
				: QImage::Format_ARGB32_Premultiplied);
		}
		crl::on_main([=, image = std::move(image)]() mutable {
			decoded(key, layer, std::move(image));
		});
	});
}

void Tiles::decoded(Key key, Layer layer, QImage image) {
	auto &tile = _tiles[key];
	tile.layers[layer] = std::move(image);
	tile.ready |= uchar(1 << layer);
	tile.used = ++_counter;
	if (tile.layers[Imagery].isNull()) {
		return;
	}
	tile.image = tile.layers[Imagery];
	if (!tile.layers[Roads].isNull() || !tile.layers[Places].isNull()) {
		auto p = QPainter(&tile.image);
		for (const auto l : { Roads, Places }) {
			if (!tile.layers[l].isNull()) {
				p.drawImage(0, 0, tile.layers[l]);
			}
		}
	}
	const auto zoom = IdOf(key).z;
	auto complete = true;
	for (auto l = 0; l != LayerCount; ++l) {
		complete = complete
			&& (!LayerUsed(l, zoom) || (tile.ready & (1 << l)));
	}
	if (complete) {
		for (auto &layer : tile.layers) {
			layer = QImage();
		}
	}
	cleanup();
	_updated.fire({});
}

void Tiles::cleanup() {
	if (int(_tiles.size()) <= kMaxTiles) {
		return;
	}
	auto list = std::vector<std::pair<uint64, Key>>();
	for (const auto &[key, tile] : _tiles) {
		if (!wanted(key)) {
			list.emplace_back(tile.used, key);
		}
	}
	ranges::sort(list);
	const auto remove = std::min(
		int(_tiles.size()) - kMaxTiles * 3 / 4,
		int(list.size()));
	for (auto i = 0; i < remove; ++i) {
		_tiles.erase(list[i].second);
	}
}

} // namespace GB::Map
