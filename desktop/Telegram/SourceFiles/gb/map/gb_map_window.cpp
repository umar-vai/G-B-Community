/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/map/gb_map_window.h"

#include "gb/map/gb_map_globe.h"
#include "gb/shell/gb_hud.h"
#include "ui/abstract_button.h"
#include "ui/painter.h"
#include "mainwindow.h"
#include "window/main_window.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"

#include <QtGui/QKeyEvent>

namespace GB::Map {
namespace {

class TextButton final : public Ui::AbstractButton {
public:
	TextButton(QWidget *parent, const QString &text, bool main)
	: AbstractButton(parent)
	, _text(text)
	, _main(main) {
		const auto font = Hud::Tracked(st::gbShellMonoBold, 0.08);
		resize(
			Hud::TextWidth(font, text) + style::ConvertScale(28),
			style::ConvertScale(34));
		setAccessibleName(text);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.fillRect(rect(), _main ? Hud::Signal() : QColor(4, 7, 10, 215));
		p.setPen(QColor(255, 255, 255, isOver() ? 200 : 70));
		p.setBrush(Qt::NoBrush);
		p.drawRect(rect().marginsRemoved({ 0, 0, 1, 1 }));
		p.setPen(QColor(255, 255, 255));
		Hud::DrawTextIn(
			p,
			Hud::Tracked(st::gbShellMonoBold, 0.08),
			rect(),
			_text,
			style::al_center);
	}
	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const QString _text;
	const bool _main = false;

};

class MapOverlay final : public Ui::RpWidget {
public:
	MapOverlay(
		QWidget *body,
		not_null<Window::SessionController*> controller,
		std::unique_ptr<Activity> own,
		Activity *shared,
		std::optional<QPointF> current,
		Fn<void(QPointF)> done);
	~MapOverlay();

protected:
	void keyPressEvent(QKeyEvent *e) override;

private:
	void close();

	const std::unique_ptr<Activity> _own;
	const base::weak_ptr<Activity> _shared;
	const not_null<Globe*> _globe;
	bool _closing = false;

};

MapOverlay::MapOverlay(
	QWidget *body,
	not_null<Window::SessionController*> controller,
	std::unique_ptr<Activity> own,
	Activity *shared,
	std::optional<QPointF> current,
	Fn<void(QPointF)> done)
: RpWidget(body)
, _own(std::move(own))
, _shared(shared)
, _globe(Ui::CreateChild<Globe>(
	this,
	_own ? _own.get() : shared,
	done ? Globe::Mode::Pick : Globe::Mode::Full)) {
	setFocusPolicy(Qt::StrongFocus);

	const auto closeButton = Ui::CreateChild<TextButton>(
		this,
		u"✕ CLOSE"_q,
		false);
	closeButton->setClickedCallback([=] { close(); });
	const auto use = done
		? Ui::CreateChild<TextButton>(this, u"USE THIS PLACE"_q, true)
		: nullptr;
	if (use) {
		use->setClickedCallback([=] {
			const auto point = _globe->middle();
			const auto callback = done;
			close();
			callback(point);
		});
	}
	sizeValue() | rpl::on_next([=](QSize size) {
		const auto pad = style::ConvertScale(8);
		_globe->setGeometry(QRect(QPoint(), size));
		closeButton->move(size.width() - closeButton->width() - pad, pad);
		if (use) {
			use->move(
				(size.width() - use->width()) / 2,
				size.height() - use->height() - style::ConvertScale(28));
		}
	}, lifetime());
	controller->widget()->bodyWidget()->sizeValue() | rpl::on_next([=](QSize size) {
		setGeometry(QRect(QPoint(), size));
		raise();
	}, lifetime());
	show();
	raise();
	setFocus();
	if (current) {
		_globe->flyTo(*current, MaxRadius(current->y(), 1.) / 12.);
	}

	// Signing out removes the map together with its data.
	controller->lifetime().add(crl::guard(this, [=] {
		delete this;
	}));
}

MapOverlay::~MapOverlay() {
	delete _globe.get(); // Before its Activity.
}

void MapOverlay::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Escape) {
		close();
		return;
	}
	e->accept();
}

void MapOverlay::close() {
	if (_closing) {
		return;
	}
	_closing = true;
	hide();
	deleteLater();
}

void Open(
		not_null<Window::SessionController*> controller,
		std::unique_ptr<Activity> own,
		Activity *shared,
		std::optional<QPointF> current,
		Fn<void(QPointF)> done) {
	const auto body = controller->widget()->bodyWidget();
	Ui::CreateChild<MapOverlay>(
		body,
		controller,
		std::move(own),
		shared,
		current,
		std::move(done));
}

} // namespace

void OpenMap(
		not_null<Window::SessionController*> controller,
		not_null<Activity*> activity) {
	Open(controller, nullptr, activity, std::nullopt, nullptr);
}

void PickPlace(
		not_null<Window::SessionController*> controller,
		std::optional<QPointF> current,
		Fn<void(QPointF)> done) {
	Open(
		controller,
		std::make_unique<Activity>(controller),
		nullptr,
		current,
		std::move(done));
}

} // namespace GB::Map
