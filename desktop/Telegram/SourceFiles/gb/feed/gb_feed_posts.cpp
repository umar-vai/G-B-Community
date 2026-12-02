/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_posts.h"

#include "gb/shell/gb_hud.h"

#include "core/file_utilities.h"
#include "data/data_changes.h"
#include "data/data_user.h"
#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_boxes.h"
#include "gb/feed/gb_feed_drive.h"
#include "gb/feed/gb_feed_identity.h"
#include "gb/feed/gb_feed_media.h"
#include "gb/feed/gb_feed_reactions.h"
#include "gb/transfers/gb_tr_boxes.h"
#include "layout/layout_document_generic_preview.h"
#include "main/main_session.h"
#include "settings/settings_common.h"
#include "ui/boxes/confirm_box.h"
#include "ui/effects/ripple_animation.h"
#include "ui/emoji_config.h"
#include "ui/empty_userpic.h"
#include "ui/filter_icons.h"
#include "ui/painter.h"
#include "ui/text/text_entity.h"
#include "ui/text/text_utilities.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/wrap/slide_wrap.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_gb.h"
#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QMouseEvent>
#include <QtGui/QGuiApplication>

namespace GB::Feed {
namespace {

// Corner ticks of a "GnB Uplink" panel: four short L marks.
void PaintHudTicks(QPainter &p, QRect r) {
	const auto t = st::gbHudTick;
	const auto w = std::max(1, style::ConvertScale(1));
	const auto color = st::windowSubTextFg->c;
	const auto l = r.x(), top = r.y();
	const auto rr = r.x() + r.width(), b = r.y() + r.height();
	p.fillRect(l, top, t, w, color);
	p.fillRect(l, top, w, t, color);
	p.fillRect(rr - t, top, t, w, color);
	p.fillRect(rr - w, top, w, t, color);
	p.fillRect(l, b - w, t, w, color);
	p.fillRect(l, b - t, w, t, color);
	p.fillRect(rr - t, b - w, t, w, color);
	p.fillRect(rr - w, b - t, w, t, color);
}


[[nodiscard]] int64 IdOf(const QJsonValue &value) {
	return value.toVariant().toLongLong();
}

// Lists are kept in memory, so coming back to the Feed from a chat shows
// the same posts at the same place instead of loading everything again.
constexpr auto kCacheLifetime = crl::time(10 * 60 * 1000);

struct ListCache {
	QJsonArray posts;
	QString cursor;
	crl::time loaded = 0;
};

using ListKey = std::pair<uint64, QString>;

[[nodiscard]] base::flat_map<ListKey, ListCache> &Caches() {
	static auto result = base::flat_map<ListKey, ListCache>();
	return result;
}

void UpdateCachedPost(uint64 viewer, const QJsonObject &post) {
	const auto id = IdOf(post.value(u"id"_q));
	for (auto &[key, cache] : Caches()) {
		if (key.first != viewer) {
			continue;
		}
		for (auto i = 0; i != cache.posts.size(); ++i) {
			if (IdOf(cache.posts[i].toObject().value(u"id"_q)) == id) {
				cache.posts[i] = post;
			}
		}
	}
}

[[nodiscard]] QString PrivacyLabel(const QString &privacy) {
	if (privacy == u"friends"_q) {
		return u"Friends"_q;
	} else if (privacy == u"only_me"_q) {
		return u"Only me"_q;
	} else if (privacy == u"community"_q) {
		return QString();
	}
	return u"Public"_q;
}

// A clickable row: userpic, name and a subtitle line.
class Header final : public Ui::AbstractButton {
public:
	Header(
		QWidget *parent,
		const QJsonObject &user,
		const QString &sub,
		not_null<Main::Session*> session)
	: AbstractButton(parent)
	, _userpic(this, user, st::gbFeedUserpic, session)
	, _name(this, DisplayName(user, session), st::gbFeedName)
	, _sub(this, sub, st::gbFeedSub) {
		const auto weak = QPointer<Header>(this);
		ResolveTelegramUser(user, session, [=](not_null<UserData*> tg) {
			if (const auto strong = weak.data(); strong && !tg->name().isEmpty()) {
				strong->_name->setText(tg->name());
				strong->resizeToWidth(strong->width());
			}
		});
		_userpic->setAttribute(Qt::WA_TransparentForMouseEvents);
		_name->setAttribute(Qt::WA_TransparentForMouseEvents);
		_sub->setAttribute(Qt::WA_TransparentForMouseEvents);
		resize(width(), st::gbFeedHeaderHeight);
	}

	void setRightSkip(int skip) {
		_rightSkip = skip;
		resizeToWidth(width());
	}

protected:
	// "TG": this person is a real Telegram user (name and photo come from
	// their Telegram account).
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto &font = st::gbFeedTgFont;
		const auto text = u"TG"_q;
		const auto padH = style::ConvertScale(4);
		const auto padV = style::ConvertScale(2);
		const auto w = font->width(text) + padH * 2;
		const auto h = font->height + padV * 2;
		const auto x = _name->x() + _name->width() + st::gbFeedSkip / 2;
		if (x + w > width() - _rightSkip) {
			return;
		}
		const auto y = _name->y() + (_name->height() - h) / 2;
		p.setPen(st::windowSubTextFg);
		p.setBrush(Qt::NoBrush);
		p.drawRect(x, y, w - 1, h - 1);
		p.setFont(font);
		p.drawText(QRect(x, y, w, h), Qt::AlignCenter, text);
	}

	int resizeGetHeight(int newWidth) override {
		const auto tagSpace = st::gbFeedTgFont->width(u"TG"_q)
			+ style::ConvertScale(8)
			+ st::gbFeedSkip;
		const auto available = std::max(
			newWidth - st::gbFeedNameLeft - _rightSkip - tagSpace,
			1);
		_userpic->moveToLeft(0, (st::gbFeedHeaderHeight - st::gbFeedUserpic) / 2);
		_name->resizeToNaturalWidth(available);
		_name->moveToLeft(st::gbFeedNameLeft, st::gbFeedNameTop);
		_sub->resizeToNaturalWidth(available);
		_sub->moveToLeft(st::gbFeedNameLeft, st::gbFeedSubTop);
		return st::gbFeedHeaderHeight;
	}

private:
	object_ptr<Userpic> _userpic;
	object_ptr<Ui::FlatLabel> _name;
	object_ptr<Ui::FlatLabel> _sub;
	int _rightSkip = 0;

};

// The "file" block of need/have posts, like a Telegram document row.
class FileBlock final : public Ui::RpWidget {
public:
	FileBlock(QWidget *parent, const QJsonObject &file, const QString &kind, bool removed)
	: RpWidget(parent)
	, _name(file.value(u"name"_q).toString())
	, _kind(kind) {
		_removed = removed;
		const auto size = IdOf(file.value(u"size"_q));
		const auto category = file.value(u"category"_q).toString();
		_specs.push_back({ u"SIZE"_q, size > 0 ? FormatBytes(size) : u"—"_q });
		_specs.push_back({
			u"TYPE"_q,
			category.isEmpty() ? u"FILE"_q : category.toUpper(),
		});
		_specs.push_back({
			u"ROUTE"_q,
			(kind == u"need"_q) ? u"REQUEST"_q
				: (kind == u"file"_q) ? (removed ? u"UNAVAILABLE"_q : u"CLOUD"_q)
				: u"P2P OFFER"_q,
		});
		const auto sha = file.value(u"sha256"_q).toString();
		if (!sha.isEmpty()) {
			_specs.push_back({ u"SHA-256"_q, sha.left(4) + u"…"_q + sha.right(4) });
		}
		resize(width(), st::gbFeedFileHeight);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return st::gbFeedFileHeight;
	}

