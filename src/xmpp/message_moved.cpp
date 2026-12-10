// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "message_moved.hh"

#include <charconv>

namespace xmpp {

namespace {

[[nodiscard]] std::optional<std::string> jid_from_xmpp_uri(std::string_view uri)
{
    // Strip whitespace, require the xmpp: scheme, drop ?query/#fragment
    // and any /resource, then percent-decode.
    while (!uri.empty() && (uri.front() == ' ' || uri.front() == '\t'))
        uri.remove_prefix(1);
    while (!uri.empty() && (uri.back() == ' ' || uri.back() == '\t'))
        uri.remove_suffix(1);
    if (!uri.starts_with("xmpp:"))
        return std::nullopt;
    uri.remove_prefix(5);
    if (const auto cut = uri.find_first_of("?#"); cut != std::string_view::npos)
        uri = uri.substr(0, cut);
    if (const auto slash = uri.find('/'); slash != std::string_view::npos)
        uri = uri.substr(0, slash);

    std::string out;
    out.reserve(uri.size());
    for (size_t i = 0; i < uri.size(); ++i)
    {
        if (uri[i] == '%' && i + 2 < uri.size())
        {
            unsigned int byte = 0;
            const auto [end, ec] = std::from_chars(
                uri.data() + i + 1, uri.data() + i + 3, byte, 16);
            if (ec == std::errc{} && end == uri.data() + i + 3 && byte != 0)
            {
                out.push_back(static_cast<char>(byte));
                i += 2;
                continue;
            }
        }
        out.push_back(uri[i]);
    }
    const auto at = out.find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= out.size())
        return std::nullopt;
    return out;
}

}  // namespace

std::optional<std::string> moved_new_jid_from_statement(StanzaView iq)
{
    if (!iq.valid())
        return std::nullopt;
    const StanzaView pubsub = iq.child("pubsub");
    if (!pubsub.valid())
        return std::nullopt;
    const StanzaView items = pubsub.child("items");
    if (!items.valid())
        return std::nullopt;
    const StanzaView item = items.child("item");
    if (!item.valid())
        return std::nullopt;
    const StanzaView moved = item.child("moved", k_moved_ns);
    if (!moved.valid())
        return std::nullopt;
    const StanzaView new_jid = moved.child("new-jid");
    if (!new_jid.valid())
        return std::nullopt;
    std::string text = new_jid.text();
    if (text.empty())
        return std::nullopt;
    return text;
}

std::optional<std::string> moved_new_jid_from_gone(StanzaView iq)
{
    if (!iq.valid())
        return std::nullopt;
    const StanzaView error = iq.child("error");
    if (!error.valid())
        return std::nullopt;
    const StanzaView gone = error.child("gone");
    if (!gone.valid())
        return std::nullopt;
    return jid_from_xmpp_uri(gone.text());
}

}  // namespace xmpp
