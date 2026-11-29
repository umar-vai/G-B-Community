/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "ui/rp_widget.h"

namespace GB::Feed {

// Shows the division or the profile's permitted geographic coordinates.
class MapCover final : public Ui::RpWidget {
public:
	struct Location {
		QString division; // "dhaka", ... (empty: not chosen yet)
		QString area;     // shown area, empty when hidden
		std::optional<QPointF> exact; // lon, lat when shared
	};

	MapCover(QWidget *parent, Location location, QStringList hud);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	void paintStatic();
	[[nodiscard]] QPointF marker() const;

	Location _location;
	QStringList _hud; // top-left, top-right, bottom-left, bottom-right
	QImage _cache;
	QPointF _marker;
	bool _hasMarker = false;
	base::Timer _pulse;
	crl::time _started = 0;

};

// Division centres (lon, lat) used by the cover and the header telemetry.
[[nodiscard]] std::optional<QPointF> DivisionCenter(const QString &division);
[[nodiscard]] QString DivisionAt(QPointF lonLat);

} // namespace GB::Feed
