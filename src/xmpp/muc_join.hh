// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <string>
#include <string_view>

#include "test_export.hh"
#include "xmpp/stanza_view.hh"

namespace weechat {
class account;
class channel;
}

namespace xmpp {

// Full MUC presence JID (room@conf/nick) for join/self-ping.
// bookmark_nick wins when non-empty; else account_nick; else localpart of account_jid.
[[nodiscard]] XMPP_TEST_EXPORT std::string muc_presence_jid(
    std::string_view room_bare,
    std::string_view bookmark_nick,
    std::string_view account_nick,
    std::string_view account_jid);

// XEP-0045 §7.2.14: history preference for join presence. Returns 50 when
// cached disco positively knows the room's conference service lacks MAM
// (so server history is the only source); 0 otherwise (unknown or MAM
// advertised — MAM catch-up is the sole history source, no duplicates).
[[nodiscard]] XMPP_TEST_EXPORT int
muc_join_history_maxstanzas(const weechat::account &account,
                            std::string_view room_bare);

// XEP-0045 §7.1: send directed join presence to pres_jid (room@conf/nick).
void send_muc_join_presence(weechat::account &account,
                            std::string_view pres_jid,
                            std::string_view room_password = {});

// Re-send join presence for every open MUC buffer (skips biboumi gateways).
// Call after any reconnect — SM resume and full reconnect both drop MUC
// occupancy independently of the c2s session. reason is for the network log line.
void rejoin_open_mucs(weechat::account &account, std::string_view reason);

// Ensure the room channel exists, reset join state, and send join presence.
// Returns the channel (room buffer may be created but not yet switched to).
[[nodiscard]] weechat::channel *join_muc_room(weechat::account &account,
                                              std::string_view room_bare,
                                              std::string_view pres_jid,
                                              std::string_view room_password = {});

// XEP-0045 §7.12: reserved nickname from a disco#info result
// (<identity name='…'>), empty when the room returned none.
[[nodiscard]] XMPP_TEST_EXPORT std::string
reserved_nick_from_disco(StanzaView query);

}  // namespace xmpp