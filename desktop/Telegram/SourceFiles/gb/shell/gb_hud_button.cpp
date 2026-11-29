/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_hud_button.h"

#include "gb/shell/gb_hud.h"
#include "ui/painter.h"
#include "styles/style_gb.h"

namespace GB::Hud {

Button::Button(
	QWidget *parent,
	QString text,
	Kind kind,
	int height)
: AbstractButton(parent)
, _text(std::move(text))
, _kind(kind)
, _height(height ? height : st::gbHudButtonHeight) {
	refreshWidth();
}

void Button::setText(QString text) {
	_text = std::move(text);
	refreshWidth();
	update();
}

void Button::refreshWidth() {
	const auto font = Tracked(st::gbShellMonoBold, 0.12);
	resize(TextWidth(font, _text) + 2 * st::gbHudButtonPad, _height);
}

void Button::onStateChanged(State was, StateChangeSource source) {
	update();
}

void Button::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	const auto hot = (_kind == Kind::Hot);
	const auto over = isOver() && isEnabled();
	const auto border = hot ? Signal() : Line2();
	if (over) {
		p.fillRect(rect(), hot ? Signal() : Ink());
	}
	p.setPen(border);
	p.setBrush(Qt::NoBrush);
	p.drawRect(rect().marginsRemoved({ 0, 0, 1, 1 }));
	p.setPen(over
		? (hot ? QColor(255, 255, 255) : Void())
		: !isEnabled()
		? InkFaint()
		: hot
		? Signal()
		: Ink());
	DrawTextIn(
		p,
		Tracked(st::gbShellMonoBold, 0.12),
		rect(),
		_text,
		style::al_center);
}

} // namespace GB::Hud
