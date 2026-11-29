/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_shell_header.h"

#include "gb/gb_section.h"
#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_boxes.h"
#include "gb/feed/gb_feed_profile.h"
#include "gb/feed/gb_feed_widget.h"
#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_mini_chat.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "history/history.h"
#include "main/main_session.h"
#include "ui/painter.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDateTime>
#include <QtCore/QPointer>
#include <QtGui/QMouseEvent>
#include <QtGui/QCursor>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wlanapi.h>
#endif // Q_OS_WIN

namespace GB::Shell {
namespace {

constexpr auto kTabCount = 5;
constexpr auto kSignalEvery = 4; // seconds between Wi-Fi reads

// Home position until the profile has a chosen area (R17): Dhaka.

// Header tab -> Feed tab (FOR YOU / FOLLOWING / NEED / HAVE / TRENDING);
// GROUPS (-1) opens communities instead.
constexpr auto kFeedTabOf = std::array<int, kTabCount>{ 0, 2, 3, -1, 4 };

#ifdef Q_OS_WIN
// Wi-Fi signal of the connected interface in dBm, read through wlanapi
// (loaded on demand so wired-only PCs need nothing). Empty if not on Wi-Fi.
[[nodiscard]] std::optional<int> ReadWifiDbm() {
	using Open = DWORD(WINAPI*)(DWORD, PVOID, PDWORD, PHANDLE);
	using Close = DWORD(WINAPI*)(HANDLE, PVOID);
	using Enum = DWORD(WINAPI*)(HANDLE, PVOID, PWLAN_INTERFACE_INFO_LIST*);
	using Query = DWORD(WINAPI*)(
		HANDLE,
		const GUID*,
		WLAN_INTF_OPCODE,
		PVOID,
		PDWORD,
		PVOID*,
		PWLAN_OPCODE_VALUE_TYPE);
	using Free = VOID(WINAPI*)(PVOID);
	static const auto module = LoadLibraryW(L"wlanapi.dll");
	if (!module) {
		return std::nullopt;
	}
	static const auto open = Open(GetProcAddress(module, "WlanOpenHandle"));
	static const auto close = Close(GetProcAddress(module, "WlanCloseHandle"));
	static const auto list = Enum(GetProcAddress(module, "WlanEnumInterfaces"));
	static const auto query = Query(GetProcAddress(module, "WlanQueryInterface"));
	static const auto release = Free(GetProcAddress(module, "WlanFreeMemory"));
	if (!open || !close || !list || !query || !release) {
		return std::nullopt;
	}
	auto version = DWORD();
	auto handle = HANDLE();
	if (open(2, nullptr, &version, &handle) != ERROR_SUCCESS) {
		return std::nullopt;
	}
	auto result = std::optional<int>();
	auto interfaces = PWLAN_INTERFACE_INFO_LIST();
	if (list(handle, nullptr, &interfaces) == ERROR_SUCCESS) {
		for (auto i = DWORD(); i != interfaces->dwNumberOfItems; ++i) {
			const auto &info = interfaces->InterfaceInfo[i];
			if (info.isState != wlan_interface_state_connected) {
				continue;
			}
			auto size = DWORD();
			auto data = PVOID();
			if (query(
					handle,
					&info.InterfaceGuid,
					wlan_intf_opcode_current_connection,
					nullptr,
					&size,
					&data,
					nullptr) == ERROR_SUCCESS) {
				const auto connection = PWLAN_CONNECTION_ATTRIBUTES(data);
				const auto quality = int(
					connection->wlanAssociationAttributes.wlanSignalQuality);
				// Windows maps -100 dBm .. -50 dBm to 0 .. 100 quality.
				result = quality / 2 - 100;
				release(data);
				break;
			}
		}
		release(interfaces);
	}
	close(handle, nullptr);
	return result;
}
#endif // Q_OS_WIN

} // namespace

Header::Header(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _search(
	this,
	st::gbShellSearchField,
	rpl::single(u"Search people, files, groups"_q),
	QString())
, _clockTimer([=] { refreshTelemetry(); }) {
	setMouseTracking(true);
	_tabs = {
		{ u"FEED"_q, &st::gbTabFeed, &st::gbTabFeedActive },
		{ u"NEED"_q, &st::gbTabNeed, &st::gbTabNeedActive },
		{ u"HAVE"_q, &st::gbTabHave, &st::gbTabHaveActive },
		{ u"GROUPS"_q, &st::gbTabGroups, &st::gbTabGroupsActive },
		{ u"TRENDING"_q, &st::gbTabTrending, &st::gbTabTrendingActive },
	};

	_search->submits() | rpl::on_next([=] {
		const auto query = _search->getLastText().trimmed();
		if (query.isEmpty()) {
			return;
		}
		if (Feed::Api::For(_controller).signedIn()) {
			Feed::ShowSearchBox(_controller, query);
		} else {
			// Without the Feed, search Telegram's own chats.
			ShowPanel(_controller, Panel::Chats);
		}
	}, _search->lifetime());

	const auto data = &controller->session().data();
	_unreadChats = data->unreadBadge();
	data->unreadBadgeChanges() | rpl::on_next([=] {
		_unreadChats = data->unreadBadge();
		update(_messages.marginsAdded({ 10, 10, 10, 10 }));
	}, lifetime());

	Feed::Api::For(_controller).unreadValue(
	) | rpl::on_next([=](const Feed::Unread &unread) {
		_unreadNotifications = unread.notifications;
		update();
	}, lifetime());

	rpl::merge(
		PanelValue(_controller) | rpl::to_empty,
		Feed::TabValue(_controller) | rpl::to_empty
	) | rpl::on_next([=] {
		update();
	}, lifetime());

	// Your picture fills in once Telegram has downloaded it.
	controller->session().downloaderTaskFinished(
	) | rpl::on_next([=] {
		update(_me.marginsAdded({ 4, 4, 4, 4 }));
	}, lifetime());

	_clockTimer.callEach(crl::time(1000));
	refreshTelemetry();
}

void Header::refreshTelemetry() {
	_clock = QDateTime::currentDateTimeUtc().toString(u"HH:mm:ss"_q);
#ifdef Q_OS_WIN
	static auto counter = 0;
	if (_signal.isEmpty() || (++counter % kSignalEvery) == 0) {
		const auto weak = QPointer<Header>(this);
		crl::async([=] {
			const auto dbm = ReadWifiDbm();
			crl::on_main([=] {
				if (!weak) {
					return;
				}
				_signal = dbm ? QString::number(*dbm) + u" dBm"_q : u"LAN"_q;
				update(_telemetryRect);
			});
		});
	}
#else // Q_OS_WIN
	_signal = u"LAN"_q;
#endif // Q_OS_WIN
	update(_telemetryRect);
}

bool Header::tabsShown() const {
	return CurrentPanel(_controller) == Panel::Feed;
}

int Header::selectedTab() const {
	const auto feed = Feed::CurrentTab(_controller);
	for (auto i = 0; i != kTabCount; ++i) {
		if (kFeedTabOf[i] == feed) {
			return i;
		}
	}
	return 0; // FOLLOWING is part of FEED
}

void Header::resizeEvent(QResizeEvent *e) {
	const auto h = height();
	const auto gap = st::gbShellGap;
	const auto pad = st::gbShellPadRight;

	// Right side first: buttons, then telemetry.
	const auto button = st::gbShellButton;
	const auto top = (h - button) / 2;
	auto right = width() - pad;
	_me = QRect(right - button, top, button, button);
	right = _me.x() - st::gbShellButtonSkip;
	_notifications = QRect(right - button, top, button, button);
	right = _notifications.x() - st::gbShellButtonSkip;
	_messages = QRect(right - button, top, button, button);
	right = _messages.x() - gap;

	const auto mono = Hud::Tracked(st::gbShellMono, 0.);
	const auto telemetryWidth = Hud::TextWidth(mono, u"SIG -100 dBm"_q)
		+ st::gbShellTelemetrySkip
		+ Hud::TextWidth(mono, u"UTC 00:00:00"_q);
	const auto showTelemetry = (width() > st::gbShellTelemetryMinWidth);
	_telemetryRect = showTelemetry
		? QRect(right - telemetryWidth, 0, telemetryWidth, h)
		: QRect(right, 0, 0, h);
	right = _telemetryRect.x() - gap;

	const auto searchWidth = std::min(
		st::gbShellSearchWidth,
		std::max(right / 3, st::gbShellSearchMinWidth));
	_searchRect = QRect(
		gap,
		(h - st::gbShellSearchHeight) / 2,
		searchWidth,
		st::gbShellSearchHeight);
	const auto prefix = Hud::TextWidth(
		Hud::Tracked(st::gbShellMonoBold, 0.),
		u"Q//"_q);
	const auto fieldLeft = _searchRect.x()
		+ st::gbShellSearchPad
		+ prefix
		+ st::gbShellSearchSkip;
	_search->setGeometry(
		fieldLeft,
		_searchRect.y() + 1,
		_searchRect.x() + _searchRect.width() - fieldLeft - 4,
		_searchRect.height() - 2);

	layoutTabs();
}

void Header::layoutTabs() {
	const auto font = Hud::Tracked(st::gbShellMono, 0.12);
	const auto icon = st::gbTabFeed.width();
	const auto padding = st::gbShellTabPad;
	auto widths = std::vector<int>();
	auto total = 0;
	for (const auto &tab : _tabs) {
		const auto w = padding * 2
			+ icon
			+ st::gbShellTabIconSkip
			+ Hud::TextWidth(font, tab.label);
		widths.push_back(w);
		total += w + st::gbShellTabSkip;
	}
	total -= st::gbShellTabSkip;
	const auto from = _searchRect.x() + _searchRect.width() + st::gbShellGap;
	const auto till = _telemetryRect.x() - st::gbShellGap;
	auto x = from + std::max((till - from - total) / 2, 0);
	for (auto i = 0; i != int(_tabs.size()); ++i) {
		_tabs[i].rect = QRect(x, 0, widths[i], height());
		x += widths[i] + st::gbShellTabSkip;
		if (_tabs[i].rect.x() + _tabs[i].rect.width() > till) {
			_tabs[i].rect = QRect(); // no room
		}
	}
}

void Header::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), Hud::Void());
	const auto line = st::lineWidth;
	p.fillRect(0, height() - line, width(), line, Hud::Line());

	// Search box.
	p.fillRect(_searchRect, Hud::Panel());
	p.setPen(Hud::Line());
	p.setBrush(Qt::NoBrush);
	p.drawRect(_searchRect.marginsRemoved({ 0, 0, 1, 1 }));
	p.setPen(Hud::Signal());
	Hud::DrawTextIn(
		p,
		Hud::Tracked(st::gbShellMonoBold, 0.),
		_searchRect.marginsRemoved({ st::gbShellSearchPad, 0, 0, 0 }),
		u"Q//"_q,
		style::al_left);

	// Tabs, only for the Feed (like the prototype).
	if (tabsShown()) {
		const auto font = Hud::Tracked(st::gbShellMono, 0.12);
		const auto selected = selectedTab();
		for (auto i = 0; i != int(_tabs.size()); ++i) {
			const auto &tab = _tabs[i];
			if (tab.rect.isEmpty()) {
				continue;
			}
			const auto active = (i == selected);
			const auto over = (_over == Hit(int(Hit::Tab0) + i));
			const auto color = active
				? Hud::Ink()
				: over
				? Hud::InkDim()
				: Hud::InkFaint();
			const auto icon = active ? tab.iconActive : tab.icon;
			const auto iconLeft = tab.rect.x() + st::gbShellTabPad;
			icon->paint(
				p,
				iconLeft,
				(height() - icon->height()) / 2,
				width(),
				color);
			p.setPen(color);
			Hud::DrawTextIn(
				p,
				font,
				QRect(
					iconLeft + icon->width() + st::gbShellTabIconSkip,
					0,
					tab.rect.width(),
					height()),
				tab.label,
				style::al_left);
			if (active) {
				p.fillRect(
					tab.rect.x(),
					height() - st::gbShellTabBar,
					tab.rect.width(),
					st::gbShellTabBar,
					Hud::Ink());
			}
		}
	}

	// Telemetry: SIG / POS / UTC.
	if (_telemetryRect.width() > 0) {
		const auto mono = Hud::Tracked(st::gbShellMono, 0.);
		auto x = _telemetryRect.x();
		const auto item = [&](const QString &key, const QString &value) {
			p.setPen(Hud::InkFaint());
			Hud::DrawTextIn(
				p,
				mono,
				QRect(x, 0, _telemetryRect.width(), height()),
				key,
				style::al_left);
			x += Hud::TextWidth(mono, key + ' ');
			p.setPen(Hud::InkDim());
			Hud::DrawTextIn(
				p,
				mono,
				QRect(x, 0, _telemetryRect.width(), height()),
				value,
				style::al_left);
			x += Hud::TextWidth(mono, value) + st::gbShellTelemetrySkip;
		};
		item(u"SIG"_q, _signal.isEmpty() ? u"..."_q : _signal);
		item(u"UTC"_q, _clock);
	}

	// Messages / Notifications / me.
	const auto paintButton = [&](
			QRect rect,
			const style::icon &icon,
			Hit hit,
			int badge) {
		const auto over = (_over == hit);
		p.fillRect(rect, Hud::Panel());
		p.setPen(over ? Hud::Line2() : Hud::Line());
		p.setBrush(Qt::NoBrush);
		p.drawRect(rect.marginsRemoved({ 0, 0, 1, 1 }));
		icon.paint(
			p,
			rect.x() + (rect.width() - icon.width()) / 2,
			rect.y() + (rect.height() - icon.height()) / 2,
			width(),
			over ? Hud::Ink() : Hud::InkDim());
		Hud::PaintBadge(
			p,
			QPoint(
				rect.x() + rect.width() + st::gbShellBadgeShift,
				rect.y() - st::gbShellBadgeShift),
			badge,
			st::gbShellBadgeHeight);
	};
	paintButton(_messages, st::gbShellMessages, Hit::Messages, _unreadChats);
	paintButton(
		_notifications,
		st::gbShellBell,
		Hit::Notifications,
		_unreadNotifications);

	_controller->session().user()->loadUserpic();
	Hud::PaintSquareUserpic(
		p,
		_controller->session().user(),
		_userpic,
		_me);
	Hud::PaintTicks(
		p,
		_me.marginsAdded({ 2, 2, 2, 2 }),
		(_over == Hit::Me) ? Hud::Ink() : Hud::Line2());
}

