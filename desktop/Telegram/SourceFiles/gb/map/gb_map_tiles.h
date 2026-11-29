/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "gb/map/gb_map_render.h"

#include <QtCore/QObject>
#include <QtNetwork/QNetworkAccessManager>

namespace GB::Map {

// Satellite tiles with roads and place names on top, shared by every globe
// in the app. Decoding happens off the main thread; tiles live in a bounded
// memory cache and in an on-disk cache that also works without internet.
class Tiles final : public QObject {
public:
	[[nodiscard]] static Tiles &Instance();

	[[nodiscard]] const QImage *find(TileId id);
	[[nodiscard]] const QImage &root() const {
		return _root;
	}

	// The tiles a globe needs now. Older requests that nobody needs any
	// more are cancelled, so moving the map never builds up a queue.
	void want(const void *who, std::vector<TileId> list);
	void forget(const void *who);

	[[nodiscard]] rpl::producer<> updated() const {
		return _updated.events();
	}
	[[nodiscard]] bool offline() const {
		return _failures > 3;
	}
	[[nodiscard]] static QString Attribution();

private:
	using Key = uint64;

	enum Layer {
		Imagery,
		Roads,
		Places,
		LayerCount,
	};

	struct Tile {
		QImage image;
		QImage layers[LayerCount];
		uchar got = 0; // layers that arrived or do not exist
		uchar ready = 0; // the same, but decoded too
		uint64 used = 0;
		crl::time retryAt = 0;
	};
	struct Load {
		QNetworkReply *reply = nullptr;
		Key key = 0;
		Layer layer = Imagery;
	};

	Tiles();

	[[nodiscard]] static Key KeyOf(TileId id);
	[[nodiscard]] static TileId IdOf(Key key);
	void pump();
	void start(Key key, Layer layer);
	void finished(QNetworkReply *reply, Key key, Layer layer);
	void decoded(Key key, Layer layer, QImage image);
	void cleanup();
	[[nodiscard]] bool wanted(Key key) const;

	std::unique_ptr<QNetworkAccessManager> _network;
	std::map<Key, Tile> _tiles;
	std::vector<Load> _loads;
	std::map<const void*, std::vector<Key>> _wanted;
	rpl::event_stream<> _updated;
	QImage _root;
	uint64 _counter = 0;
	int _failures = 0;

};

} // namespace GB::Map
