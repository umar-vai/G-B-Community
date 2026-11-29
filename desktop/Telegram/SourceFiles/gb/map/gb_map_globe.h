/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "gb/map/gb_map_activity.h"
#include "gb/map/gb_map_render.h"
#include "base/timer.h"
#include "ui/rp_widget.h"

namespace GB::Map {

// An interactive Earth: from the whole planet down to single streets, with
// the community's file transfers flying between the places.
class Globe final : public Ui::RpWidget {
public:
	enum class Mode {
		Small, // the Feed's side column
		Full, // the map window
		Pick, // the map window, choosing a point
	};

	Globe(QWidget *parent, not_null<Activity*> activity, Mode mode);
	~Globe();

	void flyTo(QPointF lonLat, double radius);
	void focusOn(const Transfer &transfer);
	[[nodiscard]] QPointF middle() const { // lon, lat
		return { _camera.lon, _camera.lat };
	}
	[[nodiscard]] rpl::producer<> expandRequests() const {
		return _expandRequests.events();
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void mouseReleaseEvent(QMouseEvent *e) override;
	void mouseDoubleClickEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	struct Button {
		QRect rect;
		QString text;
		int action = 0;
	};
	struct Flight {
		Camera from;
		Camera to;
		crl::time started = 0;
		crl::time duration = 0;
	};
	struct Row {
		QRect rect;
		Transfer transfer;
	};

	void step();
	void touched();
	void refreshTimer();
	void viewChanged();
	void layoutButtons();
	void zoomBy(double factor, QPointF anchor);
	void act(int action);
	void home();
	[[nodiscard]] double overviewRadius() const;
	[[nodiscard]] double maxRadius() const;
	[[nodiscard]] QPointF globeCenter() const;
	[[nodiscard]] int buttonAt(QPoint point) const;
	[[nodiscard]] int rowAt(QPoint point) const;
	[[nodiscard]] double deep() const; // 0 planet .. 1 street map

	void paintSky(QPainter &p);
	void paintTransfers(QPainter &p, crl::time now);
	void paintArc(
		QPainter &p,
		const Transfer &transfer,
		crl::time now,
		bool active);
	void paintPlaces(QPainter &p, crl::time now);
	void paintLabel(QPainter &p, QPointF at, const QString &text);
	void paintList(QPainter &p);
	void paintChrome(QPainter &p);

	const not_null<Activity*> _activity;
	const Mode _mode;
	Camera _camera;
	QImage _frame;
	bool _frameValid = false;
	base::Timer _timer;
	crl::time _timerDelay = 0;
	crl::time _lastStep = 0;
	crl::time _lastTouch = 0;
	crl::time _started = 0;
	crl::time _wantAt = 0;
	std::vector<TileId> _wanted;
	std::optional<Flight> _flight;
	double _targetRadius = 0.;
	QPointF _zoomAnchor;
	QPointF _velocity; // px per ms after the mouse is released
	QPointF _lastMouse;
	crl::time _lastMove = 0;
	std::vector<Button> _buttons;
	std::vector<Row> _rows;
	std::optional<Transfer> _selected;
	QPointF _mouse;
	int _overButton = -1;
	int _overRow = -1;
	bool _dragging = false;
	bool _moved = false;
	bool _autoRotate = true;
	bool _positioned = false;
	rpl::event_stream<> _expandRequests;

};

} // namespace GB::Map
