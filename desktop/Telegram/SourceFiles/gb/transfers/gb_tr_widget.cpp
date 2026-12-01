/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/transfers/gb_tr_widget.h"

#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_hud_button.h"

#include "base/unixtime.h"
#include "core/file_utilities.h"
#include "gb/downloader/gb_dl_common.h"
#include "gb/downloader/gb_dl_settings.h"
#include "gb/transfers/gb_tr_boxes.h"
#include "gb/transfers/gb_tr_daemon.h"
#include "layout/layout_document_generic_preview.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "window/window_session_controller.h"
#include "styles/style_chat.h"
#include "styles/style_chat_style.h"
#include "styles/style_dialogs.h"
#include "styles/style_gb.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_overview.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>

namespace GB::Transfers {
namespace {

using Downloader::FormatEta;
using Downloader::FormatSize;
using Downloader::FormatSpeed;

[[nodiscard]] QString Join(QStringList parts) {
	parts.removeAll(QString());
	return parts.join(u" • "_q);
}

[[nodiscard]] QString OfTotal(int64 received, int64 size) {
	return FormatSize(received) + u" of "_q + FormatSize(size);
}

[[nodiscard]] QString ExtensionOf(const QString &name) {
	return QFileInfo(name).suffix().left(4).toUpper();
}

} // namespace

List::List(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller) {
	setMouseTracking(true);
	Daemon::Instance().updates() | rpl::on_next([=] {
		refresh();
	}, lifetime());
	refresh();
}

void List::setTab(Tab tab) {
	_tab = tab;
	refresh();
}

void List::refresh() {
	auto &daemon = Daemon::Instance();
	_rows.clear();
	if (_tab == Tab::Receiving) {
		for (const auto &pending : daemon.pending()) {
			const auto info = ParseInvite(pending.link);
			if (!info) {
				continue;
			}
			_rows.push_back({
				.kind = Kind::Pending,
				.key = pending.link,
				.name = info->name,
				.status = Join({
					FormatSize(info->size),
					u"from %1, waiting for you"_q.arg(pending.from),
				}),
				.info = Join({
					Downloader::FormatDate(
						base::unixtime::parse(pending.date)),
					info->lanOnly ? u"same Wi-Fi only"_q : QString(),
				}),
				.circle = Circle::Start,
			});
		}
		for (const auto &row : daemon.receiving()) {
			auto status = QString();
			auto circle = Circle::None;
			auto error = false;
			auto active = false;
			if (row.state == u"running"_q) {
				active = true;
				circle = Circle::Stop;
				status = Join({
					u"Receiving"_q,
					OfTotal(row.received, row.size),
					(row.speed > 0.) ? FormatSpeed(row.speed) : QString(),
					(row.eta > 0.)
						? (FormatEta(int64(row.eta)) + u" left"_q)
						: QString(),
					FormatRoute(row.route),
				});
			} else if (row.state == u"queued"_q) {
				active = true;
				circle = Circle::Stop;
				status = u"Connecting to the sender..."_q;
			} else if (row.state == u"waiting"_q) {
				circle = Circle::Stop;
				error = true;
				status = Join({
					u"Waiting for the sender"_q,
					OfTotal(row.received, row.size),
					row.error,
				});
			} else if (row.state == u"paused"_q) {
				circle = Circle::Start;
				status = Join({
					u"Paused"_q,
					OfTotal(row.received, row.size),
				});
			} else if (row.state == u"completed"_q) {
				status = Join({ FormatSize(row.size), u"Received"_q });
			} else {
				circle = Circle::Start;
				error = true;
				status = u"Failed: "_q + row.error;
			}
			_rows.push_back({
				.kind = Kind::Receive,
				.key = row.id,
				.name = row.name,
				.status = status,
				.info = QDir::toNativeSeparators(row.dir),
				.path = row.finalPath,
				.route = row.route,
				.progress = row.progress,
				.circle = circle,
				.error = error,
				.active = active,
			});
		}
	} else {
		for (const auto &row : daemon.sending()) {
			_rows.push_back({
				.kind = Kind::Send,
				.key = row.id,
				.name = row.name,
				.status = Join({
					FormatSize(row.size),
					(row.speed > 0.)
						? (u"Sending "_q + FormatSpeed(row.speed))
						: u"Shared, waiting for the receiver"_q,
					(row.served > 0)
						? (FormatSize(row.served) + u" sent"_q)
						: QString(),
				}),
				.info = QDir::toNativeSeparators(row.path),
				.path = row.path,
				.active = (row.speed > 0.),
			});
		}
	}
	const auto still = ranges::any_of(_rows, [&](const Row &row) {
		return row.key == _selected;
	});
	if (!still) {
		_selected = QString();
	}
	_over = -1;
	_overCircle = false;
	resizeToWidth(width());
	update();
}

int List::rowHeight() const {
	return st::gbXferRowHeight;
}

int List::resizeGetHeight(int newWidth) {
	return int(_rows.size()) * rowHeight();
}

int List::rowIndexAt(QPoint position) const {
	if (position.y() < 0 || position.x() < 0 || position.x() >= width()) {
		return -1;
	}
	const auto index = position.y() / rowHeight();
	return (index < int(_rows.size())) ? index : -1;
}

QRect List::circleRect(int top) const {
	// The PAUSE / START button at the right end of the row.
	const auto font = Hud::Tracked(st::gbShellMonoBold, 0.12);
	const auto w = Hud::TextWidth(font, u"RECEIVE"_q) + 2 * st::gbHudButtonPad;
	const auto h = st::gbHomeCtlHeight;
	return QRect(
		width() - st::gbHomeRowPad - w,
		top + (rowHeight() - h) / 2,
		w,
		h);
}

void List::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto clip = e->rect();
	p.fillRect(clip, Hud::Panel());
	const auto height = rowHeight();
	const auto from = std::max(0, clip.top() / height);
	const auto till = std::min(int(_rows.size()), (clip.bottom() / height) + 1);
	for (auto i = from; i < till; ++i) {
		paintRow(p, _rows[i], i * height, (i == _over));
	}
}