	// "GnB Uplink" payload panel: file row on top, a spec grid below.
	void paintEvent(QPaintEvent *e) override {
		auto p = Painter(this);
		const auto line = std::max(1, style::ConvertScale(1));
		const auto border = st::windowBgRipple->c;
		p.fillRect(rect(), Hud::Void());
		p.fillRect(0, 0, width(), line, border);
		p.fillRect(0, height() - line, width(), line, border);
		p.fillRect(0, 0, line, height(), border);
		p.fillRect(width() - line, 0, line, height(), border);

		const auto pad = st::gbFeedPayloadPad;
		const auto split = st::gbFeedPayloadTop;
		const auto size = st::gbFeedFileThumb;
		const auto top = (split - size) / 2;

		// Extension box: outlined, like a file glyph.
		auto ext = QFileInfo(_name).suffix().left(4).toUpper();
		if (ext.isEmpty()) {
			ext = u"FILE"_q;
		}
		p.setPen(st::windowSubTextFg);
		p.setBrush(Hud::Void());
		p.drawRect(pad, top, size - 1, size - 1);
		p.setFont(st::gbFeedPayloadValue);
		p.setPen(st::windowFg);
		p.drawText(QRect(pad, top, size, size), Qt::AlignCenter, ext);

		// Kind tag on the right: HAVE (green) or NEED (amber).
		const auto badge = KindLabel(_kind).toUpper();
		auto right = width() - pad;
		if (!badge.isEmpty()) {
			const auto &font = st::gbFeedPayloadValue;
			const auto tw = font->width(badge) + style::ConvertScale(12);
			const auto th = font->height + style::ConvertScale(6);
			const auto color = (_kind == u"need"_q)
				? QColor(0xFF, 0xC8, 0x61)
				: st::dialogsOnlineBadgeFg->c;
			p.setPen(color);
			p.setBrush(Qt::NoBrush);
			p.drawRect(right - tw, (split - th) / 2, tw - 1, th - 1);
			p.setFont(font);
			p.drawText(QRect(right - tw, (split - th) / 2, tw, th), Qt::AlignCenter, badge);
			right -= tw + pad;
		}

		const auto left = pad + size + pad;
		const auto available = std::max(right - left, 0);
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg);
		p.drawText(
			left,
			top + st::semiboldFont->ascent + style::ConvertScale(4),
			st::semiboldFont->elided(_name, available));
		p.setFont(st::gbFeedPayloadLabel);
		p.setPen(st::windowSubTextFg);
		const auto hint = (_kind == u"need"_q)
			? u"WANTED · ANYONE CAN ANSWER"_q
			: (_kind == u"file"_q)
			? (_removed ? u"FILE REMOVED"_q : u"STORED IN TELEGRAM CLOUD"_q)
			: u"OFFERED BY OWNER"_q;
		p.drawText(
			left,
			top + size - style::ConvertScale(6),
			st::gbFeedPayloadLabel->elided(hint, available));

		// Spec grid.
		p.fillRect(0, split, width(), line, border);
		const auto columns = int(_specs.size());
		if (!columns) {
			return;
		}
		const auto cell = width() / columns;
		for (auto i = 0; i != columns; ++i) {
			const auto x = i * cell;
			if (i) {
				p.fillRect(x, split, line, height() - split, border);
			}
			const auto &[label, value] = _specs[i];
			p.setFont(st::gbFeedPayloadLabel);
			p.setPen(st::windowSubTextFg);
			p.drawText(
				x + pad,
				split + pad + st::gbFeedPayloadLabel->ascent,
				label);
			p.setFont(st::gbFeedPayloadValue);
			p.setPen(st::windowFg);
			p.drawText(
				x + pad,
				split + pad + st::gbFeedPayloadLabel->height
					+ style::ConvertScale(4) + st::gbFeedPayloadValue->ascent,
				st::gbFeedPayloadValue->elided(value, cell - pad * 2));
		}
	}

private:
	const QString _name;
	const QString _kind;
	bool _removed = false;
	std::vector<std::pair<QString, QString>> _specs;

};

// A post picture, scaled to the card width.
class Picture final : public Ui::RpWidget {
public:
	Picture(QWidget *parent, const QString &url) : RpWidget(parent) {
		resize(width(), 0);
		const auto weak = QPointer<Picture>(this);
		Api::Instance().loadImage(url, [=](QImage image) {
			if (const auto strong = weak.data()) {
				strong->_image = std::move(image);
				strong->resizeToWidth(strong->width());
				strong->update();
			}
		});
		setCursor(style::cur_pointer);
		_url = url;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		if (_image.isNull() || newWidth <= 0) {
			return 0;
		}
		const auto ratio = _image.height() / float64(_image.width());
		return std::min(int(newWidth * ratio), int(st::gbFeedImageMaxHeight));
	}

	void paintEvent(QPaintEvent *e) override {
		if (_image.isNull()) {
			return;
		}
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto scaled = _image.size().scaled(size(), Qt::KeepAspectRatio);
		const auto rect = QRect(
			QPoint((width() - scaled.width()) / 2, 0),
			scaled);
		auto path = QPainterPath();
		path.addRoundedRect(rect, st::gbFeedCardRadius, st::gbFeedCardRadius);
		p.setClipPath(path);
		p.drawImage(rect, _image);
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		File::OpenUrl(_url);
	}

private:
	QImage _image;
	QString _url;

};

// Several post pictures in a grid like Facebook: two side by side, more
// in rows of two, the fourth cell shows "+N" when there are more.
class Album final : public Ui::RpWidget {
public:
	Album(QWidget *parent, const QStringList &urls)
	: RpWidget(parent)
	, _urls(urls) {
		_images.resize(_urls.size());
		const auto weak = QPointer<Album>(this);
		for (auto i = 0; i != int(_urls.size()) && i < kShown; ++i) {
			Api::Instance().loadImage(_urls[i], [=](QImage image) {
				if (const auto strong = weak.data()) {
					strong->_images[i] = std::move(image);
					strong->update();
				}
			});
		}
		setCursor(style::cur_pointer);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto shown = std::min(int(_urls.size()), kShown);
		const auto rows = (shown + 1) / 2;
		const auto cell = (newWidth - kSkip) / 2;
		return rows * cell + (rows - 1) * kSkip;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		auto path = QPainterPath();
		path.addRoundedRect(rect(), st::gbFeedCardRadius, st::gbFeedCardRadius);
		p.setClipPath(path);
		const auto shown = std::min(int(_urls.size()), kShown);
		for (auto i = 0; i != shown; ++i) {
			const auto r = cellRect(i);
			const auto &image = _images[i];
			if (image.isNull()) {
				p.fillRect(r, Hud::Void());
			} else {
				const auto scaled = image.size().scaled(
					r.size(),
					Qt::KeepAspectRatioByExpanding);
				p.save();
				p.setClipRect(r, Qt::IntersectClip);
				p.drawImage(
					QRect(
						r.x() - (scaled.width() - r.width()) / 2,
						r.y() - (scaled.height() - r.height()) / 2,
						scaled.width(),
						scaled.height()),
					image);
				p.restore();
			}
			if (i == kShown - 1 && int(_urls.size()) > kShown) {
				p.fillRect(r, QColor(0, 0, 0, 120));
				p.setPen(st::activeButtonFg);
				p.setFont(st::gbComposeIconFont);
				p.drawText(
					r,
					Qt::AlignCenter,
					u"+%1"_q.arg(int(_urls.size()) - kShown + 1));
			}
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		const auto shown = std::min(int(_urls.size()), kShown);
		for (auto i = 0; i != shown; ++i) {
			if (cellRect(i).contains(e->pos())) {
				File::OpenUrl(_urls[i]);
				return;
			}
		}
	}

private:
	static constexpr auto kShown = 4;
	static constexpr auto kSkip = 3;

	[[nodiscard]] QRect cellRect(int index) const {
		const auto shown = std::min(int(_urls.size()), kShown);
		const auto cell = (width() - kSkip) / 2;
		if (shown == 3 && index == 2) {
			return QRect(0, cell + kSkip, width(), cell);
		}
		return QRect(
			(index % 2) * (cell + kSkip),
			(index / 2) * (cell + kSkip),
			cell,
			cell);
	}

	QStringList _urls;
	std::vector<QImage> _images;

};

// One button of the Like / Comment / Share bar: an icon (or the emoji you
// reacted with) and a label, centered, with Telegram's ripple on click.
class ActionButton final : public Ui::RippleButton {
public:
	ActionButton(QWidget *parent)
	: RippleButton(parent, st::defaultRippleAnimation) {
		resize(width(), st::gbFeedActionsHeight);
	}

