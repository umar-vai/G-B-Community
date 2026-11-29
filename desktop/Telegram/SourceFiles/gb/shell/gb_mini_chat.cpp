/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_mini_chat.h"

#include "gb/gb_section.h"
#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_hud_button.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/view/history_view_chat_section.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_chat_helpers.h"

#include <QtGui/QMouseEvent>
#include <QtGui/QRegion>
#include <QtGui/QWheelEvent>

namespace GB::Shell {
namespace {

constexpr auto kMaxOpen = 3;

} // namespace

class MiniChatDock::ChatWindow final : public Ui::RpWidget {
public:
	ChatWindow(
		not_null<MiniChatDock*> dock,
		not_null<::Window::SessionController*> controller,
		not_null<PeerData*> peer);

	[[nodiscard]] not_null<PeerData*> peer() const {
		return _peer;
	}
	void focusChat() {
		_chat->setInnerFocus();
	}
	void setMinimized(bool minimized) {
		_minimized = minimized;
	}
	[[nodiscard]] bool minimized() const {
		return _minimized;
	}

protected:
	void paintEvent(QPaintEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	const not_null<PeerData*> _peer;
	object_ptr<HistoryView::ChatWidget> _chat = { nullptr };
	std::vector<not_null<Hud::Button*>> _controls;
	bool _minimized = false;
};

MiniChatDock::ChatWindow::ChatWindow(
		not_null<MiniChatDock*> dock,
		not_null<::Window::SessionController*> controller,
		not_null<PeerData*> peer)
: RpWidget(dock)
, _peer(peer) {
	const auto add = [&](QString text, QString label, auto action) {
		const auto button = Ui::CreateChild<Hud::Button>(
			this,
			text,
			Hud::Button::Kind::Plain,
			st::gbMiniChatButton);
		button->setAccessibleName(label);
		button->setToolTip(label);
		button->setClickedCallback([=] {
			crl::on_main(dock, [=] { (dock->*action)(peer); });
		});
		_controls.push_back(button);
	};
	add(u"−"_q, u"Minimize chat"_q, &MiniChatDock::minimize);
	add(u"↗"_q, u"Open in Chats"_q, &MiniChatDock::expand);
	add(u"×"_q, u"Close chat"_q, &MiniChatDock::close);

	const auto id = HistoryView::ChatViewId{
		.history = peer->owner().history(peer),
	};
	_chat.create(this, controller, id, true);
	auto memento = HistoryView::ChatMemento(id);
	resize(st::gbMiniChatWidth, st::gbMiniChatHeight);
	_chat->setInternalState(_chat->geometry(), &memento);
	_chat->show();
}

void MiniChatDock::ChatWindow::resizeEvent(QResizeEvent *e) {
	const auto top = st::gbMiniChatButton + style::ConvertScale(4);
	const auto border = st::lineWidth;
	if (_chat) {
		_chat->setGeometry(
			border,
			top,
			std::max(width() - 2 * border, 0),
			std::max(height() - top - border, 0));
	}
	auto x = width() - style::ConvertScale(4);
	for (auto i = _controls.rbegin(); i != _controls.rend(); ++i) {
		const auto &button = *i;
		x -= button->width();
		button->move(x, style::ConvertScale(2));
		x -= style::ConvertScale(2);
	}
}

void MiniChatDock::ChatWindow::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), Hud::Panel());
	p.setPen(Hud::Line2());
	p.drawRect(rect().adjusted(0, 0, -1, -1));
}

MiniChatDock::MiniChatDock(
		QWidget *parent,
		not_null<::Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller) {
	hide();
	_controller->session().downloaderTaskFinished(
	) | rpl::on_next([=] {
		if (!_heads.empty()) {
			update();
		}
	}, lifetime());
	PanelValue(_controller) | rpl::on_next([=] {
		relayout();
	}, lifetime());
}

MiniChatDock::~MiniChatDock() = default;

void MiniChatDock::setAnchor(QRect stage) {
	if (_stage != stage) {
		_stage = stage;
		relayout();
	}
}

void MiniChatDock::open(not_null<PeerData*> peer) {
	const auto i = ranges::find_if(_windows, [&](const auto &window) {
		return window->peer() == peer;
	});
	if (i == end(_windows)) {
		_windows.push_back(std::make_unique<ChatWindow>(this, _controller, peer));
	} else {
		std::rotate(i, i + 1, end(_windows));
	}
	const auto &window = _windows.back();
	window->setMinimized(false);
	_headOffset = 0;
	relayout();
	if (!window->isHidden()) {
		window->focusChat();
	}
}

void MiniChatDock::close(not_null<PeerData*> peer) {
	_windows.erase(ranges::remove_if(_windows, [&](const auto &window) {
		return window->peer() == peer;
	}), end(_windows));
	relayout();
}

