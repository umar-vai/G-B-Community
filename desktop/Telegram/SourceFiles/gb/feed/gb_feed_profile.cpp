/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_profile.h"

#include "base/unixtime.h"
#include "data/data_user.h"
#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_boxes.h"
#include "gb/feed/gb_feed_identity.h"
#include "gb/feed/gb_feed_posts.h"
#include "gb/feed/gb_feed_cover.h"
#include "gb/map/gb_map_window.h"
#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_hud_button.h"
#include "gb/shell/gb_mini_chat.h"
#include "core/current_geo_location.h"
#include "data/data_lastseen_status.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/userpic_view.h"
#include "ui/boxes/confirm_box.h"
#include "ui/empty_userpic.h"
#include "ui/painter.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtGui/QPainterPath>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>
#include <cmath>

namespace GB::Feed {
namespace {

[[nodiscard]] int64 IdOf(const QJsonValue &value) {
	return value.toVariant().toLongLong();
}

struct NamedPlace {
	QString label;
	QPointF point;
};

[[nodiscard]] std::vector<NamedPlace> FindNamedPlaces(QString name) {
	name = name.simplified().toCaseFolded();
	if (name.isEmpty()) {
		return {};
	}
	const auto query = name.toUtf8();
	auto file = QFile(u":/gb/maps/places.tsv"_q);
	if (!file.open(QIODevice::ReadOnly)) {
		return {};
	}
	auto places = std::vector<NamedPlace>();
	while (!file.atEnd() && places.size() < 16) {
		const auto line = file.readLine();
		const auto tab = line.indexOf('\t');
		if (tab < 0 || !line.first(tab).toLower().contains(query)) {
			continue;
		}
		const auto fields = line.split('\t');
		if (fields.size() != 5) {
			continue;
		}
		const auto names = QString::fromUtf8(fields[0]).toCaseFolded().split(u'|');
		if (!names.contains(name)) {
			continue;
		}
		const auto point = QPointF(fields[2].toDouble(), fields[3].toDouble());
		if (!DivisionAt(point).isEmpty()) {
			places.push_back({ QString::fromUtf8(fields[1]), point });
		}
	}
	return places;
}

[[nodiscard]] QString Count(int value) {
	if (value >= 1000000) {
		return QString::number(value / 1000000., 'f', 1) + 'M';
	} else if (value >= 10000) {
		return QString::number(value / 1000) + 'K';
	}
	return QString::number(value);
}

// A white rounded card on the gray page, like Facebook's profile header.
class Card final : public Ui::VerticalLayout {
public:
	using VerticalLayout::VerticalLayout;

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBg);
		p.drawRoundedRect(rect(), st::gbFeedCardRadius, st::gbFeedCardRadius);
	}

};

// The cover picture (or a gradient in the person's Telegram color), the
// big round Telegram photo over its bottom edge, and the name beside it.
class Cover final : public Ui::RpWidget {
public:
	Cover(QWidget *parent, const QJsonObject &user, Main::Session *session)
	: RpWidget(parent)
	, _colorIndex(Ui::EmptyUserpic::ColorIndex(uint64(IdOf(user.value(u"id"_q)))))
	, _photo(this, user, st::gbProfilePhoto, session)
	, _name(this, DisplayName(user, session), st::gbProfileName)
	, _sub(this, QString(), st::gbProfileSub) {
		auto sub = QStringList();
		const auto username = user.value(u"username"_q).toString();
		if (!username.isEmpty()) {
			sub.push_back('@' + username);
		}
		const auto counts = user.value(u"counts"_q).toObject();
		sub.push_back(Count(counts.value(u"friends"_q).toInt()) + u" friends"_q);
		sub.push_back(Count(counts.value(u"followers"_q).toInt()) + u" followers"_q);
		_sub->setText(sub.join(u" · "_q));

		const auto cover = user.value(u"cover"_q).toString();
		if (!cover.isEmpty()) {
			const auto weak = QPointer<Cover>(this);
			Api::Instance().loadImage(cover, [=](QImage image) {
				if (const auto strong = weak.data()) {
					strong->_cover = std::move(image);
					strong->update();
				}
			});
		}
		const auto weak = QPointer<Cover>(this);
		ResolveTelegramUser(user, session, [=](not_null<UserData*> tg) {
			if (const auto strong = weak.data(); strong && !tg->name().isEmpty()) {
				strong->_name->setText(tg->name());
				strong->resizeToWidth(strong->width());
			}
		});
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto photo = st::gbProfilePhoto;
		const auto border = st::gbProfilePhotoBorder;
		const auto left = st::gbProfilePhotoLeft;
		const auto photoTop = st::gbProfileCoverHeight - photo / 2;
		_photo->moveToLeft(left + border, photoTop + border);
		const auto textLeft = left + photo + 2 * border + st::gbFeedSkip * 2;
		const auto available = std::max(newWidth - textLeft - left, 1);
		_name->resizeToWidth(available);
		_name->moveToLeft(textLeft, st::gbProfileCoverHeight + st::gbFeedSkip);
		_sub->resizeToWidth(available);
		_sub->moveToLeft(
			textLeft,
			_name->y() + _name->height() + st::gbFeedSkip / 2);
		const auto photoBottom = photoTop + photo + 2 * border;
		const auto textBottom = _sub->y() + _sub->height();
		return std::max(photoBottom, textBottom) + st::gbFeedSkip;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto cover = QRect(0, 0, width(), st::gbProfileCoverHeight);
		auto path = QPainterPath();
		path.addRoundedRect(cover, st::gbFeedCardRadius, st::gbFeedCardRadius);
		p.save();
		p.setClipPath(path);
		if (!_cover.isNull()) {
			const auto scaled = _cover.size().scaled(
				cover.size(),
				Qt::KeepAspectRatioByExpanding);
			p.drawImage(
				QRect(
					(cover.width() - scaled.width()) / 2,
					(cover.height() - scaled.height()) / 2,
					scaled.width(),
					scaled.height()),
				_cover);
		} else {
			const auto colors = Ui::EmptyUserpic::UserpicColor(_colorIndex);
			auto gradient = QLinearGradient(cover.topLeft(), cover.bottomRight());
			gradient.setStops({
				{ 0., colors.color1->c },
				{ 1., colors.color2->c },
			});
			p.fillRect(cover, gradient);
		}
		p.restore();

		// The white ring around the photo, over the cover's edge.
		const auto photo = st::gbProfilePhoto;
		const auto border = st::gbProfilePhotoBorder;
		p.setPen(Qt::NoPen);
		p.setBrush(st::windowBg);
		p.drawEllipse(QRect(
			st::gbProfilePhotoLeft,
			st::gbProfileCoverHeight - photo / 2,
			photo + 2 * border,
			photo + 2 * border));
	}

private:
	const uint8 _colorIndex = 0;
	object_ptr<Userpic> _photo;
	object_ptr<Ui::FlatLabel> _name;
	object_ptr<Ui::FlatLabel> _sub;
	QImage _cover;

};

// One number of the profile's "progress": big value, small label.
class StatButton final : public Ui::AbstractButton {
public:
	StatButton(QWidget *parent, const QString &value, const QString &label)
	: AbstractButton(parent)
	, _value(value)
	, _label(label) {
		resize(width(), st::gbProfileStatHeight);
	}