	void setContent(
			const style::icon *icon,
			const QString &emoji,
			const QString &text,
			bool active) {
		_icon = icon;
		_emoji = emoji.isEmpty() ? nullptr : Ui::Emoji::Find(emoji);
		if (_reaction != emoji) {
			// A new reaction needs its own picture; the cached one is the
			// old reaction's (this made a changed reaction look reverted).
			_reactionImage = QImage();
		}
		_reaction = emoji;
		_text = text.toUpper(); // GB Uplink: mono upper-case actions
		_active = active;
		update();
	}

	// Draw `_reaction` with Telegram's own reaction picture.
	void setSession(not_null<Main::Session*> session) {
		_session = session;
		session->downloaderTaskFinished(
		) | rpl::filter([=] {
			return !_reaction.isEmpty() && _reactionImage.isNull();
		}) | rpl::on_next([=] {
			update();
		}, lifetime());
	}

	void setIconHidden(bool hidden) {
		_iconHidden = hidden;
		update();
	}

	[[nodiscard]] QRect iconGeometry() const {
		const auto &font = st::gbHudMonoStyle.font;
		const auto iconSize = st::gbFeedActionIcon;
		const auto full = iconSize
			+ st::gbFeedActionIconSkip
			+ font->width(_text);
		return QRect(
			(width() - full) / 2,
			(height() - iconSize) / 2,
			iconSize,
			iconSize);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		if (isOver()) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(rect(), st::gbFeedCardRadius, st::gbFeedCardRadius);
		}
		paintRipple(p, 0, 0);

		const auto &font = st::gbHudMonoStyle.font;
		const auto textWidth = font->width(_text);
		const auto iconSize = st::gbFeedActionIcon;
		const auto skip = st::gbFeedActionIconSkip;
		const auto full = iconSize + skip + textWidth;
		auto left = (width() - full) / 2;
		const auto top = (height() - iconSize) / 2;
		if (_session && !_reaction.isEmpty() && _reactionImage.isNull()) {
			_reactionImage = ReactionImage(_session, _reaction);
		}
		if (_iconHidden) {
		} else if (!_reactionImage.isNull()) {
			auto hq = PainterHighQualityEnabler(p);
			p.drawImage(QRect(left, top, iconSize, iconSize), _reactionImage);
		} else if (_emoji) {
			const auto size = Ui::Emoji::GetSizeNormal();
			const auto drawn = size / style::DevicePixelRatio();
			Ui::Emoji::Draw(
				p,
				_emoji,
				size,
				left + (iconSize - drawn) / 2,
				(height() - drawn) / 2);
		} else if (_icon) {
			_icon->paint(
				p,
				left + (iconSize - _icon->width()) / 2,
				(height() - _icon->height()) / 2,
				width());
		}
		left += iconSize + skip;
		p.setFont(font);
		p.setPen(_active ? st::windowActiveTextFg : st::windowSubTextFg);
		p.drawText(
			left,
			(height() - font->height) / 2 + font->ascent,
			_text);
	}

	QImage prepareRippleMask() const override {
		return Ui::RippleAnimation::RoundRectMask(
			size(),
			st::roundRadiusLarge);
	}

private:
	const style::icon *_icon = nullptr;
	EmojiPtr _emoji = nullptr;
	QString _reaction;
	QImage _reactionImage;
	Main::Session *_session = nullptr;
	QString _text;
	bool _active = false;
	bool _iconHidden = false;

};

// Facebook's reaction summary: up to three emoji in overlapping round
// bubbles with the total next to them, big enough to read.
class ReactionSummary final : public Ui::AbstractButton {
public:
	ReactionSummary(
		QWidget *parent,
		not_null<Main::Session*> session,
		const QStringList &emoji,
		int count)
	: AbstractButton(parent)
	, _session(session) {
		session->downloaderTaskFinished(
		) | rpl::on_next([=] {
			update();
		}, lifetime());
		setContent(emoji, count);
	}

	void setContent(const QStringList &emoji, int count) {
		_emoji.clear();
		_texts.clear();
		_images.clear();
		_count = QString::number(count);
		for (const auto &text : emoji) {
			if (const auto found = Ui::Emoji::Find(text)) {
				_emoji.push_back(found);
				_texts.push_back(text);
				_images.push_back(QImage());
			}
			if (_emoji.size() == 3) {
				break;
			}
		}
		const auto bubble = st::gbFeedReactionBubble;
		const auto shown = std::max(int(_emoji.size()), 1);
		resize(
			bubble + (shown - 1) * (bubble - st::gbFeedReactionOverlap)
				+ st::gbFeedSkip / 2
				+ st::normalFont->width(_count) + 2,
			st::gbFeedSummaryHeight);
		update();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto bubble = st::gbFeedReactionBubble;
		const auto top = (height() - bubble) / 2;
		const auto size = Ui::Emoji::GetSizeNormal();
		const auto drawn = size / style::DevicePixelRatio();
		auto left = 0;
		for (auto i = int(_emoji.size()); i != 0;) {
			--i;
			const auto x = i * (bubble - st::gbFeedReactionOverlap);
			p.setPen(QPen(Hud::Line(), st::lineWidth));
			p.setBrush(Hud::Void());
			p.drawEllipse(QRect(x, top, bubble, bubble));
			if (_images[i].isNull()) {
				_images[i] = ReactionImage(_session, _texts[i]);
			}
			if (!_images[i].isNull()) {
				const auto inner = st::gbFeedReactionInner;
				p.drawImage(
					QRect(
						x + (bubble - inner) / 2,
						top + (bubble - inner) / 2,
						inner,
						inner),
					_images[i]);
			} else {
				Ui::Emoji::Draw(
					p,
					_emoji[i],
					size,
					x + (bubble - drawn) / 2,
					top + (bubble - drawn) / 2);
			}
			left = std::max(left, x + bubble);
		}
		p.setFont(isOver() ? st::normalFont->underline() : st::normalFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			left + st::gbFeedSkip / 2,
			(height() - st::normalFont->height) / 2 + st::normalFont->ascent,
			_count);
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	const not_null<Main::Session*> _session;
	std::vector<EmojiPtr> _emoji;
	QStringList _texts;
	std::vector<QImage> _images;
	QString _count;

};

[[nodiscard]] QString CountText(int count, const QString &one, const QString &many) {
	return QString::number(count) + ' ' + ((count == 1) ? one : many);
}

// A comment under a post, Facebook style: a small userpic, a gray bubble
// with the bold name and the text, and "time · Reply · Edit · Delete"
// under it.
class CommentBubble final : public Ui::RpWidget {
public:
	CommentBubble(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const QJsonObject &comment,
		const QJsonObject &post,
		Fn<void()> changed)
	: RpWidget(parent)
	, _userpic(
		this,
		comment.value(u"author"_q).toObject(),
		st::gbFeedCommentUserpic,
		&controller->session())
	, _label(this, st::gbFeedText)
	, _links(this) {
		const auto author = comment.value(u"author"_q).toObject();
		const auto userId = uint64(IdOf(author.value(u"id"_q)));
		_userpic->setAttribute(Qt::WA_TransparentForMouseEvents);
		auto text = Ui::Text::Bold(DisplayName(author));
		const auto body = comment.value(u"text"_q).toString();
		if (!body.isEmpty()) {
			text.append('\n').append(body);
		}
		const auto gif = comment.value(u"gif"_q).toString();
		if (!gif.isEmpty()) {
			_gif.create(this, gif, st::gbFeedCommentGifWidth);
			_gif->setAttribute(Qt::WA_TransparentForMouseEvents);
			_gif->show();
			_gif->heightValue() | rpl::on_next([=] {
				resizeToWidth(width());
			}, _gif->lifetime());
		}
		_label->setMarkedText(text);
		_label->setAttribute(Qt::WA_TransparentForMouseEvents);

		const auto id = IdOf(comment.value(u"id"_q));
		const auto mine = comment.value(u"mine"_q).toBool();
		const auto postMine = post.value(u"mine"_q).toBool();
		auto when = RelativeTime(IdOf(comment.value(u"created_at"_q)));
		if (!comment.value(u"edited_at"_q).isNull()
			&& !comment.value(u"edited_at"_q).isUndefined()) {
			when += u" · edited"_q;
		}
		const auto time = Ui::CreateChild<Ui::FlatLabel>(
			_links.data(),
			when,
			st::gbFeedSub);
		time->setAttribute(Qt::WA_TransparentForMouseEvents);
		_linkWidgets.push_back(time);
		const auto addLink = [&](const QString &label, Fn<void()> callback) {
			const auto link = Ui::CreateChild<Ui::LinkButton>(
				_links.data(),
				label,
				st::defaultLinkButton);
			link->setColorOverride(st::windowSubTextFg->c);
			link->setClickedCallback(std::move(callback));
			_linkWidgets.push_back(link);
		};
		addLink(u"Reply"_q, [=] { ShowCommentsBox(controller, post); });
		if (mine) {
			addLink(u"Edit"_q, [=] {
				ShowEditCommentBox(controller, id, body, changed);
			});
		}
		if (mine || postMine) {
			addLink(u"Delete"_q, [=] {
				ConfirmDeleteComment(controller, id, changed);
			});
		} else {
			addLink(u"Report"_q, [=] {
				ShowReportBox(controller, u"comment"_q, id);
			});
		}
		_links->resize(_links->width(), st::gbFeedSummaryHeight - 6);

		if (userId) {
			setCursor(style::cur_pointer);
			events() | rpl::filter([=](not_null<QEvent*> e) {
				if (e->type() != QEvent::MouseButtonRelease) {
					return false;
				}
				const auto mouse = static_cast<QMouseEvent*>(e.get());
				return mouse->button() == Qt::LeftButton
					&& (_bubble.contains(mouse->pos())
						|| _userpic->geometry().contains(mouse->pos()));
			}) | rpl::on_next([=] {
				ShowProfileBox(controller, userId);
			}, lifetime());
		}
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto &pad = st::gbFeedCommentPadding;
		const auto left = st::gbFeedCommentUserpic + st::gbFeedSkip;
		const auto available = std::max(
			newWidth - left - pad.left() - pad.right(),
			1);
		_label->resizeToNaturalWidth(available);
		_label->moveToLeft(left + pad.left(), pad.top());
		_userpic->moveToLeft(0, 0);
		_bubble = QRect(
			left,
			0,
			_label->width() + pad.left() + pad.right(),
			_label->height() + pad.top() + pad.bottom());
		auto bottom = _bubble.height();
		if (_gif) {
			_gif->resizeToWidth(st::gbFeedCommentGifWidth);
			_gif->moveToLeft(left, bottom + st::gbFeedSkip / 2);
			bottom = _gif->y() + _gif->height();
		}
		_links->setGeometry(
			left + pad.left(),
			bottom,
			std::max(newWidth - left - pad.left(), 1),
			_links->height());
		auto x = 0;
		for (const auto widget : _linkWidgets) {
			widget->moveToLeft(
				x,
				(_links->height() - widget->height()) / 2,
				_links->width());
			x += widget->width() + st::gbFeedSkip + 4;
		}
		bottom += _links->height();
		return std::max(bottom, int(st::gbFeedCommentUserpic));
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Hud::Line());
		p.setBrush(Hud::Void());
		p.drawRoundedRect(_bubble, st::gbFeedCardRadius, st::gbFeedCardRadius);
	}

private:
	object_ptr<Userpic> _userpic;
	object_ptr<Ui::FlatLabel> _label;
	object_ptr<Ui::RpWidget> _links;
	std::vector<Ui::RpWidget*> _linkWidgets;
	object_ptr<GifView> _gif = { nullptr };
	QRect _bubble;

};

} // namespace

