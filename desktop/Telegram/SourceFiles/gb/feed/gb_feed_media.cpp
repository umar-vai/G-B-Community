/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_media.h"

#include "chat_helpers/tabbed_panel.h"
#include "chat_helpers/tabbed_selector.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "gb/feed/gb_feed_api.h"
#include "inline_bots/inline_bot_result.h"
#include "main/main_session.h"
#include "ui/painter.h"
#include "ui/widgets/fields/input_field.h"
#include "window/window_session_controller.h"
#include "styles/style_chat_helpers.h"
#include "styles/style_gb.h"

#include <QtCore/QFile>

namespace GB::Feed {
namespace {

[[nodiscard]] bool IsClip(const QString &url) {
	return url.endsWith(u".mp4"_q, Qt::CaseInsensitive)
		|| url.endsWith(u".gif"_q, Qt::CaseInsensitive);
}

} // namespace

GifView::GifView(QWidget *parent, const QString &url, int maxWidth)
: RpWidget(parent)
, _maxWidth(maxWidth)
, _original(maxWidth, maxWidth * 3 / 4) {
	const auto weak = QPointer<GifView>(this);
	if (IsClip(url)) {
		Api::Instance().loadBytes(url, [=](QByteArray bytes) {
			if (const auto strong = weak.data()) {
				strong->_clip = ::Media::Clip::MakeReader(
					bytes,
					[=](::Media::Clip::Notification notification) {
						if (const auto strong = weak.data()) {
							strong->clipCallback(notification);
						}
					});
			}
		});
	} else {
		Api::Instance().loadImage(url, [=](QImage image) {
			if (const auto strong = weak.data()) {
				strong->_original = image.size();
				strong->_image = std::move(image);
				strong->resizeToWidth(strong->width());
				strong->update();
			}
		});
	}
	resize(_maxWidth, _original.height());
}

void GifView::clipCallback(::Media::Clip::Notification notification) {
	using namespace ::Media::Clip;
	if (!_clip) {
		return;
	}
	if (notification == Notification::Reinit) {
		if (_clip->state() == State::Error) {
			_clip.setBad();
			update();
			return;
		}
		if (_clip->ready() && !_clip->started()) {
			_original = QSize(_clip->width(), _clip->height());
			resizeToWidth(width());
			_clip->start({
				.frame = frameSize() * style::DevicePixelRatio(),
				.factor = style::DevicePixelRatio(),
			});
		}
	}
	update();
}

QSize GifView::frameSize() const {
	if (_original.isEmpty()) {
		return QSize(_maxWidth, _maxWidth * 3 / 4);
	}
	auto result = _original.scaled(
		QSize(_maxWidth, st::gbFeedGifMaxHeight),
		Qt::KeepAspectRatio);
	if (result.width() > _original.width()
		&& _original.width() >= _maxWidth / 2) {
		result = _original;
	}
	return QSize(std::max(result.width(), 1), std::max(result.height(), 1));
}

int GifView::resizeGetHeight(int newWidth) {
	return frameSize().height();
}

void GifView::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	auto hq = PainterHighQualityEnabler(p);
	const auto rect = QRect(QPoint(), frameSize());
	auto path = QPainterPath();
	path.addRoundedRect(rect, st::roundRadiusLarge, st::roundRadiusLarge);
	p.setClipPath(path);
	if (_clip && _clip->started()) {
		const auto paused = !window()->isActiveWindow();
		p.drawImage(rect, _clip->current({
			.frame = rect.size() * style::DevicePixelRatio(),
			.factor = style::DevicePixelRatio(),
		}, paused ? 0 : crl::now()));
	} else if (!_image.isNull()) {
		p.drawImage(rect, _image);
	} else {
		p.fillRect(rect, st::windowBgOver);
		p.setPen(st::windowSubTextFg);
		p.setFont(st::semiboldFont);
		p.drawText(rect, Qt::AlignCenter, u"GIF"_q);
	}
}

MediaPicker::MediaPicker(
	not_null<Window::SessionController*> controller,
	not_null<QWidget*> outer,
	not_null<Ui::RpWidget*> toggle,
	Ui::InputField *field,
	Fn<void(QString key, QString url)> chosen)
