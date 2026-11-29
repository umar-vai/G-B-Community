/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_effects.h"

#include "base/timer.h"
#include "ui/rp_widget.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QStandardPaths>
#include <QtCore/QThread>
#include <QtGui/QPainter>
#include <QtGui/QRadialGradient>
#include <QtGui/QLinearGradient>
#include <QtGui/QWindow>

namespace GB::Effects {
namespace {

constexpr auto kSweepPeriod = crl::time(7000);
constexpr auto kSweepFrame = crl::time(50); // 20 fps for a 3.5% band
constexpr auto kSweepHeight = 120;

struct State {
	rpl::variable<Mode> mode = Mode::Normal;
	rpl::variable<bool> enabled = true;
	bool loaded = false;
};

[[nodiscard]] QString SettingsPath() {
	return QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation) + u"/GB/ui.json"_q;
}

[[nodiscard]] Mode ModeFromString(const QString &value) {
	if (value == u"crt"_q) {
		return Mode::Crt;
	} else if (value == u"nvg"_q) {
		return Mode::Nvg;
	} else if (value == u"flir"_q) {
		return Mode::Flir;
	}
	return Mode::Normal;
}

[[nodiscard]] QString ModeToString(Mode mode) {
	switch (mode) {
	case Mode::Crt: return u"crt"_q;
	case Mode::Nvg: return u"nvg"_q;
	case Mode::Flir: return u"flir"_q;
	case Mode::Normal: break;
	}
	return u"normal"_q;
}

State &Get() {
	static auto state = State();
	if (!state.loaded) {
		state.loaded = true;
		auto file = QFile(SettingsPath());
		auto object = QJsonObject();
		if (file.open(QIODevice::ReadOnly)) {
			object = QJsonDocument::fromJson(file.readAll()).object();
		}
		// Weak PCs start with the effects off; the user can turn them on.
		const auto weak = QThread::idealThreadCount() < 4;
		state.enabled = object.contains(u"effects"_q)
			? object.value(u"effects"_q).toBool()
			: !weak;
		state.mode = ModeFromString(object.value(u"mode"_q).toString());
	}
	return state;
}

void Save() {
	const auto &state = Get();
	auto object = QJsonObject();
	object.insert(u"effects"_q, state.enabled.current());
	object.insert(u"mode"_q, ModeToString(state.mode.current()));
	const auto path = SettingsPath();
	QDir().mkpath(QFileInfo(path).absolutePath());
	auto file = QFile(path);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
	}
}

class Overlay final : public Ui::RpWidget {
public:
	explicit Overlay(not_null<QWidget*> parent);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	void refreshAnimation();
	void sweepStep();
	[[nodiscard]] QRect sweepRect(crl::time now) const;
	[[nodiscard]] bool windowShown() const;
	void prepareCache();

	base::Timer _sweep;
	crl::time _started = 0;
	QRect _lastSweep;
	QPixmap _scanlines;
	QImage _vignette;
	Mode _cachedFor = Mode::Normal;
	QSize _cachedSize;

};

Overlay::Overlay(not_null<QWidget*> parent)
: RpWidget(parent)
, _sweep([=] { sweepStep(); })
, _started(crl::now()) {
	setAttribute(Qt::WA_TransparentForMouseEvents);
	setAttribute(Qt::WA_NoSystemBackground);
	setFocusPolicy(Qt::NoFocus);

	rpl::combine(
		ModeValue(),
		EnabledValue()
	) | rpl::to_empty | rpl::on_next([=] {
		_cachedSize = QSize();
		setVisible(Enabled() || CurrentMode() != Mode::Normal);
		refreshAnimation();
		update();
	}, lifetime());

	// Pause the sweep while the window is in the background.
	if (const auto window = parent->window()->windowHandle()) {
		connect(window, &QWindow::activeChanged, this, [=] {
			refreshAnimation();
		});
		connect(window, &QWindow::visibilityChanged, this, [=] {
			refreshAnimation();
		});
	}
	refreshAnimation();
}

bool Overlay::windowShown() const {
	const auto window = this->window();
	return window
		&& window->isVisible()
		&& !window->isMinimized()
		&& window->isActiveWindow();
}

void Overlay::refreshAnimation() {
	const auto run = Enabled() && isVisible() && windowShown();
	if (run && !_sweep.isActive()) {
		_sweep.callEach(kSweepFrame);
	} else if (!run && _sweep.isActive()) {
		_sweep.cancel();
		if (!_lastSweep.isEmpty()) {
			update(base::take(_lastSweep));
		}
	}
}

QRect Overlay::sweepRect(crl::time now) const {
	const auto phase = ((now - _started) % kSweepPeriod)
		/ double(kSweepPeriod);
	const auto travel = height() + kSweepHeight;
	const auto top = int(-kSweepHeight + phase * travel);
	return QRect(0, top, width(), kSweepHeight);
}