Header::Hit Header::hitTest(QPoint point) const {
	if (_messages.contains(point)) {
		return Hit::Messages;
	} else if (_notifications.contains(point)) {
		return Hit::Notifications;
	} else if (_me.contains(point)) {
		return Hit::Me;
	} else if (_searchRect.contains(point)) {
		return Hit::Search;
	} else if (tabsShown()) {
		for (auto i = 0; i != int(_tabs.size()); ++i) {
			if (_tabs[i].rect.contains(point)) {
				return Hit(int(Hit::Tab0) + i);
			}
		}
	}
	return Hit::None;
}

void Header::mouseMoveEvent(QMouseEvent *e) {
	const auto over = hitTest(e->pos());
	if (_over != over) {
		_over = over;
		setCursor((over == Hit::None)
			? style::cur_default
			: (over == Hit::Search)
			? style::cur_text
			: style::cur_pointer);
		update();
	}
}

void Header::leaveEventHook(QEvent *e) {
	if (_over != Hit::None) {
		_over = Hit::None;
		setCursor(style::cur_default);
		update();
	}
}

void Header::activateTab(int index) {
	const auto feed = kFeedTabOf[index];
	if (feed < 0) {
		if (Feed::Api::For(_controller).signedIn()) {
			Feed::ShowCommunitiesBox(_controller);
		}
		return;
	}
	Feed::RequestTab(_controller, feed);
}

