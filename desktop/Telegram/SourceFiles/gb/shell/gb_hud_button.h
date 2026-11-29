/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/abstract_button.h"

namespace GB::Hud {

// The prototype's `.btn`: an outlined mono upper-case button. The plain one
// inverts to ink on hover; the "hot" one is signal red and fills red.
class Button final : public Ui::AbstractButton {
public:
	enum class Kind : uchar {
		Plain,
		Hot,
	};

	Button(
		QWidget *parent,
		QString text,
		Kind kind = Kind::Plain,
		int height = 0);

	void setText(QString text);
	[[nodiscard]] QString text() const {
		return _text;
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void onStateChanged(State was, StateChangeSource source) override;

private:
	void refreshWidth();

	QString _text;
	Kind _kind = Kind::Plain;
	int _height = 0;

};

} // namespace GB::Hud
