/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/downloader/gb_dl_engine.h"

#include "base/unixtime.h"
#include "gb/downloader/gb_dl_settings.h"
#include "window/window_session_controller.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace GB::Downloader {
namespace {

constexpr auto kUpdateCheckPeriod = 24 * 60 * 60;

struct Tool {
	QString exe; // yt-dlp, deno, ffmpeg
	QString url; // .exe or .zip
	QString sumsUrl; // a file with the SHA-256 (64 hex digits) in it
	QString sumsName; // the line to look for in sumsUrl, empty = any
	QStringList extract; // exe names to take out of the zip
};

[[nodiscard]] std::vector<Tool> Tools() {
	return {
		{
			u"yt-dlp"_q,
			u"https://github.com/yt-dlp/yt-dlp/releases/latest/download/"
				"yt-dlp.exe"_q,
			u"https://github.com/yt-dlp/yt-dlp/releases/latest/download/"
				"SHA2-256SUMS"_q,
			u"yt-dlp.exe"_q,
			{},
		},
		{
			u"deno"_q,
			u"https://github.com/denoland/deno/releases/latest/download/"
				"deno-x86_64-pc-windows-msvc.zip"_q,
			u"https://github.com/denoland/deno/releases/latest/download/"
				"deno-x86_64-pc-windows-msvc.zip.sha256sum"_q,
			QString(),
			{ u"deno.exe"_q },
		},
		{
			u"ffmpeg"_q,
			u"https://www.gyan.dev/ffmpeg/builds/"
				"ffmpeg-release-essentials.zip"_q,
			u"https://www.gyan.dev/ffmpeg/builds/"
				"ffmpeg-release-essentials.zip.sha256"_q,
			QString(),
			{ u"ffmpeg.exe"_q, u"ffprobe.exe"_q },
		},
	};
}

[[nodiscard]] QString ExpectedHash(
		const QByteArray &sums,
		const QString &name) {
	static const auto hex = QRegularExpression(u"\\b([0-9a-fA-F]{64})\\b"_q);
	for (const auto &line : QString::fromUtf8(sums).split('\n')) {
		if (!name.isEmpty() && !line.trimmed().endsWith(name)) {
			continue;
		}
		const auto match = hex.match(line);
		if (match.hasMatch()) {
			return match.captured(1).toLower();
		}
	}
	return QString();
}

[[nodiscard]] QString HashOf(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return QString();
	}
	auto hash = QCryptographicHash(QCryptographicHash::Sha256);
	hash.addData(&file);
	return QString::fromLatin1(hash.result().toHex());
}

[[nodiscard]] bool Missing(const QString &exe) {
	if (exe == u"yt-dlp"_q) {
		return FindYtDlp(LoadSettings()).isEmpty();
	} else if (exe == u"ffmpeg"_q) {
		return FindFfmpeg(LoadSettings()).isEmpty();
	}
	return FindDeno().isEmpty();
}

class Setup final : public QObject {
public:
	Setup() {
		_network = new QNetworkAccessManager(this);
	}

	void run(not_null<Window::SessionController*> controller) {
		if (_running) {
			return;
		}
		_controller = base::make_weak(controller);
		_queue.clear();
		for (const auto &tool : Tools()) {
			if (Missing(tool.exe)) {
				_queue.push_back(tool);
			}
		}
		if (_queue.empty()) {
			updateYtDlp();
			return;
		}
		_running = true;
		auto names = QStringList();
		for (const auto &tool : _queue) {
			names.push_back(tool.exe);
		}
		toast(u"Setting up the downloader (%1). This happens once and runs "
			"in the background."_q.arg(names.join(u", "_q)));
		next();
	}

private:
	void toast(const QString &text) {
		if (const auto controller = _controller.get()) {
			controller->showToast(text, crl::time(5000));
		}
	}

	void next() {
		if (_queue.empty()) {
			_running = false;
			if (_failed.isEmpty()) {
				toast(u"Downloader is ready."_q);
			} else {
				toast(u"Could not set up: %1. GB will try again next "
					"start."_q.arg(_failed.join(u", "_q)));
			}
			_failed.clear();
			return;
		}
		_tool = _queue.front();
		_queue.erase(begin(_queue));
		fetch(_tool.sumsUrl, QString(), [=](QByteArray sums, QString) {
			const auto expected = ExpectedHash(sums, _tool.sumsName);
			if (expected.isEmpty()) {
				fail();
				return;
			}
			QDir().mkpath(EngineFolder());
			const auto temp = EngineFolder()
				+ u"/.download-"_q
				+ _tool.exe
				+ (_tool.extract.isEmpty() ? u".exe"_q : u".zip"_q);
			fetch(_tool.url, temp, [=](QByteArray, QString path) {
				if (HashOf(path) != expected) {
					QFile::remove(path);
					fail();
				} else {
					install(path);
				}
			});
		});
	}

	void fail() {
		_failed.push_back(_tool.exe);
		next();
	}

