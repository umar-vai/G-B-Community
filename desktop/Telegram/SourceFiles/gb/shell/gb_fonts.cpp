/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_fonts.h"

#include <QtCore/QDir>
#include <QtGui/QFontDatabase>

namespace GB {

void RegisterFonts() {
	static auto done = false;
	if (done) {
		return;
	}
	done = true;
	for (const auto &file : QDir(u":/gb/fonts/"_q).entryInfoList(QDir::Files)) {
		const auto id = QFontDatabase::addApplicationFont(file.filePath());
		if (id < 0) {
			LOG(("GB Fonts: could not add '%1'.").arg(file.filePath()));
		} else {
			LOG(("GB Fonts: '%1' -> %2").arg(
				file.fileName(),
				QFontDatabase::applicationFontFamilies(id).join(u", "_q)));
		}
	}
}

} // namespace GB
