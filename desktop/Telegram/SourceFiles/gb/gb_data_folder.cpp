/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/gb_data_folder.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStandardPaths>

namespace GB {
namespace {

[[nodiscard]] bool HasLogin(const QString &tdata) {
	return QFile::exists(tdata + u"/key_datas"_q)
		|| QFile::exists(tdata + u"/key_data0"_q)
		|| QFile::exists(tdata + u"/key_data1"_q);
}

[[nodiscard]] bool CopyFolder(const QString &from, const QString &to) {
	if (!QDir().mkpath(to)) {
		return false;
	}
	const auto list = QDir(from).entryInfoList(
		QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
	for (const auto &info : list) {
		const auto target = to + '/' + info.fileName();
		const auto good = info.isDir()
			? CopyFolder(info.filePath(), target)
			: QFile::copy(info.filePath(), target);
		if (!good) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] QString FreeName(const QString &base) {
	auto result = base;
	for (auto i = 1; QFileInfo::exists(result); ++i) {
		result = base + QString::number(i);
	}
	return result;
}

// One login must never be used from two folders at once: Telegram ends the
// session then. So the old folder is renamed away before it is copied, which
// also proves that no running copy of the app is using it.
[[nodiscard]] bool MoveLogin(const QString &from, const QString &to) {
	if (QFileInfo::exists(to)
		&& !QDir().rename(to, FreeName(to + u"-before"_q))) {
		return false;
	}
	const auto moved = FreeName(from + u"-moved"_q);
	if (!QDir().rename(from, moved)) {
		return false;
	} else if (QDir().rename(moved, to)) {
		return true;
	}
	const auto part = FreeName(to + u"-part"_q); // Another drive.
	if (CopyFolder(moved, part) && QDir().rename(part, to)) {
		return true;
	}
	QDir(part).removeRecursively();
	QDir().rename(moved, from);
	return false;
}

} // namespace

QString PrepareDataFolder(const QString &exeDir) {
	const auto local = QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation);
	if (local.isEmpty()) {
		return exeDir;
	}
	const auto folder = local + u"/GB/client/"_q;
	if (!QDir().mkpath(folder)) {
		return exeDir;
	}
	const auto current = folder + u"tdata"_q;
	const auto old = exeDir + u"tdata"_q;
	if (!HasLogin(current)
		&& HasLogin(old)
		&& !MoveLogin(old, current)) {
		return exeDir;
	}
	return folder;
}

} // namespace GB
