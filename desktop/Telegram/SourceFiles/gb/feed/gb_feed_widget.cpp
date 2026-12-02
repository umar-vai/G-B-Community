/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_widget.h"

#include "gb/shell/gb_hud.h"

#include "gb/gb_section.h"
#include "gb/feed/gb_feed_api.h"
#include "gb/feed/gb_feed_boxes.h"
#include "gb/feed/gb_feed_drive.h"
#include "gb/feed/gb_feed_people.h"
#include "gb/feed/gb_feed_posts.h"
#include "gb/feed/gb_feed_uploads.h"
#include "ui/vertical_list.h"
#include "ui/wrap/vertical_layout.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "main/main_session.h"
#include "ui/painter.h"
#include "ui/userpic_view.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "window/window_session_controller.h"
#include "styles/style_gb.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtGui/QCursor>

namespace GB::Feed {
namespace {

struct TabInfo {
	QString title;
	QString path;
	QString empty;
};

const std::vector<TabInfo> &Tabs() {
	static const auto result = std::vector<TabInfo>{
		{
			u"For you"_q,
			u"/v1/feed?tab=all"_q,
			u"No posts yet.\nPress \"New post\" to ask for a file you need "
				"or share one you have."_q,
		},
		{
			u"Following"_q,
			u"/v1/feed?tab=following"_q,
			u"Posts from friends, people you follow and your communities "
				"appear here."_q,
		},
		{
			u"Need"_q,
			u"/v1/feed?tab=need"_q,
			u"Nobody is looking for a file right now."_q,
		},
		{
			u"Have"_q,
			u"/v1/feed?tab=have"_q,
			u"Nobody has shared a file yet."_q,
		},
		{
			u"Trending"_q,
			u"/v1/feed?tab=trending"_q,
			u"Nothing is trending this week."_q,
		},
	};
	return result;
}

// The card at the top of the Feed: your picture, "What do you want to
// share?" and quick buttons for the post kinds, like Facebook's composer.
class ComposerCard final : public Ui::RpWidget {
public:
	ComposerCard(
		QWidget *parent,
		not_null<Window::SessionController*> controller)
	: RpWidget(parent)
	, _controller(controller)
	, _field(this) {
		_field->setCursor(style::cur_text);
		_field->paintRequest() | rpl::on_next([=] {
			auto p = QPainter(_field.data());
			auto hq = PainterHighQualityEnabler(p);
			const auto r = _field->rect();
			p.setPen(Hud::Line());
			p.setBrush(Hud::Void());
			p.drawRect(r.adjusted(0, 0, -1, -1));
			p.setFont(st::normalFont);
			p.setPen(st::windowSubTextFg);
			p.drawText(
				r.marginsRemoved({ st::gbFeedWriteSkip, 0, 0, 0 }),
				Qt::AlignLeft | Qt::AlignVCenter,
				st::normalFont->elided(
					u"Share a file, ask for one, or post an update"_q,
					std::max(r.width() - 2 * st::gbFeedWriteSkip, 0)));
		}, _field->lifetime());
		_field->setClickedCallback([=] { ShowComposeBox(_controller); });

		const auto add = [&](
				const style::icon &icon,
				const QString &text,
				const QString &kind) {
			const auto button = CreateActionButton(this, &icon, text);
			button->setClickedCallback([=] {
				ShowComposeBox(_controller, { .kind = kind });
			});
			_buttons.push_back(button);
		};
		add(st::menuIconEdit, u"Post"_q, u"text"_q);
		add(st::menuIconSearch, u"I need a file"_q, u"need"_q);
		add(st::menuIconFile, u"I have a file"_q, u"file"_q);
		add(st::menuIconCreatePoll, u"Poll"_q, u"poll"_q);
	}

protected:
	int resizeGetHeight(int newWidth) override {
		const auto &pad = st::gbFeedCardPadding;
		const auto size = st::gbFeedComposerHeight;
		const auto fieldLeft = pad.left() + size + st::gbFeedComposerSkip;
		_field->setGeometry(
			fieldLeft,
			pad.top(),
			std::max(newWidth - fieldLeft - pad.right(), 1),
			size);
		_lineTop = pad.top() + size + st::gbFeedComposerSkip;
		const auto top = _lineTop + st::gbFeedSkip / 2;
		const auto inner = newWidth - pad.left() / 2 - pad.right() / 2;
		const auto count = int(_buttons.size());
		const auto columns = inner < style::ConvertScale(460) ? 2 : count;
		for (auto i = 0; i != count; ++i) {
			const auto index = i % columns;
			const auto left = pad.left() / 2 + inner * index / columns;
			const auto right = pad.left() / 2 + inner * (index + 1) / columns;
			_buttons[i]->setGeometry(
				left,
				top + i / columns * st::gbFeedActionsHeight,
				right - left,
				st::gbFeedActionsHeight);
		}
		return top + ((count + columns - 1) / columns) * st::gbFeedActionsHeight
			+ st::gbFeedSkip / 2;
	}

	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		auto hq = PainterHighQualityEnabler(p);
		p.setPen(Qt::NoPen);
		p.setBrush(Hud::Void());
		p.drawRoundedRect(rect(), st::gbFeedCardRadius, st::gbFeedCardRadius);
		const auto &pad = st::gbFeedCardPadding;
		_controller->session().user()->paintUserpicLeft(
			p,
			_userpic,
			pad.left(),
			pad.top(),
			width(),
			st::gbFeedComposerHeight);
		p.fillRect(
			pad.left(),
			_lineTop,
			width() - pad.left() - pad.right(),
			st::lineWidth,
			st::shadowFg);
	}

private:
	const not_null<Window::SessionController*> _controller;
	object_ptr<Ui::AbstractButton> _field;
	std::vector<not_null<Ui::AbstractButton*>> _buttons;
	Ui::PeerUserpicView _userpic;
	int _lineTop = 0;

};

class TabRow final : public Ui::RpWidget {
public:
	TabRow(QWidget *parent, int active, Fn<void(int)> activate, Fn<void()> menu)
	: RpWidget(parent)
	, _tabs(this, st::gbFeedTabs)
	, _menu(this, st::menuToggle) {
		auto titles = std::vector<QString>();
		for (const auto &tab : Tabs()) {
			titles.push_back(tab.title.toUpper());
		}
		_tabs->setSections(titles);
		_tabs->setActiveSectionFast(active);
		_tabs->sectionActivated() | rpl::on_next(
			std::move(activate),
			_tabs->lifetime());
		_menu->setAccessibleName(u"Feed menu"_q);
		_menu->setClickedCallback(std::move(menu));
	}

protected:
	int resizeGetHeight(int width) override {
		const auto menu = _menu->width();
		_tabs->resizeToWidth(std::max(width - menu, 1));
		_tabs->moveToLeft(0, 0, width);
		_menu->moveToLeft(width - menu, (_tabs->height() - _menu->height()) / 2, width);
		return std::max(_tabs->height(), _menu->height());
	}

private:
	object_ptr<Ui::SettingsSlider> _tabs;
	object_ptr<Ui::IconButton> _menu;
};

} // namespace