	void setClickable(bool clickable) {
		_clickable = clickable;
		setCursor(clickable ? style::cur_pointer : style::cur_default);
		setAttribute(Qt::WA_TransparentForMouseEvents, !clickable);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		if (_clickable && isOver()) {
			auto hq = PainterHighQualityEnabler(p);
			p.setPen(Qt::NoPen);
			p.setBrush(st::windowBgOver);
			p.drawRoundedRect(rect(), st::roundRadiusLarge, st::roundRadiusLarge);
		}
		const auto &valueFont = st::gbProfileStatValue;
		const auto &labelFont = st::normalFont;
		const auto total = valueFont->height + labelFont->height;
		const auto top = (height() - total) / 2;
		p.setFont(valueFont);
		p.setPen(st::windowBoldFg);
		p.drawText(
			QRect(0, top, width(), valueFont->height),
			Qt::AlignCenter,
			_value);
		p.setFont(labelFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			QRect(0, top + valueFont->height, width(), labelFont->height),
			Qt::AlignCenter,
			labelFont->elided(_label, width()));
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	QString _value;
	QString _label;
	bool _clickable = false;

};

// Children laid out left to right, wrapping to the next line.
class FlowRow final : public Ui::RpWidget {
public:
	using RpWidget::RpWidget;

	void push(not_null<Ui::RpWidget*> widget) {
		_widgets.push_back(widget);
		widget->show();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		auto x = 0;
		auto y = 0;
		auto line = 0;
		for (const auto widget : _widgets) {
			if (x > 0 && x + widget->width() > newWidth) {
				x = 0;
				y += line + st::gbFeedSkip;
				line = 0;
			}
			widget->moveToLeft(x, y, newWidth);
			x += widget->width() + st::gbFeedSkip;
			line = std::max(line, widget->height());
		}
		return y + line;
	}

private:
	std::vector<not_null<Ui::RpWidget*>> _widgets;

};

// Equal columns of stat buttons.
class StatsGrid final : public Ui::RpWidget {
public:
	using RpWidget::RpWidget;

	not_null<StatButton*> add(const QString &value, const QString &label) {
		const auto result = Ui::CreateChild<StatButton>(this, value, label);
		result->show();
		_buttons.push_back(result);
		return result;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto columns = 4;
		const auto count = int(_buttons.size());
		for (auto i = 0; i != count; ++i) {
			const auto column = i % columns;
			const auto row = i / columns;
			const auto left = newWidth * column / columns;
			const auto right = newWidth * (column + 1) / columns;
			_buttons[i]->setGeometry(
				left,
				row * st::gbProfileStatHeight,
				right - left,
				st::gbProfileStatHeight);
		}
		return ((count + columns - 1) / columns) * st::gbProfileStatHeight;
	}

private:
	std::vector<not_null<StatButton*>> _buttons;

};

// A person in the Friends tab: picture, name, @username; opens their page.
class PersonButton final : public Ui::AbstractButton {
public:
	PersonButton(QWidget *parent, const QJsonObject &user)
	: AbstractButton(parent)
	, _userpic(this, user, st::gbFeedUserpic)
	, _name(this, DisplayName(user), st::gbFeedName)
	, _sub(this, QString(), st::gbFeedSub) {
		const auto username = user.value(u"username"_q).toString();
		_sub->setText(username.isEmpty()
			? user.value(u"bio"_q).toString().left(80)
			: ('@' + username));
		for (const auto w : std::initializer_list<QWidget*>{
				_userpic.data(), _name.data(), _sub.data() }) {
			w->setAttribute(Qt::WA_TransparentForMouseEvents);
		}
		resize(width(), st::gbFeedHeaderHeight + st::gbFeedSkip);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto &pad = st::gbFeedCardPadding;
		const auto top = st::gbFeedSkip / 2;
		const auto available = std::max(
			newWidth - pad.left() - pad.right() - st::gbFeedNameLeft,
			1);
		_userpic->moveToLeft(pad.left(), top + (st::gbFeedHeaderHeight - st::gbFeedUserpic) / 2);
		_name->resizeToNaturalWidth(available);
		_name->moveToLeft(pad.left() + st::gbFeedNameLeft, top + st::gbFeedNameTop);
		_sub->resizeToNaturalWidth(available);
		_sub->moveToLeft(pad.left() + st::gbFeedNameLeft, top + st::gbFeedSubTop);
		return st::gbFeedHeaderHeight + st::gbFeedSkip;
	}

	void paintEvent(QPaintEvent *e) override {
		if (isOver()) {
			QPainter(this).fillRect(e->rect(), st::windowBgOver);
		}
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	object_ptr<Userpic> _userpic;
	object_ptr<Ui::FlatLabel> _name;
	object_ptr<Ui::FlatLabel> _sub;

};

[[nodiscard]] QString FormatDate(int64 unixtime) {
	if (!unixtime) {
		return QString();
	}
	return QDateTime::fromSecsSinceEpoch(unixtime).date().toString(
		u"d MMMM yyyy"_q);
}


// A ticked Uplink panel holding a vertical layout.
class HudCard final : public Ui::VerticalLayout {
public:
	using VerticalLayout::VerticalLayout;

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.fillRect(e->rect(), Hud::Panel());
		Hud::PaintTicks(p, rect(), Hud::Line2());
	}

};

// The head under the cover: the big square picture overlapping the cover,
// name with the TELEGRAM tag, @username and presence, the bio, and the
// action buttons on the right (wrapping under the name when narrow).
class ProfileHead final : public Ui::RpWidget {
public:
	ProfileHead(
		QWidget *parent,
		const QJsonObject &user,
		UserData *telegram)
	: RpWidget(parent)
	, _user(user)
	, _telegram(telegram) {
		if (_telegram) {
			_telegram->loadUserpic();
		}
		const auto username = user.value(u"username"_q).toString();
		_handle = username.isEmpty() ? QString() : ('@' + username);
		_bio = user.value(u"bio"_q).toString();
		_name = DisplayName(user);
	}

