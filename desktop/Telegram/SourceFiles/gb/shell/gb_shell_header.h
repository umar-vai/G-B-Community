/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/object_ptr.h"
#include "base/timer.h"
#include "base/unique_qptr.h"
#include "ui/rp_widget.h"
#include "ui/userpic_view.h"

namespace Ui {
class InputField;
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Shell {

// The bar across the top of the window ("GnB Uplink"): "Q//" search,
// the Feed's section tabs with icons (only while the Feed is shown), live
// telemetry (Wi-Fi signal, position, UTC clock), then Messages and
// Notifications with red badges and your own picture (opens your profile).
class Header final : public Ui::RpWidget {
public:
	Header(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;
	void mouseMoveEvent(QMouseEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void leaveEventHook(QEvent *e) override;

private:
	enum class Hit : int {
		None = -1,
		Tab0 = 0, // Tab0 + index for the five tabs
		Messages = 100,
		Notifications,
		Me,
		Search,
	};
	struct Tab {
		QString label;
		const style::icon *icon = nullptr;
		const style::icon *iconActive = nullptr;
		QRect rect;
	};

	void refreshTelemetry();
	void layoutTabs();
	void showMessagesMenu();
	void activateTab(int index);
	[[nodiscard]] Hit hitTest(QPoint point) const;
	[[nodiscard]] int selectedTab() const;
	[[nodiscard]] bool tabsShown() const;

	const not_null<Window::SessionController*> _controller;
	object_ptr<Ui::InputField> _search;
	std::vector<Tab> _tabs;
	QRect _searchRect;
	QRect _telemetryRect;
	QRect _messages;
	QRect _notifications;
	QRect _me;
	QString _signal;
	QString _clock;
	int _unreadChats = 0;
	int _unreadNotifications = 0;
	Hit _over = Hit::None;
	base::Timer _clockTimer;
	base::unique_qptr<Ui::PopupMenu> _menu;
	Ui::PeerUserpicView _userpic;

};

} // namespace GB::Shell
