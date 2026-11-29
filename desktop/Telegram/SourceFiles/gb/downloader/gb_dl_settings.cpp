/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/downloader/gb_dl_settings.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QSaveFile>
#include <QtCore/QRegularExpression>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkProxy>

namespace GB::Downloader {
namespace {

[[nodiscard]] QString SettingsFile() {
	return DataPath() + u"/settings.json"_q;
}

[[nodiscard]] QString SubtitlesKey(Subtitles value) {
	switch (value) {
	case Subtitles::Sidecar: return u"sidecar"_q;
	case Subtitles::Embed: return u"embed"_q;
	case Subtitles::Off: break;
	}
	return u"off"_q;
}

[[nodiscard]] Subtitles SubtitlesFromKey(const QString &key) {
	return (key == u"sidecar"_q)
		? Subtitles::Sidecar
		: (key == u"embed"_q)
		? Subtitles::Embed
		: Subtitles::Off;
}

[[nodiscard]] QString FindExecutable(
		const QString &configured,
		const QString &name) {
	if (!configured.isEmpty() && QFileInfo(configured).isFile()) {
		return QDir::toNativeSeparators(configured);
	}
	const auto exe = name + u".exe"_q;
	const auto appDir = QCoreApplication::applicationDirPath();
	for (const auto &candidate : {
		appDir + u"/engine/"_q + exe,
		appDir + '/' + exe,
		EngineFolder() + '/' + exe,
	}) {
		if (QFileInfo(candidate).isFile()) {
			return QDir::toNativeSeparators(candidate);
		}
	}
	const auto found = QStandardPaths::findExecutable(name);
	return found.isEmpty() ? QString() : QDir::toNativeSeparators(found);
}

[[nodiscard]] QString NormalizeProxy(QString raw, bool socks) {
	raw = raw.trimmed();
	if (raw.isEmpty()) {
		return QString();
	}
	if (!raw.contains(u"://"_q)) {
		raw = (socks ? u"socks5://"_q : u"http://"_q) + raw;
	}
	const auto url = QUrl(raw);
	const auto scheme = url.scheme();
	if (!url.isValid() || url.host().isEmpty() || url.port() == 0
		|| (scheme != u"http"_q && scheme != u"https"_q
			&& scheme != u"socks5"_q && scheme != u"socks5h"_q)) {
		return QString();
	}
	return url.scheme()
		+ u"://"_q
		+ url.authority(QUrl::FullyEncoded);
}

[[nodiscard]] bool BypassProxy(const QUrl &url) {
	const auto host = url.host().toLower();
	const auto address = QHostAddress(host);
	if (host == u"localhost"_q || address.isLoopback()) {
		return true;
	}
	const auto rules = qEnvironmentVariable("no_proxy", qEnvironmentVariable("NO_PROXY"));
	for (auto rule : rules.split(',')) {
		rule = rule.trimmed().toLower();
		if (rule == u"*"_q) {
			return true;
		} else if (rule.contains('/') && !address.isNull()) {
			const auto subnet = QHostAddress::parseSubnet(rule);
			if (subnet.second >= 0 && address.isInSubnet(subnet)) {
				return true;
			}
			continue;
		}
		if (rule.startsWith(u"*."_q)) {
			rule.remove(0, 1);
		}
		if (rule.startsWith('.')) {
			rule.remove(0, 1);
		}
		const auto authority = QUrl(u"http://"_q + rule);
		const auto domain = authority.host();
		if (!domain.isEmpty()
			&& (authority.port() < 0
				|| authority.port() == url.port(url.scheme() == u"https"_q ? 443 : 80))
			&& (host == domain || host.endsWith('.' + domain))) {
			return true;
		}
	}
	return false;
}

} // namespace

QString DataPath() {
	const auto base = QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation);
	const auto result = base + u"/GB/downloader"_q;
	QDir().mkpath(result);
	return result;
}

QString EngineFolder() {
	const auto base = QStandardPaths::writableLocation(
		QStandardPaths::GenericDataLocation);
	return base + u"/GB/engine"_q;
}

