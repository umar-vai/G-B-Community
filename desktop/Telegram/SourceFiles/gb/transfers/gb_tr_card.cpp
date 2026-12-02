/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/transfers/gb_tr_card.h"

#include "core/click_handler_types.h"
#include "data/data_document_resolver.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "gb/downloader/gb_dl_common.h"
#include "gb/shell/gb_hud.h"
#include "gb/transfers/gb_tr_daemon.h"
#include "gb/transfers/gb_tr_boxes.h"
#include "history/history.h"
#include "main/main_session.h"
#include "history/history_item.h"
#include "history/view/history_view_cursor_state.h"
#include "history/view/history_view_element.h"
#include "history/view/media/history_view_media.h"
#include "platform/platform_file_utilities.h"
#include "ui/painter.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"

#include <QtCore/QFileInfo>
#include <QtGui/QFontMetrics>

namespace GB::Transfers {
namespace {

constexpr auto kWidth = 320;
constexpr auto kHeight = 142;
constexpr auto kPadding = 12;

[[nodiscard]] std::optional<InviteInfo> ChatOffer(const QString &text) {
	const auto clean = text.trimmed();
	// Match the final line of a generated offer, or a standalone invite.
	// Ordinary messages with surrounding conversation keep their text.
	const auto lastLine = clean.section('\n', -1);
	auto invite = ParseInvite(lastLine);
	const auto generated = clean.startsWith(u"\U0001F4E6 "_q)
		&& clean.contains(u"\nSent directly with GB: open this chat in GB to receive it.\n"_q);
	return (invite && lastLine == invite->link
		&& (clean == lastLine || generated))
		? std::move(invite)
		: std::nullopt;
}

class ChatOfferCard final : public HistoryView::Media {
public:
	ChatOfferCard(not_null<HistoryView::Element*> parent, InviteInfo invite);

	void draw(Painter &p, const HistoryView::PaintContext &) const override;
	HistoryView::TextState textState(
		QPoint point,
		HistoryView::StateRequest request) const override;
	bool toggleSelectionByHandlerClick(const ClickHandlerPtr &) const override {
		return true;
	}
	bool dragItemByHandler(const ClickHandlerPtr &) const override {
		return false;
	}
	bool needsBubble() const override { return true; }
	bool customInfoLayout() const override { return false; }

private:
	QSize countOptimalSize() override { return QSize(kWidth, kHeight); }
	QSize countCurrentSize(int newWidth) override {
		return QSize(std::min(newWidth, kWidth), kHeight);
	}
	[[nodiscard]] QRect actionRect() const;
	[[nodiscard]] QString actionLabel(const ReceiveRow *row) const;
	void activate(ClickContext context);
	void repaint();

