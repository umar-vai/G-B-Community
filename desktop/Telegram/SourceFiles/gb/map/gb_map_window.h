/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Map {

class Activity;

// The whole window becomes the map. Esc or the button closes it.
void OpenMap(
	not_null<Window::SessionController*> controller,
	not_null<Activity*> activity);

// The same map for choosing a point (lon, lat) anywhere in the world.
void PickPlace(
	not_null<Window::SessionController*> controller,
	std::optional<QPointF> current,
	Fn<void(QPointF)> done);

} // namespace GB::Map
