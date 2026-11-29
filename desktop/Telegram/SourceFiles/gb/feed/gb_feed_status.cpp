/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_status.h"

#include "gb/downloader/gb_dl_common.h"
#include "gb/downloader/gb_dl_manager.h"
#include "gb/downloader/gb_dl_settings.h"
#include "gb/transfers/gb_tr_daemon.h"
#include "gb/shell/gb_effects.h"
#include "gb/shell/gb_hud.h"
#include "gb/gb_version.h"
#include "gb/updates/gb_updates.h"
#include "ui/painter.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>

#ifdef Q_OS_WIN
#include <windows.h>
#endif // Q_OS_WIN

namespace GB::Feed {
namespace {

constexpr auto kTick = crl::time(1000);
constexpr auto kEngineCheckTicks = 15; // look for yt-dlp / ffmpeg every 15 s

} // namespace

StatusBar::StatusBar(QWidget *parent)
: RpWidget(parent)
, _timer([=] { refresh(); }) {
	resize(width(), st::gbStatusHeight);
	setMouseTracking(true);
	rpl::merge(
		Effects::ModeValue() | rpl::to_empty,
		Effects::EnabledValue() | rpl::to_empty
	) | rpl::on_next([=] {
		update();
	}, lifetime());
	Updates::ReadyValue() | rpl::on_next([=] {
		update();
	}, lifetime());
	refreshEngines();
	refresh();
}

void StatusBar::refreshEngines() {
	const auto &settings = Downloader::Manager::Instance().settings();
	_ytDlp = !Downloader::FindYtDlp(settings).isEmpty();
	_ffmpeg = !Downloader::FindFfmpeg(settings).isEmpty();
}

void StatusBar::refresh() {
	if (++_ticks % kEngineCheckTicks == 0) {
		refreshEngines();
	}
	_left.clear();
	_right.clear();
	_left.push_back({ u"YT-DLP"_q, _ytDlp ? 1 : 2 });
	_left.push_back({ u"FFMPEG"_q, _ffmpeg ? 1 : 2 });

	const auto &status = Transfers::Daemon::Instance().status();
	using Engine = Transfers::EngineState;
	const auto p2pd = (status.engine == Engine::Running)
		? (status.lanAddrs.isEmpty()
			? u"P2PD READY"_q
			: u"P2PD LAN READY"_q)
		: (status.engine == Engine::Starting)
		? u"P2PD STARTING"_q
		: u"P2PD OFF"_q;
	_left.push_back({ p2pd, (status.engine == Engine::Running) ? 1 : 2 });

	const auto totals = Downloader::Manager::Instance().totals();
	_left.push_back({
		(totals.speed > 0.)
			? (u"DOWN "_q + Downloader::FormatSpeed(totals.speed).toUpper())
			: u"DOWN IDLE"_q,
		0,
	});
	if (totals.downloading > 0) {
		_left.push_back({ QString::number(totals.downloading) + u" ACTIVE"_q, 0 });
	}

#ifdef Q_OS_WIN
	auto idle = FILETIME(), kernel = FILETIME(), user = FILETIME();
	if (GetSystemTimes(&idle, &kernel, &user)) {
		const auto value = [](const FILETIME &t) {
			return (uint64(t.dwHighDateTime) << 32) | t.dwLowDateTime;
		};
		const auto i = value(idle);
		const auto total = value(kernel) + value(user);
		if (_lastTotal && total > _lastTotal) {
			const auto busy = (total - _lastTotal) - (i - _lastIdle);
			_cpu = int(100 * busy / (total - _lastTotal));
		}
		_lastIdle = i;
		_lastTotal = total;
	}
	auto memory = MEMORYSTATUSEX();
	memory.dwLength = sizeof(memory);
	if (_cpu >= 0) {
		_left.push_back({ u"CPU %1%"_q.arg(_cpu), 0 });
	}
	if (GlobalMemoryStatusEx(&memory)) {
		_left.push_back({ u"MEM %1%"_q.arg(int(memory.dwMemoryLoad)), 0 });
	}
#endif // Q_OS_WIN
	_right.push_back({
		u"G&B "_q + QString::fromLatin1(kVersionString) + u" · UPLINK"_q,
		0,
	});
	update();
}

void StatusBar::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(rect(), Hud::Void());
	p.fillRect(0, 0, width(), st::lineWidth, Hud::Line());

	const auto font = Hud::Tracked(st::gbStatusFont, 0.08);
	const auto buttonFont = Hud::Tracked(st::gbStatusButtonFont, 0.1);
	const auto skip = st::gbStatusSkip;
	const auto dot = st::gbStatusDot;
	const auto colorOf = [](int state) {
		return (state == 1)
			? Hud::Ok()
			: (state == 2)
			? Hud::Signal()
			: Hud::InkFaint();
	};

