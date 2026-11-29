/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

#include <QtCore/QJsonObject>

class UserData;

namespace Main {
class Session;
} // namespace Main

namespace GB::Feed {

// Feed users are Telegram users (users.id is the Telegram user id), so the
// Feed shows the same picture and name as Telegram does.

// The Telegram user if this session already knows them.
[[nodiscard]] UserData *TelegramUser(const QJsonObject &user, Main::Session *session);

// Calls `done` with the Telegram user: right away when known, otherwise
// after resolving their @username once. Never called when unresolvable.
void ResolveTelegramUser(
	const QJsonObject &user,
	Main::Session *session,
	Fn<void(not_null<UserData*>)> done);

// Telegram's name when known, else the name our backend has.
[[nodiscard]] QString DisplayName(
	const QJsonObject &user,
	Main::Session *session = nullptr);

} // namespace GB::Feed
