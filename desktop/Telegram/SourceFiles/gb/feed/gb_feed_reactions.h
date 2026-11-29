/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Ui {
class RpWidget;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Main {
class Session;
} // namespace Main

namespace GB::Feed {

// A reaction picked in the pill: the emoji, the icon's current frame and
// where it was on screen (global), for the fly animation.
struct ReactionPick {
	QString emoji;
	QImage icon;
	QRect from;
};

// Facebook-style reactions on a Like button: resting the mouse on it for a
// moment pops a pill with Telegram's own animated reactions above it (the
// same icons and animations as in Telegram chats). The pill stays while the
// mouse travels from the button to it; "+" opens the full list.
void SetupReactionHover(
	not_null<Ui::RpWidget*> button,
	not_null<Window::SessionController*> controller,
	Fn<void(ReactionPick)> chosen);

// Telegram's own picture of a reaction (the one chats show under
// messages). Null until loaded; repaint on downloaderTaskFinished().
[[nodiscard]] QImage ReactionImage(
	not_null<Main::Session*> session,
	const QString &emoji);

// Telegram's reaction effect: the icon flies from `pick.from` to
// `targetGlobal` and bursts there, drawn over the whole window.
void PlayReactionFly(
	not_null<Window::SessionController*> controller,
	const ReactionPick &pick,
	QRect targetGlobal,
	Fn<void()> finished);

} // namespace GB::Feed
