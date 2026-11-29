/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/timer.h"
#include "ui/rp_widget.h"

namespace GB::Downloader {

// The panel beside the Home task list ("GnB Uplink"): THROUGHPUT with a
// bar graph of the real total download speed (one bar per 0.7 s), tiles
// ACTIVE / TODAY / SAVED, and the live ENGINE LOG (yt-dlp, ffmpeg, p2pd).
// Ticks and repaints only while it is visible.
class Monitor final : public Ui::RpWidget {
public:
	explicit Monitor(QWidget *parent);

protected:
	void paintEvent(QPaintEvent *e) override;
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

private:
	void tick();
	void refreshTiles();

	base::Timer _timer;
	std::vector<float64> _history;
	float64 _speed = 0.;
	int _active = 0;
	int _today = 0;
	int64 _saved = 0;
	rpl::lifetime _watch;

};

} // namespace GB::Downloader
