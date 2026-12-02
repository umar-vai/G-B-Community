/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_boxes.h"

#include "base/unixtime.h"
#include "editor/photo_editor_common.h"
#include "editor/photo_editor_layer_widget.h"
#include "storage/storage_media_prepare.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/painter.h"
#include "core/file_utilities.h"
#include "data/data_user.h"
#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_drive.h"
#include "gb/feed/gb_feed_identity.h"
#include "gb/feed/gb_feed_media.h"
#include "gb/feed/gb_feed_uploads.h"
#include "gb/feed/gb_feed_posts.h"
#include "gb/feed/gb_feed_profile.h"
#include "gb/transfers/gb_tr_boxes.h"
#include "gb/transfers/gb_tr_daemon.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "settings/settings_common.h"
#include "ui/basic_click_handlers.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_entity.h"
#include "ui/vertical_list.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_gb.h"
#include "styles/style_info.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QBuffer>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtGui/QCursor>

namespace GB::Feed {
namespace {

using Controller = not_null<Window::SessionController*>;

[[nodiscard]] int64 IdOf(const QJsonValue &value) {
	return value.toVariant().toLongLong();
}

[[nodiscard]] Fail Toaster(Controller controller) {
	const auto weak = base::make_weak(controller);
	return [=](const QString &error) {
		if (const auto strong = weak.get()) {
			strong->showToast(ErrorText(error));
		}
	};
}

[[nodiscard]] QString NameOf(const QJsonObject &user) {
	return DisplayName(user);
}

// Accepts "4.2 GB", "700 MB", "12345" (bytes). Returns -1 if invalid.
[[nodiscard]] int64 ParseSize(const QString &text) {
	const auto match = QRegularExpression(
		u"^\\s*([0-9]+(?:[.,][0-9]+)?)\\s*([kmgt]?i?b?)?\\s*$"_q,
		QRegularExpression::CaseInsensitiveOption).match(text);
	if (!match.hasMatch()) {
		return -1;
	}
	auto value = match.captured(1).replace(',', '.').toDouble();
	const auto unit = match.captured(2).toLower();
	const auto power = unit.startsWith('k') ? 1
		: unit.startsWith('m') ? 2
		: unit.startsWith('g') ? 3
		: unit.startsWith('t') ? 4
		: 0;
	for (auto i = 0; i != power; ++i) {
		value *= 1024.;
	}
	return int64(value);
}

not_null<Ui::SettingsButton*> AddChoice(
		not_null<Ui::VerticalLayout*> container,
		Controller controller,
		const QString &title,
		std::vector<QString> labels,
		not_null<rpl::variable<int>*> value) {
	auto label = value->value() | rpl::map([=](int index) {
		return (index >= 0 && index < int(labels.size()))
			? labels[index]
			: QString();
	});
	const auto button = ::Settings::AddButtonWithLabel(
		container,
		rpl::single(title),
		std::move(label),
		st::settingsButtonNoIcon);
	button->setClickedCallback([=] {
		controller->show(Box(SingleChoiceBox, SingleChoiceBoxArgs{
			.title = rpl::single(title),
			.options = labels,
			.initialSelection = value->current(),
			.callback = [=](int index) { *value = index; },
		}));
	});
	return button;
}

not_null<Ui::InputField*> AddField(
		not_null<Ui::VerticalLayout*> container,
		const QString &placeholder,
		const QString &value = QString(),
		bool multiline = false,
		int maxLength = 0) {
	const auto field = container->add(
		object_ptr<Ui::InputField>(
			container,
			multiline ? st::newGroupDescription : st::defaultInputField,
			multiline
				? Ui::InputField::Mode::MultiLine
				: Ui::InputField::Mode::SingleLine,
			rpl::single(placeholder),
			value),
		st::boxRowPadding + QMargins(0, 0, 0, st::gbFeedSkip));
	if (maxLength) {
		field->setMaxLength(maxLength);
	}
	return field;
}

// A person: userpic, name and a sub line; clickable.
class PersonRow final : public Ui::AbstractButton {
public:
	PersonRow(QWidget *parent, const QJsonObject &user, const QString &sub,
			Main::Session *session = nullptr)
	: AbstractButton(parent)
	, _userpic(this, user, st::gbFeedUserpic, session)
	, _name(this, NameOf(user), st::gbFeedName)
	, _sub(this, sub, st::gbFeedSub) {
		for (const auto w : std::initializer_list<QWidget*>{
				_userpic.data(), _name.data(), _sub.data() }) {
			w->setAttribute(Qt::WA_TransparentForMouseEvents);
		}
		resize(width(), st::gbFeedHeaderHeight + st::gbFeedSkip);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto &pad = st::boxRowPadding;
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
			auto p = QPainter(this);
			p.fillRect(e->rect(), st::windowBgOver);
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

not_null<PersonRow*> AddPerson(
		not_null<Ui::VerticalLayout*> container,
		Controller controller,
		const QJsonObject &user,
		const QString &sub) {
	const auto row = container->add(object_ptr<PersonRow>(container, user, sub));
	const auto id = uint64(IdOf(user.value(u"id"_q)));
	row->setClickedCallback([=] { ShowProfileBox(controller, id); });
	return row;
}

// A line of link buttons laid out left to right.
not_null<Ui::RpWidget*> AddLinks(
		not_null<Ui::VerticalLayout*> container,
		std::vector<std::pair<QString, Fn<void()>>> links,
		QMargins margin = st::boxRowPadding) {
	const auto row = container->add(object_ptr<Ui::RpWidget>(container), margin);
	row->resize(row->width(), st::gbFeedActionsHeight);
	auto buttons = std::vector<Ui::LinkButton*>();
	for (auto &[text, callback] : links) {
		const auto button = Ui::CreateChild<Ui::LinkButton>(row, text);
		button->setClickedCallback(std::move(callback));
		buttons.push_back(button);
	}
	row->widthValue() | rpl::on_next([=](int width) {
		auto left = 0;
		for (const auto button : buttons) {
			button->moveToLeft(left, (row->height() - button->height()) / 2, width);
			left += button->width() + st::gbFeedActionSkip;
		}
	}, row->lifetime());
	return row;
}

not_null<Ui::FlatLabel*> AddText(
		not_null<Ui::VerticalLayout*> container,
		const QString &text,
		const style::FlatLabel &st = st::gbFeedText,
		QMargins margin = st::boxRowPadding) {
	return container->add(object_ptr<Ui::FlatLabel>(container, text, st), margin);
}

[[nodiscard]] QString NotificationText(const QJsonObject &n) {
	const auto actor = NameOf(n.value(u"actor"_q).toObject());
	const auto type = n.value(u"type"_q).toString();
	const auto text = n.value(u"text"_q).toString();
	const auto file = n.value(u"file_name"_q).toString();
	const auto community = n.value(u"community"_q).toObject().value(
		u"name"_q).toString();
	if (type == u"reaction"_q) {
		return actor + u" reacted "_q + text + u" to your post."_q;
	} else if (type == u"comment"_q) {
		return actor + u" commented: "_q + text;
	} else if (type == u"reply"_q) {
		return actor + u" replied: "_q + text;
	} else if (type == u"share"_q) {
		return actor + u" shared your post."_q;
	} else if (type == u"follow"_q) {
		return actor + u" started following you."_q;
	} else if (type == u"friend_request"_q) {
		return actor + u" sent you a friend request."_q;
	} else if (type == u"friend_accepted"_q) {
		return actor + u" accepted your friend request."_q;
	} else if (type == u"file_request"_q) {
		return actor + u" wants your file \""_q + file + u"\"."_q;
	} else if (type == u"file_approved"_q) {
		return actor + u" approved your request for \""_q + file
			+ u"\". Receive it now."_q;
	} else if (type == u"file_declined"_q) {
		return actor + u" declined your request for \""_q + file + u"\"."_q;
	} else if (type == u"join_request"_q) {
		return actor + u" asked to join "_q + community + '.';
	} else if (type == u"join_approved"_q) {
		return u"You were accepted into "_q + community + '.';
	}
	return actor + ' ' + type;
}

void ChooseAndUploadImage(
		Controller controller,
		QPointer<QWidget> parent,
		Fn<void(QString key)> done) {
	FileDialog::GetOpenPath(
		parent,
		u"Choose a picture"_q,
		u"Images (*.jpg *.jpeg *.png *.webp *.gif)"_q,
		[=](FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty()) {
				return;
			}
			controller->showToast(u"Uploading..."_q);
			Api::For(controller).uploadImage(
				result.paths.front(),
				[=](const QJsonObject &r) {
					done(r.value(u"key"_q).toString());
				},
				Toaster(controller));
		});
}

// A row of big round choices that wraps to the next line, like
// Facebook's "Add to your post" bar. The chosen one is filled.
class ChipRow final : public Ui::RpWidget {
public:
	ChipRow(
		QWidget *parent,
		std::vector<QString> labels,
		not_null<rpl::variable<int>*> value)
	: RpWidget(parent)
	, _labels(std::move(labels))
	, _value(value) {
		setMouseTracking(true);
		value->changes() | rpl::on_next([=] { update(); }, lifetime());
	}

protected:
	int resizeGetHeight(int newWidth) override {
		_rects.clear();
		const auto &font = st::semiboldFont;
		const auto height = st::gbComposeChipHeight;
		const auto skip = st::gbComposeTypeSkip;
		auto x = 0;
		auto y = 0;
		for (const auto &label : _labels) {
			const auto w = font->width(label) + 2 * st::gbFeedWriteSkip;
			if (x > 0 && x + w > newWidth) {
				x = 0;
				y += height + skip;
			}
			_rects.push_back(QRect(x, y, w, height));
			x += w + skip;
		}
		return _rects.empty() ? 0 : (y + height);
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		for (auto i = 0; i != int(_rects.size()); ++i) {
			const auto &r = _rects[i];
			const auto active = (_value->current() == i);
			p.setPen(Qt::NoPen);
			p.setBrush(active
				? st::activeButtonBg
				: (i == _over)
				? st::lightButtonBgOver
				: st::lightButtonBg);
			p.drawRoundedRect(r, r.height() / 2., r.height() / 2.);
			p.setFont(st::semiboldFont);
			p.setPen(active ? st::activeButtonFg : st::lightButtonFg);
			p.drawText(r, Qt::AlignCenter, _labels[i]);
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

	void leaveEventHook(QEvent *e) override {
		_over = -1;
		update();
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		const auto index = indexAt(e->pos());
		if (index >= 0) {
			*_value = index;
		}
	}

private:
	[[nodiscard]] int indexAt(QPoint position) const {
		for (auto i = 0; i != int(_rects.size()); ++i) {
			if (_rects[i].contains(position)) {
				return i;
			}
		}
		return -1;
	}

	std::vector<QString> _labels;
	const not_null<rpl::variable<int>*> _value;
	std::vector<QRect> _rects;
	int _over = -1;

};

// A big dashed area that reads "Choose a file", then shows the chosen
// file with "Click to change".
class DropZone final : public Ui::AbstractButton {
public:
	explicit DropZone(QWidget *parent) : AbstractButton(parent) {
		resize(width(), st::gbComposeDropHeight);
	}

	void setContent(QString icon, QString title, QString sub, bool filled) {
		_icon = std::move(icon);
		_title = std::move(title);
		_sub = std::move(sub);
		_filled = filled;
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		return st::gbComposeDropHeight;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		const auto r = QRectF(rect()).marginsRemoved({ 1., 1., 1., 1. });
		auto pen = QPen(_filled ? st::activeButtonBg : st::windowSubTextFg);
		pen.setWidthF(1.5);
		if (!_filled) {
			pen.setStyle(Qt::DashLine);
		}
		p.setPen(pen);
		p.setBrush(isOver() ? st::windowBgOver : st::windowBg);
		p.drawRoundedRect(r, st::gbComposeTypeRadius, st::gbComposeTypeRadius);

		const auto iconSize = st::gbComposeThumb / 2 + 8;
		const auto left = st::gbFeedWriteSkip * 2;
		const auto iconRect = QRect(
			left,
			(height() - iconSize) / 2,
			iconSize,
			iconSize);
		p.setPen(Qt::NoPen);
		p.setBrush(_filled ? st::activeButtonBg : st::lightButtonBg);
		p.drawEllipse(iconRect);
		p.setFont(st::gbComposeIconFont);
		p.setPen(_filled ? st::activeButtonFg : st::lightButtonFg);
		p.drawText(iconRect, Qt::AlignCenter, _icon);

		const auto textLeft = iconRect.right() + st::gbFeedWriteSkip;
		const auto available = std::max(
			width() - textLeft - st::gbFeedWriteSkip,
			1);
		p.setFont(st::semiboldFont);
		p.setPen(st::windowFg);
		p.drawText(
			textLeft,
			height() / 2 - 4,
			st::semiboldFont->elided(_title, available));
		p.setFont(st::normalFont);
		p.setPen(st::windowSubTextFg);
		p.drawText(
			textLeft,
			height() / 2 + st::normalFont->height,
			st::normalFont->elided(_sub, available));
	}

	void onStateChanged(State was, StateChangeSource source) override {
		update();
	}

private:
	QString _icon;
	QString _title;
	QString _sub;
	bool _filled = false;

};

// Pictures of a post (up to 10): thumbnails with an x to remove, a click
// opens Telegram's photo editor again. Each picture uploads as soon as
// it is added.
struct ComposePhoto {
	std::shared_ptr<Ui::PreparedFile> file;
	QImage thumb;
	QString key;
	bool uploading = false;
	int generation = 0;
};

class PhotoStrip final : public Ui::RpWidget {
public:
	PhotoStrip(
		QWidget *parent,
		not_null<std::vector<ComposePhoto>*> photos,
		Fn<void(int)> edit,
		Fn<void(int)> remove)
	: RpWidget(parent)
	, _photos(photos)
	, _edit(std::move(edit))
	, _remove(std::move(remove)) {
		setMouseTracking(true);
	}

	void refresh() {
		resizeToWidth(width());
		update();
	}

protected:
	int resizeGetHeight(int newWidth) override {
		if (_photos->empty()) {
			return 0;
		}
		const auto size = st::gbComposeThumb;
		const auto skip = st::gbComposeTypeSkip;
		const auto perRow = std::max((newWidth + skip) / (size + skip), 1);
		const auto rows = (int(_photos->size()) + perRow - 1) / perRow;
		return rows * size + (rows - 1) * skip;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		for (auto i = 0; i != int(_photos->size()); ++i) {
			const auto &photo = (*_photos)[i];
			const auto r = rectFor(i);
			auto path = QPainterPath();
			path.addRoundedRect(r, st::roundRadiusLarge, st::roundRadiusLarge);
			p.save();
			p.setClipPath(path);
			if (!photo.thumb.isNull()) {
				const auto scaled = photo.thumb.size().scaled(
					r.size(),
					Qt::KeepAspectRatioByExpanding);
				p.drawImage(
					QRect(
						r.x() - (scaled.width() - r.width()) / 2,
						r.y() - (scaled.height() - r.height()) / 2,
						scaled.width(),
						scaled.height()),
					photo.thumb);
			} else {
				p.fillRect(r, st::windowBgOver);
			}
			if (photo.uploading) {
				p.fillRect(r, QColor(0, 0, 0, 96));
				p.setPen(st::activeButtonFg);
				p.setFont(st::semiboldFont);
				p.drawText(r, Qt::AlignCenter, u"..."_q);
			}
			p.restore();
			const auto x = removeRect(i);
			p.setPen(Qt::NoPen);
			p.setBrush(QColor(0, 0, 0, (i == _overRemove) ? 200 : 140));
			p.drawEllipse(x);
			p.setPen(QPen(st::activeButtonFg, 1.5));
			const auto m = x.marginsRemoved({ 6, 6, 6, 6 });
			p.drawLine(m.topLeft(), m.bottomRight());
			p.drawLine(m.topRight(), m.bottomLeft());
		}
	}

	void mouseMoveEvent(QMouseEvent *e) override {
		auto over = -1;
		auto overRemove = -1;
		for (auto i = 0; i != int(_photos->size()); ++i) {
			if (removeRect(i).contains(e->pos())) {
				overRemove = i;
			} else if (rectFor(i).contains(e->pos())) {
				over = i;
			}
		}
		if (_over != over || _overRemove != overRemove) {
			_over = over;
			_overRemove = overRemove;
			setCursor((over >= 0 || overRemove >= 0)
				? style::cur_pointer
				: style::cur_default);
			update();
		}
	}

	void mouseReleaseEvent(QMouseEvent *e) override {
		for (auto i = 0; i != int(_photos->size()); ++i) {
			if (removeRect(i).contains(e->pos())) {
				crl::on_main(this, [=] { _remove(i); });
				return;
			} else if (rectFor(i).contains(e->pos())) {
				crl::on_main(this, [=] { _edit(i); });
				return;
			}
		}
	}

private:
	[[nodiscard]] QRect rectFor(int index) const {
		const auto size = st::gbComposeThumb;
		const auto skip = st::gbComposeTypeSkip;
		const auto perRow = std::max((width() + skip) / (size + skip), 1);
		return QRect(
			(index % perRow) * (size + skip),
			(index / perRow) * (size + skip),
			size,
			size);
	}

	[[nodiscard]] QRect removeRect(int index) const {
		const auto r = rectFor(index);
		const auto side = 22;
		return QRect(r.right() - side - 3, r.y() + 3, side, side);
	}

	const not_null<std::vector<ComposePhoto>*> _photos;
	Fn<void(int)> _edit;
	Fn<void(int)> _remove;
	int _over = -1;
	int _overRemove = -1;

};

[[nodiscard]] QByteArray PhotoBytes(const Ui::PreparedFile &file) {
	using ImageInfo = Ui::PreparedFileInformation::Image;
	const auto image = std::get_if<ImageInfo>(&file.information->media);
	if (!image) {
		return QByteArray();
	}
	auto result = image->modifications.empty()
		? image->data
		: Editor::ImageModified(base::duplicate(image->data), image->modifications);
	const auto limit = 2560;
	if (result.width() > limit || result.height() > limit) {
		result = result.scaled(
			limit,
			limit,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
	}
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	buffer.open(QIODevice::WriteOnly);
	result.save(&buffer, "JPG", 87);
	return bytes;
}

[[nodiscard]] QImage PhotoThumb(const Ui::PreparedFile &file) {
	using ImageInfo = Ui::PreparedFileInformation::Image;
	const auto image = std::get_if<ImageInfo>(&file.information->media);
	if (!image) {
		return QImage();
	}
	auto result = image->modifications.empty()
		? image->data
		: Editor::ImageModified(base::duplicate(image->data), image->modifications);
	return result.scaled(
		st::gbComposeThumb * 2,
		st::gbComposeThumb * 2,
		Qt::KeepAspectRatioByExpanding,
		Qt::SmoothTransformation);
}

} // namespace

void OpenTelegramChat(Controller controller, const QJsonObject &user) {
	// The same Telegram account: open the chat directly when it is known.
	if (const auto known = TelegramUser(user, &controller->session())) {
		controller->showPeerHistory(
			not_null<PeerData*>(known),
			Window::SectionShow(Window::SectionShow::Way::Forward));
		return;
	}
	const auto username = user.value(u"username"_q).toString();
	if (username.isEmpty()) {
		controller->showToast(u"This user has no public @username, so GB "
			"can't open a chat. Ask them to message you first."_q);
		return;
	}
	// t.me links are handled inside the app (opens the chat).
	UrlClickHandler::Open(u"https://t.me/"_q + username);
}

void ShowComposeBox(Controller controller, ComposeArgs args) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto editing = !args.edit.isEmpty();
		const auto sharing = !args.shared.isEmpty();
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(editing
			? u"Edit post"_q
			: sharing
			? u"Share post"_q
			: args.communityId
			? u"New community post"_q
			: u"Create a post"_q));
		const auto container = box->verticalLayout();

