/*
This file is part of GB, a fork of Telegram Desktop.

For license and copyright information please follow this link:
https://github.com/telegramdesktop/tdesktop/blob/master/LEGAL
*/
#pragma once

namespace HistoryView {
class Element;
class Media;
} // namespace HistoryView

namespace GB::Transfers {

[[nodiscard]] bool IsChatOffer(const QString &text);
[[nodiscard]] std::unique_ptr<HistoryView::Media> CreateChatOfferCard(
	not_null<HistoryView::Element*> parent);

} // namespace GB::Transfers