	void setButtons(std::vector<not_null<Ui::RpWidget*>> buttons) {
		_buttons = std::move(buttons);
		resizeToWidth(width());
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto photo = st::gbProfileXl;
		const auto pad = st::gbProfileHeadPad;
		const auto textLeft = pad + photo + st::gbProfileHeadSkip;
		const auto top = st::gbProfileOverlap + st::gbProfileTextTop;
		auto buttonsWidth = 0;
		auto buttonsHeight = 0;
		for (const auto button : _buttons) {
			buttonsWidth += button->width() + st::gbDlFieldSkip;
			buttonsHeight = std::max(buttonsHeight, button->height());
		}
		const auto inlineButtons = (newWidth - textLeft - pad - buttonsWidth)
			>= st::gbProfileNameMin;
		_textWidth = std::max(inlineButtons
			? (newWidth - textLeft - pad - buttonsWidth)
			: (newWidth - textLeft - pad), 10);
		const auto bioHeight = _bio.isEmpty()
			? 0
			: (st::gbProfileBioSkip + bioLines(_textWidth) * st::gbProfileBioLine);
		const auto textHeight = st::gbProfileNameHeight
			+ st::gbProfileHandleHeight
			+ bioHeight;
		auto height = std::max(photo + 6, top + textHeight);
		auto x = newWidth - pad;
		auto y = top;
		if (!inlineButtons && !_buttons.empty()) {
			y = height + st::gbFeedSkip;
			height = y + buttonsHeight;
		}
		for (auto i = int(_buttons.size()); i != 0;) {
			const auto button = _buttons[--i];
			x -= button->width();
			button->moveToLeft(x, y, newWidth);
			button->show();
			x -= st::gbDlFieldSkip;
		}
		return height + st::gbFeedSkip;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto photo = st::gbProfileXl;
		const auto pad = st::gbProfileHeadPad;
		// The picture sits half over the cover (negative top): the widget
		// is moved up by gbProfileOverlap, so draw from y = 0.
		const auto rect = QRect(pad, 0, photo, photo);
		p.fillRect(rect.marginsAdded({ 6, 6, 6, 6 }), Hud::Void());
		if (_telegram) {
			Hud::PaintSquareUserpic(p, _telegram, _userpic, rect);
		} else {
			Hud::PaintInitials(p, rect, _name);
		}
		Hud::PaintTicks(p, rect.marginsAdded({ 3, 3, 3, 3 }), Hud::Line2());
		const auto online = _telegram
			&& _telegram->lastseen().isOnline(base::unixtime::now());
		if (online) {
			p.fillRect(rect.x() + rect.width() - 8, rect.y() + rect.height() - 8, 12, 12, Hud::Void());
			p.fillRect(rect.x() + rect.width() - 6, rect.y() + rect.height() - 6, 8, 8, Hud::Ok());
		}

		const auto left = pad + photo + st::gbProfileHeadSkip;
		auto y = st::gbProfileOverlap + st::gbProfileTextTop;
		auto nameFont = QFont(st::gbProfileNameFont->f);
		nameFont.setLetterSpacing(QFont::AbsoluteSpacing, nameFont.pixelSize() * 0.02);
		const auto metrics = QFontMetrics(nameFont);
		const auto tag = u"TELEGRAM"_q;
		const auto tagFont = Hud::Tracked(st::gbFeedTgFont, 0.1);
		const auto tagWidth = Hud::TextWidth(tagFont, tag) + 10;
		const auto name = metrics.elidedText(
			_name,
			Qt::ElideRight,
			std::max(_textWidth - tagWidth - 10, 10));
		p.setFont(nameFont);
		p.setPen(Hud::Ink());
		p.drawText(left, y + metrics.ascent(), name);
		const auto tagRect = QRect(
			left + metrics.horizontalAdvance(name) + 10,
			y + (metrics.height() - 16) / 2,
			tagWidth,
			16);
		p.setPen(Hud::Line2());
		p.setBrush(Qt::NoBrush);
		p.drawRect(tagRect.marginsRemoved({ 0, 0, 1, 1 }));
		p.setPen(Hud::InkDim());
		Hud::DrawTextIn(p, tagFont, tagRect, tag, style::al_center);
		y += st::gbProfileNameHeight;

		const auto handleFont = Hud::Tracked(st::gbHomeMetaFont, 0.06);
		auto x = left;
		if (!_handle.isEmpty()) {
			p.setPen(Hud::InkDim());
			Hud::DrawTextIn(p, handleFont, QRect(x, y, _textWidth, st::gbProfileHandleHeight), _handle + u" \u00B7 "_q, style::al_left);
			x += Hud::TextWidth(handleFont, _handle + u" \u00B7 "_q);
		}
		p.setPen(online ? Hud::Ok() : Hud::InkDim());
		Hud::DrawTextIn(
			p,
			handleFont,
			QRect(x, y, _textWidth, st::gbProfileHandleHeight),
			online ? u"ONLINE"_q : lastSeen(),
			style::al_left);
		y += st::gbProfileHandleHeight;

		if (!_bio.isEmpty()) {
			y += st::gbProfileBioSkip;
			p.setPen(Hud::InkDim());
			p.setFont(st::gbProfileBioFont);
			p.drawText(
				QRect(left, y, _textWidth, bioLines(_textWidth) * st::gbProfileBioLine),
				Qt::TextWordWrap,
				_bio);
		}
	}

private:
	[[nodiscard]] int bioLines(int width) const {
		if (_bio.isEmpty() || width <= 0) {
			return 0;
		}
		const auto rect = QFontMetrics(st::gbProfileBioFont->f).boundingRect(
			QRect(0, 0, width, 10000),
			Qt::TextWordWrap,
			_bio);
		return std::max(1, (rect.height() + st::gbProfileBioLine - 1) / st::gbProfileBioLine);
	}
	[[nodiscard]] QString lastSeen() const {
		const auto seen = _user.value(u"last_seen"_q).toVariant().toLongLong();
		if (!seen) {
			return u"OFFLINE"_q;
		}
		return (u"LAST SEEN "_q + RelativeTime(seen)).toUpper();
	}

