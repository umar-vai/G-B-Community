/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/downloader/gb_dl_monitor.h"

#include "gb/downloader/gb_dl_common.h"
#include "gb/downloader/gb_dl_manager.h"
#include "gb/shell/gb_engine_log.h"
#include "gb/shell/gb_hud.h"
#include "ui/painter.h"
#include "styles/style_gb.h"

#include <QtCore/QDate>
#include <QtCore/QFileInfo>

namespace GB::Downloader {
namespace {

constexpr auto kBars = 32;
constexpr auto kTick = crl::time(700);

[[nodiscard]] QString FormatBytes(int64 bytes) {
	if (bytes >= int64(1024) * 1024 * 1024) {
		return QString::number(bytes / (1024. * 1024. * 1024.), 'f', 1)
			+ u" GB"_q;
	} else if (bytes >= 1024 * 1024) {
		return QString::number(bytes / (1024. * 1024.), 'f', 1) + u" MB"_q;
	}
	return QString::number(bytes / 1024.) + u" KB"_q;
}

} // namespace

Monitor::Monitor(QWidget *parent)
: RpWidget(parent)
, _timer([=] { tick(); })
, _history(kBars, 0.) {
	auto &manager = Manager::Instance();
	rpl::merge(
		manager.listChanges(),
		manager.itemUpdates() | rpl::to_empty
	) | rpl::on_next([=] {
		refreshTiles();
	}, lifetime());
	EngineLog::Updates() | rpl::on_next([=] {
		if (isVisible()) {
			update();
		}
	}, lifetime());
	refreshTiles();
}

void Monitor::refreshTiles() {
	const auto today = QDate::currentDate();
	_active = 0;
	_today = 0;
	_saved = 0;
	for (const auto item : Manager::Instance().items()) {
		if (CanStop(*item)) {
			++_active;
		}
		if (item->status == Status::Completed) {
			if (item->finished.toLocalTime().date() == today) {
				++_today;
			}
			_saved += item->fileSize
				? item->fileSize
				: QFileInfo(item->resultPath).size();
		}
	}
	update();
}

void Monitor::tick() {
	_speed = Manager::Instance().totals().speed;
	_history.erase(_history.begin());
	_history.push_back(_speed);
	update();
}

void Monitor::showEvent(QShowEvent *e) {
	_timer.callEach(kTick);
	_watch = EngineLog::WatchP2pd();
	RpWidget::showEvent(e);
}

void Monitor::hideEvent(QHideEvent *e) {
	_timer.cancel();
	_watch.destroy();
	RpWidget::hideEvent(e);
}

void Monitor::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(rect(), Hud::Panel());
	Hud::PaintTicks(p, rect(), Hud::Line2());

	const auto pad = st::gbHomePad;
	const auto label = Hud::Tracked(st::gbHomeLabelFont, 0.14);
	const auto paneHeight = st::gbHomePaneHeader;
	const auto w = width();

	// THROUGHPUT header.
	p.setPen(Hud::InkFaint());
	Hud::DrawTextIn(p, label, QRect(pad, 0, w, paneHeight), u"THROUGHPUT"_q, style::al_left);
	Hud::DrawTextIn(
		p,
		label,
		QRect(0, 0, w - pad, paneHeight),
		FormatSpeed(_speed).toUpper(),
		style::al_right);
	p.fillRect(0, paneHeight, w, st::lineWidth, Hud::Line());

	// Bars: the newest one red.
	const auto graphTop = paneHeight + pad;
	const auto graphHeight = st::gbHomeGraphHeight - 2 * pad;
	const auto max = std::max(
		*ranges::max_element(_history),
		1024. * 1024.); // the scale never drops below 1 MB/s
	const auto gapX = st::gbHomeGraphGap;
	const auto inner = w - 2 * pad;
	for (auto i = 0; i != kBars; ++i) {
		const auto left = pad + inner * i / kBars;
		const auto right = pad + inner * (i + 1) / kBars - gapX;
		const auto h = std::max(
			st::gbHomeGraphMin,
			int(graphHeight * _history[i] / max));
		p.fillRect(
			left,
			graphTop + graphHeight - h,
			std::max(right - left, 1),
			h,
			(i == kBars - 1) ? Hud::Signal() : Hud::InkDim());
	}

