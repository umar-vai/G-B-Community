/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/gb_sidebar.h"

#include "gb/gb_section.h"
#include "gb/gb_strings.h"
#include "gb/downloader/gb_dl_engine.h"
#include "gb/downloader/gb_dl_manager.h"
#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_shell.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/abstract_button.h"
#include "styles/style_window.h"
#include "gb/feed/gb_feed_boxes.h"
#include "gb/transfers/gb_tr_boxes.h"
#include "gb/updates/gb_updates.h"
#include "base/call_delayed.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "window/themes/window_theme.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QStandardPaths>
#include "styles/style_gb.h"
#include "ui/widgets/side_bar_button.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

namespace GB {
namespace {

// GB's "Uplink" look ships as the built-in Night theme
// (Resources/night.tdesktop-theme, made by design/theme/make_theme.py).
// Turn it on once per install, and once more whenever kThemeVersion grows,
// so a palette update reaches people who already use night mode.
constexpr auto kThemeVersion = 1;


// One entry of the "GnB Uplink" rail: line icon, tracked mono label, a red
// bar on the left when active and a square red badge.
class RailButton final : public Ui::AbstractButton {
public:
	RailButton(
		QWidget *parent,
		QString label,
		const style::icon *icon)
	: AbstractButton(parent)
	, _label(std::move(label))
	, _icon(icon) {
		resize(st::windowFiltersWidth, st::gbRailButtonHeight);
	}

	void setActive(bool active) {
		if (_active != active) {
			_active = active;
			update();
		}
	}
	void setBadge(int badge) {
		if (_badge != badge) {
			_badge = badge;
			update();
		}
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto color = _active
			? Hud::Ink()
			: isOver()
			? Hud::InkDim()
			: Hud::InkFaint();
		_icon->paint(
			p,
			(width() - _icon->width()) / 2,
			st::gbRailIconTop,
			width(),
			color);
		p.setPen(color);
		Hud::DrawTextIn(
			p,
			Hud::Tracked(st::gbRailLabelFont, 0.14),
			QRect(0, st::gbRailLabelTop, width(), st::gbRailLabelHeight),
			_label,
			style::al_center);
		if (_active) {
			p.fillRect(
				0,
				st::gbRailBarSkip,
				st::gbRailBarWidth,
				height() - 2 * st::gbRailBarSkip,
				Hud::Signal());
		}
		Hud::PaintBadge(
			p,
			QPoint(width() / 2 + st::gbRailBadgeLeft, st::gbRailBadgeTop),
			_badge,
			st::gbRailBadgeHeight);
	}
	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const QString _label;
	const style::icon *_icon = nullptr;
	bool _active = false;
	int _badge = 0;

};

} // namespace

void ApplyUplinkThemeOnce() {
	const auto dir = QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation) + u"/GB"_q;
	const auto path = dir + u"/theme-version.txt"_q;
	auto file = QFile(path);
	if (file.open(QIODevice::ReadOnly)
		&& QString::fromLatin1(file.readAll()).trimmed().toInt()
			>= kThemeVersion) {
		return;
	}
	file.close();
	QDir().mkpath(dir);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		file.write(QByteArray::number(kThemeVersion));
	}
	if (Window::Theme::IsNightMode()) {
		Window::Theme::ResetToSomeDefault();
	} else {
		Core::App().settings().setSystemDarkModeEnabled(false);
		Core::App().saveSettingsDelayed();
		Window::Theme::ToggleNightMode();
	}
}

not_null<Ui::VerticalLayout*> SetupSidebarSections(
		not_null<Ui::RpWidget*> parent,
		not_null<Window::SessionController*> controller,
		const style::SideBarButton &st) {
	struct Entry {
		Panel panel = Panel::Chats;
		QString label;
		const style::icon *icon = nullptr;
	};
	// "GnB Uplink" rail: our own line icons, short upper-case labels.
	const auto entries = std::vector<Entry>{
		{ Panel::Home, Strings::Home().toUpper(), &st::gbRailHome },
		{ Panel::Feed, Strings::Feed().toUpper(), &st::gbRailFeed },
		{ Panel::Chats, Strings::Chats().toUpper(), &st::gbRailChats },
		{ Panel::Transfers, u"XFER"_q, &st::gbRailXfer },
	};

	const auto layout = Ui::CreateChild<Ui::VerticalLayout>(parent.get());
	Ui::AddSkip(layout, st::gbRailTopSkip);
	for (const auto &entry : entries) {
		const auto button = layout->add(object_ptr<RailButton>(
			layout,
			entry.label,
			entry.icon));
		button->setAccessibleName(entry.panel == Panel::Transfers
			? Strings::Transfers()
			: entry.label);
		Ui::AddSkip(layout, st::gbRailSkip);

		const auto panel = entry.panel;
		button->setClickedCallback([=] {
			ShowPanel(controller, panel);
		});
		PanelValue(controller
		) | rpl::on_next([=](Panel shown) {
			button->setActive(shown == panel);
		}, button->lifetime());

		if (panel == Panel::Chats) {
			const auto data = &controller->session().data();
			const auto refresh = [=] {
				button->setBadge(data->unreadBadge());
			};
			data->unreadBadgeChanges() | rpl::on_next(refresh, button->lifetime());
			refresh();
		} else if (panel == Panel::Home) {
			auto &manager = Downloader::Manager::Instance();
			const auto refresh = [=] {
				button->setBadge(
					Downloader::Manager::Instance().totals().downloading);
			};
			rpl::merge(
				manager.listChanges(),
				manager.itemUpdates() | rpl::to_empty
			) | rpl::on_next(refresh, button->lifetime());
			refresh();
		}
	}

	// SYS (Telegram's settings) at the bottom of the rail.
	const auto sys = Ui::CreateChild<RailButton>(
		parent.get(),
		u"SYS"_q,
		&st::gbRailSys);
	sys->setAccessibleName(u"Settings"_q);
	sys->setClickedCallback([=] {
		controller->showSettings();
	});
	parent->heightValue() | rpl::on_next([=](int height) {
		sys->moveToLeft(0, height - sys->height() - st::gbRailSkip);
	}, sys->lifetime());
	sys->show();

	crl::on_main(controller, [] { ApplyUplinkThemeOnce(); });
	Transfers::WatchIncoming(controller);
	Feed::WatchFeed(controller);
	Updates::Watch(controller);
	Shell::WatchPanels(controller);
	base::call_delayed(crl::time(20000), controller, [=] {
		Downloader::EnsureEngine(controller);
	});

	layout->show();
	return layout;
}

} // namespace GB