	// Right side: FX, the four modes, then the version label before them.
	const auto modes = std::array{
		Effects::Mode::Normal,
		Effects::Mode::Crt,
		Effects::Mode::Nvg,
		Effects::Mode::Flir,
	};
	auto labels = std::vector<QString>{
		Effects::Enabled() ? u"FX ON"_q : u"FX OFF"_q,
	};
	for (const auto mode : modes) {
		labels.push_back(Effects::ModeName(mode));
	}
	_buttons.resize(labels.size());
	const auto bh = st::gbStatusButtonHeight;
	const auto by = (height() - bh) / 2;
	auto right = width() - skip;
	for (auto i = int(labels.size()); i != 0;) {
		--i;
		const auto w = Hud::TextWidth(buttonFont, labels[i])
			+ 2 * st::gbStatusButtonPad;
		right -= w;
		_buttons[i] = QRect(right, by, w, bh);
		right -= (i == 1) ? skip : st::gbStatusButtonSkip;
	}
	for (auto i = 0; i != int(labels.size()); ++i) {
		const auto pressed = (i == 0)
			? Effects::Enabled()
			: (Effects::CurrentMode() == modes[i - 1]);
		const auto rect = _buttons[i];
		if (pressed) {
			p.setPen(Hud::Line2());
			p.setBrush(Qt::NoBrush);
			p.drawRect(rect.marginsRemoved({ 0, 0, 1, 1 }));
		}
		p.setPen((pressed || _over == i) ? Hud::Ink() : Hud::InkFaint());
		Hud::DrawTextIn(p, buttonFont, rect, labels[i], style::al_center);
	}
	right -= skip;

	// A downloaded update: one red button, on every page.
	_update = QRect();
	if (Updates::Ready()) {
		const auto text = u"UPDATE TO "_q + Updates::ReadyVersion();
		const auto w = Hud::TextWidth(buttonFont, text)
			+ 4 * st::gbStatusButtonPad;
		right -= w;
		_update = QRect(right, by, w, bh);
		p.fillRect(_update, Hud::Signal());
		p.setPen(QColor(255, 255, 255));
		Hud::DrawTextIn(p, buttonFont, _update, text, style::al_center);
		right -= skip;
	}

	auto x = skip;
	for (const auto &part : _left) {
		const auto w = Hud::TextWidth(font, part.text);
		if (x + w > right) {
			break;
		}
		if (part.state) {
			p.setPen(Qt::NoPen);
			p.setBrush(colorOf(part.state));
			p.drawRect(x, (height() - dot) / 2, dot, dot);
			x += dot + dot;
		}
		p.setPen(Hud::InkFaint());
		Hud::DrawTextIn(p, font, QRect(x, 0, w, height()), part.text, style::al_left);
		x += w + skip * 2;
	}
	for (auto i = int(_right.size()); i != 0;) {
		const auto &part = _right[--i];
		const auto w = Hud::TextWidth(font, part.text);
		if (right - w < x) {
			break; // no room: the left side wins
		}
		right -= w;
		p.setPen(Hud::InkFaint());
		Hud::DrawTextIn(p, font, QRect(right, 0, w, height()), part.text, style::al_left);
		right -= skip * 2;
	}
}

int StatusBar::buttonAt(QPoint point) const {
	for (auto i = 0; i != int(_buttons.size()); ++i) {
		if (_buttons[i].contains(point)) {
			return i;
		}
	}
	return -1;
}

void StatusBar::mouseMoveEvent(QMouseEvent *e) {
	const auto over = buttonAt(e->pos());
	const auto overUpdate = _update.contains(e->pos());
	if (_over != over || _overUpdate != overUpdate) {
		_over = over;
		_overUpdate = overUpdate;
		setCursor((over >= 0 || overUpdate) ? style::cur_pointer : style::cur_default);
		update();
	}
}

void StatusBar::leaveEventHook(QEvent *e) {
	if (_over >= 0) {
		_over = -1;
		setCursor(style::cur_default);
		update();
	}
}

void StatusBar::mousePressEvent(QMouseEvent *e) {
	if (_update.contains(e->pos())) {
		Updates::Install();
		return;
	}
	const auto index = buttonAt(e->pos());
	if (index == 0) {
		Effects::SetEnabled(!Effects::Enabled());
	} else if (index > 0) {
		Effects::SetMode(Effects::Mode(index - 1));
	}
}

void StatusBar::showEvent(QShowEvent *e) {
	_timer.callEach(kTick);
	RpWidget::showEvent(e);
}

void StatusBar::hideEvent(QHideEvent *e) {
	_timer.cancel();
	RpWidget::hideEvent(e);
}

} // namespace GB::Feed
