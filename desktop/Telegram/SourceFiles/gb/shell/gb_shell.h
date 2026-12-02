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

namespace GB::Shell {

// The window-wide "GnB Uplink" frame around Telegram's main widget:
//
//   rail | header (search, tabs, telemetry, messages, alerts, me)
//   rail | main widget (the stage)              | intel (globe, people)
//   status bar (engines, speed, CPU/MEM, display modes) across the bottom
//
// MainWindow::updateControlsGeometry calls Layout() with the body rect and
// the rail width; it returns where the main widget goes. Without a session
// (sign-in, lock screens) the frame is removed and `body` comes back as is.
[[nodiscard]] QRect Layout(
	not_null<Ui::RpWidget*> body,
	Window::SessionController *controller,
	QRect rect,
	int railWidth);

// How much of the body's width the intel column takes on the right.
[[nodiscard]] int RightSkip(
	not_null<const Window::SessionController*> controller,
	int bodyWidth);

// How much of the body's bottom the status bar takes (the rail stops above).
[[nodiscard]] int RailBottomSkip();

// Keeps the main column in step with the rail: HOME / FEED / XFER show
// their page across the whole main area (no chat list); CHATS shows
// Telegram's chat list and chat. Opening a chat from anywhere switches to
// CHATS.
void WatchPanels(not_null<Window::SessionController*> controller);

} // namespace GB::Shell
