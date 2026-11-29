/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/rp_widget.h"
#include "ui/userpic_view.h"

class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Shell {

// Mini chats (R18): small chat windows in the bottom-right corner of the
// stage, beside the Feed and Home. Each one is Telegram's own chat screen
// (HistoryView::ChatWidget) in a floating panel, so text, emoji, stickers,
// GIFs, voice, files, replies, reactions, gifts and calls all work. Up to
// three are open side by side; more, or minimized ones, become chat heads.
class MiniChatDock final : public Ui::RpWidget {
public:
	MiniChatDock(
		QWidget *parent,
		not_null<Window::SessionController*> controller);
	~MiniChatDock();

	void open(not_null<PeerData*> peer);
	// The corner of the stage the dock grows from (bottom-right).
	void setAnchor(QRect stage);

protected:
	void paintEvent(QPaintEvent *e) override;
	void mousePressEvent(QMouseEvent *e) override;
	void wheelEvent(QWheelEvent *e) override;

private:
	class ChatWindow;
	struct Head {
		not_null<PeerData*> peer;
		QRect rect;
		mutable Ui::PeerUserpicView view;
	};

	void relayout();
	void close(not_null<PeerData*> peer);
	void minimize(not_null<PeerData*> peer);
	void expand(not_null<PeerData*> peer);

	const not_null<::Window::SessionController*> _controller;
	std::vector<std::unique_ptr<ChatWindow>> _windows;
	std::vector<Head> _heads;
	QRect _stage;
	int _headOffset = 0;
	int _maxHeadOffset = 0;

};

// Opens a mini chat in the frame of the controller's window, or the full
// chat when CHATS is shown (where the chat list is beside it anyway).
void OpenMiniChat(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer);

} // namespace GB::Shell
