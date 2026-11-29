/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include "ui/style/style_core_font.h"

class PeerData;

namespace Ui {
struct PeerUserpicView;
} // namespace Ui

namespace GB::Hud {

// Painting helpers shared by the "GnB Uplink" frame (gb/shell) and pages:
// tracked mono labels, corner ticks, square badges.

// A copy of the font with letter spacing in em (the prototype's
// `letter-spacing: .14em`).
[[nodiscard]] QFont Tracked(const style::font &font, double em);
[[nodiscard]] int TextWidth(const QFont &font, const QString &text);

// Draws text with its baseline at `baseline`.
void DrawText(
	QPainter &p,
	const QFont &font,
	int x,
	int baseline,
	const QString &text);

// Text vertically centred in `rect`, aligned left, right or centre.
void DrawTextIn(
	QPainter &p,
	const QFont &font,
	QRect rect,
	const QString &text,
	style::align align);

// The ten-pixel corner ticks that mark a panel as an instrument.
void PaintTicks(QPainter &p, QRect rect, const QColor &color);

// A red square badge with a count in it (rail, header buttons).
void PaintBadge(QPainter &p, QPoint topRight, int count, int height);

// Uplink avatars are squares: the photo cropped square, or the initials on
// a scan-line panel when there is no photo.
void PaintSquareUserpic(
	QPainter &p,
	not_null<PeerData*> peer,
	Ui::PeerUserpicView &view,
	QRect rect);
void PaintInitials(QPainter &p, QRect rect, const QString &name);

// Colors of the design (taken from the palette, so themes still apply).
[[nodiscard]] QColor Void();     // page background
[[nodiscard]] QColor Panel();    // panels and cards
[[nodiscard]] QColor Panel2();   // avatars, raised bits
[[nodiscard]] QColor Line();     // 11% ink hairlines
[[nodiscard]] QColor Line2();    // 26% ink hairlines
[[nodiscard]] QColor Ink();      // main text
[[nodiscard]] QColor InkDim();   // secondary text
[[nodiscard]] QColor InkFaint(); // labels
[[nodiscard]] QColor Signal();   // the one red accent
[[nodiscard]] QColor Ok();       // green states
[[nodiscard]] QColor Warn();     // amber states

} // namespace GB::Hud
