// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "message_fasten.hh"

namespace xmpp {

namespace {
inline constexpr std::string_view k_fasten_ns = "urn:xmpp:fasten:0";
}  // namespace

std::optional<FastenedPayload> parse_fastened_payload(StanzaView msg)
{
    if (!msg.valid())
        return std::nullopt;
    const StanzaView apply_to = msg.child("apply-to", k_fasten_ns);
    if (!apply_to.valid())
        return std::nullopt;

    FastenedPayload out;
    out.target_id = apply_to.attr_string("id");
    for (const StanzaView child : apply_to)
    {
        if (!child.is_text())
        {
            out.payload = child;
            break;
        }
    }
    if (!out.payload.valid())
        return std::nullopt;
    return out;
}

}  // namespace xmpp