	// Tiles: ACTIVE / TODAY / SAVED.
	const auto tilesTop = paneHeight + st::gbHomeGraphHeight;
	const auto tileHeight = st::gbHomeTileHeight;
	p.fillRect(0, tilesTop, w, st::lineWidth, Hud::Line());
	const auto tiles = std::array<std::pair<QString, QString>, 3>{ {
		{ u"ACTIVE"_q, QString::number(_active) },
		{ u"TODAY"_q, QString::number(_today) },
		{ u"SAVED"_q, FormatBytes(_saved) },
	} };
	const auto value = QFont(st::gbHomeTileFont->f);
	for (auto i = 0; i != 3; ++i) {
		const auto left = w * i / 3;
		const auto right = w * (i + 1) / 3;
		if (i) {
			p.fillRect(left, tilesTop, st::lineWidth, tileHeight, Hud::Line());
		}
		p.setPen(Hud::InkFaint());
		Hud::DrawTextIn(
			p,
			label,
			QRect(left + pad, tilesTop + st::gbHomeTileLabelTop, right - left, label.pixelSize() + 4),
			tiles[i].first,
			style::al_left);
		p.setPen(Hud::Ink());
		Hud::DrawTextIn(
			p,
			value,
			QRect(left + pad, tilesTop + st::gbHomeTileValueTop, right - left - pad, st::gbHomeTileFont->height),
			tiles[i].second,
			style::al_left);
	}

	// ENGINE LOG.
	const auto logTop = tilesTop + tileHeight;
	p.fillRect(0, logTop, w, st::lineWidth, Hud::Line());
	p.setPen(Hud::InkFaint());
	Hud::DrawTextIn(p, label, QRect(pad, logTop, w, paneHeight), u"ENGINE LOG"_q, style::al_left);
	p.setPen(Hud::Signal());
	Hud::DrawTextIn(p, label, QRect(0, logTop, w - pad, paneHeight), u"● LIVE"_q, style::al_right);
	const auto linesTop = logTop + paneHeight;
	p.fillRect(0, linesTop, w, st::lineWidth, Hud::Line());

	const auto mono = QFont(st::gbHomeLogFont->f);
	const auto metrics = QFontMetrics(mono);
	const auto lineHeight = st::gbHomeLogLine;
	const auto available = height() - linesTop - 2 * st::gbHomeLogPad;
	const auto fits = std::max(available / lineHeight, 0);
	const auto &lines = EngineLog::Lines();
	const auto count = std::min(int(lines.size()), fits);
	// Newest at the bottom, like a terminal.
	auto y = height() - st::gbHomeLogPad - count * lineHeight;
	p.setFont(mono);
	for (auto i = int(lines.size()) - count; i != int(lines.size()); ++i) {
		const auto &line = lines[i];
		const auto text = line.at.toString(u"HH:mm:ss"_q) + ' ' + line.text;
		p.setPen([&] {
			switch (line.level) {
			case EngineLog::Level::Highlight: return Hud::Ink();
			case EngineLog::Level::Good: return Hud::Ok();
			case EngineLog::Level::Warning: return Hud::Warn();
			case EngineLog::Level::Normal: break;
			}
			return Hud::InkDim();
		}());
		p.drawText(
			pad,
			y + (lineHeight - metrics.height()) / 2 + metrics.ascent(),
			metrics.elidedText(text, Qt::ElideRight, w - 2 * pad));
		y += lineHeight;
	}
	if (!count) {
		p.setPen(Hud::InkFaint());
		Hud::DrawTextIn(
			p,
			mono,
			QRect(pad, linesTop + st::gbHomeLogPad, w - 2 * pad, lineHeight),
			u"Waiting for engine output..."_q,
			style::al_left);
	}
}

} // namespace GB::Downloader