not_null<Ui::AbstractButton*> CreateActionButton(
		not_null<QWidget*> parent,
		const style::icon *icon,
		const QString &text) {
	const auto result = Ui::CreateChild<ActionButton>(parent.get());
	result->setContent(icon, QString(), text, false);
	result->show();
	return result;
}

QString FormatBytes(int64 size) {
	if (size < 1024) {
		return QString::number(size) + u" B"_q;
	}
	const auto units = std::array{ u"KB"_q, u"MB"_q, u"GB"_q, u"TB"_q };
	auto value = size / 1024.;
	auto index = 0;
	while (value >= 1024. && index + 1 < int(units.size())) {
		value /= 1024.;
		++index;
	}
	return QString::number(value, 'f', (value < 10.) ? 1 : 0)
		+ ' '
		+ units[index];
}

QString KindLabel(const QString &kind) {
	if (kind == u"need"_q) {
		return u"NEED"_q;
	} else if (kind == u"have"_q) {
		return u"HAVE"_q;
	} else if (kind == u"file"_q) {
		return u"CLOUD"_q;
	}
	return QString();
}

Userpic::Userpic(QWidget *parent, const QJsonObject &user, int size, Main::Session *session)
: RpWidget(parent)
, _id(uint64(IdOf(user.value(u"id"_q))))
, _name(user.value(u"name"_q).toString())
, _size(size) {
	resize(size, size);
	const auto url = user.value(u"avatar"_q).toString();
	if (!url.isEmpty()) {
		const auto weak = QPointer<Userpic>(this);
		Api::Instance().loadImage(url, [=](QImage image) {
			if (const auto strong = weak.data()) {
				strong->_image = std::move(image);
				strong->update();
			}
		});
	}
	const auto weak = QPointer<Userpic>(this);
	ResolveTelegramUser(user, session, [=](not_null<UserData*> tg) {
		if (const auto strong = weak.data()) {
			strong->setTelegramUser(tg);
		}
	});
}

void Userpic::setTelegramUser(not_null<UserData*> user) {
	if (_user == user) {
		return;
	}
	_user = user;
	user->session().changes().peerUpdates(
		user,
		Data::PeerUpdate::Flag::Photo
	) | rpl::on_next([=] {
		update();
	}, lifetime());
	user->session().downloaderTaskFinished(
	) | rpl::filter([=] {
		return _user && _user->hasUserpic();
	}) | rpl::on_next([=] {
		update();
	}, lifetime());
	update();
}

void Userpic::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	if (_user && (_user->hasUserpic() || _image.isNull())) {
		// Exactly what Telegram shows for this person.
		_user->paintUserpic(p, _view, 0, 0, _size, true);
		return;
	}
	if (!_image.isNull()) {
		auto hq = PainterHighQualityEnabler(p);
		auto path = QPainterPath();
		path.addEllipse(0, 0, _size, _size);
		p.setClipPath(path);
		const auto side = std::min(_image.width(), _image.height());
		const auto source = QRect(
			(_image.width() - side) / 2,
			(_image.height() - side) / 2,
			side,
			side);
		p.drawImage(QRect(0, 0, _size, _size), _image, source);
		return;
	}
	const auto userpic = Ui::EmptyUserpic(
		Ui::EmptyUserpic::UserpicColor(Ui::EmptyUserpic::ColorIndex(_id)),
		_name);
	userpic.paintCircle(p, 0, 0, width(), _size);
}

PostCard::PostCard(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	const QJsonObject &post)
: VerticalLayout(parent)
, _controller(controller)
, _post(post) {
	fill();
}

int64 PostCard::postId() const {
	return IdOf(_post.value(u"id"_q));
}

void PostCard::setPost(const QJsonObject &post) {
	_post = post;
	UpdateCachedPost(_controller->session().userId().bare, post);
	scheduleFill();
}

void PostCard::scheduleFill() {
	if (_fillScheduled) {
		return;
	}
	_fillScheduled = true;
	crl::on_main(this, [=] {
		_fillScheduled = false;
		fillKeepingScroll();
	});
}

void PostCard::fillKeepingScroll() {
	auto scroll = QPointer<Ui::ScrollArea>();
	for (auto w = parentWidget(); w; w = w->parentWidget()) {
		if (const auto area = dynamic_cast<Ui::ScrollArea*>(w)) {
			scroll = area;
			break;
		}
	}
	const auto top = scroll ? scroll->scrollTop() : 0;
	fill();
	if (scroll) {
		scroll->scrollToY(top);
		crl::on_main(scroll.data(), [=] {
			if (scroll) {
				scroll->scrollToY(top);
			}
		});
	}
}