void MiniChatDock::minimize(not_null<PeerData*> peer) {
	for (const auto &window : _windows) {
		if (window->peer() == peer) {
			window->setMinimized(true);
		}
	}
	_headOffset = 0;
	relayout();
}

void MiniChatDock::expand(not_null<PeerData*> peer) {
	close(peer);
	ShowPanel(_controller, Panel::Chats);
	_controller->showPeerHistory(peer);
}

void MiniChatDock::relayout() {
	if (_stage.isEmpty() || CurrentPanel(_controller) == Panel::Chats || _windows.empty()) {
		hide();
		return;
	}

	const auto skip = st::gbMiniChatSkip;
	const auto head = st::gbMiniChatHead;
	const auto availableWidth = _stage.width() - 2 * skip;
	const auto availableHeight = _stage.height() - 2 * skip;
	const auto height = std::min(st::gbMiniChatHeight, availableHeight);
	const auto minimumWidth = st::emojiPanWidth + style::ConvertScale(12);
	const auto preferredWidth = std::max(st::gbMiniChatWidth, minimumWidth);
	if (availableWidth < head || height < head) {
		hide();
		return;
	}

	auto open = std::vector<ChatWindow*>();
	for (const auto &window : _windows) {
		if (!window->minimized()) {
			open.push_back(window.get());
		}
	}
	const auto fit = [&](int width) {
		if (width < minimumWidth || height < style::ConvertScale(260)) {
			return 0;
		}
		return std::clamp((width + skip) / (preferredWidth + skip), 1, kMaxOpen);
	};
	auto count = std::min(int(open.size()), fit(availableWidth));
	auto headsWidth = 0;
	if (count < int(_windows.size())) {
		headsWidth = head + skip;
		count = std::min(count, fit(availableWidth - headsWidth));
	}
	open.erase(begin(open), end(open) - count);
	const auto paneSpace = availableWidth - headsWidth - std::max(count - 1, 0) * skip;
	const auto paneWidth = count ? std::min(preferredWidth, paneSpace / count) : 0;
	const auto headCount = int(_windows.size()) - count;
	const auto capacity = std::max(1, (availableHeight + skip) / (head + skip));
	const auto visibleHeads = std::min(capacity, headCount);
	_maxHeadOffset = headCount - visibleHeads;
	_headOffset = std::clamp(_headOffset, 0, _maxHeadOffset);
	const auto headHeight = visibleHeads * (head + skip) - (visibleHeads ? skip : 0);
	const auto dockHeight = std::max(count ? height : 0, headHeight);
	const auto dockWidth = count * paneWidth + std::max(count - 1, 0) * skip
		+ (count ? headsWidth : head);
	setGeometry(
		_stage.right() + 1 - dockWidth - skip,
		_stage.bottom() + 1 - dockHeight - skip,
		dockWidth,
		dockHeight);

	auto region = QRegion();
	auto x = 0;
	for (const auto &window : _windows) {
		const auto visible = ranges::contains(open, window.get());
		if (visible) {
			const auto rect = QRect(x, dockHeight - height, paneWidth, height);
			window->setGeometry(rect);
			region += rect;
			x += paneWidth + skip;
		}
		window->setVisible(visible);
	}
	_heads.clear();
	auto skipped = 0;
	auto y = dockHeight - head;
	for (auto i = _windows.rbegin(); i != _windows.rend(); ++i) {
		if (ranges::contains(open, i->get()) || skipped++ < _headOffset) {
			continue;
		}
		const auto rect = QRect(dockWidth - head, y, head, head);
		_heads.push_back({ (*i)->peer(), rect });
		region += rect;
		y -= head + skip;
		if (int(_heads.size()) == visibleHeads) {
			break;
		}
	}
	setMask(region);
	show();
	raise();
	update();
}

void MiniChatDock::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	for (const auto &item : _heads) {
		item.peer->loadUserpic();
		Hud::PaintSquareUserpic(p, item.peer, item.view, item.rect);
		Hud::PaintTicks(p, item.rect, Hud::Line2());
	}
}

void MiniChatDock::mousePressEvent(QMouseEvent *e) {
	if (e->button() != Qt::LeftButton) {
		return;
	}
	for (const auto &item : _heads) {
		if (item.rect.contains(e->pos())) {
			const auto peer = item.peer;
			crl::on_main(this, [=] { open(peer); });
			return;
		}
	}
}

void MiniChatDock::wheelEvent(QWheelEvent *e) {
	const auto delta = e->angleDelta().y();
	if (_maxHeadOffset && delta) {
		_headOffset = std::clamp(
			_headOffset + (delta > 0 ? 1 : -1),
			0,
			_maxHeadOffset);
		relayout();
		e->accept();
	} else {
		e->ignore();
	}
}

} // namespace GB::Shell