		// Order of the chips. "photo" is a text post that opens the
		// picture picker right away.
		const auto kinds = std::vector<QString>{
			u"text"_q, u"file"_q, u"need"_q, u"have"_q, u"poll"_q };
		const auto kindLabels = std::vector<QString>{
			u"✏️  Post"_q,
			u"\U0001F4C1  Share a file"_q,
			u"\U0001F50D  Ask for a file"_q,
			u"⚡  Big file (direct)"_q,
			u"\U0001F4CA  Poll"_q };
		const auto kindHints = std::vector<QString>{
			u"Write something, add photos, a link or tags."_q,
			u"Pick any file up to %1. It is stored in your own Telegram and "
				"anyone in the Feed can download it. The upload runs in the "
				"background, so you don't have to wait."_q,
			u"Tell people which file you are looking for. Someone who has "
				"it can share it with you."_q,
			u"For files bigger than Telegram allows. People ask you for the "
				"file and GB sends it straight from your PC to theirs."_q,
			u"Ask a question with 2 to 10 answers."_q };
		const auto privacies = std::vector<QString>{
			u"public"_q, u"friends"_q, u"only_me"_q };
		const auto privacyLabels = std::vector<QString>{
			u"\U0001F310 Public"_q, u"\U0001F465 Friends"_q, u"\U0001F512 Only me"_q };
		const auto categories = std::vector<QString>{
			u"video"_q, u"movie"_q, u"series"_q, u"music"_q, u"software"_q,
			u"game"_q, u"book"_q, u"course"_q, u"document"_q, u"image"_q,
			u"archive"_q, u"other"_q };