void PostCard::reloadPost() {
	const auto weak = QPointer<PostCard>(this);
	Api::For(_controller).get(u"/v1/posts/%1"_q.arg(postId()), [=](
			const QJsonObject &r) {
		if (const auto strong = weak.data()) {
			strong->apply(r);
		}
	});
}

void PostCard::fill() {
	_like = nullptr;
	_summary = nullptr;
	_summaryRight = nullptr;
	_summaryWrap = nullptr;
	clear();
	const auto &pad = st::gbFeedCardPadding;
	const auto margin = QMargins(pad.left(), 0, pad.right(), 0);
	Ui::AddSkip(this, pad.top());
	addHeader();

	const auto text = _post.value(u"text"_q).toString();
	if (!text.isEmpty()) {
		const auto label = add(
			object_ptr<Ui::FlatLabel>(this, QString(), st::gbFeedText),
			margin + QMargins(0, st::gbFeedSkip, 0, 0));
		label->setMarkedText(TextUtilities::ParseEntities(text, TextParseLinks));
		label->setSelectable(true);
	}
	const auto file = _post.value(u"file"_q).toObject();
	if (!file.isEmpty()) {
		addFile(file);
	}
	auto tags = QStringList();
	for (const auto tag : _post.value(u"tags"_q).toArray()) {
		tags.push_back('#' + tag.toString());
	}
	if (!tags.isEmpty()) {
		add(
			object_ptr<Ui::FlatLabel>(this, tags.join(' '), st::gbFeedSub),
			margin + QMargins(0, st::gbFeedSkip / 2, 0, 0));
	}
	const auto link = _post.value(u"link_url"_q).toString();
	if (!link.isEmpty()) {
		const auto button = add(
			object_ptr<Ui::LinkButton>(this, link),
			margin + QMargins(0, st::gbFeedSkip / 2, 0, 0));
		button->setClickedCallback([=] { File::OpenUrl(link); });
	}
	const auto media = _post.value(u"media"_q).toArray();
	if (media.size() == 1) {
		addImage(media.first().toString());
	} else if (media.size() > 1) {
		auto urls = QStringList();
		for (const auto value : media) {
			urls.push_back(value.toString());
		}
		add(
			object_ptr<Album>(this, urls),
			QMargins(pad.left(), st::gbFeedSkip, pad.right(), 0));
	}
	const auto poll = _post.value(u"poll"_q).toObject();
	if (!poll.isEmpty()) {
		addPoll(poll);
	}
	const auto shared = _post.value(u"shared"_q).toObject();
	if (!shared.isEmpty()) {
		addShared(shared);
	}
	addSummary();
	addActions();
	addCommentPreview();
	Ui::AddSkip(this, pad.bottom());
	resizeToWidth(width());
}

void PostCard::paintEvent(QPaintEvent *e) {
	// An instrument panel: flat card with corner ticks ("GnB Uplink").
	auto p = QPainter(this);
	p.fillRect(rect(), Hud::Void());
	PaintHudTicks(p, rect());
}

void PostCard::addHeader() {
	const auto &pad = st::gbFeedCardPadding;
	const auto author = _post.value(u"author"_q).toObject();
	auto sub = QStringList();
	const auto community = _post.value(u"community"_q).toObject();
	if (!community.isEmpty()) {
		sub.push_back(u"in "_q + community.value(u"name"_q).toString());
	}
	sub.push_back(RelativeTime(IdOf(_post.value(u"created_at"_q))));
	const auto privacy = PrivacyLabel(_post.value(u"privacy"_q).toString());
	if (!privacy.isEmpty()) {
		sub.push_back(privacy);
	}
	if (!_post.value(u"edited_at"_q).isNull()) {
		sub.push_back(u"edited"_q);
	}
	const auto header = add(
		object_ptr<Header>(this, author, sub.join(u" · "_q).toUpper(), &_controller->session()),
		QMargins(pad.left(), 0, pad.right(), 0));
	const auto userId = uint64(IdOf(author.value(u"id"_q)));
	const auto controller = _controller;
	header->setClickedCallback([=] {
		ShowProfileBox(controller, userId);
	});
	const auto toggle = Ui::CreateChild<Ui::IconButton>(
		header,
		st::infoTopBarMenu);
	toggle->show();
	header->setRightSkip(toggle->width());
	header->widthValue() | rpl::on_next([=](int width) {
		toggle->moveToRight(0, (header->height() - toggle->height()) / 2, width);
	}, toggle->lifetime());
	toggle->setClickedCallback([=] { showMenu(); });
	if (!community.isEmpty()) {
		const auto communityId = IdOf(community.value(u"id"_q));
		const auto name = community.value(u"name"_q).toString();
		const auto open = add(
			object_ptr<Ui::LinkButton>(this, u"Open "_q + name),
			QMargins(pad.left() + st::gbFeedNameLeft, 0, pad.right(), 0));
		open->setClickedCallback([=] {
			ShowCommunityBox(controller, communityId);
		});
	}
}

void PostCard::addFile(const QJsonObject &file) {
	const auto &pad = st::gbFeedCardPadding;
	add(
		object_ptr<FileBlock>(
			this,
			file,
			_post.value(u"kind"_q).toString(),
			_post.value(u"cloud_file"_q).toObject().value(u"removed"_q).toBool()),
		QMargins(pad.left(), st::gbFeedSkip, pad.right(), 0));
}

void PostCard::addImage(const QString &url) {
	const auto &pad = st::gbFeedCardPadding;
	add(
		object_ptr<Picture>(this, url),
		QMargins(pad.left(), st::gbFeedSkip, pad.right(), 0));
}

void PostCard::addPoll(const QJsonObject &poll) {
	const auto options = poll.value(u"options"_q).toArray();
	const auto myVote = poll.value(u"my_vote"_q);
	auto total = 0;
	for (const auto option : options) {
		total += option.toObject().value(u"votes"_q).toInt();
	}
	const auto voted = !myVote.isNull();
	Ui::AddSkip(this, st::gbFeedSkip / 2);
	for (const auto value : options) {
		const auto option = value.toObject();
		const auto index = option.value(u"idx"_q).toInt();
		const auto votes = option.value(u"votes"_q).toInt();
		auto label = QString();
		if (voted) {
			const auto percent = total ? (votes * 100 / total) : 0;
			label = QString::number(percent) + u"% ("_q
				+ QString::number(votes) + ')';
		}
		const auto mine = voted && (myVote.toInt() == index);
		const auto button = ::Settings::AddButtonWithLabel(
			this,
			rpl::single((mine ? u"✓ "_q : QString())
				+ option.value(u"text"_q).toString()),
			rpl::single(label),
			st::settingsButtonNoIcon);
		const auto id = postId();
		button->setClickedCallback([=] {
			auto body = QJsonObject();
			body.insert(u"option"_q, index);
			const auto weak = QPointer<PostCard>(this);
			Api::For(_controller).send(
				u"POST"_q,
				u"/v1/posts/%1/vote"_q.arg(id),
				body,
				[=](const QJsonObject &r) {
					if (const auto strong = weak.data()) {
						strong->apply(r);
					}
				},
				[=](const QString &error) {
					_controller->showToast(ErrorText(error));
				});
		});
	}
	const auto &pad = st::gbFeedCardPadding;
	add(
		object_ptr<Ui::FlatLabel>(
			this,
			QString::number(total) + (total == 1 ? u" vote"_q : u" votes"_q),
			st::gbFeedSub),
		QMargins(pad.left(), st::gbFeedSkip / 2, pad.right(), 0));
}