QString DefaultDownloadDir() {
	const auto downloads = QStandardPaths::writableLocation(
		QStandardPaths::DownloadLocation);
	return QDir::toNativeSeparators(
		(downloads.isEmpty() ? QDir::homePath() : downloads) + u"/GB"_q);
}

Settings LoadSettings() {
	auto result = Settings();
	result.downloadDir = DefaultDownloadDir();
	auto file = QFile(SettingsFile());
	if (!file.open(QIODevice::ReadOnly)) {
		return result;
	}
	const auto object = QJsonDocument::fromJson(file.readAll()).object();
	const auto text = [&](const char *key, QString &value) {
		const auto i = object.find(QString::fromLatin1(key));
		if (i != object.end() && i->isString()) {
			value = i->toString();
		}
	};
	const auto flag = [&](const char *key, bool &value) {
		const auto i = object.find(QString::fromLatin1(key));
		if (i != object.end() && i->isBool()) {
			value = i->toBool();
		}
	};
	text("download_dir", result.downloadDir);
	if (result.downloadDir.trimmed().isEmpty()) {
		result.downloadDir = DefaultDownloadDir();
	}
	result.defaultMode = ModeFromKey(
		object.value(u"default_mode"_q).toString());
	if (result.defaultMode == Mode::File) {
		result.defaultMode = Mode::Video;
	}
	text("video_quality", result.videoQuality);
	if (!VideoQualities().contains(result.videoQuality)) {
		result.videoQuality = u"720p"_q;
	}
	text("audio_format", result.audioFormat);
	if (!AudioFormats().contains(result.audioFormat)) {
		result.audioFormat = u"MP3"_q;
	}
	text("audio_quality", result.audioBitrate);
	if (!AudioBitrates().contains(result.audioBitrate)) {
		result.audioBitrate = u"192"_q;
	}
	result.maxConcurrent = std::clamp(
		object.value(u"max_concurrent_downloads"_q).toInt(6),
		1,
		10);
	flag("skip_existing", result.skipExisting);
	flag("organize_by_site", result.organizeBySite);
	flag("fast_mode", result.fastMode);
	flag("embed_metadata", result.embedMetadata);
	flag("embed_thumbnail", result.embedThumbnail);
	flag("catch_browser_downloads", result.catchBrowserDownloads);
	flag("confirm_browser_downloads", result.confirmBrowserDownloads);
	flag("use_system_proxy", result.useSystemProxy);
	result.subtitles = SubtitlesFromKey(
		object.value(u"subtitles"_q).toString());
	text("subtitle_langs", result.subtitleLangs);
	text("cookies_file", result.cookiesFile);
	text("cookies_browser", result.cookiesBrowser);
	text("folder_rules", result.folderRules);
	text("yt_dlp_path", result.ytDlpPath);
	text("ffmpeg_path", result.ffmpegPath);
	const auto dirs = object.value(u"capture_dirs"_q).toObject();
	for (auto i = dirs.begin(); i != dirs.end(); ++i) {
		const auto folder = i.value().toString().trimmed();
		if (!i.key().isEmpty() && !folder.isEmpty()) {
			result.captureDirs.emplace(i.key(), folder);
		}
	}
	text("capture_last_dir", result.captureLastDir);
	return result;
}

