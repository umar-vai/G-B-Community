/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/object_ptr.h"
#include "base/unique_qptr.h"
#include "ui/rp_widget.h"

namespace Ui {
class RoundButton;
class IconButton;
class FlatLabel;
class InputField;
class ScrollArea;
class SettingsSlider;
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace GB {
struct FeedViewState;
} // namespace GB

namespace GB::Feed {

class PostList;

// The Feed tab (FOR YOU / FOLLOWING / NEED / HAVE / TRENDING). The window
// header's tabs set it; the Feed page shows it.
[[nodiscard]] int CurrentTab(not_null<Window::SessionController*> controller);
[[nodiscard]] rpl::producer<int> TabValue(
	not_null<Window::SessionController*> controller);
void RequestTab(not_null<Window::SessionController*> controller, int index);

// The Feed page: sign-in, composer, search, tabs and the post list.
class Widget final : public Ui::RpWidget {
public:
	Widget(
		QWidget *parent,
		not_null<Window::SessionController*> controller);
	~Widget();

	void setInnerFocus();

protected:
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;

private:
	void showMainMenu();
	void showTab(int index);
	void updateSignedIn();
	void signIn();

	const not_null<Window::SessionController*> _controller;
	const std::shared_ptr<FeedViewState> _view;
	object_ptr<Ui::ScrollArea> _scroll;
	QPointer<Ui::RpWidget> _stage;
	QPointer<PostList> _list;
	object_ptr<Ui::FlatLabel> _signInAbout;
	object_ptr<Ui::RoundButton> _signIn;
	base::unique_qptr<Ui::PopupMenu> _menu;
	int _tab = 0;
	bool _signingIn = false;

};

} // namespace GB::Feed
