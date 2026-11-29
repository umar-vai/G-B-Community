/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "ui/rp_widget.h"

namespace GB::Feed {

// The status bar across the bottom of the window ("GnB Uplink" design):
// engine states (yt-dlp, ffmpeg, p2pd), total download speed, CPU and
// memory load, the app version, "FX" (effects on/off) and the display
// modes NORMAL / CRT / NVG / FLIR. Updates once a second while visible.
class StatusBar final : public Ui::RpWidget {
public:
	explicit StatusBar(QWidget *parent);

protected:
	void paintEvent(QPaintEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	struct Part {
		QString text;
		int state = 0; // 0 plain, 1 good, 2 bad
	};

	void refresh();
	void refreshEngines();

	[[nodiscard]] int buttonAt(QPoint point) const;

	base::Timer _timer;
	mutable std::vector<QRect> _buttons; // FX, then the four modes
	int _over = -1;
	QRect _update;
	bool _overUpdate = false;
	std::vector<Part> _left;
	std::vector<Part> _right;
	bool _ytDlp = false;
	bool _ffmpeg = false;
	int _ticks = 0;
	uint64 _lastIdle = 0;
	uint64 _lastTotal = 0;
	int _cpu = -1;

};

} // namespace GB::Feed
