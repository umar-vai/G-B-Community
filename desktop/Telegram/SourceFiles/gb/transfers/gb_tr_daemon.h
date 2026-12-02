/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QObject>

class QProcess;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace GB::Transfers {

inline constexpr auto kInvitePrefix = "gb://transfer/";

// What a gb://transfer/ link says about the offered file.
struct InviteInfo {
	QString link;
	QString id;
	QString token;
	QString name;
	int64 size = 0;
	bool lanOnly = false;
	bool reverse = false;
};
[[nodiscard]] std::optional<InviteInfo> ParseInvite(const QString &text);

struct ReceiveRow {
	QString id;
	QString name;
	QString state; // queued, running, waiting, paused, completed, failed
	QString error;
	QString route; // lan, internet, direct while running
	QString dir;
	QString finalPath;
	QString inviteId;
	QString inviteTokenHash;
	int64 size = 0;
	int64 received = 0;
	float64 progress = 0.;
	float64 speed = 0.;
	float64 eta = 0.;
};

struct SendRow {
	QString id;
	QString name;
	QString path;
	QString invite;
	int64 size = 0;
	int64 served = 0;
	float64 speed = 0.;
};

// An incoming offer the user has not answered yet ("Later").
struct PendingRow {
	QString link;
	QString from;
	TimeId date = 0;
};

enum class EngineState : uchar {
	Missing,  // p2pd.exe not found
	Starting,
	Running,
	Failed,
};

// Windows Firewall rules for p2pd.exe (TCP 38492 for same Wi-Fi, UDP 41642
// for direct internet paths), checked with "p2pd firewall check".
enum class FirewallState : uchar {
	Unknown,
	Ok,
	Missing,
	Fixing,
};

struct Status {
	EngineState engine = EngineState::Starting;
	FirewallState firewall = FirewallState::Unknown;
	QString firewallProblem;
	QString engineError;
	QStringList lanAddrs;
	int lanPort = 0;
	bool lanFirewallOpen = false;
	bool directFirewallOpen = false;
	bool directInternet = false;
	bool routerMapped = false;
	QString downloadDir;
};

// Runs GB's transfer engine (p2pd.exe) next to the app and talks to its
// local API. One per process; created on first use, stopped on quit.
class Daemon final : public QObject {
public:
	static Daemon &Instance();

	struct MapPeer {
		uint64 account = 0;
		uint64 user = 0;
		QString inviteId;
		bool sending = false;
	};
	void trackMapPeer(MapPeer peer);
	[[nodiscard]] const std::vector<MapPeer> &mapPeers() const { return _mapPeers; }

	void ensureStarted();
	void restart();

	[[nodiscard]] const Status &status() const {
		return _status;
	}
	[[nodiscard]] const std::vector<ReceiveRow> &receiving() const {
		return _receiving;
	}
	[[nodiscard]] const std::vector<SendRow> &sending() const {
		return _sending;
	}
	[[nodiscard]] const std::vector<PendingRow> &pending() const {
		return _pending;
	}
	[[nodiscard]] rpl::producer<> updates() const {
		return _updates.events();
	}

	// While a Transfers page is visible, poll every second.
	void setWatching(bool watching);

	// Re-reads the firewall rules (fast, no admin rights needed).
	FirewallState checkFirewall();
	// True once per install: the first-run "allow in firewall" question
	// has not been answered yet and the rules are missing.
	[[nodiscard]] bool shouldAskFirewall();
	void setFirewallAsked();
	// Runs "p2pd firewall add", which shows Windows' admin (UAC) prompt.
	void fixFirewall(bool direct, Fn<void(bool ok, QString error)> done);

	void createOffer(
		const QString &path,
		Fn<void(SendRow)> done,
		Fn<void(QString)> fail);
	void deleteOffer(const QString &id);
	void receive(
		const QString &link,
		const QString &dir,
		Fn<void()> done,
		Fn<void(QString)> fail,
		Fn<void(QString)> signal = nullptr);
	void connectReverse(const QString &signal);
	void mapRouter(Fn<void()> done, Fn<void(QString)> fail);
	void pause(const QString &id);
	void resume(const QString &id);
	void remove(const QString &id, bool deleteFile);

	// Incoming offers from chats.
	[[nodiscard]] bool wasHandled(const InviteInfo &info) const;
	void markHandled(const InviteInfo &info);
	void addPending(const QString &link, const QString &from, TimeId date);
	void removePending(const QString &link);
	[[nodiscard]] bool isReceiving(const InviteInfo &info) const;
	[[nodiscard]] const ReceiveRow *receiveRow(const InviteInfo &info) const;

private:
	Daemon();
	~Daemon();

	void stop();
	void tryConnect(int attempt);
	void startProcess();
	void poll();
	void schedulePoll();
	void request(
		const QByteArray &verb,
		const QString &path,
		const QByteArray &body,
		Fn<void(QByteArray)> done,
		Fn<void(QString)> fail);
	void applyStatus(const QByteArray &data);
	void applyReceiving(const QByteArray &data);
	void applySending(const QByteArray &data);
	void loadSettings();
	void saveSettings();
	void notify();

	std::unique_ptr<QNetworkAccessManager> _network;
	std::unique_ptr<QTimer> _timer;
	QProcess *_process = nullptr;
	QString _addr;
	QString _key;
	Status _status;
	std::vector<ReceiveRow> _receiving;
	std::vector<SendRow> _sending;
	std::vector<PendingRow> _pending;
	std::vector<MapPeer> _mapPeers;
	base::flat_map<QString, std::pair<int64, crl::time>> _servedSamples;
	QStringList _handled;
	bool _firewallAsked = false;
	bool _started = false;
	bool _polling = false;
	bool _pollAgain = false;
	int _watching = 0;
	rpl::event_stream<> _updates;

};

[[nodiscard]] QString FormatRoute(const QString &route);

} // namespace GB::Transfers
