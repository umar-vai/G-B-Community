/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_shell.h"

#include "gb/gb_section.h"
#include "gb/feed/gb_feed_intel.h"
#include "gb/feed/gb_feed_status.h"
#include "gb/shell/gb_effects.h"
#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_mini_chat.h"
#include "gb/shell/gb_shell_header.h"
#include "dialogs/dialogs_key.h"
#include "ui/rp_widget.h"
#include "ui/widgets/scroll_area.h"
#include "window/window_session_controller.h"
#include "window/main_window.h"
#include "mainwindow.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"

#include <QtCore/QPointer>

namespace GB::Shell {
namespace {

class Frame final : public QObject {
public:
	Frame(
		not_null<Ui::RpWidget*> body,
		not_null<Window::SessionController*> controller);
	~Frame();

	[[nodiscard]] Window::SessionController *controller() const {
		return _controller;
	}
	[[nodiscard]] QRect layout(QRect rect, int railWidth);
	[[nodiscard]] MiniChatDock *dock() const {
		return _dock.data();
	}
	void layoutAgain() {
		if (!_last.isEmpty()) {
			(void)layout(_last, _lastRail);
		}
	}

private:
	const not_null<Ui::RpWidget*> _body;
	Window::SessionController *_controller = nullptr;
	QPointer<Header> _header;
	QPointer<Ui::RpWidget> _intelBg;
	QPointer<Ui::ScrollArea> _intelScroll;
	QPointer<Feed::Intel> _intel;
	QPointer<Feed::StatusBar> _status;
	QPointer<Ui::RpWidget> _railLine;
	QPointer<Ui::RpWidget> _overlay;
	QPointer<MiniChatDock> _dock;
	QRect _last;
	int _lastRail = 0;
	rpl::lifetime _lifetime;

};

Frame::Frame(
	not_null<Ui::RpWidget*> body,
	not_null<Window::SessionController*> controller)
: QObject(body.get())
, _body(body)
, _controller(controller) {
	setObjectName(u"gb_shell_frame"_q);

	_header = Ui::CreateChild<Header>(body.get(), controller);
	_header->show();

	// Intel column: void background, then the scrolling globe + people.
	_intelBg = Ui::CreateChild<Ui::RpWidget>(body.get());
	_intelBg->paintRequest() | rpl::on_next([=](QRect clip) {
		QPainter(_intelBg.data()).fillRect(clip, Hud::Void());
	}, _intelBg->lifetime());
	_intelScroll = Ui::CreateChild<Ui::ScrollArea>(
		_intelBg.data(),
		st::defaultScrollArea);
	_intel = _intelScroll->setOwnedWidget(
		object_ptr<Feed::Intel>(_intelScroll.data(), controller));
	_intelBg->show();

	_status = Ui::CreateChild<Feed::StatusBar>(body.get());
	_status->show();

	// The 1px line between the rail and everything else.
	_railLine = Ui::CreateChild<Ui::RpWidget>(body.get());
	_railLine->paintRequest() | rpl::on_next([=](QRect clip) {
		QPainter(_railLine.data()).fillRect(clip, Hud::Line());
	}, _railLine->lifetime());
	_railLine->show();

	_dock = Ui::CreateChild<MiniChatDock>(body.get(), controller);

	_overlay = Effects::CreateOverlay(body.get());
	_overlay->show();

	// The account may sign out: drop the frame with its controller.
	const auto weak = QPointer<Frame>(this);
	controller->lifetime().add([=] {
		if (const auto strong = weak.data()) {
			strong->_controller = nullptr;
			strong->deleteLater();
		}
	});
}

Frame::~Frame() {
	for (const auto widget : std::initializer_list<QWidget*>{
		_header.data(),
		_intelBg.data(),
		_status.data(),
		_railLine.data(),
		_overlay.data(),
		static_cast<QWidget*>(_dock.data()),
	}) {
		delete widget;
	}
}

QRect Frame::layout(QRect rect, int railWidth) {
	_last = rect;
	_lastRail = railWidth;
	const auto statusHeight = st::gbStatusHeight;
	const auto headerHeight = st::gbShellHeaderHeight;
	const auto gap = st::gbShellGap;
	const auto padRight = st::gbShellPadRight;

	_status->setGeometry(
		rect.x(),
		rect.y() + rect.height() - statusHeight,
		rect.width(),
		statusHeight);
	_header->setGeometry(
		rect.x() + railWidth,
		rect.y(),
		rect.width() - railWidth,
		headerHeight);
	_railLine->setGeometry(
		rect.x() + railWidth - st::lineWidth,
		rect.y(),
		st::lineWidth,
		rect.height() - statusHeight);

	const auto top = rect.y() + headerHeight;
	const auto middle = rect.height() - headerHeight - statusHeight;
	const auto showIntel = (RightSkip(_controller, rect.width()) > 0);
	const auto intelWidth = st::gbShellIntelWidth;
	_intelBg->setVisible(showIntel);
	auto main = QRect(
		rect.x() + railWidth,
		top,
		rect.width() - railWidth,
		middle);
	if (showIntel) {
		const auto intelSpace = gap + intelWidth + padRight;
		_intelBg->setGeometry(
			rect.x() + rect.width() - intelSpace,
			top,
			intelSpace,
			middle);
		_intelScroll->setGeometry(
			gap,
			0,
			intelWidth,
			middle);
		_intel->resizeToWidth(intelWidth);
		main.setWidth(main.width() - intelSpace);
	}
	_dock->setAnchor(main);
	_overlay->setGeometry(rect);
	_header->raise();
	_intelBg->raise();
	_status->raise();
	_railLine->raise();
	if (!_dock->isHidden()) {
		_dock->raise();
	}
	_overlay->raise();
	return main;
}

[[nodiscard]] Frame *FindFrame(not_null<Ui::RpWidget*> body) {
	for (const auto child : body->children()) {
		if (const auto frame = dynamic_cast<Frame*>(child)) {
			return frame;
		}
	}
	return nullptr;
}

void ShowPanelSection(
		not_null<Window::SessionController*> controller,
		Panel panel) {
	const auto section = (panel == Panel::Home)
		? Section::Home
		: (panel == Panel::Feed)
		? Section::Feed
		: (panel == Panel::Transfers)
		? Section::Transfers
		: Section::None;
	if (section == Section::None) {
		// CHATS: the chat list plus the open chat, or an empty main column.
		if (!controller->activeChatCurrent()) {
			controller->clearSectionStack(Window::SectionShow(
				Window::SectionShow::Way::ClearStack,
				anim::type::instant,
				anim::activation::background));
		}
		return;
	}
	controller->showSection(
		std::make_shared<SectionMemento>(section),
		Window::SectionShow(
			Window::SectionShow::Way::ClearStack,
			anim::type::instant,
			anim::activation::background));
}

} // namespace

QRect Layout(
		not_null<Ui::RpWidget*> body,
		Window::SessionController *controller,
		QRect rect,
		int railWidth) {
	auto frame = FindFrame(body);
	if (frame && frame->controller() != controller) {
		delete frame;
		frame = nullptr;
	}
	if (!controller || !railWidth) {
		return rect.marginsRemoved({ railWidth, 0, 0, 0 });
	}
	if (!frame) {
		frame = new Frame(body, controller);
	}
	return frame->layout(rect, railWidth);
}

void OpenMiniChat(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto body = controller->widget()->bodyWidget();
	const auto frame = body ? FindFrame(body) : nullptr;
	if (CurrentPanel(controller) == Panel::Chats || !frame || !frame->dock()) {
		controller->showPeerHistory(peer);
		return;
	}
	frame->dock()->open(peer);
	// Keep the overlay on top of the new window.
	frame->layoutAgain();
}

int RightSkip(
		not_null<const Window::SessionController*> controller,
		int bodyWidth) {
	return (CurrentPanel(controller) == Panel::Feed
		&& bodyWidth >= st::gbShellIntelMinWindow)
		? (st::gbShellGap + st::gbShellIntelWidth + st::gbShellPadRight)
		: 0;
}

int RailBottomSkip() {
	return st::gbStatusHeight;
}

void WatchPanels(not_null<Window::SessionController*> controller) {
	PanelValue(controller
	) | rpl::skip(1) | rpl::on_next([=](Panel panel) {
		controller->widget()->updateControlsGeometry();
		controller->updateColumnLayout();
		ShowPanelSection(controller, panel);
	}, controller->lifetime());

	// A chat opened from anywhere (intel, Feed "Message", a link) shows in
	// CHATS, where the chat list sits beside it.
	controller->activeChatChanges(
	) | rpl::filter([](const Dialogs::Key &key) {
		return bool(key);
	}) | rpl::on_next([=] {
		if (CurrentPanel(controller) != Panel::Chats) {
			ShowPanel(controller, Panel::Chats);
		}
	}, controller->lifetime());
}

} // namespace GB::Shell