void PostCard::addShared(const QJsonObject &shared) {
	const auto &pad = st::gbFeedCardPadding;
	const auto margin = QMargins(
		pad.left() + st::gbFeedSkip * 2,
		st::gbFeedSkip,
		pad.right(),
		0);
	if (shared.value(u"unavailable"_q).toBool()) {
		add(
			object_ptr<Ui::FlatLabel>(
				this,
				u"↪ This post is no longer available."_q,
				st::gbFeedSub),
			margin);
		return;
	}
	const auto author = shared.value(u"author"_q).toObject();
	auto text = u"↪ "_q + author.value(u"name"_q).toString();
	const auto file = shared.value(u"file"_q).toObject();
	if (!file.isEmpty()) {
		text += u" • "_q + KindLabel(shared.value(u"kind"_q).toString())
			+ ' ' + file.value(u"name"_q).toString();
	}
	const auto body = shared.value(u"text"_q).toString();
	if (!body.isEmpty()) {
		text += u"\n"_q + body.left(300);
	}
	const auto button = add(
		object_ptr<Ui::LinkButton>(this, u"Open the original post"_q),
		margin);
	insert(
		count() - 1,
		object_ptr<Ui::FlatLabel>(this, text, st::gbFeedSub),
		margin);
	const auto id = IdOf(shared.value(u"id"_q));
	const auto controller = _controller;
	button->setClickedCallback([=] { ShowPostBox(controller, id); });
}

namespace {

struct SummaryData {
	QStringList emoji;
	int reactions = 0;
	QString right;
};

[[nodiscard]] SummaryData ComputeSummary(const QJsonObject &post) {
	auto result = SummaryData();
	const auto counts = post.value(u"counts"_q).toObject();
	result.reactions = counts.value(u"reactions"_q).toInt();
	const auto comments = counts.value(u"comments"_q).toInt();
	const auto shares = counts.value(u"shares"_q).toInt();
	const auto requests = counts.value(u"requests"_q).toInt();
	const auto downloads = counts.value(u"downloads"_q).toInt();
	const auto kind = post.value(u"kind"_q).toString();
	auto right = QStringList();
	if (comments) {
		right.push_back(CountText(comments, u"comment"_q, u"comments"_q));
	}
	if (shares) {
		right.push_back(CountText(shares, u"share"_q, u"shares"_q));
	}
	if (downloads) {
		right.push_back(CountText(downloads, u"download"_q, u"downloads"_q));
	}
	if (requests && kind == u"have"_q) {
		right.push_back(CountText(requests, u"request"_q, u"requests"_q));
	}
	result.right = right.join(u" · "_q);
	for (const auto value : post.value(u"top_reactions"_q).toArray()) {
		result.emoji.push_back(value.toString());
	}
	if (result.reactions && result.emoji.isEmpty()) {
		result.emoji.push_back(u"👍"_q);
	}
	return result;
}

} // namespace

void PostCard::addSummary() {
	// Facebook's summary line: reaction icons with the total on the left,
	// comments / shares / downloads on the right. It collapses when empty.
	const auto &pad = st::gbFeedCardPadding;
	const auto data = ComputeSummary(_post);
	_summaryWrap = add(
		object_ptr<Ui::SlideWrap<Ui::RpWidget>>(
			this,
			object_ptr<Ui::RpWidget>(this),
			QMargins(pad.left(), st::gbFeedSkip, pad.right(), 0)));
	const auto row = _summaryWrap->entity();
	row->resize(row->width(), st::gbFeedSummaryHeight);
	const auto id = postId();
	const auto controller = _controller;
	const auto weak = QPointer<PostCard>(this);
	const auto leftButton = Ui::CreateChild<ReactionSummary>(
		row,
		&controller->session(),
		data.emoji,
		data.reactions);
	leftButton->setClickedCallback([=] { ShowReactionsBox(controller, id); });
	const auto rightButton = Ui::CreateChild<Ui::LinkButton>(
		row,
		data.right,
		st::defaultLinkButton);
	rightButton->setColorOverride(st::windowSubTextFg->c);
	rightButton->setClickedCallback([=] {
		if (const auto strong = weak.data()) {
			ShowCommentsBox(controller, strong->_post);
		}
	});
	_summary = leftButton;
	_summaryRight = rightButton;
	const auto layout = [=](int width) {
		const auto top = [&](not_null<QWidget*> w) {
			return (row->height() - w->height()) / 2;
		};
		leftButton->moveToLeft(0, top(leftButton), width);
		rightButton->moveToRight(0, top(rightButton), width);
	};
	row->widthValue() | rpl::on_next(layout, row->lifetime());
	leftButton->widthValue() | rpl::on_next([=] {
		layout(row->width());
	}, leftButton->lifetime());
	rightButton->widthValue() | rpl::on_next([=] {
		layout(row->width());
	}, rightButton->lifetime());
	leftButton->setVisible(data.reactions > 0);
	rightButton->setVisible(!data.right.isEmpty());
	_summaryWrap->toggle(
		data.reactions > 0 || !data.right.isEmpty(),
		anim::type::instant);
}

void PostCard::refreshReactions() {
	const auto myReaction = _post.value(u"my_reaction"_q).toString();
	if (const auto like = static_cast<ActionButton*>(_like)) {
		like->setContent(
			Ui::LookupFilterIcon(Ui::FilterIcon::Like).normal,
			myReaction,
			myReaction.isEmpty() ? u"Like"_q : u"Reacted"_q,
			!myReaction.isEmpty());
	}
	if (!_summaryWrap) {
		return;
	}
	const auto data = ComputeSummary(_post);
	static_cast<ReactionSummary*>(_summary)->setContent(
		data.emoji,
		data.reactions);
	_summary->setVisible(data.reactions > 0);
	_summaryRight->setText(data.right);
	_summaryRight->setVisible(!data.right.isEmpty());
	_summaryWrap->toggle(
		data.reactions > 0 || !data.right.isEmpty(),
		anim::type::normal);
}

void PostCard::addActions() {
	const auto &pad = st::gbFeedCardPadding;
	const auto kind = _post.value(u"kind"_q).toString();
	const auto mine = _post.value(u"mine"_q).toBool();
	const auto controller = _controller;
	const auto post = _post;

	// A thin line, then equal-width buttons, like Facebook.
	const auto line = add(
		object_ptr<Ui::RpWidget>(this),
		QMargins(pad.left(), st::gbFeedSkip, pad.right(), 0));
	line->resize(line->width(), st::lineWidth);
	line->paintRequest() | rpl::on_next([=] {
		QPainter(line).fillRect(line->rect(), st::shadowFg);
	}, line->lifetime());

	const auto row = add(
		object_ptr<Ui::RpWidget>(this),
		QMargins(pad.left() / 2, st::gbFeedSkip / 2, pad.right() / 2, 0));
	row->resize(row->width(), st::gbFeedActionsHeight);
	auto buttons = std::vector<ActionButton*>();
	const auto addButton = [&](
			const style::icon *icon,
			const QString &emoji,
			const QString &text,
			bool active,
			Fn<void()> callback) {
		const auto button = Ui::CreateChild<ActionButton>(row);
		button->setContent(icon, emoji, text, active);
		button->setClickedCallback(std::move(callback));
		button->show();
		buttons.push_back(button);
		return button;
	};

	const auto myReaction = _post.value(u"my_reaction"_q).toString();
	const auto weak = QPointer<PostCard>(this);
	const auto like = addButton(
		Ui::LookupFilterIcon(Ui::FilterIcon::Like).normal,
		myReaction,
		myReaction.isEmpty() ? u"Like"_q : u"Reacted"_q,
		!myReaction.isEmpty(),
		[=] {
			// Read the state at click time: reactions update in place.
			if (const auto strong = weak.data()) {
				const auto current = strong->_post.value(
					u"my_reaction"_q).toString();
				strong->react(current.isEmpty()
					? ReactionPick{ .emoji = u"👍"_q }
					: ReactionPick());
			}
		});
	like->setSession(&controller->session());
	_like = like;
	SetupReactionHover(like, controller, [=](ReactionPick pick) {
		if (const auto strong = weak.data()) {
			strong->react(pick);
		}
	});
	addButton(&st::menuIconReply, QString(), u"Comment"_q, false, [=] {
		if (const auto strong = weak.data()) {
			ShowCommentsBox(controller, strong->_post);
		}
	});
	addButton(&st::menuIconShare, QString(), u"Share"_q, false, [=] {
		ShowComposeBox(controller, { .shared = post });
	});
	if (kind == u"file"_q) {
		const auto cloud = _post.value(u"cloud_file"_q).toObject();
		const auto removed = cloud.isEmpty()
			|| cloud.value(u"removed"_q).toBool();
		const auto id = postId();
		addButton(
			&st::menuIconDownload,
			QString(),
			removed ? u"Removed"_q : u"Download"_q,
			!removed,
			[=] {
				if (removed) {
					controller->showToast(u"The owner removed this file."_q);
				} else {
					DownloadCloudFile(controller, cloud, id);
				}
			});
	} else if (kind == u"have"_q) {
		if (mine) {
			addButton(&st::menuIconDownload, QString(), u"Requests"_q, false, [=] {
				ShowRequestsBox(controller);
			});
		} else {
			const auto request = _post.value(u"my_request"_q).toObject();
			const auto status = request.value(u"status"_q).toString();
			if (status == u"approved"_q) {
				const auto invite = request.value(u"invite"_q).toString();
				addButton(&st::menuIconDownload, QString(), u"Receive"_q, true, [=] {
					Transfers::Receive(controller, invite);
				});
			} else if (status == u"pending"_q) {
				addButton(&st::menuIconSchedule, QString(), u"Requested"_q, false, [=] {
					controller->showToast(
						u"Waiting for the owner to approve your request."_q);
				});
			} else {
				addButton(&st::menuIconDownload, QString(), u"Request"_q, false, [=] {
					requestFile();
				});
			}
		}
	}
	row->widthValue() | rpl::on_next([=](int width) {
		const auto count = int(buttons.size());
		for (auto i = 0; i != count; ++i) {
			const auto left = width * i / count;
			const auto right = width * (i + 1) / count;
			buttons[i]->setGeometry(left, 0, right - left, row->height());
		}
	}, row->lifetime());
}

