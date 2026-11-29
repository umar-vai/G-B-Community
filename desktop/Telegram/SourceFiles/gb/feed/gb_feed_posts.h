/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/unique_qptr.h"
#include "gb/feed/gb_feed_reactions.h"
#include "ui/rp_widget.h"
#include "ui/userpic_view.h"
#include "ui/wrap/vertical_layout.h"

#include <QtCore/QJsonObject>

namespace Ui {
class AbstractButton;
class PopupMenu;
class FlatLabel;
class LinkButton;
class ScrollArea;
template <typename Widget>
class SlideWrap;
} // namespace Ui

class UserData;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Feed {

// A round user picture: the person's Telegram photo (Feed users are
// Telegram users), else our avatar from R2, else Telegram-style initials.
class Userpic final : public Ui::RpWidget {
public:
	Userpic(QWidget *parent, const QJsonObject &user, int size, Main::Session *session = nullptr);

protected:
	void paintEvent(QPaintEvent *e) override;

private:
	void setTelegramUser(not_null<UserData*> user);

	const uint64 _id = 0;
	const QString _name;
	const int _size = 0;
	QImage _image;
	UserData *_user = nullptr;
	Ui::PeerUserpicView _view;

};

// One post, painted like a Telegram channel post: header, text, file
// block for need/have posts, picture, poll, counters and actions.
class PostCard final : public Ui::VerticalLayout {
public:
	PostCard(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const QJsonObject &post);

	void setPost(const QJsonObject &post);
	[[nodiscard]] int64 postId() const;

protected:
	void paintEvent(QPaintEvent *e) override;

private:
	void fill();
	void addHeader();
	void addFile(const QJsonObject &file);
	void addImage(const QString &url);
	void addPoll(const QJsonObject &poll);
	void addShared(const QJsonObject &shared);
	void addActions();
	void addSummary();
	void addCommentPreview();
	void showMenu();
	void showReactions(QPoint globalPosition);
	void react(const ReactionPick &pick);
	void sendReaction(const QString &emoji);
	void requestFile();
	void apply(const QJsonObject &response);
	void reloadPost();

	// Reactions change only the summary and the Like button, in place:
	// rebuilding the card would delete the button inside its own click.
	void refreshReactions();

	// Other changes rebuild the card on the next main loop pass and keep
	// the Feed scrolled where it was.
	void scheduleFill();
	void fillKeepingScroll();

	const not_null<Window::SessionController*> _controller;
	QJsonObject _post;
	// Only the answer to the latest reaction request is applied, so a slow
	// answer to an older pick cannot bring that older reaction back.
	// Requests go one at a time; picks made meanwhile collapse into one.
	int _reactionRequest = 0;
	bool _reactionSending = false;
	std::optional<QString> _reactionQueued;
	base::unique_qptr<Ui::PopupMenu> _menu;
	Ui::RpWidget *_like = nullptr;
	Ui::RpWidget *_summary = nullptr;
	Ui::LinkButton *_summaryRight = nullptr;
	Ui::SlideWrap<Ui::RpWidget> *_summaryWrap = nullptr;
	bool _fillScheduled = false;

};

// A paged list of posts from one endpoint ("/v1/feed?tab=all" etc).
class PostList final : public Ui::VerticalLayout {
public:
	PostList(
		QWidget *parent,
		not_null<Window::SessionController*> controller,
		const QString &path,
		const QString &emptyText);

	void reload();

	// True when the posts came from memory (keep the scroll position).
	[[nodiscard]] bool fromCache() const {
		return _fromCache;
	}

	// A widget shown above the posts (the Feed's composer card).
	void setTop(object_ptr<Ui::RpWidget> top);

private:
	void load();
	void addPost(const QJsonObject &post);

	const not_null<Window::SessionController*> _controller;
	const QString _path;
	const QString _emptyText;
	Ui::VerticalLayout *_top = nullptr;
	Ui::VerticalLayout *_posts = nullptr;
	Ui::FlatLabel *_status = nullptr;
	Ui::LinkButton *_more = nullptr;
	QString _cursor;
	bool _loading = false;
	bool _fromCache = false;
	int _generation = 0;

};

// A Like / Comment / Share style button: icon (or emoji) and a label.
[[nodiscard]] not_null<Ui::AbstractButton*> CreateActionButton(
	not_null<QWidget*> parent,
	const style::icon *icon,
	const QString &text);

[[nodiscard]] QString FormatBytes(int64 size);
[[nodiscard]] QString KindLabel(const QString &kind);

} // namespace GB::Feed