void List::paintRow(Painter &p, const Row &row, int top, bool over) {
	// Prototype `.xfer`: name + route tag, the 40-cell bar, then the
	// direction / size line with progress on the right.
	const auto height = rowHeight();
	const auto selected = (_selected == row.key);
	if (selected || over) {
		auto bg = Hud::Ink();
		bg.setAlphaF(selected ? 0.06 : 0.035);
		p.fillRect(0, top, width(), height, bg);
	}
	const auto pad = st::gbHomeRowPad;
	const auto button = circleRect(top);
	const auto hasButton = (row.circle != Circle::None);
	const auto left = pad;
	const auto right = hasButton ? (button.x() - pad) : (width() - pad);
	const auto available = right - left;
	if (available <= 0) {
		return;
	}
	const auto label = Hud::Tracked(st::gbHomeMetaFont, 0.1);
	auto y = top + pad;

	// Route tag (LAN in green) at the right end of the name line.
	const auto route = row.route.toUpper();
	auto tagWidth = 0;
	if (!route.isEmpty()) {
		const auto tagFont = Hud::Tracked(st::gbXferTagFont, 0.14);
		tagWidth = Hud::TextWidth(tagFont, route) + 12;
		const auto tag = QRect(right - tagWidth, y + 1, tagWidth, 18);
		const auto lan = (row.route == u"lan"_q);
		p.setPen(lan ? Hud::Ok() : Hud::Line2());
		p.setBrush(Qt::NoBrush);
		p.drawRect(tag.marginsRemoved({ 0, 0, 1, 1 }));
		p.setPen(lan ? Hud::Ok() : Hud::InkDim());
		Hud::DrawTextIn(p, tagFont, tag, route, style::al_center);
	}
	const auto nameFont = st::gbHomeNameFont;
	p.setFont(nameFont);
	p.setPen(Hud::Ink());
	p.drawTextLeft(
		left,
		y,
		width(),
		nameFont->elided(
			row.name,
			available - tagWidth - (tagWidth ? 10 : 0)));
	y += nameFont->height + 8;

	const auto cells = 40;
	const auto gap = st::gbHomeBarGap;
	const auto complete = (row.progress >= 1.)
		|| (row.kind == Kind::Receive
			&& !row.active
			&& !row.error
			&& row.circle == Circle::None);
	const auto filled = complete
		? cells
		: int(std::round(std::clamp(row.progress, 0., 1.) * cells));
	for (auto i = 0; i != cells; ++i) {
		const auto x0 = left + (available + gap) * i / cells;
		const auto x1 = left + (available + gap) * (i + 1) / cells - gap;
		p.fillRect(
			x0,
			y,
			std::max(x1 - x0, 1),
			st::gbHomeBarHeight,
			(i < filled)
				? (complete
					? Hud::Ok()
					: row.error
					? Hud::Signal()
					: Hud::Ink())
				: Hud::Line());
	}
	y += st::gbHomeBarHeight + 8;

	const auto arrow = (row.kind == Kind::Send)
		? QString::fromUtf8("\xE2\x86\x92 ")
		: QString::fromUtf8("\xE2\x86\x90 ");
	const auto rightText = (complete && row.kind != Kind::Send)
		? QString::fromUtf8("COMPLETE \xC2\xB7 HASH OK")
		: (!complete && row.progress > 0.)
		? (QString::number(int(std::round(row.progress * 100))) + u"%"_q)
		: QString();
	const auto rightWidth = rightText.isEmpty()
		? 0
		: Hud::TextWidth(label, rightText);
	p.setFont(label);
	const auto metrics = QFontMetrics(label);
	p.setPen(row.error ? Hud::Signal() : Hud::InkFaint());
	p.drawText(
		left,
		y + metrics.ascent(),
		metrics.elidedText(
			(arrow + row.status).toUpper(),
			Qt::ElideRight,
			available - rightWidth - (rightWidth ? 12 : 0)));
	if (rightWidth) {
		p.setPen(complete ? Hud::Ok() : Hud::InkDim());
		p.drawText(right - rightWidth, y + metrics.ascent(), rightText);
	}

	if (hasButton) {
		const auto text = (row.circle == Circle::Stop)
			? u"PAUSE"_q
			: (row.kind == Kind::Pending)
			? u"RECEIVE"_q
			: u"START"_q;
		const auto overButton = over && _overCircle;
		const auto hot = (row.kind == Kind::Pending);
		if (overButton) {
			p.fillRect(button, hot ? Hud::Signal() : Hud::Ink());
		}
		p.setPen(hot ? Hud::Signal() : Hud::Line2());
		p.setBrush(Qt::NoBrush);
		p.drawRect(button.marginsRemoved({ 0, 0, 1, 1 }));
		p.setPen(overButton
			? (hot ? QColor(255, 255, 255) : Hud::Void())
			: hot
			? Hud::Signal()
			: Hud::Ink());
		Hud::DrawTextIn(
			p,
			Hud::Tracked(st::gbShellMonoBold, 0.12),
			button,
			text,
			style::al_center);
	}
	p.fillRect(
		0,
		top + height - st::lineWidth,
		width(),
		st::lineWidth,
		Hud::Line());
}

