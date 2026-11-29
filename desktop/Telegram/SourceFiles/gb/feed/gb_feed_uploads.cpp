/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_uploads.h"

#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_drive.h"
#include "gb/feed/gb_feed_posts.h"
#include "layout/layout_document_generic_preview.h"
#include "ui/painter.h"
#include "mainwindow.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"

#include <QtCore/QFileInfo>
#include <QtWidgets/QApplication>

namespace GB::Feed {
namespace {

void Notify(
		const base::weak_ptr<Window::SessionController> &weak,
		const QString &text) {
	if (const auto controller = weak.get()) {
		controller->showToast(text, crl::time(6000));
		QApplication::alert(controller->widget()->window());
	}
}

} // namespace

Uploads &Uploads::Instance() {
	static auto result = Uploads();
	return result;
}

void Uploads::start(
		not_null<Window::SessionController*> controller,
		const QString &path,
		QJsonObject body) {
	auto entry = Entry();
	entry.data.id = ++_lastId;
	entry.data.name = QFileInfo(path).fileName();
	entry.data.total = QFileInfo(path).size();
	entry.controller = base::make_weak(controller);
	entry.path = path;
	entry.body = std::move(body);
	_entries.push_back(std::move(entry));
	run(_lastId);
	controller->showToast(
		u"Uploading in the background. You can keep using GB; "
			"we'll tell you when your post is live."_q,
		crl::time(5000));
}

void Uploads::run(int id) {
	const auto entry = find(id);
	if (!entry) {
		return;
	}
	const auto controller = entry->controller.get();
	if (!controller) {
		entry->data.state = BackgroundUpload::State::Failed;
		entry->data.error = u"The window was closed."_q;
		refresh();
		return;
	}
	entry->data.state = BackgroundUpload::State::Uploading;
	entry->data.sent = 0;
	entry->data.error = QString();
	const auto weak = entry->controller;
	const auto name = entry->data.name;
	const auto failed = [=](QString error) {
		if (const auto e = find(id)) {
			e->data.state = BackgroundUpload::State::Failed;
			e->data.error = (error == u"file_too_big"_q)
				? u"This file is bigger than Telegram allows."_q
				: ErrorText(error);
			e->cancel = nullptr;
			refresh();
		}
		Notify(weak, u"Upload of \"%1\" failed."_q.arg(name));
	};
	entry->cancel = UploadToDrive(controller, entry->path, [=](
			UploadProgress p) {
		if (const auto e = find(id)) {
			e->data.sent = p.sent;
			if (p.total > 0) {
				e->data.total = p.total;
			}
			refresh();
		}
	}, [=](QJsonObject file) {
		const auto e = find(id);
		if (!e) {
			return;
		}
		e->data.state = BackgroundUpload::State::Posting;
		e->cancel = nullptr;
		refresh();
		auto body = e->body;
		body.insert(u"cloud_file_id"_q, file.value(u"id"_q));
		Api::For(controller).send(u"POST"_q, u"/v1/posts"_q, body, [=](
				const QJsonObject &) {
			if (const auto e = find(id)) {
				e->data.state = BackgroundUpload::State::Done;
				e->data.sent = e->data.total;
				refresh();
			}
			if (const auto strong = weak.get()) { Api::For(strong).notifyChanged(); }
			Notify(weak, u"✓ \"%1\" is uploaded. Your post is live."_q.arg(
				name));
		}, [=](const QString &error) { failed(error); });
	}, failed);
	refresh();
}

void Uploads::cancel(int id) {
	if (const auto e = find(id)) {
		if (const auto cancel = base::take(e->cancel)) {
			cancel();
		}
	}
	dismiss(id);
}

void Uploads::retry(int id) {
	run(id);
}

void Uploads::dismiss(int id) {
	_entries.erase(ranges::remove(_entries, id, [](const Entry &e) {
		return e.data.id;
	}), end(_entries));
	refresh();
}

auto Uploads::find(int id) -> Entry* {
	const auto i = ranges::find(_entries, id, [](const Entry &e) {
		return e.data.id;
	});
	return (i == end(_entries)) ? nullptr : &*i;
}

void Uploads::refresh() {
	_list.clear();
	for (const auto &entry : _entries) {
		_list.push_back(entry.data);
	}
	_changes.fire({});
}

const std::vector<BackgroundUpload> &Uploads::list() const {
	return _list;
}

rpl::producer<> Uploads::changes() const {
	return _changes.events();
}

bool Uploads::busy() const {
	return ranges::any_of(_list, [](const BackgroundUpload &u) {
		return u.state == BackgroundUpload::State::Uploading
			|| u.state == BackgroundUpload::State::Posting;
	});
}

UploadsBar::UploadsBar(QWidget *parent) : RpWidget(parent) {
	setMouseTracking(true);
	Uploads::Instance().changes() | rpl::on_next([=] {
		resizeToWidth(width());
		update();
	}, lifetime());
	resizeToWidth(width());
}

int UploadsBar::resizeGetHeight(int newWidth) {
	const auto count = int(Uploads::Instance().list().size());
	const auto result = count
		? (count * st::gbUploadRowHeight + st::gbFeedCardSkip)
		: 0;
	_buttons.clear();
	const auto &list = Uploads::Instance().list();
	const auto &font = st::semiboldFont;
	const auto &pad = st::gbFeedCardPadding;
	for (auto i = 0; i != count; ++i) {
		const auto &u = list[i];
		const auto top = i * st::gbUploadRowHeight;
		auto right = newWidth - pad.right();
		const auto add = [&](const QString &text, int action) {
			const auto w = font->width(text) + 2 * st::gbFeedSkip;
			const auto rect = QRect(
				right - w,
				top + (st::gbUploadRowHeight - st::gbUploadButtonHeight) / 2,
				w,
				st::gbUploadButtonHeight);
			_buttons.push_back({ rect, u.id, action, text });
			right -= w + st::gbFeedSkip;
		};
		using State = BackgroundUpload::State;
		if (u.state == State::Uploading) {
			add(u"Cancel"_q, 1);
		} else if (u.state == State::Failed) {
			add(u"Close"_q, 3);
			add(u"Retry"_q, 2);
		} else if (u.state == State::Done) {
			add(u"OK"_q, 3);
		}
	}
	return result;
}

void UploadsBar::paintEvent(QPaintEvent *e) {
	const auto &list = Uploads::Instance().list();
	if (list.empty()) {
		return;
	}
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto &pad = st::gbFeedCardPadding;
	using State = BackgroundUpload::State;
	for (auto i = 0; i != int(list.size()); ++i) {
		const auto &u = list[i];
		const auto row = QRect(
			0,
			i * st::gbUploadRowHeight,
			width(),
			st::gbUploadRowHeight - st::gbFeedSkip / 2);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBg);
		p.drawRoundedRect(row, st::gbFeedCardRadius, st::gbFeedCardRadius);

		// File type square.
		const auto preview = Layout::DocumentGenericPreview::Create(u.name);
		const auto thumb = st::gbUploadThumb;
		const auto thumbRect = QRect(
			pad.left(),
			row.y() + (row.height() - thumb) / 2,
			thumb,
			thumb);
		p.setBrush((u.state == State::Done)
			? st::boxTextFgGood->b
			: (u.state == State::Failed)
			? st::attentionButtonFg->b
			: preview.color);
		p.drawRoundedRect(thumbRect, thumb / 2., thumb / 2.);
		p.setPen(st::windowFgActive);
		p.setFont(st::semiboldFont);
		p.drawText(thumbRect, Qt::AlignCenter, (u.state == State::Done)
			? u"✓"_q
			: (u.state == State::Failed)
			? u"!"_q
			: u"↑"_q);

		// Text and progress.
		auto buttonsLeft = row.right() - pad.right();
		for (const auto &b : _buttons) {
			if (b.id == u.id) {
				buttonsLeft = std::min(buttonsLeft, b.rect.x());
			}
		}
		const auto left = thumbRect.right() + st::gbFeedSkip * 2;
		const auto available = std::max(buttonsLeft - left - st::gbFeedSkip, 1);
		const auto percent = (u.total > 0)
			? int(u.sent * 100 / u.total)
			: 0;
		const auto title = (u.state == State::Uploading)
			? u"Uploading %1% · "_q.arg(percent) + u.name
			: (u.state == State::Posting)
			? u"Publishing post · "_q + u.name
			: (u.state == State::Done)
			? u"Posted · "_q + u.name
			: u"Upload failed · "_q + u.name;
		const auto sub = (u.state == State::Failed)
			? u.error
			: (u.state == State::Done)
			? u"Your post is live in the Feed."_q
			: (FormatBytes(u.sent) + u" of "_q + FormatBytes(u.total)
				+ u" · you can keep using GB"_q);
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg);
		p.drawText(
			left,
			row.y() + st::gbUploadTitleTop + st::semiboldFont->ascent,
			st::semiboldFont->elided(title, available));
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			left,
			row.y() + st::gbUploadSubTop + st::normalFont->ascent,
			st::normalFont->elided(sub, available));
		if (u.state == State::Uploading || u.state == State::Posting) {
			const auto bar = QRect(
				left,
				row.y() + st::gbUploadBarTop,
				available,
				st::gbUploadBarHeight);
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(bar, bar.height() / 2., bar.height() / 2.);
			const auto filled = (u.state == State::Posting)
				? bar.width()
				: (bar.width() * percent / 100);
			if (filled > 0) {
				p.setBrush(st::windowActiveTextFg);
				p.drawRoundedRect(
					QRect(bar.x(), bar.y(), filled, bar.height()),
					bar.height() / 2.,
					bar.height() / 2.);
			}
		}
	}
	const auto &font = st::semiboldFont;
	for (auto i = 0; i != int(_buttons.size()); ++i) {
		const auto &b = _buttons[i];
		p.setPen(Qt::NoPen);
		p.setBrush((i == _over) ? st::lightButtonBgOver : st::lightButtonBg);
		p.drawRoundedRect(
			b.rect,
			b.rect.height() / 2.,
			b.rect.height() / 2.);
		p.setFont(font);
		p.setPen(st::lightButtonFg);
		p.drawText(b.rect, Qt::AlignCenter, b.text);
	}
}

void UploadsBar::mouseMoveEvent(QMouseEvent *e) {
	auto over = -1;
	for (auto i = 0; i != int(_buttons.size()); ++i) {
		if (_buttons[i].rect.contains(e->pos())) {
			over = i;
		}
	}
	if (_over != over) {
		_over = over;
		setCursor((over >= 0) ? style::cur_pointer : style::cur_default);
		update();
	}
}

void UploadsBar::leaveEventHook(QEvent *e) {
	if (_over >= 0) {
		_over = -1;
		setCursor(style::cur_default);
		update();
	}
}

void UploadsBar::mouseReleaseEvent(QMouseEvent *e) {
	for (const auto &b : _buttons) {
		if (b.rect.contains(e->pos())) {
			const auto id = b.id;
			const auto action = b.action;
			crl::on_main(this, [=] {
				auto &uploads = Uploads::Instance();
				if (action == 1) {
					uploads.cancel(id);
				} else if (action == 2) {
					uploads.retry(id);
				} else {
					uploads.dismiss(id);
				}
			});
			return;
		}
	}
}

} // namespace GB::Feed
