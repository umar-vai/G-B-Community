/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/shell/gb_engine_log.h"

#include "base/timer.h"

#include <QtCore/QFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QRegularExpression>
#include <QtCore/QTime>

namespace GB::EngineLog {
namespace {

constexpr auto kKeep = 300;
constexpr auto kReadChunk = 64 * 1024;

struct State {
	std::deque<Line> lines;
	rpl::event_stream<> updates;
	int watchers = 0;
	std::unique_ptr<base::Timer> p2pdTimer;
	qint64 p2pdOffset = -1;
	QByteArray p2pdPartial;
};

State &Get() {
	static auto state = State();
	return state;
}

[[nodiscard]] QString P2pdLogPath() {
	// Same folder as the Transfers engine (%LocalAppData%\GB\p2pd).
	return QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation) + u"/GB/p2pd/p2pd.log"_q;
}

[[nodiscard]] Level P2pdLevel(const QString &line) {
	const auto lower = line.toLower();
	if (lower.contains(u"error"_q)
		|| lower.contains(u"fail"_q)
		|| lower.contains(u"retry"_q)
		|| lower.contains(u"relay"_q)) {
		return Level::Warning;
	} else if (lower.contains(u"direct"_q)
		|| lower.contains(u"completed"_q)
		|| lower.contains(u"sha256 ok"_q)
		|| lower.contains(u"verified"_q)) {
		return Level::Good;
	}
	return Level::Normal;
}

void ReadP2pd() {
	auto &state = Get();
	auto file = QFile(P2pdLogPath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto size = file.size();
	if (state.p2pdOffset < 0 || size < state.p2pdOffset) {
		// First look (or the engine restarted with a new log): show only
		// the last few lines, not the whole history.
		state.p2pdOffset = std::max<qint64>(0, size - 2048);
		state.p2pdPartial.clear();
	}
	if (size == state.p2pdOffset) {
		return;
	}
	file.seek(state.p2pdOffset);
	const auto chunk = file.read(std::min<qint64>(size - state.p2pdOffset, kReadChunk));
	state.p2pdOffset += chunk.size();
	state.p2pdPartial += chunk;
	auto newline = state.p2pdPartial.indexOf('\n');
	while (newline >= 0) {
		auto line = QString::fromUtf8(state.p2pdPartial.left(newline)).trimmed();
		state.p2pdPartial.remove(0, newline + 1);
		// Go's log prefix "2026/11/28 21:03:04 " is replaced by our clock.
		static const auto stamp = QRegularExpression(
			u"^(\\d{4}/\\d{2}/\\d{2} )?\\d{2}:\\d{2}:\\d{2}(\\.\\d+)? "_q);
		line.remove(stamp);
		if (!line.isEmpty()) {
			Push(u"[p2pd] "_q + line, P2pdLevel(line));
		}
		newline = state.p2pdPartial.indexOf('\n');
	}
	if (state.p2pdPartial.size() > kReadChunk) {
		state.p2pdPartial.clear();
	}
}

} // namespace

void Push(QString text, Level level) {
	auto &state = Get();
	state.lines.push_back({
		.at = QTime::currentTime(),
		.text = std::move(text),
		.level = level,
	});
	while (state.lines.size() > kKeep) {
		state.lines.pop_front();
	}
	state.updates.fire({});
}

void PushYtDlp(const QString &line) {
	if (line.isEmpty() || line.startsWith(u"GB"_q)) {
		return;
	}
	const auto lower = line.toLower();
	const auto level = (line.startsWith(u"[Merger]"_q)
		|| line.startsWith(u"[ExtractAudio]"_q)
		|| line.startsWith(u"[ffmpeg]"_q)
		|| line.startsWith(u"[VideoConvertor]"_q)
		|| line.startsWith(u"[FixupM"_q))
		? Level::Highlight
		: (line.startsWith(u"[info]"_q) || line.startsWith(u"[download] Destination"_q))
		? Level::Highlight
		: (lower.contains(u"error"_q) || lower.contains(u"warning"_q)
			|| lower.contains(u"retry"_q))
		? Level::Warning
		: (lower.contains(u"has already been downloaded"_q)
			|| lower.contains(u"deleting original file"_q))
		? Level::Good
		: Level::Normal;
	// ffmpeg works under yt-dlp's post-processors: label those lines so.
	const auto ffmpeg = line.startsWith(u"[Merger]"_q)
		|| line.startsWith(u"[ExtractAudio]"_q)
		|| line.startsWith(u"[VideoConvertor]"_q)
		|| line.startsWith(u"[Fixup"_q);
	Push(ffmpeg ? (u"[ffmpeg] "_q + line) : line, level);
}

const std::deque<Line> &Lines() {
	return Get().lines;
}

rpl::producer<> Updates() {
	return Get().updates.events();
}

rpl::lifetime WatchP2pd() {
	auto &state = Get();
	if (!state.watchers++) {
		state.p2pdTimer = std::make_unique<base::Timer>([] { ReadP2pd(); });
		state.p2pdTimer->callEach(crl::time(1000));
		ReadP2pd();
	}
	auto result = rpl::lifetime();
	result.add([] {
		auto &state = Get();
		if (!--state.watchers) {
			state.p2pdTimer = nullptr;
		}
	});
	return result;
}

} // namespace GB::EngineLog