void List::updateOver(QPoint position) {
	const auto index = rowIndexAt(position);
	const auto overCircle = (index >= 0)
		&& (_rows[index].circle != Circle::None)
		&& circleRect(index * rowHeight()).contains(position);
	if (index != _over || overCircle != _overCircle) {
		if (_over >= 0) {
			update(0, _over * rowHeight(), width(), rowHeight());
		}
		_over = index;
		_overCircle = overCircle;
		if (_over >= 0) {
			update(0, _over * rowHeight(), width(), rowHeight());
		}
		setCursor(_overCircle ? style::cur_pointer : style::cur_default);
	}
}

void List::mouseMoveEvent(QMouseEvent *e) {
	updateOver(e->pos());
}

void List::leaveEventHook(QEvent *e) {
	updateOver(QPoint(-1, -1));
}

void List::mousePressEvent(QMouseEvent *e) {
	updateOver(e->pos());
	_pressed = (e->button() == Qt::LeftButton) ? _over : -1;
	if (_over >= 0) {
		_selected = _rows[_over].key;
		update();
	}
}

void List::mouseReleaseEvent(QMouseEvent *e) {
	const auto pressed = base::take(_pressed);
	updateOver(e->pos());
	if (pressed >= 0 && pressed == _over && _overCircle) {
		const auto row = _rows[pressed];
		clickCircle(row);
	}
}