int CurrentTab(not_null<Window::SessionController*> controller) {
	return FeedState(controller)->tab.current();
}

rpl::producer<int> TabValue(not_null<Window::SessionController*> controller) {
	return FeedState(controller)->tab.value();
}

void RequestTab(not_null<Window::SessionController*> controller, int index) {
	FeedState(controller)->tab = std::clamp(index, 0, int(Tabs().size()) - 1);
}

Widget::Widget(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _view(FeedState(controller))
, _scroll(this, st::gbFeedScroll)
, _signInAbout(
	this,
	u"The Feed is GB's social network: ask for files you need, share "
		"files you have, follow people and join communities.\n\nSign in "
		"with your Telegram account. GB sends a one-time code to "
		"@GnBfeedBot from your account; no password is needed."_q,
	st::gbDlEmpty)
, _signIn(
	this,
	rpl::single(u"Sign in with Telegram"_q),
	st::defaultActiveButton) {
	_signIn->setTextTransform(Ui::RoundButtonTextTransform::NoTransform);

	_signIn->setClickedCallback([=] { signIn(); });

	_tab = _view->tab.current();
	// The window header's FEED / NEED / HAVE / TRENDING pick the tab too.
	_view->tab.changes() | rpl::on_next([=](int index) {
		if (_tab != index && Api::For(_controller).signedIn()) {
			showTab(index);
		}
	}, lifetime());

	auto &api = Api::For(_controller);
	api.signedInValue() | rpl::on_next([=] {
		updateSignedIn();
	}, lifetime());
	api.changes() | rpl::on_next([=] {
		if (_list) {
			_list->reload();
		}
	}, lifetime());
	api.refreshUnread();

	// No extra clicks: signing in to the Feed only needs the Telegram
	// account, so it starts by itself the first time the Feed is shown.
	if (!api.signedIn()) {
		crl::on_main(this, [=] {
			signIn();
		});
	}
}

Widget::~Widget() {
	if (_list) {
		_view->scroll[_tab] = _scroll->scrollTop();
	}
}

void Widget::setInnerFocus() {
	setFocus();
}

void Widget::signIn() {
	if (_signingIn) {
		return;
	}
	_signingIn = true;
	_controller->showToast(u"Signing in through @GnBfeedBot..."_q);
	const auto weak = QPointer<Widget>(this);
	Api::For(_controller).signIn(_controller, [=] {
		if (const auto strong = weak.data()) {
			strong->_signingIn = false;
			strong->_controller->showToast(u"Signed in to GB Feed."_q);
		}
	}, [=](const QString &error) {
		if (const auto strong = weak.data()) {
			strong->_signingIn = false;
			strong->_controller->showToast(ErrorText(error));
		}
	});
}

void Widget::updateSignedIn() {
	const auto signedIn = Api::For(_controller).signedIn();
	_scroll->setVisible(signedIn);
	_signInAbout->setVisible(!signedIn);
	_signIn->setVisible(!signedIn);
	if (signedIn) {
		showTab(_view->tab.current());
	} else {
		_list = nullptr;
		_stage = nullptr;
		_scroll->setOwnedWidget(object_ptr<Ui::RpWidget>(this));
	}
	resizeEvent(nullptr);
}

void Widget::showTab(int index) {
	if (_list) {
		_view->scroll[_tab] = _scroll->scrollTop();
	}
	_tab = index;
	const auto &tab = Tabs()[index];
	_stage = _scroll->setOwnedWidget(object_ptr<Ui::RpWidget>(this));
	_list = Ui::CreateChild<PostList>(_stage.data(), _controller, tab.path, tab.empty);
	_list->show();
	_list->heightValue() | rpl::on_next([=](int height) {
		_stage->resize(_stage->width(), height);
	}, _list->lifetime());
	auto top = object_ptr<Ui::VerticalLayout>(_list.data());
	top->add(object_ptr<UploadsBar>(top.data()));
	top->add(object_ptr<PeopleStrip>(top.data(), _controller));
	Ui::AddSkip(top.data(), st::gbFeedCardSkip);
	top->add(object_ptr<ComposerCard>(top.data(), _controller));
	Ui::AddSkip(top.data(), st::gbFeedCardSkip);
	top->add(object_ptr<TabRow>(top.data(), index, [=](int next) {
		crl::on_main(this, [=] { RequestTab(_controller, next); });
	}, [=] { showMainMenu(); }));
	_list->setTop(std::move(top));
	resizeEvent(nullptr);
	const auto restore = _list->fromCache() ? _view->scroll[index] : 0;
	_scroll->scrollToY(restore);
	if (restore) {
		// The cards finish their layout a moment later.
		const auto list = _list;
		crl::on_main(this, [=] {
			if (list && _list == list) {
				_scroll->scrollToY(restore);
			}
		});
	}
}

void Widget::showMainMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = _controller;
	auto &api = Api::For(_controller);
	if (!api.signedIn()) {
		menu->addAction(u"Sign in with Telegram"_q, [=] {
			signIn();
		}, &st::menuIconProfile);
		menu->popup(QCursor::pos());
		return;
	}
	const auto friendRequests = api.unread().friendRequests;
	const auto approved = api.unread().approvedRequests;
	menu->addAction(u"My profile"_q, [=] {
		ShowProfileBox(controller, Api::For(_controller).myId());
	}, &st::menuIconProfile);
	menu->addAction(friendRequests
		? u"Friend requests (%1)"_q.arg(friendRequests)
		: u"Friend requests"_q, [=] {
		ShowFriendRequestsBox(controller);
	}, &st::menuIconInvite);
	menu->addAction(approved
		? u"File requests (%1 ready)"_q.arg(approved)
		: u"File requests"_q, [=] {
		ShowRequestsBox(controller);
	}, &st::menuIconDownload);
	menu->addAction(u"Communities"_q, [=] {
		ShowCommunitiesBox(controller);
	}, &st::menuIconGroups);
	menu->addAction(u"People you may know"_q, [=] {
		ShowSuggestionsBox(controller);
	}, &st::menuIconAddToFolder);
	menu->addAction(u"Saved posts"_q, [=] {
		ShowPostsBox(
			controller,
			u"Saved"_q,
			u"/v1/me/saved"_q,
			u"Nothing saved yet."_q);
	}, &st::menuIconFave);
	menu->addAction(u"Refresh"_q, [=] {
		if (_list) {
			_list->reload();
		}
		Api::For(_controller).refreshUnread();
	}, &st::menuIconRestore);
	menu->addSeparator();
	menu->addAction(u"Sign out of GB Feed"_q, [=] {
		Api::For(_controller).signOut();
	}, &st::menuIconLeave);
	menu->popup(QCursor::pos());
}

