/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_hud.h"

#include "data/data_peer.h"
#include "ui/painter.h"
#include "ui/userpic_view.h"
#include "styles/style_gb.h"
#include "styles/style_widgets.h"
#include "styles/style_window.h"

#include <QtGui/QFontMetricsF>

namespace GB::Hud {
namespace {

[[nodiscard]] QColor WithAlpha(QColor color, double alpha) {
	color.setAlphaF(alpha);
	return color;
}

} // namespace

QFont Tracked(const style::font &font, double em) {
	auto result = QFont(font->f);
	result.setLetterSpacing(
		QFont::AbsoluteSpacing,
		em * font->f.pixelSize());
	return result;
}

int TextWidth(const QFont &font, const QString &text) {
	return int(std::ceil(QFontMetricsF(font).horizontalAdvance(text)));
}

void DrawText(
		QPainter &p,
		const QFont &font,
		int x,
		int baseline,
		const QString &text) {
	p.setFont(font);
	p.drawText(QPoint(x, baseline), text);
}

void DrawTextIn(
		QPainter &p,
		const QFont &font,
		QRect rect,
		const QString &text,
		style::align align) {
	const auto metrics = QFontMetricsF(font);
	const auto width = TextWidth(font, text);
	const auto x = (align & Qt::AlignRight)
		? (rect.x() + rect.width() - width)
		: (align & Qt::AlignHCenter)
		? (rect.x() + (rect.width() - width) / 2)
		: rect.x();
	const auto baseline = rect.y()
		+ (rect.height() - metrics.height()) / 2.
		+ metrics.ascent();
	p.setFont(font);
	p.drawText(QPointF(x, baseline), text);
}

void PaintTicks(QPainter &p, QRect rect, const QColor &color) {
	const auto t = st::gbHudTick;
	const auto line = std::max(1, style::ConvertScale(1));
	const auto l = rect.x(), top = rect.y();
	const auto r = rect.x() + rect.width(), b = rect.y() + rect.height();
	p.fillRect(l, top, t, line, color);
	p.fillRect(l, top, line, t, color);
	p.fillRect(r - t, top, t, line, color);
	p.fillRect(r - line, top, line, t, color);
	p.fillRect(l, b - line, t, line, color);
	p.fillRect(l, b - t, line, t, color);
	p.fillRect(r - t, b - line, t, line, color);
	p.fillRect(r - line, b - t, line, t, color);
}

void PaintBadge(QPainter &p, QPoint topRight, int count, int height) {
	if (count <= 0) {
		return;
	}
	const auto text = (count > 99) ? u"99+"_q : QString::number(count);
	const auto font = Tracked(st::gbShellBadgeFont, 0.);
	const auto width = std::max(height, TextWidth(font, text) + 6);
	const auto rect = QRect(topRight.x() - width, topRight.y(), width, height);
	p.fillRect(rect, Signal());
	p.setPen(QColor(255, 255, 255));
	DrawTextIn(p, font, rect, text, style::al_center);
}

void PaintInitials(QPainter &p, QRect rect, const QString &name) {
	p.fillRect(rect, Panel2());
	// The prototype's scan pattern: a faint line every 3 px.
	auto line = Ink();
	line.setAlphaF(0.05);
	for (auto y = rect.y(); y < rect.y() + rect.height(); y += 3) {
		p.fillRect(rect.x(), y, rect.width(), 1, line);
	}
	p.setPen(Line2());
	p.setBrush(Qt::NoBrush);
	p.drawRect(rect.marginsRemoved({ 0, 0, 1, 1 }));
	auto initials = QString();
	for (const auto &word : name.split(' ', Qt::SkipEmptyParts)) {
		initials += word.at(0).toUpper();
		if (initials.size() == 2) {
			break;
		}
	}
	auto font = QFont(st::gbShellDisplay->f);
	font.setPixelSize(std::max(rect.height() * 13 / 40, 8));
	font.setLetterSpacing(QFont::AbsoluteSpacing, font.pixelSize() * 0.04);
	p.setPen(Ink());
	DrawTextIn(p, font, rect, initials, style::al_center);
}

void PaintSquareUserpic(
		QPainter &p,
		not_null<PeerData*> peer,
		Ui::PeerUserpicView &view,
		QRect rect) {
	const auto image = peer->userpicCloudImage(view);
	if (!image || image->isNull()) {
		PaintInitials(p, rect, peer->name());
		return;
	}
	auto hq = PainterHighQualityEnabler(p);
	const auto side = std::min(image->width(), image->height());
	const auto source = QRect(
		(image->width() - side) / 2,
		(image->height() - side) / 2,
		side,
		side);
	p.drawImage(rect, *image, source);
	p.setPen(Line2());
	p.setBrush(Qt::NoBrush);
	p.drawRect(rect.marginsRemoved({ 0, 0, 1, 1 }));
}

QColor Void() {
	return st::sideBarBg->c;
}

QColor Panel() {
	return st::windowBg->c;
}

QColor Panel2() {
	return st::windowBgOver->c;
}

QColor Line() {
	return WithAlpha(st::windowFg->c, 0.11);
}

QColor Line2() {
	return WithAlpha(st::windowFg->c, 0.26);
}

QColor Ink() {
	return st::windowFg->c;
}

QColor InkDim() {
	return st::windowSubTextFg->c;
}

QColor InkFaint() {
	return st::sideBarTextFg->c;
}

QColor Signal() {
	return st::sideBarBadgeBg->c;
}

QColor Ok() {
	return st::dialogsOnlineBadgeFg->c;
}

QColor Warn() {
	return QColor(0xff, 0xc8, 0x61);
}

} // namespace GB::Hud