		struct State {
			rpl::variable<int> kind = 0;
			rpl::variable<int> privacy = 0;
			rpl::variable<int> category = 11;
			rpl::variable<QString> localPath;
			std::vector<ComposePhoto> photos;
			PhotoStrip *strip = nullptr;
			bool sending = false;
		};
		const auto state = box->lifetime().make_state<State>();
		const auto initialKind = ranges::find(kinds, args.kind) - begin(kinds);
		if (initialKind < int(kinds.size())) {
			state->kind = int(initialKind);
		}
		const auto limitText = FormatBytes(DriveFileLimit(controller));
		const auto kindIs = [=](std::vector<int> list) {
			return state->kind.value() | rpl::map([=](int kind) {
				return !editing && !sharing && ranges::contains(list, kind);
			});
		};

		if (sharing) {
			const auto author = NameOf(args.shared.value(u"author"_q).toObject());
			AddText(container, u"Sharing a post by "_q + author, st::gbFeedSub);
			Ui::AddSkip(container);
		} else if (!editing) {
			AddText(container, u"What do you want to post?"_q, st::gbFeedName);
			Ui::AddSkip(container, st::gbFeedSkip);
			container->add(
				object_ptr<ChipRow>(container, kindLabels, &state->kind),
				st::boxRowPadding);
			Ui::AddSkip(container, st::gbFeedSkip);
			const auto hint = AddText(container, QString(), st::gbComposeHint);
			state->kind.value() | rpl::on_next([=](int kind) {
				hint->setText((kind == 1)
					? kindHints[kind].arg(limitText)
					: kindHints[kind]);
			}, hint->lifetime());
			Ui::AddSkip(container);
		}
		const auto text = AddField(
			container,
			u"What's on your mind?"_q,
			editing ? args.edit.value(u"text"_q).toString() : QString(),
			true,
			5000);

		// file / have: the big "Choose a file" button.
		const auto dropWrap = container->add(
			object_ptr<Ui::SlideWrap<DropZone>>(
				container,
				object_ptr<DropZone>(container),
				st::boxRowPadding + QMargins(0, 0, 0, st::gbFeedSkip)));
		const auto drop = dropWrap->entity();

		// need / have: name and size typed by hand.
		const auto fileWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		const auto file = fileWrap->entity();
		const auto fileName = AddField(file, u"File name"_q, QString(), false, 300);
		const auto fileSize = AddField(file, u"Size, e.g. 4.2 GB (optional)"_q);
		fileWrap->toggleOn(kindIs({ 2, 3 }));

		const auto refreshDrop = [=] {
			const auto path = state->localPath.current();
			const auto kind = state->kind.current();
			if (path.isEmpty()) {
				drop->setContent(
					u"\U0001F4C1"_q,
					(kind == 3)
						? u"Choose the big file on this PC"_q
						: u"Click here to choose a file"_q,
					(kind == 3)
						? u"Its name and size are filled in for you"_q
						: (u"Up to "_q + limitText
							+ u" · uploads in the background"_q),
					false);
			} else {
				const auto info = QFileInfo(path);
				drop->setContent(
					u"✓"_q,
					info.fileName(),
					FormatBytes(info.size()) + u" · click to change"_q,
					true);
			}
		};
		state->localPath.changes() | rpl::on_next([=](const QString &) {
			refreshDrop();
		}, drop->lifetime());
		state->kind.changes() | rpl::on_next([=](int) {
			refreshDrop();
		}, drop->lifetime());
		refreshDrop();
		drop->setClickedCallback([=] {
			FileDialog::GetOpenPath(
				QPointer<QWidget>(box.get()),
				u"Choose the file to share"_q,
				QString(),
				crl::guard(box, [=](FileDialog::OpenResult &&result) {
					if (result.paths.isEmpty()) {
						return;
					}
					const auto path = result.paths.front();
					const auto info = QFileInfo(path);
					if (state->kind.current() == 1
						&& info.size() > DriveFileLimit(controller)) {
						controller->showToast(u"This file is bigger than "
							"Telegram allows. Choose \"Big file (direct)\" "
							"to send it straight from your PC instead."_q);
						return;
					}
					state->localPath = path;
					fileName->setText(info.fileName());
					fileSize->setText(FormatBytes(info.size()));
				}));
		});
		dropWrap->toggleOn(kindIs({ 1, 3 }));

		const auto categoryWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		AddChoice(
			categoryWrap->entity(),
			controller,
			u"Category"_q,
			categories,
			&state->category);
		categoryWrap->toggleOn(kindIs({ 1, 2, 3 }));

		// poll: options.
		const auto pollWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		const auto options = AddField(
			pollWrap->entity(),
			u"Answers, one per line (2 to 10)"_q,
			QString(),
			true);
		pollWrap->toggleOn(kindIs({ 4 }));

		// "Add to your post": photos, link, tags.
		Ui::InputField *tags = nullptr;
		Ui::InputField *link = nullptr;
		Fn<void()> choosePhotos;
		if (!sharing) {
			auto initialTags = QStringList();
			for (const auto tag : args.edit.value(u"tags"_q).toArray()) {
				initialTags.push_back('#' + tag.toString());
			}
			const auto linkWrap = container->add(
				object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
					container,
					object_ptr<Ui::VerticalLayout>(container)));
			link = AddField(linkWrap->entity(), u"Link, e.g. https://..."_q);
			linkWrap->hide(anim::type::instant);
			const auto tagsWrap = container->add(
				object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
					container,
					object_ptr<Ui::VerticalLayout>(container)));
			tags = AddField(
				tagsWrap->entity(),
				u"Tags, e.g. #linux #iso"_q,
				initialTags.join(' '));
			tagsWrap->toggle(!initialTags.isEmpty(), anim::type::instant);

			if (!editing) {
				state->strip = container->add(
					object_ptr<PhotoStrip>(
						container,
						&state->photos,
						[=](int index) {
							auto &photo = state->photos[index];
							const auto shared = photo.file;
							Editor::OpenWithPreparedFile(
								box,
								controller->uiShow(),
								shared.get(),
								st::sendMediaPreviewSize,
								crl::guard(box, [=](bool ok) {
									if (!ok) {
										return;
									}
									const auto i = ranges::find(
										state->photos,
										shared,
										&ComposePhoto::file);
									if (i == end(state->photos)) {
										return;
									}
									i->thumb = PhotoThumb(*shared);
									i->key = QString();
									i->uploading = true;
									const auto generation = ++i->generation;
									state->strip->refresh();
									Api::For(controller).uploadBytes(
										PhotoBytes(*shared),
										crl::guard(box, [=](const QJsonObject &r) {
											const auto j = ranges::find(
												state->photos,
												shared,
												&ComposePhoto::file);
											if (j != end(state->photos)
												&& j->generation == generation) {
												j->key = r.value(u"key"_q).toString();
												j->uploading = false;
												state->strip->refresh();
											}
										}),
										Toaster(controller));
								}));
						},
						[=](int index) {
							state->photos.erase(begin(state->photos) + index);
							state->strip->refresh();
						}),
					st::boxRowPadding + QMargins(0, 0, 0, st::gbFeedSkip));
				choosePhotos = [=] {
					FileDialog::GetOpenPaths(
						QPointer<QWidget>(box.get()),
						u"Choose photos"_q,
						u"Images (*.jpg *.jpeg *.png *.webp)"_q,
						crl::guard(box, [=](FileDialog::OpenResult &&result) {
							for (const auto &path : result.paths) {
								if (state->photos.size() >= 10) {
									controller->showToast(
										u"Up to 10 photos in one post."_q);
									break;
								}
								auto list = Storage::PrepareMediaList(
									QStringList{ path },
									st::sendMediaPreviewSize,
									controller->session().premium());
								if (list.error != Ui::PreparedList::Error::None
									|| list.files.empty()) {
									continue;
								}
								auto photo = ComposePhoto();
								photo.file = std::make_shared<Ui::PreparedFile>(
									std::move(list.files.front()));
								photo.thumb = PhotoThumb(*photo.file);
								if (photo.thumb.isNull()) {
									continue;
								}
								photo.uploading = true;
								const auto shared = photo.file;
								state->photos.push_back(std::move(photo));
								Api::For(controller).uploadBytes(
									PhotoBytes(*shared),
									crl::guard(box, [=](const QJsonObject &r) {
										const auto j = ranges::find(
											state->photos,
											shared,
											&ComposePhoto::file);
										if (j != end(state->photos)) {
											j->key = r.value(u"key"_q).toString();
											j->uploading = false;
											state->strip->refresh();
										}
									}),
									Toaster(controller));
							}
							state->strip->refresh();
							if (!state->photos.empty()) {
								controller->showToast(u"Click a photo to "
									"edit it (crop, draw, stickers)."_q);
							}
						}));
				};
			}

