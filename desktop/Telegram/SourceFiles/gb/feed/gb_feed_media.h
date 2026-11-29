/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "base/unique_qptr.h"
#include "media/clip/media_clip_reader.h"
#include "ui/rp_widget.h"

class DocumentData;

namespace ChatHelpers {
class TabbedPanel;
} // namespace ChatHelpers

namespace Ui {
class InputField;
class IconButton;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace GB::Feed {

// A GIF (silent mp4 or .gif) or a sticker picture from our media store,
// played in a loop with Telegram's clip reader, rounded corners.
class GifView final : public Ui::RpWidget {
public:
	GifView(QWidget *parent, const QString &url, int maxWidth);

protected:
	int resizeGetHeight(int newWidth) override;
	void paintEvent(QPaintEvent *e) override;

private:
	void clipCallback(::Media::Clip::Notification notification);
	[[nodiscard]] QSize frameSize() const;

	const int _maxWidth = 0;
	::Media::Clip::ReaderPointer _clip;
	QImage _image;
	QSize _original;

};

// Telegram's emoji / stickers / GIFs panel attached to a toggle button.
// Emoji go into `field`; a chosen GIF or static sticker is uploaded to
// our media store and its key is passed to `chosen`.
class MediaPicker final {
public:
	MediaPicker(
		not_null<Window::SessionController*> controller,
		not_null<QWidget*> outer,
		not_null<Ui::RpWidget*> toggle,
		Ui::InputField *field,
		Fn<void(QString key, QString url)> chosen);
	~MediaPicker();

	void toggle();

private:
	void updateGeometry();
	void upload(not_null<DocumentData*> document);

	const not_null<Window::SessionController*> _controller;
	const not_null<Ui::RpWidget*> _toggle;
	base::unique_qptr<ChatHelpers::TabbedPanel> _panel;
	Fn<void(QString, QString)> _chosen;
	rpl::lifetime _loading;
	rpl::lifetime _lifetime;

};

} // namespace GB::Feed