void List::mouseDoubleClickEvent(QMouseEvent *e) {
	updateOver(e->pos());
	if (_over >= 0 && !_overCircle) {
		const auto row = _rows[_over];
		openRow(row);
	}
}

void List::contextMenuEvent(QContextMenuEvent *e) {
	const auto position = (e->reason() == QContextMenuEvent::Mouse)
		? e->pos()
		: QPoint(0, 0);
	const auto index = rowIndexAt(position);
	if (index < 0) {
		return;
	}
	_selected = _rows[index].key;
	update();
	const auto row = _rows[index];
	showMenu(row, e->globalPos());
	e->accept();
}

void List::clickCircle(const Row &row) {
	auto &daemon = Daemon::Instance();
	if (row.kind == Kind::Pending) {
		Receive(_controller, row.key);
	} else if (row.circle == Circle::Stop) {
		daemon.pause(row.key);
	} else if (row.circle == Circle::Start) {
		daemon.resume(row.key);
	}
}

void List::openRow(const Row &row) {
	if (row.kind == Kind::Pending) {
		Receive(_controller, row.key);
	} else if (!row.path.isEmpty() && QFileInfo::exists(row.path)) {
		if (row.kind == Kind::Send) {
			File::ShowInFolder(row.path);
		} else {
			File::Launch(row.path);
		}
	} else if (row.circle == Circle::Start) {
		Daemon::Instance().resume(row.key);
	}
}

void List::showMenu(const Row &row, QPoint globalPosition) {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = _controller;
	const auto key = row.key;
	const auto path = row.path;
	const auto name = row.name;
	switch (row.kind) {
	case Kind::Pending:
		menu->addAction(u"Receive"_q, [=] {
			Receive(controller, key);
		}, &st::menuIconDownload);
		menu->addAction(u"Copy link"_q, [=] {
			QGuiApplication::clipboard()->setText(key);
			controller->showToast(u"Link copied."_q);
		}, &st::menuIconLink);
		menu->addSeparator();
		menu->addAction(u"Decline"_q, [=] {
			Daemon::Instance().removePending(key);
		}, &st::menuIconRemove);
		break;
	case Kind::Receive: {
		const auto exists = !path.isEmpty() && QFileInfo::exists(path);
		if (exists) {
			menu->addAction(u"Open"_q, [=] {
				File::Launch(path);
			}, &st::menuIconFile);
			menu->addAction(u"Show in folder"_q, [=] {
				File::ShowInFolder(path);
			}, &st::menuIconShowInFolder);
		}
		if (row.circle == Circle::Stop) {
			menu->addAction(u"Pause"_q, [=] {
				Daemon::Instance().pause(key);
			}, &st::menuIconCancel);
		} else if (row.circle == Circle::Start) {
			menu->addAction(u"Resume"_q, [=] {
				Daemon::Instance().resume(key);
			}, &st::menuIconDownload);
		}
		menu->addSeparator();
		menu->addAction(u"Remove from list"_q, [=] {
			Daemon::Instance().remove(key, false);
		}, &st::menuIconRemove);
		menu->addAction(exists ? u"Delete file"_q : u"Cancel and delete"_q, [=] {
			controller->show(Ui::MakeConfirmBox({
				.text = u"Delete \"%1\" from the disk? This cannot be "
					"undone."_q.arg(name),
				.confirmed = [=](Fn<void()> close) {
					Daemon::Instance().remove(key, true);
					close();
				},
				.confirmText = rpl::single(u"Delete"_q),
				.confirmStyle = &st::attentionBoxButton,
			}));
		}, &st::menuIconDelete);
	} break;
	case Kind::Send: {
		const auto rows = Daemon::Instance().sending();
		const auto i = ranges::find(rows, key, &SendRow::id);
		if (i == end(rows)) {
			return;
		}
		const auto invite = i->invite;
		const auto size = i->size;
		menu->addAction(u"Send link to a chat"_q, [=] {
			SendInviteToChat(controller, invite, name, size);
		}, &st::menuIconForward);
		menu->addAction(u"Copy link"_q, [=] {
			QGuiApplication::clipboard()->setText(invite);
			controller->showToast(u"Link copied."_q);
		}, &st::menuIconLink);
		menu->addAction(u"Show in folder"_q, [=] {
			File::ShowInFolder(path);
		}, &st::menuIconShowInFolder);
		menu->addSeparator();
		menu->addAction(u"Stop sharing"_q, [=] {
			Daemon::Instance().deleteOffer(key);
		}, &st::menuIconRemove);
	} break;
	}
	menu->popup(globalPosition);
}