	const QJsonObject _user;
	UserData *_telegram = nullptr;
	Ui::PeerUserpicView _userpic;
	QString _name;
	QString _handle;
	QString _bio;
	std::vector<not_null<Ui::RpWidget*>> _buttons;
	int _textWidth = 0;

};

// Six numbers in a ticked row: label above, big display value below.
class StatsRow final : public Ui::RpWidget {
public:
	StatsRow(QWidget *parent, std::vector<std::pair<QString, QString>> items)
	: RpWidget(parent)
	, _items(std::move(items)) {
		resize(width(), st::gbProfileStatsHeight);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		_columns = (newWidth >= st::gbProfileStatsWide) ? int(_items.size()) : 3;
		const auto rows = (int(_items.size()) + _columns - 1) / _columns;
		return rows * st::gbProfileStatsHeight;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.fillRect(rect(), Hud::Panel());
		Hud::PaintTicks(p, rect(), Hud::Line2());
		const auto label = Hud::Tracked(st::gbHomeLabelFont, 0.14);
		auto value = QFont(st::gbProfileStatFont->f);
		value.setLetterSpacing(QFont::AbsoluteSpacing, value.pixelSize() * 0.02);
		const auto h = st::gbProfileStatsHeight;
		for (auto i = 0; i != int(_items.size()); ++i) {
			const auto column = i % _columns;
			const auto row = i / _columns;
			const auto left = width() * column / _columns;
			const auto right = width() * (column + 1) / _columns;
			const auto top = row * h;
			if (column + 1 < _columns) {
				p.fillRect(right - 1, top, 1, h, Hud::Line());
			}
			if (row > 0 && column == 0) {
				p.fillRect(0, top, width(), 1, Hud::Line());
			}
			const auto pad = st::gbProfileStatPad;
			p.setPen(Hud::InkFaint());
			Hud::DrawTextIn(p, label, QRect(left + pad, top + pad, right - left - 2 * pad, 14), _items[i].first, style::al_left);
			p.setPen(Hud::Ink());
			Hud::DrawTextIn(p, value, QRect(left + pad, top + pad + 18, right - left - 2 * pad, h - pad * 2 - 18), _items[i].second, style::al_left);
		}
	}

private:
	std::vector<std::pair<QString, QString>> _items;
	int _columns = 6;

};

// A label: value line of the side cards ("TELEGRAM   @name").
class KvRow final : public Ui::RpWidget {
public:
	KvRow(QWidget *parent, QString key, QString value, bool mono = false)
	: RpWidget(parent)
	, _key(std::move(key))
	, _value(std::move(value))
	, _mono(mono) {
		resize(width(), st::gbProfileKvHeight);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		p.setPen(Hud::InkFaint());
		const auto label = Hud::Tracked(st::gbHomeLabelFont, 0.12);
		Hud::DrawTextIn(p, label, rect(), _key.toUpper(), style::al_left);
		const auto keyWidth = Hud::TextWidth(label, _key.toUpper()) + 12;
		const auto font = _mono
			? Hud::Tracked(st::gbHomeMetaFont, 0.)
			: QFont(st::gbProfileBioFont->f);
		p.setPen(Hud::Ink());
		const auto metrics = QFontMetrics(font);
		Hud::DrawTextIn(
			p,
			font,
			rect(),
			metrics.elidedText(_value, Qt::ElideLeft, std::max(width() - keyWidth, 10)),
			style::al_right);
	}

private:
	QString _key;
	QString _value;
	bool _mono = false;

};

// Upload over 24 hours: an area line. Without data it shows a flat line.
class Sparkline final : public Ui::RpWidget {
public:
	Sparkline(QWidget *parent, std::vector<float64> values)
	: RpWidget(parent)
	, _values(std::move(values)) {
		resize(width(), st::gbProfileSparkHeight);
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto w = double(width()), h = double(height());
		const auto max = _values.empty()
			? 1.
			: std::max(*ranges::max_element(_values), 1e-9);
		auto line = QPainterPath();
		const auto count = std::max(int(_values.size()), 2);
		for (auto i = 0; i != count; ++i) {
			const auto v = _values.empty() ? 0. : _values[i];
			const auto pt = QPointF(w * i / (count - 1), h - 2 - (h - 4) * v / max);
			i ? line.lineTo(pt) : line.moveTo(pt);
		}
		auto area = line;
		area.lineTo(w, h);
		area.lineTo(0, h);
		area.closeSubpath();
		auto fill = Hud::Ink();
		fill.setAlphaF(0.06);
		p.fillPath(area, fill);
		p.setPen(QPen(Hud::Ink(), 1.));
		p.setBrush(Qt::NoBrush);
		p.drawPath(line);
	}

private:
	std::vector<float64> _values;

};

// Square friend tiles, three per row.
class FriendGrid final : public Ui::RpWidget {
public:
	FriendGrid(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		QJsonArray users)
	: RpWidget(parent)
	, _controller(controller) {
		setMouseTracking(true);
		for (const auto value : users) {
			auto user = value.toObject();
			_friends.push_back({ .user = user, .name = DisplayName(user) });
			if (_friends.size() == 6) {
				break;
			}
		}
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto gap = st::gbProfileGridGap;
		const auto cell = (newWidth - 2 * gap) / 3;
		const auto rows = (int(_friends.size()) + 2) / 3;
		_cell = cell;
		return rows ? (rows * (cell + st::gbProfileGridName + gap) - gap) : 0;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		const auto gap = st::gbProfileGridGap;
		for (auto i = 0; i != int(_friends.size()); ++i) {
			const auto rect = cellRect(i);
			Hud::PaintInitials(p, rect, _friends[i].name);
			p.setPen((i == _over) ? Hud::Ink() : Hud::InkDim());
			p.setFont(st::gbProfileGridFont);
			p.drawText(
				QRect(rect.x(), rect.y() + rect.height() + 4, rect.width(), st::gbProfileGridName - 4),
				Qt::AlignLeft | Qt::AlignTop,
				st::gbProfileGridFont->elided(_friends[i].name, rect.width()));
			(void)gap;
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		const auto over = indexAt(e->pos());
		if (_over != over) {
			_over = over;
			setCursor((over >= 0) ? style::cur_pointer : style::cur_default);
			update();
		}
	}

	void mousePressEvent(QMouseEvent *e) override {
		const auto index = indexAt(e->pos());
		if (index >= 0) {
			const auto id = uint64(IdOf(_friends[index].user.value(u"id"_q)));
			const auto controller = _controller;
			crl::on_main(controller, [=] { ShowProfilePage(controller, id); });
		}
	}

private:
	struct Friend {
		QJsonObject user;
		QString name;
	};
	[[nodiscard]] QRect cellRect(int i) const {
		const auto gap = st::gbProfileGridGap;
		const auto column = i % 3, row = i / 3;
		return QRect(
			column * (_cell + gap),
			row * (_cell + st::gbProfileGridName + gap),
			_cell,
			_cell);
	}
	[[nodiscard]] int indexAt(QPoint point) const {
		for (auto i = 0; i != int(_friends.size()); ++i) {
			if (cellRect(i).contains(point)) {
				return i;
			}
		}
		return -1;
	}

	const not_null<Window::SessionController*> _controller;
	std::vector<Friend> _friends;
	int _cell = 0;
	int _over = -1;

};

// Side column + main column, side first and on top when narrow.
class TwoColumns final : public Ui::RpWidget {
public:
	TwoColumns(QWidget *parent)
	: RpWidget(parent)
	, _side(Ui::CreateChild<Ui::VerticalLayout>(this))
	, _main(Ui::CreateChild<Ui::VerticalLayout>(this)) {
		for (const auto column : { _side.get(), _main.get() }) {
			column->heightValue() | rpl::on_next([=] {
				resizeToWidth(width());
			}, column->lifetime());
		}
	}

	[[nodiscard]] not_null<Ui::VerticalLayout*> side() const {
		return _side;
	}
	[[nodiscard]] not_null<Ui::VerticalLayout*> main() const {
		return _main;
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto gap = st::gbProfileColumnsGap;
		if (newWidth >= st::gbProfileColumnsMin) {
			const auto side = st::gbProfileSideWidth;
			_side->resizeToWidth(side);
			_side->moveToLeft(0, 0, newWidth);
			_main->resizeToWidth(newWidth - side - gap);
			_main->moveToLeft(side + gap, 0, newWidth);
			return std::max(_side->height(), _main->height());
		}
		_side->resizeToWidth(newWidth);
		_side->moveToLeft(0, 0, newWidth);
		_main->resizeToWidth(newWidth);
		_main->moveToLeft(0, _side->height() + gap, newWidth);
		return _side->height() + gap + _main->height();
	}

private:
	const not_null<Ui::VerticalLayout*> _side;
	const not_null<Ui::VerticalLayout*> _main;

};

[[nodiscard]] QString DivisionTitle(const QString &division) {
	if (division.isEmpty()) {
		return QString();
	}
	return division.left(1).toUpper() + division.mid(1);
}

} // namespace

void ShowProfilePage(
		not_null<Window::SessionController*> controller,
		uint64 userId) {
	if (!userId) {
		return;
	}
	controller->hideLayer(anim::type::instant);
	controller->showSection(
		std::make_shared<ProfileMemento>(userId),
		Window::SectionShow(Window::SectionShow::Way::Forward));
}

object_ptr<Window::SectionWidget> ProfileMemento::createWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		Window::Column column,
		const QRect &geometry) {
	auto result = object_ptr<ProfileWidget>(
		parent,
		controller,
		_userId,
		_tab,
		_scrollTop);
	result->setGeometry(geometry);
	return result;
}

ProfileWidget::ProfileWidget(
	QWidget *parent,
	not_null<Window::SessionController*> controller,
	uint64 userId,
	int tab,
	int scrollTop)
: Window::SectionWidget(parent, controller)
, _userId(userId)
, _topBar(this)
, _back(_topBar.data(), st::infoTopBarBack)
, _title(_topBar.data(), QString(), st::gbFeedTitle)
, _scroll(this)
, _tab(tab)
, _restoreScroll(scrollTop) {
	setAttribute(Qt::WA_OpaquePaintEvent);
	_back->setClickedCallback([=] {
		controller->showBackFromStack();
	});
	_topBar->paintRequest() | rpl::on_next([=] {
		auto p = QPainter(_topBar.data());
		p.fillRect(_topBar->rect(), Hud::Void());
		p.fillRect(
			0,
			_topBar->height() - st::lineWidth,
			_topBar->width(),
			st::lineWidth,
			Hud::Line());
	}, _topBar->lifetime());
	_title->setText(u"Loading..."_q);
	load();
}

