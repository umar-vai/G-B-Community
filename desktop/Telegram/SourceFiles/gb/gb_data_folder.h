/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QString>

namespace GB {

// The sign in lives in %LocalAppData%/GB/client/tdata, whatever folder the
// program itself is in: a new version, a new zip or a reinstall never asks
// to log in again. A login made by an older build (tdata beside the exe) is
// moved there once. Returns the folder with a trailing slash.
[[nodiscard]] QString PrepareDataFolder(const QString &exeDir);

} // namespace GB