			AddText(container, u"Add to your post"_q, st::gbFeedName);
			Ui::AddSkip(container, st::gbFeedSkip);
			const auto bar = container->add(
				object_ptr<Ui::RpWidget>(container),
				st::boxRowPadding);
			bar->resize(bar->width(), st::gbComposeChipHeight);
			auto chips = std::vector<Ui::RoundButton*>();
			const auto addChip = [&](QString label, Fn<void()> callback) {
				const auto chip = Ui::CreateChild<Ui::RoundButton>(
					bar,
					rpl::single(std::move(label)),
					st::gbComposeChip);
				chip->setTextTransform(
					Ui::RoundButtonTextTransform::NoTransform);
				chip->setClickedCallback(std::move(callback));
				chips.push_back(chip);
			};
			if (choosePhotos) {
				addChip(u"\U0001F5BC  Photos"_q, choosePhotos);
			}
			if (!editing) {
				addChip(u"\U0001F517  Link"_q, [=] {
					linkWrap->toggle(!linkWrap->toggled(), anim::type::normal);
					if (linkWrap->toggled()) {
						link->setFocusFast();
					}
				});
			} else {
				link = nullptr;
			}
			addChip(u"#️⃣  Tags"_q, [=] {
				tagsWrap->toggle(!tagsWrap->toggled(), anim::type::normal);
				if (tagsWrap->toggled()) {
					tags->setFocusFast();
				}
			});
			bar->widthValue() | rpl::on_next([=](int width) {
				auto left = 0;
				for (const auto chip : chips) {
					chip->moveToLeft(left, 0, width);
					left += chip->width() + st::gbComposeTypeSkip;
				}
			}, bar->lifetime());
			Ui::AddSkip(container);
		}
		if (!args.communityId
			&& (editing
				? args.edit.value(u"community"_q).toObject().isEmpty()
				: true)) {
			if (editing) {
				const auto current = ranges::find(
					privacies,
					args.edit.value(u"privacy"_q).toString()) - begin(privacies);
				state->privacy = std::min(int(current), 0 + 2);
			}
			AddChoice(
				container,
				controller,
				u"Who can see it"_q,
				privacyLabels,
				&state->privacy);
		}

		const auto submit = [=] {
			if (state->sending) {
				return;
			}
			const auto kind = kinds[state->kind.current()];
			auto body = QJsonObject();
			body.insert(u"text"_q, text->getLastText().trimmed());
			if (tags) {
				body.insert(u"tags"_q, tags->getLastText());
			}
			if (!args.communityId) {
				body.insert(u"privacy"_q, privacies[state->privacy.current()]);
			}
			auto method = u"POST"_q;
			auto path = u"/v1/posts"_q;
			if (editing) {
				method = u"PATCH"_q;
				path += '/' + QString::number(IdOf(args.edit.value(u"id"_q)));
			} else if (sharing) {
				body.insert(
					u"shared_post_id"_q,
					IdOf(args.shared.value(u"id"_q)));
			} else {
				body.insert(u"kind"_q, kind);
				if (args.communityId) {
					body.insert(u"community_id"_q, args.communityId);
				}
				if (link && !link->getLastText().trimmed().isEmpty()) {
					body.insert(u"link_url"_q, link->getLastText().trimmed());
				}
				auto media = QJsonArray();
				for (const auto &photo : state->photos) {
					if (photo.uploading || photo.key.isEmpty()) {
						controller->showToast(
							u"Wait a moment, the photos are still uploading."_q);
						return;
					}
					media.push_back(photo.key);
				}
				if (!media.isEmpty()) {
					body.insert(u"media"_q, media);
				}
				if (kind == u"need"_q || kind == u"have"_q) {
					auto f = QJsonObject();
					const auto name = fileName->getLastText().trimmed();
					if (name.isEmpty()) {
						fileName->showError();
						return;
					}
					f.insert(u"name"_q, name);
					const auto sizeText = fileSize->getLastText().trimmed();
					if (!sizeText.isEmpty()) {
						const auto size = ParseSize(sizeText);
						if (size < 0) {
							fileSize->showError();
							return;
						}
						f.insert(u"size"_q, double(size));
					}
					f.insert(
						u"category"_q,
						categories[state->category.current()]);
					body.insert(u"file"_q, f);
				} else if (kind == u"poll"_q) {
					auto list = QJsonArray();
					for (const auto &line : options->getLastText().split('\n')) {
						if (!line.trimmed().isEmpty()) {
							list.push_back(line.trimmed());
						}
					}
					if (list.size() < 2 || list.size() > 10) {
						options->showError();
						return;
					}
					body.insert(u"options"_q, list);
				} else if (kind == u"file"_q) {
					const auto local = state->localPath.current();
					if (local.isEmpty()) {
						controller->showToast(u"Choose the file first."_q);
						return;
					}
					auto f = QJsonObject();
					f.insert(
						u"category"_q,
						categories[state->category.current()]);
					body.insert(u"file"_q, f);
					// Upload in the background; the post appears when done.
					Uploads::Instance().start(controller, local, body);
					box->closeBox();
					return;
				}
			}
			state->sending = true;
			const auto weak = QPointer<Ui::GenericBox>(box.get());
			Api::For(controller).send(method, path, body, [=](const QJsonObject &) {
				controller->showToast(editing ? u"Saved."_q : u"Posted."_q);
				Api::For(controller).notifyChanged();
				if (const auto strong = weak.data()) {
					strong->closeBox();
				}
			}, [=](const QString &error) {
				state->sending = false;
				controller->showToast(ErrorText(error));
			});
		};
		auto postText = state->kind.value() | rpl::map([=](int kind) {
			return editing
				? u"Save"_q
				: sharing
				? u"Share"_q
				: (kind == 1)
				? u"Post (uploads in background)"_q
				: u"Post"_q;
		});
		box->addButton(std::move(postText), submit);
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
		box->setFocusCallback([=] { text->setFocusFast(); });
		if (args.photo && choosePhotos) {
			crl::on_main(box, choosePhotos);
		}
	}));
}