QString ProfileWidget::path(const QString &what) const {
	return u"/v1/users/%1/"_q.arg(_userId) + what;
}

int ProfileWidget::contentWidth() const {
	const auto &padding = st::gbFeedPadding;
	const auto available = width() - padding.left() - padding.right();
	return std::max(std::min(available, st::gbProfileUplinkWidth), 0);
}

void ProfileWidget::load() {
	const auto weak = QPointer<ProfileWidget>(this);
	Api::For(controller()).get(u"/v1/users/%1"_q.arg(_userId), [=](
			const QJsonObject &r) {
		if (const auto strong = weak.data()) {
			strong->_user = r.value(u"user"_q).toObject();
			strong->build();
		}
	}, [=](const QString &error) {
		if (const auto strong = weak.data()) {
			strong->_title->setText(ErrorText(error));
		}
	});
}

void ProfileWidget::build() {
	const auto keepScroll = _inner ? _scroll->scrollTop() : _restoreScroll;
	const auto session = &controller()->session();
	_telegram = TelegramUser(_user, session);
	_title->setText(DisplayName(_user, session).toUpper());
	_title->resizeToWidth(std::max(
		_topBar->width() - _back->width() - st::gbFeedSkip * 2,
		1));

	const auto inner = _scroll->setOwnedWidget(
		object_ptr<Ui::VerticalLayout>(this));
	_inner = inner.data();
	addCover(inner);
	addStats(inner);
	const auto columns = inner->add(
		object_ptr<TwoColumns>(inner),
		QMargins(0, st::gbProfileColumnsGap, 0, st::gbProfileColumnsGap));
	addSide(columns->side());
	addTabs(columns->main());
	_tabContent = columns->main()->add(
		object_ptr<Ui::VerticalLayout>(columns->main()));
	showTab(std::clamp(_tab, 0, int(_tabs.size()) - 1));
	resizeEvent(nullptr);
	_scroll->scrollToY(keepScroll);
	crl::on_main(this, [=] { _scroll->scrollToY(keepScroll); });

	const auto weak = QPointer<ProfileWidget>(this);
	ResolveTelegramUser(_user, session, [=](not_null<UserData*> tg) {
		if (const auto strong = weak.data()) {
			if (strong->_telegram != tg) {
				strong->_telegram = tg;
				strong->build(); // Real Telegram picture and presence.
			}
		}
	});
}

void ProfileWidget::addCover(not_null<Ui::VerticalLayout*> container) {
	const auto location = _user.value(u"location"_q).toObject();
	auto data = MapCover::Location{
		.division = location.value(u"division"_q).toString(),
		.area = location.value(u"area"_q).toString(),
	};
	const auto exact = location.value(u"exact"_q).toObject();
	if (!exact.isEmpty()) {
		data.exact = QPointF(
			exact.value(u"lon"_q).toDouble(),
			exact.value(u"lat"_q).toDouble());
	}
	const auto level = data.exact
		? (_user.value(u"is_me"_q).toBool()
			&& !location.value(u"exact_visible"_q).toBool()
			? u"DEVICE LOCATION · PRIVATE"_q
			: u"EXACT LOCATION SHOWN"_q)
		: !data.area.isEmpty()
		? u"AREA NAME SHOWN · MAP AT DIVISION LEVEL"_q
		: data.division.isEmpty()
		? u"LOCATION NOT SET"_q
		: u"AREA SHOWN AT DIVISION LEVEL"_q;
	const auto id = QString::number(_userId);
	const auto masked = (id.size() > 4)
		? (id.left(2) + QString(id.size() - 4, QChar(0x2022)) + id.right(2))
		: id;
	const auto joined = QDateTime::fromSecsSinceEpoch(
		IdOf(_user.value(u"created_at"_q))).toString(u"MMM yyyy"_q).toUpper();
	container->add(object_ptr<MapCover>(
		container,
		std::move(data),
		QStringList{
			u"PRIVATE NODE"_q,
			level,
			u"TG ID "_q + masked,
			u"JOINED "_q + joined,
		}));

	const auto head = container->add(
		object_ptr<ProfileHead>(container, _user, _telegram),
		QMargins(0, -st::gbProfileOverlap, 0, 0));
	auto buttons = std::vector<not_null<Ui::RpWidget*>>();
	addButtons(head, &buttons);
	head->setButtons(std::move(buttons));
}

void ProfileWidget::addButtons(
		not_null<Ui::RpWidget*> parent,
		not_null<std::vector<not_null<Ui::RpWidget*>>*> into) {
	using Kind = Hud::Button::Kind;
	const auto controller = this->controller();
	const auto user = _user;
	const auto isMe = _user.value(u"is_me"_q).toBool();
	const auto rel = _user.value(u"relationship"_q).toObject();
	const auto add = [&](QString text, Kind kind, Fn<void()> callback) {
		const auto button = Ui::CreateChild<Hud::Button>(
			parent.get(),
			std::move(text),
			kind);
		button->setClickedCallback(std::move(callback));
		into->push_back(button);
	};
	if (isMe) {
		add(u"EDIT PROFILE"_q, Kind::Hot, [=] {
			ShowEditProfileBox(controller);
		});
		add(u"LOCATION"_q, Kind::Plain, [=] { showLocationBox(); });
	} else {
		const auto telegram = _telegram;
		add(u"MESSAGE"_q, Kind::Hot, [=] {
			if (telegram) {
				Shell::OpenMiniChat(controller, telegram);
			} else {
				OpenTelegramChat(controller, user);
			}
		});
		const auto friendState = rel.value(u"friend"_q).toString();
		if (friendState == u"none"_q || friendState.isEmpty()) {
			add(u"ADD FRIEND"_q, Kind::Plain, [=] { act(u"POST"_q, u"friend"_q); });
		} else if (friendState == u"incoming"_q) {
			add(u"ACCEPT FRIEND"_q, Kind::Plain, [=] { act(u"POST"_q, u"friend"_q); });
		} else if (friendState == u"outgoing"_q) {
			add(u"REQUESTED"_q, Kind::Plain, [=] { act(u"DELETE"_q, u"friend"_q); });
		} else {
			add(u"FRIENDS \u2713"_q, Kind::Plain, [=] {
				controller->show(Ui::MakeConfirmBox({
					.text = u"Remove from friends?"_q,
					.confirmed = [=](Fn<void()> close) {
						act(u"DELETE"_q, u"friend"_q);
						close();
					},
					.confirmText = rpl::single(u"Unfriend"_q),
				}));
			});
		}
		const auto following = rel.value(u"following"_q).toBool();
		add(following ? u"FOLLOWING \u2713"_q : u"FOLLOW"_q, Kind::Plain, [=] {
			act(following ? u"DELETE"_q : u"POST"_q, u"follow"_q);
		});
	}
	add(QString::fromUtf8("\xC2\xB7\xC2\xB7\xC2\xB7"), Kind::Plain, [=] { showMoreMenu(); });
}