	void install(const QString &path) {
		const auto folder = EngineFolder();
		if (_tool.extract.isEmpty()) {
			const auto target = folder + '/' + _tool.exe + u".exe"_q;
			QFile::remove(target);
			if (!QFile::rename(path, target)) {
				QFile::remove(path);
				fail();
				return;
			}
			next();
			return;
		}
		// Windows 10+ ships bsdtar, which reads zip files.
		const auto unpack = folder + u"/.unpack-"_q + _tool.exe;
		QDir(unpack).removeRecursively();
		QDir().mkpath(unpack);
		const auto process = new QProcess(this);
		process->setWorkingDirectory(unpack);
		connect(process, &QProcess::finished, this, [=](int code) {
			process->deleteLater();
			QFile::remove(path);
			auto ok = (code == 0);
			for (const auto &name : _tool.extract) {
				auto found = QString();
				auto it = QDirIterator(
					unpack,
					{ name },
					QDir::Files,
					QDirIterator::Subdirectories);
				if (it.hasNext()) {
					found = it.next();
				}
				const auto target = folder + '/' + name;
				QFile::remove(target);
				if (found.isEmpty() || !QFile::rename(found, target)) {
					ok = false;
				}
			}
			QDir(unpack).removeRecursively();
			if (ok) {
				next();
			} else {
				fail();
			}
		});
		process->start(
			qEnvironmentVariable("SystemRoot", u"C:\\Windows"_q)
				+ u"\\System32\\tar.exe"_q,
			{ u"-xf"_q, QDir::toNativeSeparators(path) });
	}

	void fetch(
			const QString &url,
			const QString &toFile,
			Fn<void(QByteArray, QString)> done) {
		auto request = QNetworkRequest(QUrl(url));
		const auto proxy = ActiveProxyUrl(LoadSettings(), request.url());
		if (!SupportsNativeProxy(proxy)) {
			fail();
			return;
		}
		_network->setProxy(NativeProxy(proxy));
		request.setHeader(
			QNetworkRequest::UserAgentHeader,
			u"GB-engine-setup"_q);
		request.setTransferTimeout(60000);
		const auto reply = _network->get(request);
		const auto file = toFile.isEmpty()
			? std::shared_ptr<QFile>()
			: std::make_shared<QFile>(toFile);
		if (file && !file->open(QIODevice::WriteOnly)) {
			reply->abort();
			reply->deleteLater();
			fail();
			return;
		}
		if (file) {
			connect(reply, &QNetworkReply::readyRead, this, [=] {
				file->write(reply->readAll());
			});
		}
		connect(reply, &QNetworkReply::finished, this, [=] {
			reply->deleteLater();
			const auto code = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
			auto data = reply->readAll();
			if (file) {
				file->write(data);
				file->close();
			}
			if (reply->error() != QNetworkReply::NoError || code != 200) {
				if (file) {
					QFile::remove(toFile);
				}
				fail();
				return;
			}
			done(std::move(data), toFile);
		});
	}

	// yt-dlp breaks when sites change, so keep it current. "-U" checks
	// the release signature itself. Only our own copy is updated.
	void updateYtDlp() {
		const auto ytDlp = FindYtDlp(LoadSettings());
		const auto app = QCoreApplication::applicationDirPath();
		const auto ours = QDir::cleanPath(QDir::fromNativeSeparators(ytDlp));
		if (ytDlp.isEmpty()
			|| !(ours.startsWith(QDir::cleanPath(EngineFolder()))
				|| ours.startsWith(QDir::cleanPath(app)))) {
			return;
		}
		const auto stamp = EngineFolder() + u"/yt-dlp-update-check.txt"_q;
		{
			auto file = QFile(stamp);
			if (file.open(QIODevice::ReadOnly)) {
				const auto last = file.readAll().trimmed().toLongLong();
				if (base::unixtime::now() - last < kUpdateCheckPeriod) {
					return;
				}
			}
		}
		QDir().mkpath(EngineFolder());
		{
			auto file = QFile(stamp);
			if (file.open(QIODevice::WriteOnly)) {
				file.write(QByteArray::number(int64(base::unixtime::now())));
			}
		}
		const auto process = new QProcess(this);
		connect(process, &QProcess::finished, process, &QObject::deleteLater);
		const auto proxy = ActiveProxyUrl(LoadSettings(), QUrl(Tools().front().url));
		process->setProcessEnvironment(ProcessEnvironment(proxy));
		process->start(ytDlp, { u"--ignore-config"_q, u"--proxy"_q, proxy, u"-U"_q });
	}

	QNetworkAccessManager *_network = nullptr;
	base::weak_ptr<Window::SessionController> _controller;
	std::vector<Tool> _queue;
	Tool _tool;
	QStringList _failed;
	bool _running = false;

};

} // namespace

void EnsureEngine(not_null<Window::SessionController*> controller) {
	static auto setup = QPointer<Setup>();
	if (!setup) {
		setup = new Setup();
		QObject::connect(
			QCoreApplication::instance(),
			&QCoreApplication::aboutToQuit,
			setup,
			&QObject::deleteLater);
	}
	setup->run(controller);
}

} // namespace GB::Downloader