void ShowCommentsBox(Controller controller, const QJsonObject &post) {
	const auto postId = IdOf(post.value(u"id"_q));
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(u"Comments"_q));
		const auto container = box->verticalLayout();
		const auto author = NameOf(post.value(u"author"_q).toObject());
		auto summary = author;
		const auto file = post.value(u"file"_q).toObject();
		if (!file.isEmpty()) {
			summary += u" • "_q + KindLabel(post.value(u"kind"_q).toString())
				+ ' ' + file.value(u"name"_q).toString();
		}
		const auto text = post.value(u"text"_q).toString();
		if (!text.isEmpty()) {
			summary += u"\n"_q + text.left(400);
		}
		AddText(container, summary, st::gbFeedSub);
		Ui::AddSkip(container);
		Ui::AddDivider(container);
		Ui::AddSkip(container);

		struct State {
			int64 replyTo = 0;
			bool sending = false;
			QString gif; // R2 key of the attached GIF, sent with "Send"
		};
		const auto state = box->lifetime().make_state<State>();
		const auto list = container->add(object_ptr<Ui::VerticalLayout>(container));
		const auto replying = container->add(
			object_ptr<Ui::SlideWrap<Ui::RpWidget>>(
				container,
				object_ptr<Ui::RpWidget>(container)));
		replying->hide(anim::type::instant);
		const auto replyRow = replying->entity();
		const auto replyLabel = Ui::CreateChild<Ui::LinkButton>(
			replyRow,
			QString());
		replyRow->resize(replyRow->width(), st::gbFeedActionsHeight);
		replyLabel->moveToLeft(st::boxRowPadding.left(), 6);
		// The chosen GIF waits here until "Send", with a way to remove it.
		const auto gifWrap = container->add(
			object_ptr<Ui::SlideWrap<Ui::VerticalLayout>>(
				container,
				object_ptr<Ui::VerticalLayout>(container)));
		gifWrap->hide(anim::type::instant);
		const auto gifHolder = gifWrap->entity();
		const auto field = AddField(container, u"Write a comment..."_q, QString(), true, 2000);
		const auto tools = container->add(
			object_ptr<Ui::RpWidget>(container),
			st::boxRowPadding + QMargins(0, st::gbFeedSkip / 2, 0, 0));
		tools->resize(tools->width(), st::gbComposeChipHeight);
		const auto gifButton = Ui::CreateChild<Ui::RoundButton>(
			tools,
			rpl::single(u"😀  Emoji, sticker or GIF"_q),
			st::gbComposeChip);
		gifButton->setTextTransform(Ui::RoundButtonTextTransform::NoTransform);
		gifButton->moveToLeft(0, 0);
		replyLabel->setClickedCallback([=] {
			state->replyTo = 0;
			replying->hide(anim::type::normal);
		});

		const auto load = std::make_shared<Fn<void()>>();
		*load = [=] {
			const auto weak = QPointer<Ui::VerticalLayout>(list);
			Api::For(controller).get(u"/v1/posts/%1/comments"_q.arg(postId), [=](
					const QJsonObject &r) {
				const auto strong = weak.data();
				if (!strong) {
					return;
				}
				strong->clear();
				const auto comments = r.value(u"comments"_q).toArray();
				if (comments.isEmpty()) {
					AddText(strong, u"No comments yet. Be the first."_q, st::gbFeedSub);
				}
				auto authors = base::flat_map<int64, QString>();
				for (const auto value : comments) {
					const auto c = value.toObject();
					authors[IdOf(c.value(u"id"_q))] = NameOf(
						c.value(u"author"_q).toObject());
				}
				for (const auto value : comments) {
					const auto c = value.toObject();
					const auto id = IdOf(c.value(u"id"_q));
					const auto parent = IdOf(c.value(u"parent_id"_q));
					const auto user = c.value(u"author"_q).toObject();
					auto sub = RelativeTime(IdOf(c.value(u"created_at"_q)));
					const auto edited = c.value(u"edited_at"_q);
					if (!edited.isNull() && !edited.isUndefined()) {
						sub += u" • edited"_q;
					}
					if (parent && authors.contains(parent)) {
						sub = u"reply to "_q + authors[parent] + u" • "_q + sub;
					}
					const auto indent = parent ? st::gbFeedNameLeft : 0;
					const auto row = strong->add(object_ptr<PersonRow>(
						strong, user, sub, &controller->session()));
					const auto userId = uint64(IdOf(user.value(u"id"_q)));
					row->setClickedCallback([=] {
						ShowProfileBox(controller, userId);
					});
					const auto label = AddText(
						strong,
						QString(),
						st::gbFeedText,
						st::boxRowPadding + QMargins(st::gbFeedNameLeft + indent, 0, 0, 0));
					label->setMarkedText(TextUtilities::ParseEntities(
						c.value(u"text"_q).toString(),
						TextParseLinks));
					label->setSelectable(true);
					const auto gif = c.value(u"gif"_q).toString();
					if (!gif.isEmpty()) {
						strong->add(
							object_ptr<GifView>(
								strong,
								gif,
								st::gbFeedCommentGifWidth),
							st::boxRowPadding + QMargins(
								st::gbFeedNameLeft + indent,
								st::gbFeedSkip / 2,
								0,
								0));
					}
					auto links = std::vector<std::pair<QString, Fn<void()>>>();
					const auto name = NameOf(user);
					links.push_back({ u"Reply"_q, [=] {
						state->replyTo = id;
						replyLabel->setText(u"Replying to "_q + name + u"  ✕"_q);
						replying->show(anim::type::normal);
						field->setFocusFast();
					} });
					const auto changed = [=] {
						(*load)();
						Api::For(controller).notifyChanged();
					};
					if (c.value(u"mine"_q).toBool()) {
						const auto text = c.value(u"text"_q).toString();
						links.push_back({ u"Edit"_q, [=] {
							ShowEditCommentBox(controller, id, text, changed);
						} });
					}
					if (c.value(u"mine"_q).toBool()
						|| post.value(u"mine"_q).toBool()) {
						links.push_back({ u"Delete"_q, [=] {
							ConfirmDeleteComment(controller, id, changed);
						} });
					} else {
						links.push_back({ u"Report"_q, [=] {
							ShowReportBox(controller, u"comment"_q, id);
						} });
					}
					AddLinks(
						strong,
						std::move(links),
						st::boxRowPadding + QMargins(st::gbFeedNameLeft + indent, 0, 0, 0));
				}
				strong->resizeToWidth(strong->width());
			}, Toaster(controller));
		};
		(*load)();

		const auto send = std::make_shared<Fn<void(QString)>>();
		const auto submit = [=] {
			(*send)(state->gif);
		};
		const auto picker = box->lifetime().make_state<MediaPicker>(
			controller,
			box->getDelegate()->outerContainer(),
			gifButton,
			field,
			crl::guard(box, [=](QString key, QString url) {
				state->gif = key;
				gifHolder->clear();
				gifHolder->add(
					object_ptr<GifView>(
						gifHolder,
						url,
						st::gbFeedCommentGifWidth),
					st::boxRowPadding + QMargins(0, st::gbFeedSkip / 2, 0, 0));
				const auto remove = gifHolder->add(
					object_ptr<Ui::LinkButton>(
						gifHolder,
						u"✕ Remove GIF"_q),
					st::boxRowPadding + QMargins(0, st::gbFeedSkip / 2, 0, st::gbFeedSkip));
				remove->setClickedCallback([=] {
					state->gif = QString();
					gifWrap->hide(anim::type::normal);
				});
				gifHolder->resizeToWidth(gifHolder->width());
				gifWrap->show(anim::type::normal);
				field->setFocusFast();
			}));
		gifButton->setClickedCallback([=] { picker->toggle(); });
		*send = [=](QString gif) {
			const auto value = field->getLastText().trimmed();
			if ((value.isEmpty() && gif.isEmpty()) || state->sending) {
				field->showError();
				return;
			}
			auto body = QJsonObject();
			if (!value.isEmpty()) {
				body.insert(u"text"_q, value);
			}
			if (!gif.isEmpty()) {
				body.insert(u"gif"_q, gif);
			}
			if (state->replyTo) {
				body.insert(u"parent_id"_q, state->replyTo);
			}
			state->sending = true;
			const auto weak = QPointer<Ui::InputField>(field);
			Api::For(controller).send(
				u"POST"_q,
				u"/v1/posts/%1/comments"_q.arg(postId),
				body,
				[=](const QJsonObject &) {
					state->sending = false;
					state->replyTo = 0;
					state->gif = QString();
					if (const auto strong = weak.data()) {
						strong->clear();
						replying->hide(anim::type::instant);
						gifWrap->hide(anim::type::instant);
						(*load)();
					}
					Api::For(controller).notifyChanged();
				},
				[=](const QString &error) {
					state->sending = false;
					controller->showToast(ErrorText(error));
				});
		};
		box->addButton(rpl::single(u"Send"_q), submit);
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		box->setFocusCallback([=] { field->setFocusFast(); });
	}));
}

void ShowEditCommentBox(
		Controller controller,
		int64 commentId,
		const QString &text,
		Fn<void()> done) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Edit comment"_q));
		const auto field = AddField(
			box->verticalLayout(),
			u"Comment"_q,
			text,
			true,
			2000);
		const auto sending = box->lifetime().make_state<bool>(false);
		const auto save = [=] {
			const auto value = field->getLastText().trimmed();
			if (value.isEmpty()) {
				field->showError();
				return;
			} else if (*sending) {
				return;
			}
			*sending = true;
			auto body = QJsonObject();
			body.insert(u"text"_q, value);
			const auto weak = QPointer<Ui::GenericBox>(box.get());
			Api::For(controller).send(
				u"PATCH"_q,
				u"/v1/comments/%1"_q.arg(commentId),
				body,
				[=](const QJsonObject &) {
					if (const auto strong = weak.data()) {
						strong->closeBox();
					}
					if (done) {
						done();
					}
				},
				[=](const QString &error) {
					*sending = false;
					controller->showToast(ErrorText(error));
				});
		};
		field->submits() | rpl::on_next(save, field->lifetime());
		box->addButton(rpl::single(u"Save"_q), save);
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
		box->setFocusCallback([=] { field->setFocusFast(); });
	}));
}

void ConfirmDeleteComment(
		Controller controller,
		int64 commentId,
		Fn<void()> done) {
	controller->show(Ui::MakeConfirmBox({
		.text = u"Delete this comment?"_q,
		.confirmed = [=](Fn<void()> close) {
			Api::For(controller).send(
				u"DELETE"_q,
				u"/v1/comments/%1"_q.arg(commentId),
				{},
				[=](const QJsonObject &) {
					if (done) {
						done();
					}
				},
				Toaster(controller));
			close();
		},
		.confirmText = rpl::single(u"Delete"_q),
		.confirmStyle = &st::attentionBoxButton,
	}));
}

void ShowPostBox(Controller controller, int64 postId) {
	Api::For(controller).get(u"/v1/posts/%1"_q.arg(postId), [=](const QJsonObject &r) {
		const auto post = r.value(u"post"_q).toObject();
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setWidth(st::boxWideWidth);
			box->setTitle(rpl::single(u"Post"_q));
			box->verticalLayout()->add(
				object_ptr<PostCard>(box->verticalLayout(), controller, post));
			box->addButton(rpl::single(u"Comments"_q), [=] {
				ShowCommentsBox(controller, post);
			});
			box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		}));
	}, Toaster(controller));
}

void ShowProfileBox(Controller controller, uint64 userId) {
	// Facebook-style: the profile is a page in the main column now.
	ShowProfilePage(controller, userId);
}