void SaveSettings(const Settings &settings) {
	auto object = QJsonObject();
	object.insert(u"download_dir"_q, settings.downloadDir);
	object.insert(u"default_mode"_q, ModeKey(settings.defaultMode));
	object.insert(u"video_quality"_q, settings.videoQuality);
	object.insert(u"audio_format"_q, settings.audioFormat);
	object.insert(u"audio_quality"_q, settings.audioBitrate);
	object.insert(u"max_concurrent_downloads"_q, settings.maxConcurrent);
	object.insert(u"skip_existing"_q, settings.skipExisting);
	object.insert(u"organize_by_site"_q, settings.organizeBySite);
	object.insert(u"fast_mode"_q, settings.fastMode);
	object.insert(u"embed_metadata"_q, settings.embedMetadata);
	object.insert(u"embed_thumbnail"_q, settings.embedThumbnail);
	object.insert(
		u"catch_browser_downloads"_q,
		settings.catchBrowserDownloads);
	object.insert(
		u"confirm_browser_downloads"_q,
		settings.confirmBrowserDownloads);
	object.insert(u"use_system_proxy"_q, settings.useSystemProxy);
	object.insert(u"subtitles"_q, SubtitlesKey(settings.subtitles));
	object.insert(u"subtitle_langs"_q, settings.subtitleLangs);
	object.insert(u"cookies_file"_q, settings.cookiesFile);
	object.insert(u"cookies_browser"_q, settings.cookiesBrowser);
	object.insert(u"folder_rules"_q, settings.folderRules);
	object.insert(u"yt_dlp_path"_q, settings.ytDlpPath);
	object.insert(u"ffmpeg_path"_q, settings.ffmpegPath);
	auto dirs = QJsonObject();
	for (const auto &[key, folder] : settings.captureDirs) {
		dirs.insert(key, folder);
	}
	object.insert(u"capture_dirs"_q, dirs);
	object.insert(u"capture_last_dir"_q, settings.captureLastDir);
	auto file = QSaveFile(SettingsFile());
	if (file.open(QIODevice::WriteOnly)) {
		file.write(QJsonDocument(object).toJson(QJsonDocument::Indented));
		file.commit();
	}
}

QStringList SubtitleOptions() {
	return { u"Off"_q, u"Sidecar file"_q, u"Embed in video"_q };
}

QStringList CookieBrowserOptions() {
	return { u"None"_q, u"Firefox"_q, u"Chrome"_q, u"Edge"_q, u"Brave"_q };
}

QString FindYtDlp(const Settings &settings) {
	return FindExecutable(settings.ytDlpPath, u"yt-dlp"_q);
}

QString FindFfmpeg(const Settings &settings) {
	return FindExecutable(settings.ffmpegPath, u"ffmpeg"_q);
}

QString FindDeno() {
	return FindExecutable(QString(), u"deno"_q);
}

QString ActiveProxyUrl(const Settings &settings, const QUrl &url) {
	if (!settings.useSystemProxy || BypassProxy(url)) {
		return {};
	}
	const auto https = url.scheme() == u"https"_q;
	for (const auto key : {
			https ? "https_proxy" : "http_proxy",
			https ? "HTTPS_PROXY" : "HTTP_PROXY",
			"http_proxy", "HTTP_PROXY", "all_proxy", "ALL_PROXY" }) {
		const auto normalized = NormalizeProxy(
			qEnvironmentVariable(key),
			QByteArray(key).toLower().startsWith("all"));
		if (!normalized.isEmpty()) {
			return normalized;
		}
	}
	for (const auto &proxy : QNetworkProxyFactory::systemProxyForQuery(
			QNetworkProxyQuery(url))) {
		if (proxy.type() == QNetworkProxy::NoProxy) {
			break;
		}
		const auto socks = (proxy.type() == QNetworkProxy::Socks5Proxy);
		if (!socks && proxy.type() != QNetworkProxy::HttpProxy
			&& proxy.type() != QNetworkProxy::HttpCachingProxy) {
			continue;
		}
		auto address = QUrl();
		address.setScheme(socks ? u"socks5h"_q : u"http"_q);
		address.setHost(proxy.hostName());
		address.setPort(proxy.port());
		if (!proxy.user().isEmpty() || !proxy.password().isEmpty()) {
			address.setUserName(proxy.user());
			address.setPassword(proxy.password());
		}
		return address.toString(QUrl::FullyEncoded);
	}
	return {};
}

bool SupportsNativeProxy(const QString &proxy) {
	return !proxy.startsWith(u"https://"_q);
}