void PostCard::addCommentPreview() {
	const auto &pad = st::gbFeedCardPadding;
	const auto controller = _controller;
	const auto post = _post;
	const auto preview = _post.value(u"comment_preview"_q).toArray();
	const auto total = _post.value(u"counts"_q).toObject().value(
		u"comments"_q).toInt();
	if (total > preview.size()) {
		const auto more = add(
			object_ptr<Ui::LinkButton>(
				this,
				u"View all %1 comments"_q.arg(total),
				st::defaultLinkButton),
			QMargins(pad.left(), st::gbFeedSkip / 2, pad.right(), 0));
		more->setColorOverride(st::windowSubTextFg->c);
		more->setClickedCallback([=] { ShowCommentsBox(controller, post); });
	}
	const auto weak = QPointer<PostCard>(this);
	const auto changed = [=] {
		if (const auto strong = weak.data()) {
			strong->reloadPost();
		}
	};
	for (const auto value : preview) {
		const auto comment = value.toObject();
		add(
			object_ptr<CommentBubble>(this, controller, comment, post, changed),
			QMargins(pad.left(), st::gbFeedSkip / 2, pad.right(), 0));
	}

	// "Write a comment..." opens the comments with the field focused.
	const auto write = add(
		object_ptr<Ui::AbstractButton>(this),
		QMargins(pad.left(), st::gbFeedSkip / 2, pad.right(), 0));
	write->resize(write->width(), st::gbFeedWriteHeight);
	write->setCursor(style::cur_text);
	write->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(write);
		auto hq = PainterHighQualityEnabler(p);
		const auto r = write->rect();
		p.setPen(Hud::Line());
		p.setBrush(Hud::Void());
		p.drawRect(r.adjusted(0, 0, -1, -1));
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			r.marginsRemoved({ st::gbFeedWriteSkip, 0, 0, 0 }),
			Qt::AlignLeft | Qt::AlignVCenter,
			u"Write a comment..."_q);
	}, write->lifetime());
	write->setClickedCallback([=] { ShowCommentsBox(controller, post); });
}

void PostCard::apply(const QJsonObject &response) {
	const auto post = response.value(u"post"_q).toObject();
	if (post.isEmpty()) {
		return;
	}
	// Only the reaction fields differ: update in place, no rebuild.
	const auto strip = [](QJsonObject value) {
		value.remove(u"my_reaction"_q);
		value.remove(u"top_reactions"_q);
		auto counts = value.value(u"counts"_q).toObject();
		counts.remove(u"reactions"_q);
		value.insert(u"counts"_q, counts);
		return value;
	};
	if (strip(post) == strip(_post)) {
		_post = post;
		UpdateCachedPost(_controller->session().userId().bare, post);
		refreshReactions();
		return;
	}
	setPost(post);
}

void PostCard::react(const ReactionPick &pick) {
	const auto emoji = pick.emoji;
	const auto old = _post.value(u"my_reaction"_q).toString();
	if (old == emoji) {
		return;
	}

	// Show it at once, like Telegram does.
	auto post = _post;
	auto counts = post.value(u"counts"_q).toObject();
	auto total = counts.value(u"reactions"_q).toInt();
	if (old.isEmpty() && !emoji.isEmpty()) {
		++total;
	} else if (!old.isEmpty() && emoji.isEmpty()) {
		total = std::max(total - 1, 0);
	}
	counts.insert(u"reactions"_q, total);
	post.insert(u"counts"_q, counts);
	auto top = QJsonArray();
	if (!emoji.isEmpty()) {
		top.push_back(emoji);
	}
	for (const auto value : post.value(u"top_reactions"_q).toArray()) {
		const auto text = value.toString();
		if (text != emoji && (text != old || total > 1) && top.size() < 3) {
			top.push_back(text);
		}
	}
	post.insert(u"top_reactions"_q, total ? top : QJsonArray());
	post.insert(u"my_reaction"_q, emoji.isEmpty()
		? QJsonValue(QJsonValue::Null)
		: QJsonValue(emoji));
	_post = post;
	UpdateCachedPost(_controller->session().userId().bare, post);
	refreshReactions();
	if (!emoji.isEmpty()) {
		if (const auto like = static_cast<ActionButton*>(_like)) {
			// Telegram's fly: from the pill (or the button) to the icon.
			const auto icon = like->iconGeometry();
			const auto target = QRect(
				like->mapToGlobal(icon.topLeft()),
				icon.size());
			auto fly = pick;
			if (fly.from.isEmpty()) {
				fly.from = target;
			}
			like->setIconHidden(true);
			const auto guarded = QPointer<Ui::RpWidget>(like);
			PlayReactionFly(_controller, fly, target, [=] {
				if (const auto strong = guarded.data()) {
					static_cast<ActionButton*>(strong)->setIconHidden(false);
				}
			});
		}
	}

	sendReaction(emoji);
}

void PostCard::sendReaction(const QString &emoji) {
	if (_reactionSending) {
		_reactionQueued = emoji;
		return;
	}
	_reactionSending = true;
	const auto id = postId();
	auto body = QJsonObject();
	if (!emoji.isEmpty()) {
		body.insert(u"emoji"_q, emoji);
	}
	const auto weak = QPointer<PostCard>(this);
	const auto controller = _controller;
	const auto request = ++_reactionRequest;
	// After an answer: send the pick made meanwhile, or show the answer.
	const auto finished = [=](const QJsonObject &r) {
		const auto strong = weak.data();
		if (!strong) {
			return;
		}
		strong->_reactionSending = false;
		if (auto queued = base::take(strong->_reactionQueued)) {
			strong->sendReaction(*queued);
		} else if (strong->_reactionRequest == request && !r.isEmpty()) {
			strong->apply(r);
		}
	};
	Api::For(_controller).send(
		emoji.isEmpty() ? u"DELETE"_q : u"PUT"_q,
		u"/v1/posts/%1/reaction"_q.arg(id),
		body,
		finished,
		[=](const QString &error) {
			controller->showToast(ErrorText(error));
			// The server may or may not have the change: show what it has.
			Api::For(_controller).get(
				u"/v1/posts/%1"_q.arg(id),
				finished,
				[=](const QString &) { finished({}); });
		});
}