Widget::Widget(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _send(this, u"SEND A FILE"_q, Hud::Button::Kind::Hot)
, _receive(this, u"PASTE A LINK"_q)
, _menuToggle(this, QString::fromUtf8("\xC2\xB7\xC2\xB7\xC2\xB7"))
, _status(this, QString(), st::gbDlSummary)
, _signIn(this, u"Sign in to connect"_q)
, _firewall(this, u"Allow in firewall"_q)
, _tabs(this, st::gbFeedTabs)
, _scroll(this)
, _empty(this, QString(), st::gbDlEmpty) {
	_send->setClickedCallback([=] { SendFile(_controller); });
	_receive->setClickedCallback([=] { ShowReceiveLinkBox(_controller); });
	_menuToggle->setClickedCallback([=] { showMainMenu(); });
	_signIn->setClickedCallback([=] {
		const auto url = Daemon::Instance().status().loginUrl;
		if (!url.isEmpty()) {
			QGuiApplication::clipboard()->setText(url);
			File::OpenUrl(url);
			_controller->showToast(u"Sign-in link opened and copied. On a "
				"friend's PC, send this link to the account owner: they "
				"open it and click Connect."_q);
		}
	});
	_signIn->hide();
	_firewall->setClickedCallback([=] {
		ShowFirewallBox(_controller);
	});
	_firewall->hide();

	_tabs->setSections({ u"RECEIVING"_q, u"SENDING"_q });
	_tabs->setActiveSectionFast(0);
	_tabs->sectionActivated() | rpl::on_next([=](int index) {
		_tab = index ? Tab::Sending : Tab::Receiving;
		if (_list) {
			_list->setTab(_tab);
		}
		updateEmpty();
	}, _tabs->lifetime());

	_list = _scroll->setOwnedWidget(object_ptr<List>(this, controller));
	_empty->setAttribute(Qt::WA_TransparentForMouseEvents);

	auto &daemon = Daemon::Instance();
	daemon.setWatching(true);
	daemon.updates() | rpl::on_next([=] {
		updateStatus();
		updateEmpty();
	}, lifetime());
	updateStatus();
	updateEmpty();
}

Widget::~Widget() {
	Daemon::Instance().setWatching(false);
}

void Widget::setInnerFocus() {
	setFocus();
}

void Widget::showMainMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = _controller;
	auto &daemon = Daemon::Instance();
	menu->addAction(u"Open received files folder"_q, [=] {
		auto folder = Daemon::Instance().status().downloadDir;
		if (folder.isEmpty()) {
			folder = Downloader::DefaultDownloadDir();
		}
		QDir().mkpath(folder);
		File::Launch(folder);
	}, &st::menuIconShowInFolder);
	const auto internet = daemon.internetEnabled();
	menu->addAction(internet
		? u"Turn off internet transfers"_q
		: u"Turn on internet transfers (test mode)"_q, [=] {
		if (internet) {
			Daemon::Instance().setInternetEnabled(false);
			return;
		}
		controller->show(Ui::MakeConfirmBox({
			.text = u"Until GB's own network server is ready, internet "
				"transfers use a Tailscale account in test mode. GB will "
				"show a sign-in link: both PCs must sign in with the SAME "
				"Tailscale account.\n\nSame Wi-Fi transfers work without "
				"this."_q,
			.confirmed = [=](Fn<void()> close) {
				Daemon::Instance().setInternetEnabled(true);
				close();
			},
			.confirmText = rpl::single(u"Turn on"_q),
		}));
	}, &st::menuIconSettings);
	menu->addAction(daemon.hasJoinKey()
		? u"Change join key..."_q
		: u"Use a join key..."_q, [=] {
		showJoinKeyBox();
	}, &st::menuIconLock);
	const auto url = daemon.status().loginUrl;
	if (!url.isEmpty()
		&& daemon.status().networkState == u"needs_login"_q) {
		menu->addAction(u"Copy sign-in link"_q, [=] {
			QGuiApplication::clipboard()->setText(url);
			controller->showToast(u"Sign-in link copied."_q);
		}, &st::menuIconCopy);
	}
	if (daemon.status().firewall != FirewallState::Ok) {
		menu->addAction(u"Allow in Windows Firewall"_q, [=] {
			ShowFirewallBox(controller);
		}, &st::menuIconPermissions);
	}
	menu->addAction(u"Restart transfer engine"_q, [=] {
		Daemon::Instance().restart();
	}, &st::menuIconRestore);
	menu->popup(QCursor::pos());
}

