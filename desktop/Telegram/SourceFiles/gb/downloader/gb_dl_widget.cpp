/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/downloader/gb_dl_widget.h"

#include "core/file_utilities.h"
#include "gb/downloader/gb_dl_boxes.h"
#include "gb/downloader/gb_dl_monitor.h"
#include "gb/shell/gb_hud.h"
#include "gb/shell/gb_hud_button.h"

#include <QtGui/QPainterPath>
#include "layout/layout_document_generic_preview.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/discrete_sliders.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/widgets/scroll_area.h"
#include "window/window_session_controller.h"
#include "styles/style_chat.h"
#include "styles/style_chat_style.h"
#include "styles/style_dialogs.h"
#include "styles/style_gb.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_overview.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtGui/QClipboard>
#include <QtGui/QCursor>
#include <QtGui/QGuiApplication>

namespace GB::Downloader {
namespace {

[[nodiscard]] std::vector<QString> FilterLabels() {
	return {
		u"All"_q,
		u"Unfinished"_q,
		u"Finished"_q,
		u"Video"_q,
		u"Audio"_q,
		u"Files"_q,
	};
}

[[nodiscard]] QString StatusLine(const Item &item) {
	const auto display = DisplayOf(item);
	auto parts = QStringList();
	const auto &metrics = item.metrics;
	switch (display) {
	case Display::Downloading:
	case Display::Connecting:
	case Display::Finishing: {
		parts.push_back(DisplayText(item));
		if (metrics.downloaded > 0) {
			const auto total = FormatSize(metrics.total);
			parts.push_back(total.isEmpty()
				? FormatSize(metrics.downloaded)
				: (FormatSize(metrics.downloaded)
					+ u" of "_q
					+ (metrics.estimate ? u"~"_q : QString())
					+ total));
		}
		if (display != Display::Finishing && metrics.speed > 0.) {
			parts.push_back(FormatSpeed(metrics.speed));
		}
		if (display == Display::Downloading && metrics.eta >= 0) {
			parts.push_back(FormatEta(metrics.eta) + u" left"_q);
		}
	} break;
	case Display::Complete: {
		const auto size = item.fileSize
			? item.fileSize
			: QFileInfo(item.resultPath).size();
		parts.push_back(FormatSize(size));
		parts.push_back(item.detail.startsWith(u"Already"_q)
			? item.detail
			: u"Complete"_q);
	} break;
	case Display::Failed:
		parts.push_back(item.error.isEmpty()
			? u"Failed"_q
			: (u"Failed: "_q + item.error.simplified()));
		break;
	case Display::Paused:
		parts.push_back(DisplayText(item));
		if (metrics.downloaded > 0) {
			const auto total = FormatSize(metrics.total);
			parts.push_back(total.isEmpty()
				? FormatSize(metrics.downloaded)
				: (FormatSize(metrics.downloaded) + u" of "_q + total));
		}
		break;
	default:
		parts.push_back(DisplayText(item));
		break;
	}
	parts.removeAll(QString());
	return parts.join(u" • "_q);
}

[[nodiscard]] QString InfoLine(const Item &item) {
	auto parts = QStringList();
	parts.push_back(WebsiteOf(item.pageUrl.isEmpty() ? item.url : item.pageUrl));
	if (item.mode == Mode::Video && !item.quality.isEmpty()) {
		parts.push_back(item.quality);
	} else if (item.mode == Mode::Audio) {
		parts.push_back(item.audioFormat);
	}
	parts.push_back(FormatDate((item.finished.isValid()
		? item.finished
		: item.added)));
	parts.removeAll(QString());
	return parts.join(u" • "_q);
}

[[nodiscard]] QString ExtensionLabel(const Item &item) {
	auto ext = ExtensionOf(NameOf(item));
	if (ext.isEmpty()) {
		ext = (item.mode == Mode::Audio)
			? item.audioFormat.toLower()
			: (item.mode == Mode::Video)
			? u"mp4"_q
			: QString();
	}
	return ext.toUpper();
}

} // namespace

List::List(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller) {
	setMouseTracking(true);
	auto &manager = Manager::Instance();
	manager.listChanges() | rpl::on_next([=] {
		refresh();
	}, lifetime());
	manager.itemUpdates() | rpl::on_next([=](uint64 id) {
		const auto item = Manager::Instance().find(id);
		if (item && !Matches(*item, _filter, _query)) {
			refresh();
		} else {
			updateRow(id);
		}
	}, lifetime());
	refresh();
}

void List::setFilter(Filter filter, const QString &query) {
	_filter = filter;
	_query = query;
	refresh();
}

void List::refresh() {
	_rows.clear();
	for (const auto item : Manager::Instance().items()) {
		if (Matches(*item, _filter, _query)) {
			_rows.push_back({ item->id });
		}
	}
	_over = -1;
	_overCircle = false;
	resizeToWidth(width());
	update();
}

int List::rowHeight() const {
	return st::gbHomeRowHeight;
}

int List::resizeGetHeight(int newWidth) {
	return int(_rows.size()) * rowHeight();
}

int List::rowIndexAt(QPoint position) const {
	if (position.y() < 0 || position.x() < 0 || position.x() >= width()) {
		return -1;
	}
	const auto index = position.y() / rowHeight();
	return (index < int(_rows.size())) ? index : -1;
}

QRect List::circleRect(int top) const {
	// The OPEN / PAUSE / START button at the right end of the row.
	const auto font = Hud::Tracked(st::gbShellMonoBold, 0.12);
	const auto w = Hud::TextWidth(font, u"RESUME"_q) + 2 * st::gbHudButtonPad;
	const auto h = st::gbHomeCtlHeight;
	return QRect(
		width() - st::gbHomeRowPad - w,
		top + (rowHeight() - h) / 2,
		w,
		h);
}

void List::updateRow(uint64 id) {
	for (auto i = 0; i != int(_rows.size()); ++i) {
		if (_rows[i].id == id) {
			update(0, i * rowHeight(), width(), rowHeight());
			return;
		}
	}
}

void List::paintEvent(QPaintEvent *e) {
	auto p = Painter(this);
	const auto clip = e->rect();
	p.fillRect(clip, Hud::Panel());
	const auto height = rowHeight();
	const auto from = std::max(0, clip.top() / height);
	const auto till = std::min(
		int(_rows.size()),
		(clip.bottom() / height) + 1);
	auto &manager = Manager::Instance();
	for (auto i = from; i < till; ++i) {
		if (const auto item = manager.find(_rows[i].id)) {
			paintRow(p, *item, i * height, (i == _over));
		}
	}
}

void List::paintRow(Painter &p, const Item &item, int top, bool over) {
	const auto height = rowHeight();
	const auto selected = (_selected == item.id);
	if (selected || over) {
		auto bg = Hud::Ink();
		bg.setAlphaF(selected ? 0.06 : 0.035);
		p.fillRect(0, top, width(), height, bg);
	}
	const auto pad = st::gbHomeRowPad;
	const auto display = DisplayOf(item);
	const auto active = (display == Display::Connecting)
		|| (display == Display::Downloading)
		|| (display == Display::Finishing)
		|| (display == Display::Stopping)
		|| (display == Display::Queued)
		|| (display == Display::Retrying);
	const auto done = (display == Display::Complete);
	const auto failed = (display == Display::Failed)
		|| (display == Display::Missing);

	// File glyph with a folded corner and the extension at the bottom.
	const auto icon = QRect(
		pad,
		top + (height - st::gbHomeIconHeight) / 2,
		st::gbHomeIconWidth,
		st::gbHomeIconHeight);
	{
		auto hq = PainterHighQualityEnabler(p);
		auto path = QPainterPath();
		const auto fold = icon.width() * 0.3;
		path.moveTo(icon.x() + 0.5, icon.y() + 0.5);
		path.lineTo(icon.x() + icon.width() - fold, icon.y() + 0.5);
		path.lineTo(icon.x() + icon.width() - 0.5, icon.y() + icon.height() * 0.22);
		path.lineTo(icon.x() + icon.width() - 0.5, icon.y() + icon.height() - 0.5);
		path.lineTo(icon.x() + 0.5, icon.y() + icon.height() - 0.5);
		path.closeSubpath();
		p.setPen(Hud::Line2());
		p.setBrush(Hud::Panel2());
		p.drawPath(path);
	}
	p.setPen(Hud::InkDim());
	Hud::DrawTextIn(
		p,
		Hud::Tracked(st::gbHomeIconFont, 0.1),
		QRect(icon.x(), icon.y() + icon.height() - 22, icon.width(), 16),
		ExtensionLabel(item).left(4),
		style::al_center);

	const auto button = circleRect(top);
	const auto left = icon.x() + icon.width() + pad;
	const auto right = button.x() - pad;
	const auto available = right - left;
	if (available <= 0) {
		return;
	}

	// Name.
	const auto nameFont = st::gbHomeNameFont;
	auto y = top + (height - (nameFont->height + 6 + st::gbHomeBarHeight + 6 + st::gbHomeMetaFont->height)) / 2;
	p.setFont(nameFont);
	p.setPen(Hud::Ink());
	p.drawTextLeft(left, y, width(), nameFont->elided(NameOf(item), available));
	y += nameFont->height + 6;

	// The 40-cell progress bar.
	const auto cells = 40;
	const auto gap = st::gbHomeBarGap;
	const auto filled = done ? cells : int(std::round(std::clamp(item.progress, 0., 1.) * cells));
	const auto cellColor = done ? Hud::Ok() : failed ? Hud::Signal() : Hud::Ink();
	for (auto i = 0; i != cells; ++i) {
		const auto x0 = left + (available + gap) * i / cells;
		const auto x1 = left + (available + gap) * (i + 1) / cells - gap;
		p.fillRect(
			x0,
			y,
			std::max(x1 - x0, 1),
			st::gbHomeBarHeight,
			(i < filled) ? cellColor : Hud::Line());
	}
	y += st::gbHomeBarHeight + 6;

	// Meta: site · size · speed or state.
	const auto &metrics = item.metrics;
	auto parts = QStringList();
	parts.push_back(WebsiteOf(item.pageUrl.isEmpty() ? item.url : item.pageUrl));
	if (done) {
		parts.push_back(FormatSize(item.fileSize
			? item.fileSize
			: QFileInfo(item.resultPath).size()));
	} else if (metrics.downloaded > 0) {
		const auto total = FormatSize(metrics.total);
		parts.push_back(total.isEmpty()
			? FormatSize(metrics.downloaded)
			: (FormatSize(metrics.downloaded) + u" / "_q + total));
	}
	if (display == Display::Downloading && metrics.speed > 0.) {
		parts.push_back(FormatSpeed(metrics.speed));
		if (metrics.eta >= 0) {
			parts.push_back(u"ETA "_q + FormatEta(metrics.eta));
		}
	} else if (failed) {
		parts.push_back(item.error.isEmpty()
			? DisplayText(item)
			: (u"FAILED: "_q + item.error.simplified()));
	} else {
		parts.push_back(DisplayText(item));
	}
	parts.removeAll(QString());
	const auto meta = Hud::Tracked(st::gbHomeMetaFont, 0.02);
	p.setPen(failed ? Hud::Signal() : Hud::InkFaint());
	p.setFont(meta);
	const auto metrics2 = QFontMetrics(meta);
	p.drawText(
		left,
		y + metrics2.ascent(),
		metrics2.elidedText(parts.join(u"   "_q).toUpper(), Qt::ElideRight, available));

	// Row button.
	const auto label = done
		? u"OPEN"_q
		: active
		? u"PAUSE"_q
		: (display == Display::Paused)
		? u"RESUME"_q
		: failed
		? u"RETRY"_q
		: u"START"_q;
	const auto overButton = over && _overCircle;
	if (overButton) {
		p.fillRect(button, Hud::Ink());
	}
	p.setPen(Hud::Line2());
	p.setBrush(Qt::NoBrush);
	p.drawRect(button.marginsRemoved({ 0, 0, 1, 1 }));
	p.setPen(overButton ? Hud::Void() : Hud::Ink());
	Hud::DrawTextIn(
		p,
		Hud::Tracked(st::gbShellMonoBold, 0.12),
		button,
		label,
		style::al_center);

	p.fillRect(0, top + height - st::lineWidth, width(), st::lineWidth, Hud::Line());
}

void List::updateOver(QPoint position) {
	const auto index = rowIndexAt(position);
	auto overCircle = false;
	if (index >= 0) {
		overCircle = circleRect(index * rowHeight()).contains(position);
	}
	if (index != _over || overCircle != _overCircle) {
		if (_over >= 0) {
			update(0, _over * rowHeight(), width(), rowHeight());
		}
		_over = index;
		_overCircle = overCircle;
		if (_over >= 0) {
			update(0, _over * rowHeight(), width(), rowHeight());
		}
		setCursor(_overCircle ? style::cur_pointer : style::cur_default);
	}
}

void List::mouseMoveEvent(QMouseEvent *e) {
	updateOver(e->pos());
}

void List::leaveEventHook(QEvent *e) {
	updateOver(QPoint(-1, -1));
}

void List::mousePressEvent(QMouseEvent *e) {
	updateOver(e->pos());
	_pressed = (e->button() == Qt::LeftButton) ? _over : -1;
	if (_over >= 0 && _over < int(_rows.size())) {
		_selected = _rows[_over].id;
		update();
	}
}

void List::mouseReleaseEvent(QMouseEvent *e) {
	const auto pressed = base::take(_pressed);
	updateOver(e->pos());
	if (pressed >= 0 && pressed == _over && _overCircle) {
		clickCircle(_rows[pressed].id);
	}
}

void List::mouseDoubleClickEvent(QMouseEvent *e) {
	updateOver(e->pos());
	if (_over >= 0 && !_overCircle) {
		openItem(_rows[_over].id);
	}
}

void List::contextMenuEvent(QContextMenuEvent *e) {
	const auto position = (e->reason() == QContextMenuEvent::Mouse)
		? e->pos()
		: QPoint(0, 0);
	const auto index = rowIndexAt(position);
	if (index < 0) {
		return;
	}
	_selected = _rows[index].id;
	update();
	showMenu(_rows[index].id, e->globalPos());
	e->accept();
}

void List::clickCircle(uint64 id) {
	auto &manager = Manager::Instance();
	const auto item = manager.find(id);
	if (!item) {
		return;
	}
	const auto display = DisplayOf(*item);
	if (CanStop(*item)) {
		manager.pause(id);
	} else if (display == Display::Failed) {
		manager.retry(id);
	} else if (CanResume(*item)) {
		manager.resume(id);
	} else if (display == Display::Complete) {
		openItem(id);
	}
}

void List::openItem(uint64 id) {
	const auto item = Manager::Instance().find(id);
	if (!item) {
		return;
	}
	const auto display = DisplayOf(*item);
	if (display == Display::Complete && !item->resultPath.isEmpty()) {
		File::Launch(item->resultPath);
	} else if (display == Display::Missing) {
		_controller->showToast(u"The file was moved or deleted."_q);
	} else if (CanResume(*item)) {
		Manager::Instance().resume(id);
	} else if (display == Display::Failed) {
		ShowPropertiesBox(_controller, id);
	}
}

void List::showMenu(uint64 id, QPoint globalPosition) {
	const auto item = Manager::Instance().find(id);
	if (!item) {
		return;
	}
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = _controller;
	const auto display = DisplayOf(*item);
	const auto path = item->resultPath;
	const auto folder = item->folder;
	const auto url = item->url;
	const auto page = item->pageUrl;
	if (display == Display::Complete) {
		menu->addAction(u"Open"_q, [=] {
			File::Launch(path);
		}, &st::menuIconFile);
		menu->addAction(u"Show in folder"_q, [=] {
			File::ShowInFolder(path);
		}, &st::menuIconShowInFolder);
	} else if (!folder.isEmpty()) {
		menu->addAction(u"Open folder"_q, [=] {
			QDir().mkpath(folder);
			File::Launch(folder);
		}, &st::menuIconShowInFolder);
	}
	if (CanStop(*item)) {
		menu->addAction(u"Pause"_q, [=] {
			Manager::Instance().pause(id);
		}, &st::menuIconCancel);
	}
	if (display == Display::Paused) {
		menu->addAction(u"Resume"_q, [=] {
			Manager::Instance().resume(id);
		}, &st::menuIconDownload);
	} else if (display == Display::Failed || display == Display::Cancelled) {
		menu->addAction(u"Retry"_q, [=] {
			Manager::Instance().retry(id);
		}, &st::menuIconRestore);
	}
	if ((display == Display::Complete || display == Display::Missing)
		&& !url.isEmpty()) {
		menu->addAction(u"Download again"_q, [=] {
			Manager::Instance().redownload(id);
		}, &st::menuIconDownload);
	}
	if (!url.isEmpty()) {
		menu->addAction(u"Copy link"_q, [=] {
			QGuiApplication::clipboard()->setText(url);
			controller->showToast(u"Link copied."_q);
		}, &st::menuIconLink);
	}
	if (display == Display::Complete) {
		menu->addAction(u"Copy file path"_q, [=] {
			QGuiApplication::clipboard()->setText(path);
			controller->showToast(u"File path copied."_q);
		}, &st::menuIconCopy);
	}
	if (!page.isEmpty() || !url.isEmpty()) {
		menu->addAction(u"Open web page"_q, [=] {
			File::OpenUrl(page.isEmpty() ? url : page);
		}, &st::menuIconShare);
	}
	menu->addAction(u"Properties"_q, [=] {
		ShowPropertiesBox(controller, id);
	}, &st::menuIconInfo);
	menu->addSeparator();
	if (CanStop(*item) || display == Display::Paused) {
		menu->addAction(u"Cancel download"_q, [=] {
			Manager::Instance().cancel(id);
		}, &st::menuIconCancel);
	}
	menu->addAction(u"Remove from list"_q, [=] {
		Manager::Instance().remove(id, false);
	}, &st::menuIconRemove);
	if (display == Display::Complete) {
		menu->addAction(u"Delete file"_q, [=] {
			const auto name = QFileInfo(path).fileName();
			controller->show(Ui::MakeConfirmBox({
				.text = u"Delete \"%1\" from the disk? This cannot be "
					"undone."_q.arg(name),
				.confirmed = [=](Fn<void()> close) {
					Manager::Instance().remove(id, true);
					close();
				},
				.confirmText = rpl::single(u"Delete"_q),
				.confirmStyle = &st::attentionBoxButton,
			}));
		}, &st::menuIconDelete);
	}
	menu->popup(globalPosition);
}

Widget::Widget(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: RpWidget(parent)
, _controller(controller)
, _field(
	this,
	st::gbHomeLinkField,
	Ui::InputField::Mode::NoNewlines,
	rpl::single(u"https://"_q))
, _download(this, u"DOWNLOAD"_q, Hud::Button::Kind::Hot, st::gbHomeLinkHeight)
, _batch(this, u"BATCH"_q, Hud::Button::Kind::Plain, st::gbHomeLinkHeight)
, _more(this, u"···"_q, Hud::Button::Kind::Plain, st::gbHomeLinkHeight)
, _tabs(this, st::gbFeedTabs)
, _summary(this, QString(), st::gbDlSummary)
, _scroll(this)
, _monitor(this)
, _empty(this, QString(), st::gbDlEmpty) {
	_download->setClickedCallback([=] { submit(); });
	_batch->setClickedCallback([=] { ShowBatchBox(_controller); });
	_field->submits() | rpl::on_next([=] {
		submit();
	}, _field->lifetime());
	_more->setClickedCallback([=] { showMainMenu(); });

	auto labels = FilterLabels();
	for (auto &label : labels) {
		label = label.toUpper();
	}
	_tabs->setSections(labels);
	_tabs->setActiveSectionFast(0);
	_tabs->sectionActivated() | rpl::on_next([=](int index) {
		_filter = Filter(std::clamp(index, 0, 5));
		applyFilter();
	}, _tabs->lifetime());

	_list = _scroll->setOwnedWidget(object_ptr<List>(this, controller));
	_empty->setAttribute(Qt::WA_TransparentForMouseEvents);

	auto &manager = Manager::Instance();
	manager.listChanges() | rpl::on_next([=] {
		updateSummary();
		updateEmpty();
	}, lifetime());
	manager.itemUpdates() | rpl::on_next([=] {
		updateSummary();
	}, lifetime());
	updateSummary();
	updateEmpty();
}

void Widget::setInnerFocus() {
	_field->setFocusFast();
}

void Widget::submit() {
	const auto text = _field->getLastText().trimmed();
	if (text.isEmpty()) {
		_field->showError();
		return;
	}
	const auto parsed = ParseBatchUrls(text);
	if (parsed.urls.size() > 1) {
		ShowBatchBox(_controller);
		return;
	}
	StartDownload(_controller, parsed.urls.isEmpty()
		? text
		: parsed.urls.front());
	_field->setText(QString());
}

void Widget::showMainMenu() {
	_menu = base::make_unique_q<Ui::PopupMenu>(this, st::popupMenuWithIcons);
	const auto menu = _menu.get();
	const auto controller = _controller;
	menu->addAction(u"Batch download"_q, [=] {
		ShowBatchBox(controller);
	}, &st::menuIconAdd);
	menu->addAction(u"Resume all"_q, [=] {
		Manager::Instance().resumeAll();
	}, &st::menuIconDownload);
	menu->addAction(u"Pause all"_q, [=] {
		Manager::Instance().pauseAll();
	}, &st::menuIconCancel);
	menu->addAction(u"Retry failed"_q, [=] {
		const auto count = Manager::Instance().retryFailed();
		controller->showToast(count
			? u"Retrying %1 failed downloads."_q.arg(count)
			: u"No failed downloads."_q);
	}, &st::menuIconRestore);
	menu->addAction(u"Clean up list"_q, [=] {
		const auto count = Manager::Instance().cleanUp();
		controller->showToast(count
			? u"Removed %1 failed, cancelled or missing items."_q.arg(count)
			: u"Nothing to clean up."_q);
	}, &st::menuIconClear);
	menu->addAction(u"Open download folder"_q, [=] {
		const auto folder = Manager::Instance().settings().downloadDir;
		QDir().mkpath(folder);
		File::Launch(folder);
	}, &st::menuIconShowInFolder);
	menu->addSeparator();
	menu->addAction(u"Downloader settings"_q, [=] {
		ShowSettingsBox(controller);
	}, &st::menuIconSettings);
	menu->popup(QCursor::pos());
}

void Widget::updateSummary() {
	const auto totals = Manager::Instance().totals();
	auto parts = QStringList();
	if (totals.downloading) {
		parts.push_back(u"%1 downloading"_q.arg(totals.downloading));
	}
	if (totals.speed > 0.) {
		parts.push_back(FormatSpeed(totals.speed));
	}
	if (totals.queued) {
		parts.push_back(u"%1 queued"_q.arg(totals.queued));
	}
	if (totals.paused) {
		parts.push_back(u"%1 paused"_q.arg(totals.paused));
	}
	if (totals.failed) {
		parts.push_back(u"%1 failed"_q.arg(totals.failed));
	}
	if (parts.isEmpty() && !Manager::Instance().engineAvailable()) {
		parts.push_back(u"Video engine (yt-dlp) not found: only direct "
			"file links will work. See Downloader settings."_q);
	}
	_summary->setText(parts.join(u" • "_q));
}

void Widget::updateEmpty() {
	if (!_list) {
		return;
	}
	const auto empty = _list->empty();
	_empty->setText((_filter == Filter::All && _list->empty())
		? u"No downloads yet.\nPaste a link above to download a video, "
			"music or any file."_q
		: u"Nothing here."_q);
	_empty->setVisible(empty);
	resizeEvent(nullptr);
}

void Widget::applyFilter() {
	if (_list) {
		_list->setFilter(_filter, QString());
	}
	updateEmpty();
}

void Widget::resizeEvent(QResizeEvent *e) {
	// Prototype: title, the link bar card, then the task list card beside
	// the throughput / engine log panel (1.4 : 1).
	const auto &padding = st::gbHomePadding;
	const auto available = width() - padding.left() - padding.right();
	const auto contentWidth = std::max(
		std::min(available, st::gbHomeMaxWidth),
		0);
	const auto left = (width() - contentWidth) / 2;
	auto top = padding.top() + st::gbHomeTitleHeight + st::gbHomeSubHeight
		+ st::gbHomeSkip;

	const auto pad = st::gbHomeLinkPad;
	const auto skip = st::gbDlFieldSkip;
	_linkCard = QRect(left, top, contentWidth, st::gbHomeLinkHeight + 2 * pad);
	const auto buttons = _download->width() + skip + _batch->width()
		+ skip + _more->width();
	const auto fieldWidth = std::max(contentWidth - 2 * pad - buttons - skip, 0);
	_field->setGeometry(left + pad, top + pad, fieldWidth, st::gbHomeLinkHeight);
	auto x = left + pad + fieldWidth + skip;
	_download->moveToLeft(x, top + pad);
	x += _download->width() + skip;
	_batch->moveToLeft(x, top + pad);
	x += _batch->width() + skip;
	_more->moveToLeft(x, top + pad);
	top += _linkCard.height() + st::gbHomeSkip;

	const auto gap = st::gbHomeSkip;
	const auto split = (contentWidth >= st::gbShellSearchWidth * 2 + gap);
	const auto listWidth = split
		? ((contentWidth - gap) * st::gbHomeSplitRatio / 100)
		: contentWidth;
	const auto bottom = height() - padding.bottom();
	const auto listHeight = split
		? std::max(bottom - top, 0)
		: std::max((bottom - top) * 3 / 5, 0);
	_listCard = QRect(left, top, listWidth, listHeight);

	auto inner = top;
	_tabs->resizeToWidth(listWidth - 2);
	_tabs->moveToLeft(left + 1, inner + 1);
	inner += _tabs->height() + 1;
	_summary->resizeToWidth(listWidth - 2 * st::gbHomeRowPad);
	_summary->moveToLeft(left + st::gbHomeRowPad, inner + 6);
	inner += st::gbDlSummaryHeight + 6;

	_scroll->setGeometry(
		left + 1,
		inner,
		listWidth - 2,
		std::max(top + listHeight - inner - 1, 0));
	if (_list) {
		_list->resizeToWidth(listWidth - 2);
	}
	_empty->resizeToWidth(listWidth - 2);
	_empty->moveToLeft(left + 1, inner + st::gbDlEmptyTop);

	if (split) {
		_monitor->setGeometry(
			left + listWidth + gap,
			top,
			contentWidth - listWidth - gap,
			listHeight);
	} else {
		_monitor->setGeometry(
			left,
			top + listHeight + gap,
			contentWidth,
			std::max(bottom - top - listHeight - gap, 0));
	}
}

void Widget::paintEvent(QPaintEvent *e) {
	auto p = QPainter(this);
	p.fillRect(e->rect(), Hud::Void());

	const auto &padding = st::gbHomePadding;
	const auto left = _linkCard.x();
	auto top = padding.top();
	p.setPen(Hud::Ink());
	auto title = Hud::Tracked(st::gbHomeTitleFont, 0.04);
	Hud::DrawTextIn(p, title, QRect(left, top, width(), st::gbHomeTitleHeight), u"DOWNLOADER"_q, style::al_left);
	top += st::gbHomeTitleHeight;
	p.setPen(Hud::InkDim());
	Hud::DrawTextIn(
		p,
		QFont(st::gbHomeSubFont->f),
		QRect(left, top, width(), st::gbHomeSubHeight),
		u"Paste a link from any site. Video, audio or plain files."_q,
		style::al_left);

	p.fillRect(_linkCard, Hud::Panel());
	Hud::PaintTicks(p, _linkCard, Hud::Line2());

	p.fillRect(_listCard, Hud::Panel());
	p.setPen(Hud::Line());
	p.setBrush(Qt::NoBrush);
	p.drawRect(_listCard.marginsRemoved({ 0, 0, 1, 1 }));
}

} // namespace GB::Downloader