void PostCard::showReactions(QPoint globalPosition) {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	for (const auto &emoji : { u"👍"_q, u"❤"_q, u"😁"_q, u"😮"_q, u"😢"_q, u"🔥"_q, u"🙏"_q }) {
		_menu->addAction(emoji, [=] { react(ReactionPick{ .emoji = emoji }); });
	}
	if (!_post.value(u"my_reaction"_q).toString().isEmpty()) {
		_menu->addSeparator();
		_menu->addAction(u"Remove reaction"_q, [=] { react(ReactionPick()); });
	}
	_menu->popup(globalPosition);
}

void PostCard::requestFile() {
	const auto id = postId();
	const auto weak = QPointer<PostCard>(this);
	const auto controller = _controller;
	const auto name = _post.value(u"file"_q).toObject().value(
		u"name"_q).toString();
	controller->show(Ui::MakeConfirmBox({
		.text = u"Ask for \"%1\"? The owner gets your request and can send "
			"the file straight to your PC."_q.arg(name),
		.confirmed = [=](Fn<void()> close) {
			Api::For(_controller).send(
				u"POST"_q,
				u"/v1/posts/%1/request"_q.arg(id),
				{},
				[=](const QJsonObject &) {
					controller->showToast(u"Request sent."_q);
					Api::For(_controller).get(
						u"/v1/posts/%1"_q.arg(id),
						[=](const QJsonObject &r) {
							if (const auto strong = weak.data()) {
								strong->apply(r);
							}
						});
				},
				[=](const QString &error) {
					controller->showToast(ErrorText(error));
				});
			close();
		},
		.confirmText = rpl::single(u"Request"_q),
	}));
}

void PostCard::showMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = _controller;
	const auto id = postId();
	const auto post = _post;
	const auto saved = _post.value(u"saved"_q).toBool();
	const auto mine = _post.value(u"mine"_q).toBool();
	const auto weak = QPointer<PostCard>(this);
	menu->addAction(saved ? u"Remove from saved"_q : u"Save post"_q, [=] {
		Api::For(_controller).send(
			saved ? u"DELETE"_q : u"PUT"_q,
			u"/v1/posts/%1/save"_q.arg(id),
			{},
			[=](const QJsonObject &) {
				controller->showToast(saved ? u"Removed."_q : u"Saved."_q);
				if (const auto strong = weak.data()) {
					auto copy = strong->_post;
					copy.insert(u"saved"_q, !saved);
					strong->_post = copy;
				}
			},
			[=](const QString &error) {
				controller->showToast(ErrorText(error));
			});
	}, &st::menuIconFave);
	const auto text = _post.value(u"text"_q).toString();
	if (!text.isEmpty()) {
		menu->addAction(u"Copy text"_q, [=] {
			QGuiApplication::clipboard()->setText(text);
			controller->showToast(u"Copied."_q);
		}, &st::menuIconCopy);
	}
	const auto file = _post.value(u"file"_q).toObject();
	if (!file.isEmpty()) {
		const auto name = file.value(u"name"_q).toString();
		menu->addAction(u"Copy file name"_q, [=] {
			QGuiApplication::clipboard()->setText(name);
			controller->showToast(u"Copied."_q);
		}, &st::menuIconCopy);
	}
	menu->addAction(u"Comments"_q, [=] {
		ShowCommentsBox(controller, post);
	}, &st::menuIconReply);
	const auto author = _post.value(u"author"_q).toObject();
	if (!mine && !author.value(u"username"_q).toString().isEmpty()) {
		menu->addAction(u"Message in Telegram"_q, [=] {
			OpenTelegramChat(controller, author);
		}, &st::menuIconChats);
	}
	if (mine) {
		menu->addAction(u"Edit"_q, [=] {
			ShowComposeBox(controller, { .edit = post });
		}, &st::menuIconEdit);
		menu->addAction(u"Delete"_q, [=] {
			controller->show(Ui::MakeConfirmBox({
				.text = u"Delete this post?"_q,
				.confirmed = [=](Fn<void()> close) {
					Api::For(_controller).send(
						u"DELETE"_q,
						u"/v1/posts/%1"_q.arg(id),
						{},
						[=](const QJsonObject &) {
							if (const auto strong = weak.data()) {
								strong->hide();
								strong->resize(strong->width(), 0);
							}
						},
						[=](const QString &error) {
							controller->showToast(ErrorText(error));
						});
					close();
				},
				.confirmText = rpl::single(u"Delete"_q),
				.confirmStyle = &st::attentionBoxButton,
			}));
		}, &st::menuIconDelete);
	} else {
		menu->addAction(u"Report"_q, [=] {
			ShowReportBox(controller, u"post"_q, id);
		}, &st::menuIconReport);
	}
	menu->popup(QCursor::pos());
}

PostList::PostList(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	const QString &path,
	const QString &emptyText)
: VerticalLayout(parent)
, _controller(controller)
, _path(path)
, _emptyText(emptyText) {
	_top = add(object_ptr<Ui::VerticalLayout>(this));
	_posts = add(object_ptr<Ui::VerticalLayout>(this));
	_status = add(
		object_ptr<Ui::FlatLabel>(this, QString(), st::gbDlEmpty),
		QMargins(st::gbFeedSkip, st::gbDlEmptyTop / 2, st::gbFeedSkip, 0));
	_more = add(
		object_ptr<Ui::LinkButton>(this, u"Show more"_q),
		QMargins(0, st::gbFeedSkip, 0, st::gbFeedSkip * 2),
		style::al_top);
	_more->setClickedCallback([=] { load(); });
	_more->hide();
	const auto i = Caches().find(ListKey{ _controller->session().userId().bare, _path });
	if (i != end(Caches())
		&& !i->second.posts.isEmpty()
		&& crl::now() - i->second.loaded < kCacheLifetime) {
		_fromCache = true;
		_cursor = i->second.cursor;
		for (const auto value : i->second.posts) {
			addPost(value.toObject());
		}
		_more->setVisible(!_cursor.isEmpty());
		_status->hide();
	} else {
		reload();
	}
}

void PostList::addPost(const QJsonObject &post) {
	_posts->add(
		object_ptr<PostCard>(_posts, _controller, post),
		QMargins(0, 0, 0, st::gbFeedCardSkip));
}

void PostList::setTop(object_ptr<Ui::RpWidget> top) {
	_top->clear();
	_top->add(std::move(top), QMargins(0, 0, 0, st::gbFeedCardSkip));
	resizeToWidth(width());
}

void PostList::reload() {
	++_generation;
	_loading = false;
	_cursor = QString();
	_posts->clear();
	Caches().remove(ListKey{ _controller->session().userId().bare, _path });
	load();
}

void PostList::load() {
	if (_loading) {
		return;
	}
	_loading = true;
	_more->hide();
	if (_posts->count() == 0) {
		_status->setText(u"Loading..."_q);
		_status->show();
	}
	const auto generation = _generation;
	auto path = _path;
	if (!_cursor.isEmpty()) {
		path += (path.contains('?') ? u"&cursor="_q : u"?cursor="_q) + _cursor;
	}
	const auto weak = QPointer<PostList>(this);
	Api::For(_controller).get(path, [=](const QJsonObject &r) {
		const auto strong = weak.data();
		if (!strong || strong->_generation != generation) {
			return;
		}
		strong->_loading = false;
		auto &cache = Caches()[ListKey{
			strong->_controller->session().userId().bare, strong->_path,
		}];
		for (const auto value : r.value(u"posts"_q).toArray()) {
			strong->addPost(value.toObject());
			cache.posts.push_back(value);
		}
		const auto next = r.value(u"next_cursor"_q);
		strong->_cursor = next.isNull()
			? QString()
			: QString::number(next.toVariant().toLongLong());
		cache.cursor = strong->_cursor;
		cache.loaded = crl::now();
		strong->_more->setVisible(!strong->_cursor.isEmpty());
		strong->_status->setText(strong->_emptyText);
		strong->_status->setVisible(strong->_posts->count() == 0);
		strong->resizeToWidth(strong->width());
	}, [=](const QString &error) {
		const auto strong = weak.data();
		if (!strong || strong->_generation != generation) {
			return;
		}
		strong->_loading = false;
		strong->_status->setText(ErrorText(error));
		strong->_status->show();
		strong->_more->setVisible(!strong->_cursor.isEmpty());
	});
}

} // namespace GB::Feed