void Widget::showJoinKeyBox() {
	const auto controller = _controller;
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Join key"_q));
		box->setWidth(st::boxWideWidth);
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			u"Test mode: paste a reusable Tailscale auth key "
				"(tskey-auth-...) from the account owner's admin page "
				"(Settings, Keys). This PC then joins internet transfers "
				"without a browser sign-in. Leave empty to use the "
				"sign-in link instead. Keep the key secret."_q,
			st::boxLabel));
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			rpl::single(u"tskey-auth-..."_q),
			QString()));
		const auto submit = [=] {
			const auto key = field->getLastText().trimmed();
			if (!key.isEmpty() && !key.startsWith(u"tskey-"_q)) {
				field->showError();
				return;
			}
			auto &daemon = Daemon::Instance();
			daemon.setJoinKey(key);
			if (!key.isEmpty() && !daemon.internetEnabled()) {
				daemon.setInternetEnabled(true);
			}
			box->closeBox();
		};
		field->submits() | rpl::on_next(submit, field->lifetime());
		box->addButton(rpl::single(u"Save"_q), submit);
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
		box->setFocusCallback([=] { field->setFocusFast(); });
	}));
}

void Widget::updateStatus() {
	const auto &status = Daemon::Instance().status();
	auto text = QString();
	auto signIn = false;
	auto showFirewall = false;
	switch (status.engine) {
	case EngineState::Missing:
	case EngineState::Failed:
		text = status.engineError;
		break;
	case EngineState::Starting:
		text = u"Starting the transfer engine..."_q;
		break;
	case EngineState::Running: {
		const auto needsLanRule = status.firewall == FirewallState::Missing
			&& !status.lanFirewallOpen;
		const auto lan = status.lanAddrs.isEmpty()
			? u"Same Wi-Fi: no local network"_q
			: needsLanRule
			? u"Same Wi-Fi: allow firewall access on the sending PC"_q
			: (u"Same Wi-Fi: ready ("_q
				+ status.lanAddrs.front().section(':', 0, 0)
				+ ')');
		_ready = (status.lanAddrs.isEmpty() || needsLanRule)
			? QString()
			: (u"SAME WI-FI: READY "_q
				+ status.lanAddrs.front().section(':', 0, 0));
		auto internet = QString();
		const auto &state = status.networkState;
		if (state == u"running"_q) {
			internet = u"Internet: connected"_q;
		} else if (state == u"connecting"_q) {
			internet = u"Internet: connecting..."_q;
		} else if (state == u"needs_login"_q) {
			internet = u"Internet: sign-in needed"_q;
			signIn = !status.loginUrl.isEmpty();
		} else if (state == u"failed"_q) {
			internet = u"Internet: failed ("_q + status.networkError + ')';
		} else {
			internet = u"Internet: off"_q;
		}
		auto firewall = QString();
		if (status.firewall == FirewallState::Missing) {
			firewall = needsLanRule
				? u"Firewall: LAN rule missing or blocked"_q
				: u"Firewall: internet rule missing"_q;
			showFirewall = true;
		} else if (status.firewall == FirewallState::Fixing) {
			firewall = u"Firewall: waiting for permission..."_q;
		}
		text = Join({ lan, internet, firewall });
	} break;
	}
	_status->setText(text);
	if (_signIn->isHidden() == signIn
		|| _firewall->isHidden() == showFirewall) {
		_signIn->setVisible(signIn);
		_firewall->setVisible(showFirewall);
		resizeEvent(nullptr);
	}
}