void ShowEditProfileBox(Controller controller) {
	Api::For(controller).get(u"/v1/me"_q, [=](const QJsonObject &r) {
		const auto user = r.value(u"user"_q).toObject();
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(rpl::single(u"Edit profile"_q));
			const auto container = box->verticalLayout();
			const auto name = AddField(container, u"Name"_q, NameOf(user), false, 64);
			const auto bio = AddField(container, u"About you"_q, user.value(u"bio"_q).toString(), true, 500);
			const auto avatar = box->lifetime().make_state<QString>();
			const auto showDownloads = box->lifetime().make_state<bool>(
				user.value(u"show_downloads"_q).toBool());
			const auto downloadsToggle = container->add(
				object_ptr<Ui::SettingsButton>(
					container,
					rpl::single(u"Show my downloads on my profile"_q),
					st::settingsButtonNoIcon));
			downloadsToggle->toggleOn(rpl::single(*showDownloads));
			downloadsToggle->toggledValue() | rpl::on_next([=](bool on) {
				*showDownloads = on;
			}, downloadsToggle->lifetime());
			AddText(
				container,
				u"Off: only you can see the files you downloaded."_q,
				st::gbFeedSub);
			const auto label = AddText(container, QString(), st::gbFeedSub);
			AddLinks(container, { { u"Change profile picture..."_q, [=] {
				ChooseAndUploadImage(controller, QPointer<QWidget>(box.get()), crl::guard(box, [=](QString key) {
					*avatar = key;
					label->setText(u"New picture ready."_q);
				}));
			} } });
			box->addButton(rpl::single(u"Save"_q), [=] {
				auto body = QJsonObject();
				body.insert(u"name"_q, name->getLastText().trimmed());
				body.insert(u"bio"_q, bio->getLastText().trimmed());
				body.insert(u"show_downloads"_q, *showDownloads);
				if (!avatar->isEmpty()) {
					body.insert(u"avatar"_q, *avatar);
				}
				const auto weak = QPointer<Ui::GenericBox>(box.get());
				Api::For(controller).send(u"PATCH"_q, u"/v1/me"_q, body, [=](const QJsonObject &) {
					controller->showToast(u"Profile saved."_q);
					Api::For(controller).notifyChanged();
					if (const auto strong = weak.data()) {
						strong->closeBox();
					}
				}, Toaster(controller));
			});
			box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
		}));
	}, Toaster(controller));
}

void ShowNotificationsBox(Controller controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(u"Notifications"_q));
		const auto container = box->verticalLayout();
		const auto list = container->add(object_ptr<Ui::VerticalLayout>(container));
		AddText(list, u"Loading..."_q, st::gbFeedSub);
		const auto weak = QPointer<Ui::VerticalLayout>(list);
		Api::For(controller).get(u"/v1/notifications"_q, [=](const QJsonObject &r) {
			const auto strong = weak.data();
			if (!strong) {
				return;
			}
			strong->clear();
			const auto items = r.value(u"notifications"_q).toArray();
			if (items.isEmpty()) {
				AddText(strong, u"No notifications yet."_q, st::gbFeedSub);
			}
			auto maxId = int64(0);
			for (const auto value : items) {
				const auto n = value.toObject();
				maxId = std::max(maxId, IdOf(n.value(u"id"_q)));
				const auto type = n.value(u"type"_q).toString();
				const auto actor = n.value(u"actor"_q).toObject();
				auto sub = RelativeTime(IdOf(n.value(u"created_at"_q)));
				if (!n.value(u"read"_q).toBool()) {
					sub = u"● new • "_q + sub;
				}
				const auto row = strong->add(object_ptr<PersonRow>(
					strong,
					actor.isEmpty() ? QJsonObject{ { u"name"_q, u"GB"_q } } : actor,
					sub));
				AddText(
					strong,
					NotificationText(n),
					st::gbFeedText,
					st::boxRowPadding + QMargins(st::gbFeedNameLeft, 0, 0, st::gbFeedSkip));
				const auto postId = IdOf(n.value(u"post_id"_q));
				const auto communityId = IdOf(
					n.value(u"community"_q).toObject().value(u"id"_q));
				const auto actorId = uint64(IdOf(actor.value(u"id"_q)));
				row->setClickedCallback([=] {
					if (type.startsWith(u"file_"_q)) {
						ShowRequestsBox(controller);
					} else if (type == u"friend_request"_q) {
						ShowFriendRequestsBox(controller);
					} else if (communityId) {
						ShowCommunityBox(controller, communityId);
					} else if (postId) {
						ShowPostBox(controller, postId);
					} else if (actorId) {
						ShowProfileBox(controller, actorId);
					}
				});
			}
			strong->resizeToWidth(strong->width());
			if (maxId) {
				auto body = QJsonObject();
				body.insert(u"up_to"_q, double(maxId));
				Api::For(controller).send(u"POST"_q, u"/v1/notifications/read"_q, body, [=](const QJsonObject &) {
					Api::For(controller).refreshUnread();
				});
			}
		}, Toaster(controller));
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ApproveFileRequest(
		Controller controller,
		int64 requestId,
		const QString &fileName,
		Fn<void()> done) {
	FileDialog::GetOpenPath(
		QPointer<QWidget>(controller->widget().get()),
		u"Choose \"%1\" on this PC"_q.arg(fileName),
		QString(),
		[=](FileDialog::OpenResult &&result) {
			if (result.paths.isEmpty()) {
				return;
			}
			auto &daemon = Transfers::Daemon::Instance();
			daemon.ensureStarted();
			daemon.createOffer(result.paths.front(), [=](Transfers::SendRow offer) {
				auto body = QJsonObject();
				body.insert(u"invite"_q, offer.invite);
				Api::For(controller).send(
					u"POST"_q,
					u"/v1/requests/%1/approve"_q.arg(requestId),
					body,
					[=](const QJsonObject &) {
						controller->showToast(u"Approved. The file is shared "
							"and the requester's GB will start receiving it. "
							"Keep GB open until it finishes."_q);
						if (done) {
							done();
						}
					},
					Toaster(controller));
			}, [=](QString error) {
				controller->showToast(u"Could not share the file: "_q + error);
			});
		});
}

void ShowRequestsBox(Controller controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(u"File requests"_q));
		const auto container = box->verticalLayout();
		const auto fill = std::make_shared<Fn<void()>>();
		const auto incoming = container->add(object_ptr<Ui::VerticalLayout>(container));
		const auto outgoing = container->add(object_ptr<Ui::VerticalLayout>(container));
		*fill = [=] {
			const auto load = [=](
					not_null<Ui::VerticalLayout*> list,
					const QString &box_,
					const QString &title) {
				const auto weak = QPointer<Ui::VerticalLayout>(list.get());
				Api::For(controller).get(u"/v1/requests?box="_q + box_, [=](const QJsonObject &r) {
					const auto strong = weak.data();
					if (!strong) {
						return;
					}
					strong->clear();
					Ui::AddSubsectionTitle(strong, rpl::single(title));
					const auto items = r.value(u"requests"_q).toArray();
					if (items.isEmpty()) {
						AddText(strong, u"None."_q, st::gbFeedSub);
					}
					const auto mineToGive = (box_ == u"incoming"_q);
					for (const auto value : items) {
						const auto q = value.toObject();
						const auto id = IdOf(q.value(u"id"_q));
						const auto status = q.value(u"status"_q).toString();
						const auto file = q.value(u"file"_q).toObject();
						const auto name = file.value(u"name"_q).toString();
						const auto size = IdOf(file.value(u"size"_q));
						auto sub = name;
						if (size > 0) {
							sub += u" • "_q + FormatBytes(size);
						}
						sub += u" • "_q + status;
						AddPerson(strong, controller, q.value(u"user"_q).toObject(), sub);
						const auto note = q.value(u"note"_q).toString();
						if (!note.isEmpty()) {
							AddText(strong, note, st::gbFeedSub,
								st::boxRowPadding + QMargins(st::gbFeedNameLeft, 0, 0, 0));
						}
						auto links = std::vector<std::pair<QString, Fn<void()>>>();
						if (mineToGive && status == u"pending"_q) {
							links.push_back({ u"Approve and send"_q, [=] {
								ApproveFileRequest(controller, id, name, [=] { (*fill)(); });
							} });
							links.push_back({ u"Decline"_q, [=] {
								Api::For(controller).send(u"POST"_q, u"/v1/requests/%1/decline"_q.arg(id), {},
									[=](const QJsonObject &) { (*fill)(); }, Toaster(controller));
							} });
						} else if (!mineToGive && status == u"approved"_q) {
							const auto invite = q.value(u"invite"_q).toString();
							links.push_back({ u"Receive now"_q, [=] {
								Transfers::Receive(controller, invite);
							} });
						} else if (!mineToGive && status == u"pending"_q) {
							links.push_back({ u"Cancel request"_q, [=] {
								Api::For(controller).send(u"POST"_q, u"/v1/requests/%1/cancel"_q.arg(id), {},
									[=](const QJsonObject &) { (*fill)(); }, Toaster(controller));
							} });
						}
						const auto postId = IdOf(q.value(u"post_id"_q));
						links.push_back({ u"Open post"_q, [=] { ShowPostBox(controller, postId); } });
						AddLinks(strong, std::move(links),
							st::boxRowPadding + QMargins(st::gbFeedNameLeft, 0, 0, st::gbFeedSkip));
					}
					strong->resizeToWidth(strong->width());
				}, Toaster(controller));
			};
			load(incoming, u"incoming"_q, u"People asking for your files"_q);
			load(outgoing, u"outgoing"_q, u"Files you asked for"_q);
		};
		(*fill)();
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ShowPeopleBox(Controller controller, const QString &title, const QString &path) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		const auto list = box->verticalLayout()->add(
			object_ptr<Ui::VerticalLayout>(box->verticalLayout()));
		AddText(list, u"Loading..."_q, st::gbFeedSub);
		const auto weak = QPointer<Ui::VerticalLayout>(list);
		Api::For(controller).get(path, [=](const QJsonObject &r) {
			const auto strong = weak.data();
			if (!strong) {
				return;
			}
			strong->clear();
			const auto users = r.value(u"users"_q).toArray();
			if (users.isEmpty()) {
				AddText(strong, u"Nobody here yet."_q, st::gbFeedSub);
			}
			for (const auto value : users) {
				const auto user = value.toObject();
				const auto username = user.value(u"username"_q).toString();
				AddPerson(strong, controller, user, username.isEmpty()
					? user.value(u"bio"_q).toString().left(60)
					: ('@' + username));
			}
			strong->resizeToWidth(strong->width());
		}, Toaster(controller));
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ShowSuggestionsBox(Controller controller) {
	ShowPeopleBox(controller, u"People you may know"_q, u"/v1/suggestions"_q);
}

