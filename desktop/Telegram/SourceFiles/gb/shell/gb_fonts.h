/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace GB {

// Adds the "GnB Uplink" fonts shipped in Resources/gb/fonts (all SIL OFL
// 1.1): Chakra Petch for headings and the logo, IBM Plex Sans for text,
// IBM Plex Mono for labels, numbers and logs. Must run before the style
// manager starts, so the families resolve when gb.style fonts are made.
void RegisterFonts();

} // namespace GB