void ProfileWidget::addStats(not_null<Ui::VerticalLayout*> container) {
	const auto counts = _user.value(u"counts"_q).toObject();
	const auto stats = _user.value(u"stats"_q).toObject();
	container->add(
		object_ptr<StatsRow>(container, std::vector<std::pair<QString, QString>>{
			{ u"FILES SHARED"_q, Count(stats.value(u"files_shared"_q).toInt()) },
			{ u"NEEDS"_q, Count(stats.value(u"needs"_q).toInt()) },
			{ u"GIVEN"_q, Count(stats.value(u"downloads_given"_q).toInt()) },
			{ u"REACTIONS"_q, Count(stats.value(u"reactions_received"_q).toInt()) },
			{ u"FRIENDS"_q, Count(counts.value(u"friends"_q).toInt()) },
			{ u"FOLLOWERS"_q, Count(counts.value(u"followers"_q).toInt()) },
		}),
		QMargins(0, st::gbProfileColumnsGap, 0, 0));
}

void ProfileWidget::addSide(not_null<Ui::VerticalLayout*> container) {
	const auto pad = st::gbProfileCardPad;
	const auto padding = QMargins(pad, 0, pad, 0);
	const auto label = [&](not_null<HudCard*> card, QString text) {
		card->add(
			object_ptr<KvRow>(card, std::move(text), QString()),
			QMargins(pad, pad, pad, 4));
	};

	// About.
	const auto about = container->add(object_ptr<HudCard>(container));
	label(about, u"About"_q);
	const auto username = _user.value(u"username"_q).toString();
	const auto location = _user.value(u"location"_q).toObject();
	const auto division = DivisionTitle(location.value(u"division"_q).toString());
	const auto area = location.value(u"area"_q).toString();
	about->add(object_ptr<KvRow>(about, u"Telegram"_q, username.isEmpty() ? u"\u2014"_q : ('@' + username), true), padding);
	about->add(object_ptr<KvRow>(about, u"Area"_q, area.isEmpty()
		? (division.isEmpty() ? u"\u2014"_q : (division + u" Division"_q))
		: (area + u", "_q + division)), padding);
	about->add(object_ptr<KvRow>(about, u"Node"_q, u"Private"_q), padding);
	about->add(object_ptr<KvRow>(about, u"Joined"_q, QDateTime::fromSecsSinceEpoch(
		IdOf(_user.value(u"created_at"_q))).toString(u"MMM yyyy"_q)), padding);
	Ui::AddSkip(about, pad);
	Ui::AddSkip(container, st::gbProfileColumnsGap);

	// Upload over 24 h and routes: real numbers come with the network
	// reports (NetworkHub); until then the line is flat and says so.
	const auto upload = container->add(object_ptr<HudCard>(container));
	upload->add(
		object_ptr<KvRow>(upload, u"Upload \u00B7 24h"_q, u"NO DATA YET"_q, true),
		QMargins(pad, pad, pad, 6));
	upload->add(object_ptr<Sparkline>(upload, std::vector<float64>()), padding);
	upload->add(
		object_ptr<KvRow>(upload, u"Routes"_q, u"LAN \u2014 \u00B7 BDIX \u2014 \u00B7 RELAY \u2014"_q, true),
		QMargins(pad, 6, pad, pad));
	Ui::AddSkip(container, st::gbProfileColumnsGap);

	// Friends.
	const auto friends = container->add(object_ptr<HudCard>(container));
	const auto counts = _user.value(u"counts"_q).toObject();
	friends->add(
		object_ptr<KvRow>(friends, u"Friends"_q, QString::number(counts.value(u"friends"_q).toInt()), true),
		QMargins(pad, pad, pad, 8));
	const auto holder = friends->add(object_ptr<Ui::VerticalLayout>(friends), padding);
	Ui::AddSkip(friends, pad);
	const auto controller = this->controller();
	const auto weak = QPointer<Ui::VerticalLayout>(holder);
	Api::For(controller).get(path(u"friends"_q), [=](const QJsonObject &r) {
		if (const auto strong = weak.data()) {
			strong->add(object_ptr<FriendGrid>(
				strong,
				controller,
				r.value(u"users"_q).toArray()));
			strong->resizeToWidth(strong->width());
		}
	});
}

void ProfileWidget::addTabs(not_null<Ui::VerticalLayout*> container) {
	_tabs.clear();
	const auto postsTab = [=](const QString &query, const QString &empty) {
		return [=](not_null<Ui::VerticalLayout*> into) {
			into->add(object_ptr<PostList>(
				into,
				controller(),
				path(u"posts"_q) + query,
				empty));
		};
	};
	_tabs.push_back({ u"POSTS"_q, postsTab(QString(), u"No posts yet."_q) });
	_tabs.push_back({ u"FILES"_q, postsTab(u"?kind=files"_q, u"No shared files yet."_q) });
	_tabs.push_back({ u"NEED"_q, postsTab(u"?kind=need"_q, u"No file requests yet."_q) });
	_tabs.push_back({ u"PHOTOS"_q, postsTab(u"?kind=photos"_q, u"No photos yet."_q) });
	const auto stats = _user.value(u"stats"_q).toObject();
	const auto downloadsVisible = _user.value(u"is_me"_q).toBool()
		|| (stats.contains(u"downloaded"_q)
			&& !stats.value(u"downloaded"_q).isNull());
	if (downloadsVisible) {
		_tabs.push_back({ u"DOWNLOADS"_q, [=](not_null<Ui::VerticalLayout*> into) {
			fillDownloads(into);
		} });
	}
	_tabs.push_back({ u"ABOUT"_q, [=](not_null<Ui::VerticalLayout*> into) {
		fillAbout(into);
	} });

	const auto slider = container->add(
		object_ptr<Ui::SettingsSlider>(container, st::gbFeedTabs),
		QMargins(0, 0, 0, 0));
	auto titles = std::vector<QString>();
	for (const auto &tab : _tabs) {
		titles.push_back(tab.title);
	}
	slider->setSections(titles);
	slider->setActiveSectionFast(std::clamp(_tab, 0, int(_tabs.size()) - 1));
	slider->sectionActivated() | rpl::on_next([=](int index) {
		showTab(index);
	}, slider->lifetime());
}

void ProfileWidget::showTab(int index) {
	if (!_tabContent || index < 0 || index >= int(_tabs.size())) {
		return;
	}
	_tab = index;
	_tabContent->clear();
	_tabs[index].fill(_tabContent.data());
	_tabContent->resizeToWidth(contentWidth());
}

void ProfileWidget::fillPeople(
		not_null<Ui::VerticalLayout*> container,
		const QString &path) {
	const auto card = container->add(object_ptr<Card>(container));
	const auto status = card->add(
		object_ptr<Ui::FlatLabel>(card, u"Loading..."_q, st::gbFeedSub),
		st::gbFeedCardPadding);
	const auto controller = this->controller();
	const auto weak = QPointer<Ui::VerticalLayout>(card);
	Api::For(controller).get(path, [=](const QJsonObject &r) {
		const auto strong = weak.data();
		if (!strong) {
			return;
		}
		const auto users = r.value(u"users"_q).toArray();
		status->setText(users.isEmpty() ? u"Nobody here yet."_q : QString());
		status->setVisible(users.isEmpty());
		for (const auto value : users) {
			const auto user = value.toObject();
			const auto id = uint64(IdOf(user.value(u"id"_q)));
			const auto row = strong->add(object_ptr<PersonButton>(strong, user));
			row->setClickedCallback([=] { ShowProfilePage(controller, id); });
		}
		strong->resizeToWidth(strong->width());
	}, [=](const QString &error) {
		if (weak) {
			status->setText(ErrorText(error));
		}
	});
}