void ShowFriendRequestsBox(Controller controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Friend requests"_q));
		const auto list = box->verticalLayout()->add(
			object_ptr<Ui::VerticalLayout>(box->verticalLayout()));
		const auto fill = std::make_shared<Fn<void()>>();
		*fill = [=] {
			const auto weak = QPointer<Ui::VerticalLayout>(list);
			Api::For(controller).get(u"/v1/me/friend-requests"_q, [=](const QJsonObject &r) {
				const auto strong = weak.data();
				if (!strong) {
					return;
				}
				strong->clear();
				const auto section = [&](const QString &title, const QString &key, bool incoming) {
					Ui::AddSubsectionTitle(strong, rpl::single(title));
					const auto users = r.value(key).toArray();
					if (users.isEmpty()) {
						AddText(strong, u"None."_q, st::gbFeedSub);
					}
					for (const auto value : users) {
						const auto user = value.toObject();
						const auto id = IdOf(user.value(u"id"_q));
						AddPerson(strong, controller, user, QString());
						const auto act = [=](const QString &method) {
							Api::For(controller).send(method, u"/v1/users/%1/friend"_q.arg(id), {},
								[=](const QJsonObject &) {
									(*fill)();
									Api::For(controller).refreshUnread();
								}, Toaster(controller));
						};
						if (incoming) {
							AddLinks(strong, {
								{ u"Accept"_q, [=] { act(u"POST"_q); } },
								{ u"Decline"_q, [=] { act(u"DELETE"_q); } },
							}, st::boxRowPadding + QMargins(st::gbFeedNameLeft, 0, 0, 0));
						} else {
							AddLinks(strong, {
								{ u"Cancel"_q, [=] { act(u"DELETE"_q); } },
							}, st::boxRowPadding + QMargins(st::gbFeedNameLeft, 0, 0, 0));
						}
					}
				};
				section(u"Received"_q, u"incoming"_q, true);
				section(u"Sent"_q, u"outgoing"_q, false);
				strong->resizeToWidth(strong->width());
			}, Toaster(controller));
		};
		(*fill)();
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ShowPostsBox(
		Controller controller,
		const QString &title,
		const QString &path,
		const QString &emptyText) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(title));
		box->verticalLayout()->add(object_ptr<PostList>(
			box->verticalLayout(),
			controller,
			path,
			emptyText));
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ShowReactionsBox(Controller controller, int64 postId) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Reactions"_q));
		const auto list = box->verticalLayout()->add(
			object_ptr<Ui::VerticalLayout>(box->verticalLayout()));
		const auto weak = QPointer<Ui::VerticalLayout>(list);
		Api::For(controller).get(u"/v1/posts/%1/reactions"_q.arg(postId), [=](const QJsonObject &r) {
			const auto strong = weak.data();
			if (!strong) {
				return;
			}
			for (const auto value : r.value(u"reactions"_q).toArray()) {
				const auto item = value.toObject();
				AddPerson(
					strong,
					controller,
					item.value(u"user"_q).toObject(),
					item.value(u"emoji"_q).toString());
			}
			strong->resizeToWidth(strong->width());
		}, Toaster(controller));
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ShowCommunitiesBox(Controller controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Communities"_q));
		const auto container = box->verticalLayout();
		AddLinks(container, { { u"+ Create a group or page"_q, [=] {
			box->closeBox();
			ShowCreateCommunityBox(controller);
		} } });
		const auto addList = [=](const QString &title, const QString &path) {
			const auto list = container->add(object_ptr<Ui::VerticalLayout>(container));
			const auto weak = QPointer<Ui::VerticalLayout>(list);
			Api::For(controller).get(path, [=](const QJsonObject &r) {
				const auto strong = weak.data();
				if (!strong) {
					return;
				}
				Ui::AddSubsectionTitle(strong, rpl::single(title));
				const auto items = r.value(u"communities"_q).toArray();
				if (items.isEmpty()) {
					AddText(strong, u"None yet."_q, st::gbFeedSub);
				}
				for (const auto value : items) {
					const auto c = value.toObject();
					const auto id = IdOf(c.value(u"id"_q));
					auto sub = QStringList{
						c.value(u"kind"_q).toString() == u"page"_q ? u"Page"_q : u"Group"_q,
						c.value(u"privacy"_q).toString(),
						QString::number(c.value(u"member_count"_q).toInt()) + u" members"_q,
					};
					const auto role = c.value(u"my_role"_q).toString();
					if (!role.isEmpty()) {
						sub.push_back(role);
					}
					auto pseudoUser = QJsonObject{
						{ u"id"_q, double(id) },
						{ u"name"_q, c.value(u"name"_q).toString() },
						{ u"avatar"_q, c.value(u"avatar"_q) },
					};
					const auto row = strong->add(object_ptr<PersonRow>(
						strong,
						pseudoUser,
						sub.join(u" • "_q)));
					row->setClickedCallback([=] {
						ShowCommunityBox(controller, id);
					});
				}
				strong->resizeToWidth(strong->width());
			}, Toaster(controller));
		};
		addList(u"Yours"_q, u"/v1/communities?mine=1"_q);
		addList(u"Discover"_q, u"/v1/communities"_q);
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
	}));
}

void ShowCommunityBox(Controller controller, int64 communityId) {
	const auto base = u"/v1/communities/%1"_q.arg(communityId);
	Api::For(controller).get(base, [=](const QJsonObject &r) {
		const auto c = r.value(u"community"_q).toObject();
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setWidth(st::boxWideWidth);
			box->setTitle(rpl::single(c.value(u"name"_q).toString()));
			const auto container = box->verticalLayout();
			const auto role = c.value(u"my_role"_q).toString();
			const auto isPage = (c.value(u"kind"_q).toString() == u"page"_q);
			const auto isStaff = (role == u"owner"_q || role == u"admin"_q || role == u"moderator"_q);
			const auto isMember = !role.isEmpty() && role != u"pending"_q;
			auto info = QStringList{
				isPage ? u"Page"_q : u"Group"_q,
				c.value(u"privacy"_q).toString(),
				QString::number(c.value(u"member_count"_q).toInt())
					+ (isPage ? u" followers"_q : u" members"_q),
			};
			if (!role.isEmpty()) {
				info.push_back(u"you: "_q + role);
			}
			AddText(container, info.join(u" • "_q), st::gbFeedSub);
			const auto description = c.value(u"description"_q).toString();
			if (!description.isEmpty()) {
				AddText(container, description);
			}
			const auto rules = c.value(u"rules"_q).toString();
			if (!rules.isEmpty()) {
				Ui::AddSubsectionTitle(container, rpl::single(u"Rules"_q));
				AddText(container, rules);
			}
			const auto reopen = [=] {
				box->closeBox();
				ShowCommunityBox(controller, communityId);
			};
			auto links = std::vector<std::pair<QString, Fn<void()>>>();
			if (role.isEmpty()) {
				links.push_back({ isPage ? u"Follow"_q : u"Join"_q, [=] {
					Api::For(controller).send(u"POST"_q, base + u"/join"_q, {},
						[=](const QJsonObject &) { reopen(); }, Toaster(controller));
				} });
			} else if (role == u"pending"_q) {
				links.push_back({ u"Cancel join request"_q, [=] {
					Api::For(controller).send(u"DELETE"_q, base + u"/join"_q, {},
						[=](const QJsonObject &) { reopen(); }, Toaster(controller));
				} });
			} else if (role != u"owner"_q) {
				links.push_back({ isPage ? u"Unfollow"_q : u"Leave"_q, [=] {
					Api::For(controller).send(u"DELETE"_q, base + u"/join"_q, {},
						[=](const QJsonObject &) { reopen(); }, Toaster(controller));
				} });
			}
			const auto telegram = c.value(u"telegram_link"_q).toString();
			if (!telegram.isEmpty()) {
				links.push_back({ u"Open group chat"_q, [=] {
					box->closeBox();
					UrlClickHandler::Open(telegram);
				} });
			}
			if (isMember && (!isPage || isStaff)) {
				links.push_back({ u"New post"_q, [=] {
					ShowComposeBox(controller, { .communityId = communityId });
				} });
			}
			AddLinks(container, std::move(links));
			auto more = std::vector<std::pair<QString, Fn<void()>>>();
			more.push_back({ isPage ? u"Followers"_q : u"Members"_q, [=] {
				ShowPeopleBox(controller, u"Members"_q, base + u"/members"_q);
			} });
			if (isStaff && !isPage) {
				more.push_back({ u"Join requests"_q, [=] {
					controller->show(Box([=](not_null<Ui::GenericBox*> inner) {
						inner->setTitle(rpl::single(u"Join requests"_q));
						const auto list = inner->verticalLayout()->add(
							object_ptr<Ui::VerticalLayout>(inner->verticalLayout()));
						const auto weak = QPointer<Ui::VerticalLayout>(list);
						Api::For(controller).get(base + u"/members?role=pending"_q, [=](const QJsonObject &r) {
							const auto strong = weak.data();
							if (!strong) {
								return;
							}
							const auto members = r.value(u"members"_q).toArray();
							if (members.isEmpty()) {
								AddText(strong, u"No requests."_q, st::gbFeedSub);
							}
							for (const auto value : members) {
								const auto user = value.toObject();
								const auto id = IdOf(user.value(u"id"_q));
								AddPerson(strong, controller, user, QString());
								const auto path = base + u"/members/"_q + QString::number(id);
								AddLinks(strong, {
									{ u"Approve"_q, [=] {
										auto body = QJsonObject();
										body.insert(u"role"_q, u"member"_q);
										Api::For(controller).send(u"POST"_q, path, body, [=](const QJsonObject &) {
											controller->showToast(u"Approved."_q);
										}, Toaster(controller));
									} },
									{ u"Decline"_q, [=] {
										Api::For(controller).send(u"DELETE"_q, path, {}, [=](const QJsonObject &) {
											controller->showToast(u"Declined."_q);
										}, Toaster(controller));
									} },
								}, st::boxRowPadding + QMargins(st::gbFeedNameLeft, 0, 0, 0));
							}
							strong->resizeToWidth(strong->width());
						}, Toaster(controller));
						inner->addButton(rpl::single(u"Close"_q), [=] { inner->closeBox(); });
					}));
				} });
			}
			if (!isStaff) {
				more.push_back({ u"Report"_q, [=] {
					ShowReportBox(controller, u"community"_q, communityId);
				} });
			}
			AddLinks(container, std::move(more));
			Ui::AddSkip(container);
			Ui::AddDivider(container);
			container->add(object_ptr<PostList>(
				container,
				controller,
				base + u"/posts"_q,
				(c.value(u"privacy"_q).toString() == u"private"_q && !isMember)
					? u"Join to see the posts."_q
					: u"No posts yet."_q));
			box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		}));
	}, Toaster(controller));
}

