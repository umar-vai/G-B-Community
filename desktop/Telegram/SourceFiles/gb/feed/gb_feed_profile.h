/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/object_ptr.h"
#include "base/unique_qptr.h"
#include "window/section_memento.h"
#include "window/section_widget.h"

#include <QtCore/QJsonObject>

class UserData;

namespace Ui {
class FlatLabel;
class IconButton;
class PopupMenu;
class ScrollArea;
class VerticalLayout;
} // namespace Ui

namespace GB::Feed {

// Opens a person's Feed profile as a page in the main column, Facebook
// style: cover, Telegram photo, stats and tabs with their whole history.
void ShowProfilePage(
	not_null<Window::SessionController*> controller,
	uint64 userId);

class ProfileMemento final : public Window::SectionMemento {
public:
	explicit ProfileMemento(uint64 userId, int tab = 0, int scrollTop = 0)
	: _userId(userId)
	, _tab(tab)
	, _scrollTop(scrollTop) {
	}

	object_ptr<Window::SectionWidget> createWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		Window::Column column,
		const QRect &geometry) override;

	[[nodiscard]] uint64 userId() const {
		return _userId;
	}
	[[nodiscard]] int tab() const {
		return _tab;
	}
	[[nodiscard]] int scrollTop() const {
		return _scrollTop;
	}

private:
	uint64 _userId = 0;
	int _tab = 0;
	int _scrollTop = 0;

};

class ProfileWidget final : public Window::SectionWidget {
public:
	ProfileWidget(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		uint64 userId,
		int tab,
		int scrollTop);

	bool showInternal(
		not_null<Window::SectionMemento*> memento,
		const Window::SectionShow &params) override;
	bool sameTypeAs(not_null<Window::SectionMemento*> memento) override;
	std::shared_ptr<Window::SectionMemento> createMemento() override;

	bool floatPlayerHandleWheelEvent(QEvent *e) override;
	QRect floatPlayerAvailableRect() override;

	void doSetInnerFocus() override;

protected:
	void resizeEvent(QResizeEvent *e) override;
	void paintEvent(QPaintEvent *e) override;

private:
	struct Tab {
		QString title;
		Fn<void(not_null<Ui::VerticalLayout*>)> fill;
	};

	void load();
	void build();
	void addCover(not_null<Ui::VerticalLayout*> container);
	void addButtons(not_null<Ui::RpWidget*> parent, not_null<std::vector<not_null<Ui::RpWidget*>>*> into);
	void addStats(not_null<Ui::VerticalLayout*> container);
	void addSide(not_null<Ui::VerticalLayout*> container);
	void addTabs(not_null<Ui::VerticalLayout*> container);
	void showLocationBox();
	void showTab(int index);
	void fillPeople(
		not_null<Ui::VerticalLayout*> container,
		const QString &path);
	void fillDownloads(not_null<Ui::VerticalLayout*> container);
	void fillAbout(not_null<Ui::VerticalLayout*> container);
	void act(const QString &method, const QString &what);
	void showMoreMenu();
	[[nodiscard]] QString path(const QString &what) const;
	[[nodiscard]] int contentWidth() const;

	const uint64 _userId = 0;
	QJsonObject _user;
	UserData *_telegram = nullptr;
	object_ptr<Ui::RpWidget> _topBar;
	object_ptr<Ui::IconButton> _back;
	object_ptr<Ui::FlatLabel> _title;
	object_ptr<Ui::ScrollArea> _scroll;
	QPointer<Ui::VerticalLayout> _inner;
	QPointer<Ui::VerticalLayout> _tabContent;
	std::vector<Tab> _tabs;
	base::unique_qptr<Ui::PopupMenu> _menu;
	int _tab = 0;
	int _restoreScroll = 0;

};

} // namespace GB::Feed