: _controller(controller)
, _toggle(toggle)
, _chosen(std::move(chosen)) {
	using Selector = ChatHelpers::TabbedSelector;
	_panel = base::make_unique_q<ChatHelpers::TabbedPanel>(
		outer,
		controller,
		object_ptr<Selector>(
			nullptr,
			controller->uiShow(),
			Window::GifPauseReason::Layer,
			field ? Selector::Mode::Full : Selector::Mode::StickersAndGifs));
	_panel->setDesiredHeightValues(
		1.,
		st::emojiPanMinHeight / 2,
		st::emojiPanMinHeight);
	_panel->hide();
	const auto selector = _panel->selector();
	selector->setCurrentPeer(controller->session().user().get());
	const auto weakField = QPointer<Ui::InputField>(field);
	selector->emojiChosen(
	) | rpl::on_next([=](ChatHelpers::EmojiChosen data) {
		if (const auto strong = weakField.data()) {
			Ui::InsertEmojiAtCursor(strong->textCursor(), data.emoji);
		}
	}, _lifetime);
	selector->fileChosen(
	) | rpl::on_next([=](ChatHelpers::FileChosen data) {
		_panel->hideAnimated();
		upload(data.document);
	}, _lifetime);
	selector->inlineResultChosen(
	) | rpl::on_next([=](ChatHelpers::InlineChosen data) {
		_panel->hideAnimated();
		if (const auto document = data.result->document()) {
			upload(document);
		} else {
			_controller->showToast(u"This GIF can't be used here."_q);
		}
	}, _lifetime);

	toggle->installEventFilter(_panel.get());
	outer->installEventFilter(_panel.get());
}

MediaPicker::~MediaPicker() = default;

void MediaPicker::toggle() {
	updateGeometry();
	_panel->toggleAnimated();
}

void MediaPicker::updateGeometry() {
	const auto parent = _panel->parentWidget();
	const auto global = _toggle->mapToGlobal(QPoint(_toggle->width(), 0));
	const auto local = parent->mapFromGlobal(global);
	_panel->moveBottomRight(local.y(), std::min(
		local.x() + _panel->width() / 2,
		parent->width()));
}

void MediaPicker::upload(not_null<DocumentData*> document) {
	if (const auto sticker = document->sticker()) {
		if (!sticker->isStatic()) {
			_controller->showToast(
				u"Animated stickers can't be used yet. Pick a GIF or a "
					"regular sticker."_q);
			return;
		}
	} else if (!document->isGifv() && !document->isAnimation()) {
		_controller->showToast(u"Pick a GIF or a sticker."_q);
		return;
	}
	if (document->size > 8 * 1024 * 1024) {
		_controller->showToast(u"This GIF is too big (8 MB max)."_q);
		return;
	}
	const auto media = document->createMediaView();
	const auto controller = _controller;
	const auto chosen = _chosen;
	const auto send = [=](QByteArray bytes) {
		controller->showToast(u"Adding the GIF..."_q);
		Api::For(controller).uploadBytes(bytes, [=](const QJsonObject &r) {
			chosen(
				r.value(u"key"_q).toString(),
				r.value(u"url"_q).toString());
		}, [=](const QString &error) {
			controller->showToast(ErrorText(error));
		});
	};
	const auto ready = [=] {
		auto bytes = media->bytes();
		if (bytes.isEmpty()) {
			auto file = QFile(document->filepath(true));
			if (file.open(QIODevice::ReadOnly)) {
				bytes = file.readAll();
			}
		}
		if (bytes.isEmpty()) {
			return false;
		}
		send(QByteArray(bytes.constData(), bytes.size()));
		return true;
	};
	_loading.destroy();
	if (ready()) {
		return;
	}
	document->save(document->stickerOrGifOrigin(), QString());
	document->session().downloaderTaskFinished(
	) | rpl::on_next([=] {
		if (media->loaded() && ready()) {
			_loading.destroy();
		}
	}, _loading);
}

} // namespace GB::Feed