void ShowCreateCommunityBox(Controller controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"New community"_q));
		const auto container = box->verticalLayout();
		const auto kind = box->lifetime().make_state<rpl::variable<int>>(0);
		const auto privacy = box->lifetime().make_state<rpl::variable<int>>(0);
		AddChoice(container, controller, u"Type"_q,
			{ u"Group (members post)"_q, u"Page (only admins post)"_q }, kind);
		AddChoice(container, controller, u"Who can join"_q,
			{ u"Anyone (public)"_q, u"Approved members (private)"_q }, privacy);
		Ui::AddSkip(container);
		const auto name = AddField(container, u"Name"_q, QString(), false, 80);
		const auto handle = AddField(container, u"Handle, e.g. linux_bd (optional)"_q, QString(), false, 32);
		const auto description = AddField(container, u"Description"_q, QString(), true, 1000);
		const auto rules = AddField(container, u"Rules (optional)"_q, QString(), true, 2000);
		const auto telegram = AddField(container, u"Telegram group link, https://t.me/... (optional)"_q);
		box->addButton(rpl::single(u"Create"_q), [=] {
			if (name->getLastText().trimmed().isEmpty()) {
				name->showError();
				return;
			}
			auto body = QJsonObject();
			body.insert(u"kind"_q, kind->current() ? u"page"_q : u"group"_q);
			body.insert(u"privacy"_q, privacy->current() ? u"private"_q : u"public"_q);
			body.insert(u"name"_q, name->getLastText().trimmed());
			body.insert(u"handle"_q, handle->getLastText().trimmed());
			body.insert(u"description"_q, description->getLastText().trimmed());
			body.insert(u"rules"_q, rules->getLastText().trimmed());
			body.insert(u"telegram_link"_q, telegram->getLastText().trimmed());
			const auto weak = QPointer<Ui::GenericBox>(box.get());
			Api::For(controller).send(u"POST"_q, u"/v1/communities"_q, body, [=](const QJsonObject &r) {
				if (const auto strong = weak.data()) {
					strong->closeBox();
				}
				ShowCommunityBox(
					controller,
					IdOf(r.value(u"community"_q).toObject().value(u"id"_q)));
			}, Toaster(controller));
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
		box->setFocusCallback([=] { name->setFocusFast(); });
	}));
}

void ShowSearchBox(Controller controller, const QString &query) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setWidth(st::boxWideWidth);
		box->setTitle(rpl::single(u"Search GB"_q));
		const auto container = box->verticalLayout();
		const auto field = AddField(container, u"People, communities, posts, file names or SHA-256"_q, query);
		const auto results = container->add(object_ptr<Ui::VerticalLayout>(container));
		const auto run = [=] {
			const auto q = field->getLastText().trimmed();
			results->clear();
			if (q.isEmpty()) {
				return;
			}
			AddText(results, u"Searching..."_q, st::gbFeedSub);
			const auto weak = QPointer<Ui::VerticalLayout>(results);
			Api::For(controller).get(
				u"/v1/search?q="_q + QString::fromUtf8(QUrl::toPercentEncoding(q)),
				[=](const QJsonObject &r) {
					const auto strong = weak.data();
					if (!strong) {
						return;
					}
					strong->clear();
					const auto people = r.value(u"people"_q).toArray();
					const auto communities = r.value(u"communities"_q).toArray();
					const auto posts = r.value(u"posts"_q).toArray();
					if (people.isEmpty() && communities.isEmpty() && posts.isEmpty()) {
						AddText(strong, u"Nothing found."_q, st::gbFeedSub);
					}
					if (!people.isEmpty()) {
						Ui::AddSubsectionTitle(strong, rpl::single(u"People"_q));
						for (const auto value : people) {
							const auto user = value.toObject();
							const auto username = user.value(u"username"_q).toString();
							AddPerson(strong, controller, user, username.isEmpty() ? QString() : ('@' + username));
						}
					}
					if (!communities.isEmpty()) {
						Ui::AddSubsectionTitle(strong, rpl::single(u"Communities"_q));
						for (const auto value : communities) {
							const auto c = value.toObject();
							const auto id = IdOf(c.value(u"id"_q));
							const auto row = strong->add(object_ptr<PersonRow>(
								strong,
								QJsonObject{
									{ u"id"_q, double(id) },
									{ u"name"_q, c.value(u"name"_q).toString() },
									{ u"avatar"_q, c.value(u"avatar"_q) },
								},
								QString::number(c.value(u"member_count"_q).toInt()) + u" members"_q));
							row->setClickedCallback([=] { ShowCommunityBox(controller, id); });
						}
					}
					if (!posts.isEmpty()) {
						Ui::AddSubsectionTitle(strong, rpl::single(u"Posts"_q));
						for (const auto value : posts) {
							strong->add(object_ptr<PostCard>(strong, controller, value.toObject()));
						}
					}
					strong->resizeToWidth(strong->width());
				},
				Toaster(controller));
		};
		field->submits() | rpl::on_next([=] { run(); }, field->lifetime());
		run();
		box->addButton(rpl::single(u"Search"_q), run);
		box->addButton(rpl::single(u"Close"_q), [=] { box->closeBox(); });
		box->setFocusCallback([=] { field->setFocusFast(); });
	}));
}

void ShowReportBox(Controller controller, const QString &targetType, int64 targetId) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(u"Report"_q));
		const auto container = box->verticalLayout();
		const auto reasons = std::vector<QString>{
			u"Spam"_q, u"Copyright violation"_q, u"Abuse or harassment"_q,
			u"Illegal content"_q, u"Other"_q };
		const auto reason = box->lifetime().make_state<rpl::variable<int>>(0);
		AddChoice(container, controller, u"Reason"_q, reasons, reason);
		Ui::AddSkip(container);
		const auto details = AddField(container, u"Details (optional)"_q, QString(), true, 900);
		box->addButton(rpl::single(u"Send report"_q), [=] {
			auto body = QJsonObject();
			body.insert(u"target_type"_q, targetType);
			body.insert(u"target_id"_q, double(targetId));
			auto text = reasons[reason->current()];
			const auto extra = details->getLastText().trimmed();
			if (!extra.isEmpty()) {
				text += u": "_q + extra;
			}
			body.insert(u"reason"_q, text);
			const auto weak = QPointer<Ui::GenericBox>(box.get());
			Api::For(controller).send(u"POST"_q, u"/v1/reports"_q, body, [=](const QJsonObject &) {
				controller->showToast(u"Thanks. Our moderators will review it."_q);
				if (const auto strong = weak.data()) {
					strong->closeBox();
				}
			}, Toaster(controller));
		});
		box->addButton(rpl::single(u"Cancel"_q), [=] { box->closeBox(); });
	}));
}

void WatchFeed(Controller controller) {
	auto &api = Api::For(controller);
	struct State {
		int notifications = -1;
		base::flat_set<QString> offered;
	};
	const auto state = std::make_shared<State>();
	const auto weak = base::make_weak(controller);
	api.unreadValue() | rpl::on_next([=](const Unread &unread) {
		const auto strong = weak.get();
		if (!strong) {
			return;
		}
		if (state->notifications >= 0
			&& unread.notifications > state->notifications) {
			const auto added = unread.notifications - state->notifications;
			strong->showToast(u"GB Feed: %1 new notification%2."_q
				.arg(added)
				.arg(added == 1 ? QString() : u"s"_q));
		}
		state->notifications = unread.notifications;
		if (unread.approvedRequests <= 0) {
			return;
		}
		Api::For(controller).get(u"/v1/requests?box=outgoing"_q, [=](const QJsonObject &r) {
			const auto strong = weak.get();
			if (!strong) {
				return;
			}
			auto &daemon = Transfers::Daemon::Instance();
			for (const auto value : r.value(u"requests"_q).toArray()) {
				const auto q = value.toObject();
				if (q.value(u"status"_q).toString() != u"approved"_q) {
					continue;
				}
				const auto invite = q.value(u"invite"_q).toString();
				const auto info = Transfers::ParseInvite(invite);
				if (!info
					|| state->offered.contains(invite)
					|| daemon.wasHandled(*info)
					|| daemon.isReceiving(*info)) {
					continue;
				}
				state->offered.emplace(invite);
				Transfers::ShowIncomingBox(
					strong,
					*info,
					NameOf(q.value(u"user"_q).toObject()) + u" (GB Feed)"_q,
					TimeId(IdOf(q.value(u"updated_at"_q))));
			}
		});
	}, controller->lifetime());
}

} // namespace GB::Feed