void Overlay::sweepStep() {
	if (!windowShown()) {
		refreshAnimation();
		return;
	}
	const auto now = sweepRect(crl::now());
	update(_lastSweep.united(now));
	_lastSweep = now;
}

void Overlay::resizeEvent(QResizeEvent *e) {
	_cachedSize = QSize();
}

void Overlay::prepareCache() {
	const auto mode = CurrentMode();
	if (_cachedSize == size() && _cachedFor == mode) {
		return;
	}
	_cachedSize = size();
	_cachedFor = mode;
	const auto crt = (mode == Mode::Crt);

	// Scanlines: one bright (or, in CRT, dark) row every 3 px.
	const auto ratio = devicePixelRatioF();
	auto tile = QImage(
		QSize(8, 3) * ratio,
		QImage::Format_ARGB32_Premultiplied);
	tile.setDevicePixelRatio(ratio);
	tile.fill(Qt::transparent);
	{
		auto p = QPainter(&tile);
		p.fillRect(
			QRectF(0, 0, 8, 1),
			crt ? QColor(0, 0, 0, 72) : QColor(255, 255, 255, 5));
	}
	_scanlines = QPixmap::fromImage(std::move(tile));

	// Vignette: clear in the middle, darker toward the corners.
	_vignette = QImage(size() * ratio, QImage::Format_ARGB32_Premultiplied);
	_vignette.setDevicePixelRatio(ratio);
	_vignette.fill(Qt::transparent);
	if (!size().isEmpty()) {
		auto p = QPainter(&_vignette);
		const auto center = QPointF(width() / 2., height() / 2.);
		// CSS "ellipse at center" reaches the corners: scale a circle.
		const auto rx = width() / 2. * std::sqrt(2.);
		const auto ry = height() / 2. * std::sqrt(2.);
		auto gradient = QRadialGradient(QPointF(0, 0), 1.);
		gradient.setColorAt(0., Qt::transparent);
		gradient.setColorAt(crt ? 0.45 : 0.55, Qt::transparent);
		gradient.setColorAt(1., QColor(0, 0, 0, crt ? 204 : 140));
		p.translate(center);
		p.scale(rx, ry);
		p.fillRect(QRectF(-1.5, -1.5, 3, 3), gradient);
	}
}

void Overlay::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto clip = e->rect();
	const auto mode = CurrentMode();

	// NVG and FLIR recolor what is already painted below (all widgets
	// share one backing store), so they work as tints over the whole UI.
	if (mode == Mode::Nvg) {
		p.setCompositionMode(QPainter::CompositionMode_Multiply);
		p.fillRect(clip, QColor(110, 255, 140));
		p.setCompositionMode(QPainter::CompositionMode_Screen);
		p.fillRect(clip, QColor(0, 22, 4));
		p.setCompositionMode(QPainter::CompositionMode_SourceOver);
	} else if (mode == Mode::Flir) {
		p.setCompositionMode(QPainter::CompositionMode_Multiply);
		p.fillRect(clip, QColor(255, 170, 90));
		p.setCompositionMode(QPainter::CompositionMode_Screen);
		p.fillRect(clip, QColor(40, 0, 52));
		p.setCompositionMode(QPainter::CompositionMode_SourceOver);
	} else if (mode == Mode::Crt) {
		// A touch more contrast, like the prototype's CRT filter.
		p.setCompositionMode(QPainter::CompositionMode_SoftLight);
		p.fillRect(clip, QColor(160, 160, 160));
		p.setCompositionMode(QPainter::CompositionMode_SourceOver);
	}
	if (!Enabled()) {
		return;
	}
	prepareCache();
	p.drawTiledPixmap(clip, _scanlines, clip.topLeft());
	p.drawImage(clip, _vignette, QRectF(
		clip.topLeft() * _vignette.devicePixelRatio(),
		clip.size() * _vignette.devicePixelRatio()));

	if (_sweep.isActive()) {
		const auto band = sweepRect(crl::now());
		if (band.intersects(clip)) {
			auto gradient = QLinearGradient(band.topLeft(), band.bottomLeft());
			gradient.setColorAt(0., Qt::transparent);
			gradient.setColorAt(0.5, QColor(220, 235, 245, 9));
			gradient.setColorAt(1., Qt::transparent);
			p.fillRect(band.intersected(clip), gradient);
		}
	}
}

} // namespace

Mode CurrentMode() {
	return Get().mode.current();
}

rpl::producer<Mode> ModeValue() {
	return Get().mode.value();
}

void SetMode(Mode mode) {
	Get().mode = mode;
	Save();
}

QString ModeName(Mode mode) {
	return ModeToString(mode).toUpper();
}

bool Enabled() {
	return Get().enabled.current();
}

rpl::producer<bool> EnabledValue() {
	return Get().enabled.value();
}

void SetEnabled(bool enabled) {
	Get().enabled = enabled;
	Save();
}

not_null<Ui::RpWidget*> CreateOverlay(not_null<QWidget*> parent) {
	return Ui::CreateChild<Overlay>(parent.get());
}

} // namespace GB::Effects