	const InviteInfo _invite;
	const bool _out;
	bool _accepting = false;
	ClickHandlerPtr _action;
	rpl::lifetime _lifetime;
};

ChatOfferCard::ChatOfferCard(
	not_null<HistoryView::Element*> parent,
	InviteInfo invite)
: Media(parent)
, _invite(std::move(invite))
, _out(parent->data()->out())
, _action(std::make_shared<LambdaClickHandler>([weak = base::make_weak(this)](
		ClickContext context) {
	if (const auto strong = weak.get()) {
		strong->activate(std::move(context));
	}
})) {
	if (!_out) {
		Daemon::Instance().updates() | rpl::on_next([=] {
			repaint();
		}, _lifetime);
	}
}

void ChatOfferCard::repaint() {
	history()->owner().requestViewRepaint(parent());
}

QRect ChatOfferCard::actionRect() const {
	return QRect(kPadding, 94, std::max(0, width() - 2 * kPadding), 26);
}

QString ChatOfferCard::actionLabel(const ReceiveRow *row) const {
	if (_out || _accepting) {
		return {};
	} else if (!row) {
		return u"ACCEPT"_q;
	} else if (row->state == u"completed"_q && !row->finalPath.isEmpty()) {
		return u"OPEN FILE"_q;
	} else if (row->state == u"paused"_q || row->state == u"failed"_q
		|| (row->state == u"waiting"_q && _invite.reverse)) {
		return u"RETRY"_q;
	}
	return {};
}

void ChatOfferCard::draw(Painter &p, const HistoryView::PaintContext &) const {
	const auto row = _out ? nullptr : Daemon::Instance().receiveRow(_invite);
	const auto ready = row && row->state == u"completed"_q;
	auto status = _out
		? (_invite.lanOnly ? u"File offer sent · LAN only"_q : u"File offer sent"_q)
		: u"%1 wants to send you a file"_q.arg(
			parent()->data()->from()->shortName());
	if (_accepting) {
		status = u"Starting transfer..."_q;
	} else if (ready) {
		status = u"Your file is ready"_q;
	} else if (row) {
		if (row->state == u"paused"_q) {
			status = u"Transfer paused"_q;
		} else if (row->state == u"failed"_q) {
			status = u"Transfer failed. See Transfers for details."_q;
		} else if (row->state == u"waiting"_q) {
			status = _invite.lanOnly
				? u"LAN only. Sender unreachable."_q
				: u"Waiting for the sender. Retrying..."_q;
		} else if (row->state == u"running"_q) {
			status = u"Receiving · %1%"_q.arg(int(std::clamp(row->progress, 0., 1.) * 100));
		} else {
			status = u"Connecting to the sender..."_q;
		}
	}
	if (!row && !_out && !_accepting && _invite.lanOnly) {
		status = u"Accept on the same Wi-Fi or LAN"_q;
	}
	const auto card = QRect(0, 0, width(), height());
	const auto innerWidth = std::max(0, width() - 2 * kPadding);
	p.fillRect(card, Hud::Panel());
	Hud::PaintTicks(p, card, ready ? Hud::Ok() : Hud::Line2());
	const auto titleFont = QFont(st::gbHomeNameFont->f);
	const auto labelFont = Hud::Tracked(st::gbHomeMetaFont, 0.04);
	const auto line = [&](int y, const QFont &font, const QString &text) {
		Hud::DrawTextIn(p, font, QRect(kPadding, y, innerWidth, 20),
			QFontMetrics(font).elidedText(text, Qt::ElideRight, innerWidth),
			style::al_left);
	};
	p.setPen(Hud::Ink());
	line(10, titleFont, _invite.name);
	p.setPen(Hud::InkDim());
	line(34, labelFont, Downloader::FormatSize(_invite.size));
	p.setPen(ready ? Hud::Ok() : Hud::Ink());
	line(56, labelFont, status);

	if (row) {
		const auto progress = std::clamp(row->progress, 0., 1.);
		p.fillRect(kPadding, 82, innerWidth, st::gbHomeBarHeight, Hud::Line());
		p.fillRect(kPadding, 82, int(innerWidth * progress), st::gbHomeBarHeight,
			ready ? Hud::Ok() : Hud::Signal());
	}
	if (const auto label = actionLabel(row); !label.isEmpty()) {
		const auto button = actionRect();
		p.fillRect(button, Hud::Panel2());
		p.setPen(ready ? Hud::Ok() : Hud::Signal());
		Hud::DrawTextIn(p, labelFont, button, label, style::al_center);
	}
}

HistoryView::TextState ChatOfferCard::textState(
		QPoint point,
		HistoryView::StateRequest request) const {
	auto result = HistoryView::TextState(parent());
	if (!_out
		&& !request.onlyMessageText
		&& actionRect().contains(point)
		&& !actionLabel(Daemon::Instance().receiveRow(_invite)).isEmpty()) {
		result.link = _action;
	}
	return result;
}

void ChatOfferCard::activate(ClickContext context) {
	const auto my = context.other.value<ClickHandlerContext>();
	const auto controller = my.sessionWindow.get();
	if (!controller || _out || _accepting) {
		return;
	}
	auto &daemon = Daemon::Instance();
	if (const auto row = daemon.receiveRow(_invite)) {
		if (row->state == u"completed"_q) {
			const auto path = row->finalPath;
			if (QFileInfo(path).isFile()) {
				Platform::File::PostprocessDownloaded(path);
				Data::LaunchWithWarning(path, parent()->data().get());
			} else {
				controller->showToast(u"The received file is no longer on disk."_q);
			}
			return;
		}
		if (!_invite.reverse || !parent()->history()->peer->isUser()) {
			if (row->state == u"paused"_q || row->state == u"failed"_q) {
				daemon.resume(row->id);
			}
			return;
		}
	}
	_accepting = true;
	repaint();
	const auto weak = base::make_weak(this);
	const auto weakController = base::make_weak(controller);
	const auto finish = [=] {
		if (const auto strong = weak.get()) {
			strong->_accepting = false;
			strong->repaint();
		}
	};
	const auto sender = parent()->data()->from();
	if (parent()->history()->peer->isUser() && sender->isUser()) {
		daemon.trackMapPeer({
			.account = controller->session().userId().bare,
			.user = peerToUser(sender->id).bare,
			.inviteId = _invite.id,
		});
	}
	const auto history = parent()->history();
	const auto link = _invite.link;
	const auto reverse = _invite.reverse && history->peer->isUser();
	const auto start = [=] {
		if (!weakController.get()) {
			finish();
			return;
		}
		auto &engine = Daemon::Instance();
		engine.ensureStarted();
		auto signal = Fn<void(QString)>();
		if (reverse) {
			signal = [=](QString text) {
				if (weakController.get()) {
					SendReverseSignal(history, text);
				}
			};
		}
		engine.receive(link, QString(), finish, [=](QString error) {
			finish();
			if (const auto strong = weakController.get()) {
				strong->showToast(u"Could not receive: "_q + error);
			}
		}, std::move(signal));
	};
	if (reverse && daemon.status().directInternet
		&& !daemon.status().directFirewallOpen) {
		ShowFirewallBox(controller, start, true);
	} else {
		start();
	}
}

} // namespace

bool IsChatOffer(const QString &text) {
	return ChatOffer(text).has_value();
}

std::unique_ptr<HistoryView::Media> CreateChatOfferCard(
		not_null<HistoryView::Element*> parent) {
	if (auto invite = ChatOffer(parent->data()->originalText().text)) {
		return std::make_unique<ChatOfferCard>(parent, std::move(*invite));
	}
	return nullptr;
}

} // namespace GB::Transfers
