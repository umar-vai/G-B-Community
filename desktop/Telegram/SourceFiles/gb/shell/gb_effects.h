/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace Ui {
class RpWidget;
} // namespace Ui

namespace GB::Effects {

// Display modes of the "GnB Uplink" design, picked in the status bar.
// NORMAL and CRT are drawn by the overlay; NVG and FLIR are palettes.
enum class Mode : uchar {
	Normal,
	Crt,
	Nvg,
	Flir,
};

[[nodiscard]] Mode CurrentMode();
[[nodiscard]] rpl::producer<Mode> ModeValue();
void SetMode(Mode mode);
[[nodiscard]] QString ModeName(Mode mode);

// "Effects off": no scanlines, vignette or sweep. Off by default on PCs
// with fewer than four logical cores. Saved in %LocalAppData%\GB\ui.json.
[[nodiscard]] bool Enabled();
[[nodiscard]] rpl::producer<bool> EnabledValue();
void SetEnabled(bool enabled);

// A transparent widget over the whole window body that never takes the
// mouse: scanlines, corner vignette and a faint light band that runs from
// top to bottom every 7 seconds. The band only moves while the window is
// visible and active, at a low frame rate, so an idle window costs
// nothing.
[[nodiscard]] not_null<Ui::RpWidget*> CreateOverlay(
	not_null<QWidget*> parent);

} // namespace GB::Effects