void ProfileWidget::fillDownloads(not_null<Ui::VerticalLayout*> container) {
	const auto card = container->add(object_ptr<Card>(container));
	const auto &pad = st::gbFeedCardPadding;
	const auto status = card->add(
		object_ptr<Ui::FlatLabel>(card, u"Loading..."_q, st::gbFeedSub),
		pad);
	const auto controller = this->controller();
	const auto weak = QPointer<Ui::VerticalLayout>(card);
	Api::For(controller).get(path(u"downloads"_q), [=](const QJsonObject &r) {
		const auto strong = weak.data();
		if (!strong) {
			return;
		}
		const auto list = r.value(u"downloads"_q).toArray();
		const auto note = list.isEmpty()
			? u"No downloads from the Feed yet."_q
			: (_user.value(u"is_me"_q).toBool()
				&& !_user.value(u"show_downloads"_q).toBool())
			? u"Only you can see this list (Edit profile to share it)."_q
			: QString();
		status->setText(note);
		status->setVisible(!note.isEmpty());
		for (const auto value : list) {
			const auto item = value.toObject();
			const auto file = item.value(u"file"_q).toObject();
			const auto owner = item.value(u"owner"_q).toObject();
			const auto postId = IdOf(item.value(u"post_id"_q));
			auto text = file.value(u"name"_q).toString();
			auto sub = QStringList();
			const auto size = IdOf(file.value(u"size"_q));
			if (size > 0) {
				sub.push_back(FormatBytes(size));
			}
			sub.push_back(u"from "_q + DisplayName(owner));
			sub.push_back(RelativeTime(IdOf(item.value(u"created_at"_q))));
			const auto button = strong->add(
				object_ptr<Ui::SettingsButton>(
					strong,
					rpl::single(text),
					st::settingsButtonNoIcon),
				QMargins(0, 0, 0, 0));
			strong->add(
				object_ptr<Ui::FlatLabel>(strong, sub.join(u" · "_q), st::gbFeedSub),
				QMargins(pad.left() + 6, 0, pad.right(), st::gbFeedSkip));
			if (postId) {
				button->setClickedCallback([=] {
					ShowPostBox(controller, postId);
				});
			}
		}
		strong->resizeToWidth(strong->width());
	}, [=](const QString &error) {
		if (weak) {
			status->setText(error == u"private"_q
				? u"These downloads are private."_q
				: ErrorText(error));
		}
	});
}

void ProfileWidget::fillAbout(not_null<Ui::VerticalLayout*> container) {
	const auto card = container->add(object_ptr<Card>(container));
	const auto &pad = st::gbFeedCardPadding;
	const auto line = [&](const QString &label, const QString &value) {
		if (value.isEmpty()) {
			return;
		}
		card->add(
			object_ptr<Ui::FlatLabel>(card, label, st::gbFeedSub),
			QMargins(pad.left(), st::gbFeedSkip, pad.right(), 0));
		const auto text = card->add(
			object_ptr<Ui::FlatLabel>(card, value, st::gbFeedText),
			QMargins(pad.left(), 2, pad.right(), 0));
		text->setSelectable(true);
	};
	line(u"About"_q, _user.value(u"bio"_q).toString());
	const auto username = _user.value(u"username"_q).toString();
	line(u"Telegram username"_q, username.isEmpty() ? QString() : ('@' + username));
	line(u"Telegram ID"_q, QString::number(_userId));
	line(u"Joined GB"_q, FormatDate(IdOf(_user.value(u"created_at"_q))));
	const auto seen = IdOf(_user.value(u"last_seen"_q));
	line(u"Last active"_q, seen ? RelativeTime(seen) : QString());
	Ui::AddSkip(card, pad.bottom() + st::gbFeedSkip);
}

void ProfileWidget::showLocationBox() {
	const auto location = _user.value(u"location"_q).toObject();
	const auto weak = QPointer<ProfileWidget>(this);
	const auto controller = this->controller();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Location"_q));
		const auto content = box->verticalLayout();
		const auto divisions = std::vector<QString>{
			u"barishal"_q, u"chattogram"_q, u"dhaka"_q, u"khulna"_q,
			u"mymensingh"_q, u"rajshahi"_q, u"rangpur"_q, u"sylhet"_q,
		};
		const auto current = location.value(u"division"_q).toString();
		const auto group = std::make_shared<Ui::RadiobuttonGroup>(
			ranges::contains(divisions, current)
				? int(ranges::find(divisions, current) - begin(divisions))
				: -1);
		Ui::AddSubsectionTitle(content, rpl::single(u"Division (always shown)"_q));
		for (auto i = 0; i != int(divisions.size()); ++i) {
			content->add(
				object_ptr<Ui::Radiobutton>(
					content,
					group,
					i,
					DivisionTitle(divisions[i])),
				st::boxRowPadding + QMargins(0, 4, 0, 4));
		}
		Ui::AddSubsectionTitle(content, rpl::single(u"Area"_q));
		const auto area = content->add(
			object_ptr<Ui::InputField>(
				content,
				st::defaultInputField,
				rpl::single(u"e.g. Jatrabari, Shonir Akhra, Rayerbag"_q),
				location.value(u"area"_q).toString()),
			st::boxRowPadding);
		const auto areaVisible = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				u"Show my area on my profile (everyone sees it)"_q,
				location.value(u"area_visible"_q).toBool(true)),
			st::boxRowPadding + QMargins(0, 12, 0, 4));
		const auto exact = content->add(
			object_ptr<Ui::Checkbox>(
				content,
				u"Show my exact location (everyone sees where you are)"_q,
				location.value(u"exact_visible"_q).toBool(false)),
			st::boxRowPadding + QMargins(0, 8, 0, 4));
		content->add(
			object_ptr<Ui::FlatLabel>(
				content,
				u"Use my current location saves a Windows location reading "
					"to your GB profile. Keep exact sharing off to see that "
					"pin only on your own profile. Named places are from GeoNames.org."_q,
				st::gbFeedSub),
			st::boxRowPadding + QMargins(0, 4, 0, 8));
		const auto savedExact = location.value(u"exact"_q).toObject();
		const auto saving = std::make_shared<bool>(false);
		const auto locating = std::make_shared<bool>(false);
		const auto selectedDivision = [=] {
			const auto i = group->current();
			return (i >= 0 && i < int(divisions.size()))
				? divisions[i] : QString();
		};
		const auto save = [=](std::optional<QPointF> point) {
			if (*saving) {
				return;
			}
			const auto division = point ? DivisionAt(*point) : selectedDivision();
			const auto areaText = area->getLastText().trimmed();
			const auto changed = division != current
				|| areaText != location.value(u"area"_q).toString();
			if (!point && exact->checked() && (savedExact.isEmpty() || changed)) {
				controller->showToast(u"Set a fresh map pin before sharing it."_q);
				return;
			}
			auto body = QJsonObject{
				{ u"area"_q, areaText.isEmpty()
					? QJsonValue()
					: QJsonValue(areaText) },
				{ u"area_visible"_q, areaVisible->checked() },
				{ u"exact_visible"_q, exact->checked() },
			};
			if (!division.isEmpty()) {
				body.insert(u"division"_q, division);
			} else if (point) { // A pin outside Bangladesh.
				body.insert(u"division"_q, QJsonValue());
			}
			if (point) {
				body.insert(u"geo"_q, QJsonObject{
					{ u"lat"_q, point->y() },
					{ u"lon"_q, point->x() },
				});
			} else if (changed) {
				body.insert(u"geo"_q, QJsonValue());
			}
			*saving = true;
			Api::For(controller).send(u"PATCH"_q, u"/v1/me"_q, body, crl::guard(box, [=](const QJsonObject &) {
				if (const auto strong = weak.data()) {
					strong->load();
				}
				box->closeBox();
			}), crl::guard(box, [=](const QString &error) {
				*saving = false;
				controller->showToast(ErrorText(error));
			}));
		};
		box->addButton(rpl::single(u"Save"_q), [=] {
			if (*saving || *locating) {
				return;
			}
			const auto input = area->getLastText().trimmed();
			if (input.isEmpty()
				|| (!savedExact.isEmpty() && input == location.value(u"area"_q).toString()
					&& selectedDivision() == current)) {
				save(std::nullopt);
				return;
			}
			const auto matches = FindNamedPlaces(input);
			if (matches.empty()) {
				if (!exact->checked()) {
					save(std::nullopt);
				} else {
					controller->showToast(u"GeoNames has no matching area. Try another spelling or use your current location."_q);
				}
				return;
			}
			const auto menu = Ui::CreateChild<Ui::PopupMenu>(box, st::popupMenuWithIcons);
			menu->deleteOnHide(true);
			for (const auto &match : matches) {
				const auto division = selectedDivision();
				if (!division.isEmpty() && DivisionAt(match.point) != division) {
					continue;
				}
				menu->addAction(u"%1 · %2"_q.arg(
					match.label,
					DivisionTitle(DivisionAt(match.point))),
					[=, point = match.point] { save(point); });
			}
			menu->addAction(u"Save area name only"_q, [=] { save(std::nullopt); });
			menu->popup(QCursor::pos());
		});
		box->addLeftButton(rpl::single(u"Pick on map"_q), [=] {
			if (*saving || *locating) {
				return;
			}
			const auto now = savedExact.isEmpty()
				? DivisionCenter(current)
				: std::make_optional(QPointF(
					savedExact.value(u"lon"_q).toDouble(),
					savedExact.value(u"lat"_q).toDouble()));
			Map::PickPlace(controller, now, crl::guard(box, [=](QPointF point) {
				save(point);
			}));
		});
		box->addButton(rpl::single(u"Use my current location"_q), [=] {
			if (*saving || std::exchange(*locating, true)) {
				return;
			}
			Core::ResolveCurrentGeoLocation(crl::guard(box, [=](Core::GeoLocation geo) {
				*locating = false;
				if (!geo.exact() || !std::isfinite(geo.point.x())
					|| !std::isfinite(geo.point.y())
					|| geo.horizontalAccuracyMeters.value_or(0.) > 750.) {
					controller->showToast(u"Windows could not get an accurate location. Check Location Services and desktop app access."_q);
					return;
				}
				save(QPointF(geo.point.y(), geo.point.x()));
			}));
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
	}));
}

