/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QTime>
#include <deque>

namespace GB::EngineLog {

// The live ENGINE LOG of the Home page: real output lines of the engines
// (yt-dlp with its ffmpeg post-processing, the HTTP downloader, p2pd).
// Kept in memory only, the last few hundred lines.

enum class Level : uchar {
	Normal,
	Highlight, // white: what is being worked on
	Good,      // green: finished, verified, direct path
	Warning,   // amber: retries, reconnects, errors
};

struct Line {
	QTime at;
	QString text;
	Level level = Level::Normal;
};

void Push(QString text, Level level = Level::Normal);

// yt-dlp's own lines ("[youtube] ...", "[Merger] ...") get a level from
// their tag; GB's internal marker lines are skipped.
void PushYtDlp(const QString &line);

[[nodiscard]] const std::deque<Line> &Lines();
[[nodiscard]] rpl::producer<> Updates();

// While at least one view watches, new lines of p2pd.log are read once a
// second and pushed as "[p2pd] ...". Returns the watch's lifetime.
[[nodiscard]] rpl::lifetime WatchP2pd();

} // namespace GB::EngineLog
