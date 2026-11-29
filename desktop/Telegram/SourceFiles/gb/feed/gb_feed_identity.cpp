/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#include "gb/feed/gb_feed_identity.h"

#include "apiwrap.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "main/main_session.h"

namespace GB::Feed {
namespace {

struct Resolving {
	std::vector<Fn<void(not_null<UserData*>)>> callbacks;
};

// Per session: usernames being resolved and the ones Telegram refused.
struct ResolveState {
	base::flat_map<QString, Resolving> pending;
	base::flat_set<QString> failed;
};

[[nodiscard]] ResolveState &StateFor(not_null<Main::Session*> session) {
	static auto states = base::flat_map<uint64, ResolveState>();
	return states[session->userId().bare];
}

[[nodiscard]] uint64 IdOf(const QJsonObject &user) {
	return uint64(user.value(u"id"_q).toVariant().toLongLong());
}

} // namespace

UserData *TelegramUser(const QJsonObject &user, Main::Session *session) {
	const auto id = IdOf(user);
	if (!session || !id) {
		return nullptr;
	}
	return session->data().userLoaded(UserId(id));
}

void ResolveTelegramUser(
		const QJsonObject &user,
		Main::Session *session,
		Fn<void(not_null<UserData*>)> done) {
	if (const auto known = TelegramUser(user, session)) {
		done(known);
		return;
	}
	const auto id = IdOf(user);
	const auto username = user.value(u"username"_q).toString().toLower();
	if (!session || !id || username.isEmpty()) {
		return;
	}
	auto &state = StateFor(session);
	if (state.failed.contains(username)) {
		return;
	}
	auto &resolving = state.pending[username];
	resolving.callbacks.push_back(std::move(done));
	if (resolving.callbacks.size() > 1) {
		return; // Already asked Telegram.
	}
	const auto finish = [=](UserData *result) {
		auto &state = StateFor(session);
		const auto i = state.pending.find(username);
		if (i == end(state.pending)) {
			return;
		}
		auto callbacks = std::move(i->second.callbacks);
		state.pending.erase(i);
		if (!result) {
			state.failed.emplace(username);
			return;
		}
		for (const auto &callback : callbacks) {
			callback(result);
		}
	};
	session->api().request(MTPcontacts_ResolveUsername(
		MTP_flags(0),
		MTP_string(username),
		MTP_string()
	)).done([=](const MTPcontacts_ResolvedPeer &result) {
		result.match([&](const MTPDcontacts_resolvedPeer &data) {
			session->data().processUsers(data.vusers());
			session->data().processChats(data.vchats());
		});
		// The @username must still belong to the same Telegram account.
		finish(session->data().userLoaded(UserId(id)));
	}).fail([=] {
		finish(nullptr);
	}).send();
}

QString DisplayName(const QJsonObject &user, Main::Session *session) {
	if (const auto known = TelegramUser(user, session)) {
		const auto name = known->name();
		if (!name.isEmpty()) {
			return name;
		}
	}
	const auto name = user.value(u"name"_q).toString();
	if (!name.isEmpty()) {
		return name;
	}
	const auto username = user.value(u"username"_q).toString();
	return username.isEmpty() ? u"GB user"_q : ('@' + username);
}

} // namespace GB::Feed