void ProfileWidget::act(const QString &method, const QString &what) {
	const auto weak = QPointer<ProfileWidget>(this);
	const auto controller = this->controller();
	Api::For(controller).send(method, path(what), {}, [=](const QJsonObject &) {
		if (const auto strong = weak.data()) {
			strong->load();
		}
	}, [=](const QString &error) {
		controller->showToast(ErrorText(error));
	});
}

void ProfileWidget::showMoreMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = this->controller();
	const auto id = _userId;
	const auto username = _user.value(u"username"_q).toString();
	const auto link = username.isEmpty()
		? QString()
		: (u"https://t.me/"_q + username);
	if (!link.isEmpty()) {
		menu->addAction(u"Copy Telegram link"_q, [=] {
			QGuiApplication::clipboard()->setText(link);
			controller->showToast(u"Copied."_q);
		}, &st::menuIconCopy);
	}
	menu->addAction(u"Copy Telegram ID"_q, [=] {
		QGuiApplication::clipboard()->setText(QString::number(id));
		controller->showToast(u"Copied."_q);
	}, &st::menuIconCopy);
	if (!_user.value(u"is_me"_q).toBool()) {
		const auto rel = _user.value(u"relationship"_q).toObject();
		const auto muted = rel.value(u"muted"_q).toBool();
		const auto blocked = rel.value(u"blocked"_q).toBool();
		menu->addAction(muted ? u"Unmute"_q : u"Mute"_q, [=] {
			act(muted ? u"DELETE"_q : u"POST"_q, u"mute"_q);
		}, &st::menuIconMute);
		menu->addAction(blocked ? u"Unblock"_q : u"Block"_q, [=] {
			act(blocked ? u"DELETE"_q : u"POST"_q, u"block"_q);
		}, &st::menuIconBlock);
		menu->addAction(u"Report"_q, [=] {
			ShowReportBox(controller, u"user"_q, int64(id));
		}, &st::menuIconReport);
	}
	if (const auto telegram = _telegram) {
		menu->addAction(u"Telegram profile"_q, [=] {
			controller->showPeerInfo(telegram);
		}, &st::menuIconProfile);
	}
	if (_user.value(u"is_me"_q).toBool()) {
		menu->addAction(u"Saved posts"_q, [=] {
			ShowPostsBox(controller, u"Saved"_q, u"/v1/me/saved"_q, u"Nothing saved yet."_q);
		}, &st::menuIconFave);
	} else {
		const auto user = _user;
		menu->addAction(u"Friends"_q, [=] {
			ShowPeopleBox(controller, DisplayName(user) + u"'s friends"_q, path(u"friends"_q));
		}, &st::menuIconGroups);
	}
	menu->addAction(u"Refresh"_q, [=] { load(); }, &st::menuIconRestore);
	menu->popup(QCursor::pos());
}

bool ProfileWidget::showInternal(
		not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) {
	return sameTypeAs(memento);
}

bool ProfileWidget::sameTypeAs(not_null<Window::SectionMemento*> memento) {
	const auto other = dynamic_cast<ProfileMemento*>(memento.get());
	return other && (other->userId() == _userId);
}

std::shared_ptr<Window::SectionMemento> ProfileWidget::createMemento() {
	return std::make_shared<ProfileMemento>(
		_userId,
		_tab,
		_inner ? _scroll->scrollTop() : 0);
}

bool ProfileWidget::floatPlayerHandleWheelEvent(QEvent *e) {
	return false;
}

QRect ProfileWidget::floatPlayerAvailableRect() {
	return mapToGlobal(rect());
}

void ProfileWidget::doSetInnerFocus() {
	setFocus();
}

void ProfileWidget::resizeEvent(QResizeEvent *e) {
	const auto barHeight = st::gbProfileTopBarHeight;
	_topBar->setGeometry(0, 0, width(), barHeight);
	_back->moveToLeft(0, (barHeight - _back->height()) / 2);
	_title->resizeToWidth(std::max(
		width() - _back->width() - st::gbFeedSkip * 2,
		1));
	_title->moveToLeft(
		_back->width(),
		(barHeight - _title->height()) / 2);
	const auto content = contentWidth();
	const auto left = (width() - content) / 2;
	_scroll->setGeometry(
		left,
		barHeight,
		content,
		std::max(height() - barHeight, 0));
	if (_inner) {
		_inner->resizeToWidth(content);
	}
}

void ProfileWidget::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), Hud::Void());
}

} // namespace GB::Feed