QNetworkProxy NativeProxy(const QString &proxy) {
	if (proxy.isEmpty()) {
		return QNetworkProxy(QNetworkProxy::NoProxy);
	}
	const auto address = QUrl(proxy);
	const auto socks = address.scheme().startsWith(u"socks"_q);
	auto result = QNetworkProxy(
		socks ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy,
		address.host(),
		uint16(address.port(socks ? 1080 : 80)),
		address.userName(),
		address.password());
	if (address.scheme() == u"socks5"_q) {
		result.setCapabilities(result.capabilities() & ~QNetworkProxy::HostNameLookupCapability);
	}
	return result;
}

QString ProxyLabel(const QString &proxy) {
	return proxy.isEmpty() ? u"Direct"_q : QUrl(proxy).toString(QUrl::RemoveUserInfo);
}

QString RedactNetworkText(const QString &text) {
	static const auto webUrl = QRegularExpression(
		u"(?:https?|socks5h?)://[^\\s<>\"']+"_q,
		QRegularExpression::CaseInsensitiveOption);
	auto result = QString();
	auto offset = qsizetype(0);
	auto matches = webUrl.globalMatch(text);
	while (matches.hasNext()) {
		const auto match = matches.next();
		const auto url = QUrl(match.captured());
		result += text.mid(offset, match.capturedStart() - offset);
		result += url.isValid() ? url.toString(
			QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment
				| QUrl::RemovePath) : u"[URL]"_q;
		offset = match.capturedEnd();
	}
	return result + text.mid(offset);
}

QProcessEnvironment ProcessEnvironment(const QString &proxy) {
	auto result = QProcessEnvironment::systemEnvironment();
	for (const auto key : {
			u"http_proxy"_q, u"HTTP_PROXY"_q,
			u"https_proxy"_q, u"HTTPS_PROXY"_q,
			u"all_proxy"_q, u"ALL_PROXY"_q,
			u"no_proxy"_q, u"NO_PROXY"_q }) {
		result.remove(key);
	}
	if (!proxy.isEmpty()) {
		result.insert(u"http_proxy"_q, proxy);
		result.insert(u"https_proxy"_q, proxy);
		result.insert(u"all_proxy"_q, proxy);
	}
	result.insert(u"PYTHONIOENCODING"_q, u"utf-8"_q);
	result.insert(u"PYTHONUTF8"_q, u"1"_q);
	return result;
}

QString MissingDrive(const QString &folder) {
	const auto path = QDir::toNativeSeparators(folder.trimmed());
	auto root = QString();
	if (path.size() >= 2 && path[1] == ':' && path[0].isLetter()) {
		root = path.left(2);
	} else if (path.startsWith(u"\\\\"_q)) {
		const auto parts = path.mid(2).split('\\', Qt::SkipEmptyParts);
		if (parts.size() >= 2) {
			root = u"\\\\"_q + parts[0] + '\\' + parts[1];
		}
	}
	if (root.isEmpty() || QFileInfo(root + '\\').isDir()) {
		return QString();
	}
	return root.toUpper();
}

AvailableFolder AvailableFolderFor(const QString &folder) {
	const auto drive = MissingDrive(folder);
	if (drive.isEmpty()) {
		return { .folder = folder };
	}
	return {
		.folder = DefaultDownloadDir(),
		.note = u"%1 not found - using Downloads"_q.arg(drive),
	};
}

Target ResolveTarget(
		const Settings &settings,
		const QString &url,
		const QString &quality) {
	auto result = Target{
		.folder = settings.downloadDir,
		.quality = quality,
	};
	const auto rule = MatchRule(url, ParseRules(settings.folderRules));
	if (rule) {
		if (!rule->folder.isEmpty()) {
			result.folder = rule->folder;
		}
		if (!rule->quality.isEmpty()) {
			result.quality = rule->quality;
		}
		return result;
	}
	if (settings.organizeBySite) {
		auto label = PlatformName(url);
		label = SafeFilename(label, QString());
		if (!label.isEmpty()) {
			result.folder = QDir(settings.downloadDir).filePath(label);
		}
	}
	result.folder = QDir::toNativeSeparators(result.folder);
	return result;
}

} // namespace GB::Downloader