void Header::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	const auto hit = hitTest(e->pos());
	if (hit == Hit::Search) {
		_search->setFocus();
	} else if (hit == Hit::Messages) {
		showMessagesMenu();
	} else if (hit == Hit::Notifications) {
		if (Feed::Api::For(_controller).signedIn()) {
			Feed::ShowNotificationsBox(_controller);
		}
	} else if (hit == Hit::Me) {
		// Feed ids are Telegram user ids.
		const auto id = _controller->session().userId().bare;
		LOG(("GB Shell: me clicked, feed signed in: %1").arg(
			Feed::Api::For(_controller).signedIn() ? "yes" : "no"));
		ShowPanel(_controller, Panel::Feed);
		const auto controller = _controller;
		crl::on_main(controller, [=] {
			Feed::ShowProfilePage(controller, id);
		});
	} else if (int(hit) >= int(Hit::Tab0)
		&& int(hit) < int(Hit::Tab0) + kTabCount) {
		activateTab(int(hit) - int(Hit::Tab0));
	}
}

void Header::showMessagesMenu() {
	// Recent Telegram chats, unread first; a click opens the chat.
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto list = _controller->session().data().chatsList()->indexed();
	auto shown = 0;
	for (const auto &row : list->all()) {
		const auto history = row->history();
		if (!history) {
			continue;
		}
		const auto peer = history->peer;
		if (peer->isSelf()) {
			continue;
		}
		const auto unread = history->unreadCount();
		const auto name = peer->name()
			+ (unread > 0 ? (u"  ·  "_q + QString::number(unread)) : QString());
		const auto controller = _controller;
		_menu->addAction(name, [=] {
			OpenMiniChat(controller, peer);
		});
		if (++shown == 10) {
			break;
		}
	}
	if (!shown) {
		_menu->addAction(u"No chats yet"_q, [] {});
	}
	_menu->addSeparator();
	_menu->addAction(u"All chats"_q, [=] {
		ShowPanel(_controller, Panel::Chats);
	}, &st::menuIconChats);
	_menu->popup(mapToGlobal(QPoint(
		_messages.x() + _messages.width(),
		_messages.y() + _messages.height() + st::gbShellGap / 2)));
}

} // namespace GB::Shell
