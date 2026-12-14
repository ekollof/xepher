// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "muc_join.hh"

#include <ranges>

#include <fmt/core.h>

#include "account.hh"
#include "channel.hh"
#include "weechat/ui_port.hh"
#include "xmpp/iq_bookmarks.hh"
#include "xmpp/node.hh"
#include "xmpp/stanza.hh"
#include "xmpp/sticker_pack_uri.hh"
#include "xmpp/xep-0045.inl"

namespace xmpp {

std::string muc_presence_jid(const std::string_view room_bare,
                             const std::string_view bookmark_nick,
                             const std::string_view account_nick,
                             const std::string_view account_jid)
{
    const ::jid parsed(nullptr, std::string(room_bare));
    std::string effective_nick;
    if (!bookmark_nick.empty())
        effective_nick = std::string(bookmark_nick);
    else if (!account_nick.empty())
        effective_nick = std::string(account_nick);
    else
        effective_nick = ::jid(nullptr, std::string(account_jid)).local;

    return fmt::format("{}@{}/{}", parsed.local, parsed.domain, effective_nick);
}

int muc_join_history_maxstanzas(const weechat::account &account,
                                std::string_view room_bare)
{
    const std::string service = ::jid(nullptr, std::string(room_bare)).domain;
    if (service.empty())
        return 0;
    const auto caps = account.gather_server_capabilities();
    for (const auto &component : caps.components)
    {
        if (component.jid != service)
            continue;
        const bool has_mam = std::ranges::contains(component.features,
                                                   "urn:xmpp:mam:2");
        return has_mam ? 0 : 50;
    }
    return 0; // not discovered yet — assume MAM-first (no duplicates)
}

void send_muc_join_presence(weechat::account &account,
                            const std::string_view pres_jid,
                            const std::string_view room_password,
                            const muc_history_prefs &history)
{
    auto join_pres = stanza::presence().to(pres_jid).from(account.jid());
    muc_history_prefs prefs = history;
    if (prefs.maxstanzas < 0)
        prefs.maxstanzas = muc_join_history_maxstanzas(account, pres_jid);
    static_cast<stanza::xep0045::presence &>(join_pres).muc_join(
        room_password, prefs);
    account.connection.send(join_pres.build(account.context).get());

    const ::jid parsed(nullptr, std::string(pres_jid));
    if (!parsed.bare.empty() && !parsed.resource.empty())
    {
        if (auto ch_it = account.channels.find(parsed.bare);
            ch_it != account.channels.end())
            ch_it->second.set_self_nick(parsed.resource);
    }
}

void rejoin_open_mucs(weechat::account &account, const std::string_view reason)
{
    const std::string account_nick(account.nickname());
    const std::string account_jid(account.jid());
    const std::string reason_str(reason.empty() ? "reconnect" : reason);

    for (auto &[room_jid, ch] : account.channels)
    {
        if (ch.type != weechat::channel::chat_type::MUC || !ch.buffer)
            continue;
        if (is_biboumi_gateway_room(room_jid))
            continue;

        // Prefer the nick we last used in this room (own_nick, which also
        // falls back to the bookmark/account nick) so a nickname-conflict
        // suffix is kept and a lingering ghost cannot bounce us back.
        const std::string pres_jid = muc_presence_jid(
            room_jid, ch.own_nick(), account_nick, account_jid);

        // Reset join flood filter so history/occupants refresh like a real join.
        ch.joining = true;
        ch.join_conflict_retries = 0;
        ch.rejoin_suppress_catchup = false;
        weechat::UiPort::for_buffer(account.buffer)->printf_network(
            fmt::format("Re-joining MUC after {}: {}", reason_str, room_jid));
        send_muc_join_presence(account, pres_jid);
    }
}

weechat::channel *join_muc_room(weechat::account &account,
                                std::string_view room_bare,
                                std::string_view pres_jid,
                                std::string_view room_password,
                                const muc_history_prefs &history)
{
    const std::string room(room_bare);
    auto [it_ch, inserted] = account.channels.try_emplace(
        room, account, weechat::channel::chat_type::MUC, room, room);
    auto &ch = it_ch->second;
    if (inserted)
        account.load_pgp_keys();

    // Treat as a fresh join so smart-filter/MAM paths refresh occupancy.
    ch.joining = true;
    ch.join_conflict_retries = 0;
    ch.join_password = std::string(room_password);
    ch.revert_nick.clear();
    ch.pending_nick.clear();
    ch.probe_nick.clear();
    ch.rejoin_suppress_catchup = false;
    send_muc_join_presence(account, pres_jid, room_password, history);
    return &ch;
}

std::string reserved_nick_from_disco(StanzaView query)
{
    if (!query.valid())
        return {};
    const StanzaView identity = query.child("identity");
    if (!identity.valid())
        return {};
    return identity.attr_string("name");
}

std::optional<muc_action_uri> parse_muc_action_uri(std::string_view uri)
{
    constexpr std::string_view k_scheme = "xmpp:";
    if (!uri.starts_with(k_scheme))
        return std::nullopt;

    const std::size_t qmark = uri.find('?', k_scheme.size());
    if (qmark == std::string_view::npos)
        return std::nullopt;

    auto decoded_jid = percent_decode(uri.substr(k_scheme.size(), qmark - k_scheme.size()));
    if (!decoded_jid || decoded_jid->empty())
        return std::nullopt;
    // A resource, if present, does not identify the room.
    if (const std::size_t slash = decoded_jid->find('/'); slash != std::string::npos)
        decoded_jid->resize(slash);
    const std::size_t at = decoded_jid->find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= decoded_jid->size())
        return std::nullopt;

    std::optional<muc_action_uri::action> kind;
    std::string password;
    std::vector<std::string> invitees;
    const std::string_view query = uri.substr(qmark + 1);
    for (auto token_r : query | std::views::split(';'))
    {
        const std::string token(token_r.begin(), token_r.end());
        if (token.empty())
            continue;
        const std::size_t eq = token.find('=');
        if (eq == std::string::npos)
        {
            // Bare action name: ?join / ?invite (§16.7 examples).
            if (token == "join")
                kind = muc_action_uri::action::join;
            else if (token == "invite")
                kind = muc_action_uri::action::invite;
            else
                return std::nullopt;
            continue;
        }
        const std::string key = token.substr(0, eq);
        auto value = percent_decode(std::string_view(token).substr(eq + 1));
        if (!value)
            return std::nullopt;
        if (key == "action")
        {
            if (*value == "join")
                kind = muc_action_uri::action::join;
            else if (*value == "invite")
                kind = muc_action_uri::action::invite;
            else
                return std::nullopt;
        }
        else if (key == "password")
            password = std::move(*value);
        else if (key == "jid")
        {
            // Invitee bare JIDs only; drop any resource.
            if (const std::size_t slash = value->find('/'); slash != std::string::npos)
                value->resize(slash);
            if (!value->contains('@'))
                return std::nullopt;
            invitees.push_back(std::move(*value));
        }
        // Unknown keys are ignored (XEP-0147 extensibility).
    }

    if (!kind)
        return std::nullopt;
    if (*kind == muc_action_uri::action::invite)
    {
        if (invitees.empty())
            return std::nullopt;
    }
    else
    {
        invitees.clear();
    }

    return muc_action_uri{*kind, std::move(*decoded_jid),
                          std::move(password), std::move(invitees)};
}

}  // namespace xmpp