void Widget::updateEmpty() {
	if (!_list) {
		return;
	}
	_empty->setText((_tab == Tab::Receiving)
		? u"Nothing received yet.\nWhen someone sends you a file with GB, "
			"it appears here. Same Wi-Fi goes at full LAN speed."_q
		: u"Nothing shared yet.\nPress \"Send a file\" to send any size "
			"of file directly to a chat."_q);
	_empty->setVisible(_list->empty());
	resizeEvent(nullptr);
}

void Widget::resizeEvent(QResizeEvent *e) {
	// Prototype: title + subtitle (ready label on the right), the status
	// line, tabs and rows in one ticked card, then SEND A FILE / PASTE.
	const auto &padding = st::gbHomePadding;
	const auto available = width() - padding.left() - padding.right();
	const auto contentWidth = std::max(
		std::min(available, st::gbHomeMaxWidth),
		0);
	const auto left = (width() - contentWidth) / 2;
	auto top = padding.top() + st::gbHomeTitleHeight + st::gbHomeSubHeight
		+ st::gbHomeSkip / 2;

	auto statusWidth = contentWidth;
	auto linksRight = left + contentWidth;
	for (const auto link : { _signIn.data(), _firewall.data() }) {
		if (!link->isHidden()) {
			linksRight -= link->width();
			link->moveToLeft(linksRight, top);
			linksRight -= st::gbDlFieldSkip;
			statusWidth -= link->width() + st::gbDlFieldSkip;
		}
	}
	_status->resizeToWidth(std::max(statusWidth, 0));
	_status->moveToLeft(left, top);
	top += std::max(_status->height(), st::gbDlSummaryHeight)
		+ st::gbHomeSkip / 2;

	const auto bottom = height() - padding.bottom() - _send->height()
		- st::gbHomeSkip;
	_card = QRect(left, top, contentWidth, std::max(bottom - top, 0));
	_tabs->resizeToWidth(contentWidth - 2);
	_tabs->moveToLeft(left + 1, top + 1);
	const auto listTop = top + 1 + _tabs->height();
	_scroll->setGeometry(
		left + 1,
		listTop,
		contentWidth - 2,
		std::max(_card.y() + _card.height() - listTop - 1, 0));
	if (_list) {
		_list->resizeToWidth(contentWidth - 2);
	}
	_empty->resizeToWidth(contentWidth - 2);
	_empty->moveToLeft(left + 1, listTop + st::gbDlEmptyTop);

	const auto buttonsTop = _card.y() + _card.height() + st::gbHomeSkip;
	_send->moveToLeft(left, buttonsTop);
	_receive->moveToLeft(
		left + _send->width() + st::gbDlFieldSkip,
		buttonsTop);
	_menuToggle->moveToLeft(
		_receive->x() + _receive->width() + st::gbDlFieldSkip,
		buttonsTop);
}

void Widget::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), Hud::Void());
	const auto &padding = st::gbHomePadding;
	const auto left = _card.x();
	auto top = padding.top();
	p.setPen(Hud::Ink());
	Hud::DrawTextIn(
		p,
		Hud::Tracked(st::gbHomeTitleFont, 0.04),
		QRect(left, top, width(), st::gbHomeTitleHeight),
		u"TRANSFERS"_q,
		style::al_left);
	if (!_ready.isEmpty()) {
		p.setPen(Hud::Ok());
		Hud::DrawTextIn(
			p,
			Hud::Tracked(st::gbHomeLabelFont, 0.14),
			QRect(
				left,
				top,
				_card.width(),
				st::gbHomeTitleHeight + st::gbHomeSubHeight),
			_ready,
			style::al_right);
	}
	top += st::gbHomeTitleHeight;
	p.setPen(Hud::InkDim());
	Hud::DrawTextIn(
		p,
		QFont(st::gbHomeSubFont->f),
		QRect(left, top, width(), st::gbHomeSubHeight),
		u"Direct PC-to-PC. No size limit. Same Wi-Fi uses the fast LAN path."_q,
		style::al_left);
	p.fillRect(_card, Hud::Panel());
	Hud::PaintTicks(p, _card, Hud::Line2());
}

} // namespace GB::Transfers