void Widget::resizeEvent(QResizeEvent *e) {
	// The window frame (gb/shell) owns search, alerts, the intel column
	// and the status bar; the Feed is the column in the middle.
	const auto &padding = st::gbFeedPadding;
	const auto available = width() - padding.left() - padding.right();
	const auto contentWidth = std::max(
		std::min(available, st::gbFeedMaxWidth),
		0);
	const auto left = padding.left()
		+ std::max(available - contentWidth, 0) / 2;

	if (!Api::For(_controller).signedIn()) {
		_signInAbout->resizeToWidth(std::min(contentWidth, st::gbPageMaxWidth));
		_signInAbout->moveToLeft(
			(width() - _signInAbout->width()) / 2,
			st::gbFeedSignInTop);
		_signIn->moveToLeft(
			(width() - _signIn->width()) / 2,
			st::gbFeedSignInTop + _signInAbout->height() + st::gbFeedSkip * 3);
		return;
	}
	const auto top = padding.top();
	_scroll->setGeometry(0, top, width(), std::max(height() - top, 0));
	if (_list && _stage) {
		_list->moveToLeft(left, 0, width());
		_list->resizeToWidth(contentWidth);
		_stage->resize(width(), _list->height());
	}
}

void Widget::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	// Gray page, white cards (Facebook's layout in Telegram's colors).
	p.fillRect(e->rect(), Hud::Void());
}

} // namespace GB::Feed
