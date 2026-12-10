// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "message_correct.hh"

#include <fmt/core.h>

#include "xmpp/message_fasten.hh"
#include "xmpp/node.hh"

namespace xmpp {

bool stanza_has_message_correction(StanzaView msg)
{
    return msg.child("replace", k_message_correct_ns).valid()
        || (parse_fastened_payload(msg).has_value()
            && parse_fastened_payload(msg)->payload.name() == "replace");
}

std::optional<MessageCorrection> parse_message_correction(StanzaView msg)
{
    StanzaView replace = msg.child("replace", k_message_correct_ns);
    std::string target_id;
    if (replace.valid())
    {
        target_id = replace.attr_string("id");
    }
    else if (auto fastened = parse_fastened_payload(msg);
             fastened && fastened->payload.name() == "replace"
             && fastened->payload.xmlns().value_or("") == k_message_correct_ns)
    {
        // XEP-0422 fastened form: target comes from <apply-to id>.
        replace = fastened->payload;
        target_id = fastened->target_id;
        if (target_id.empty())
            target_id = replace.attr_string("id");
    }
    else
        return std::nullopt;

    if (target_id.empty())
        return std::nullopt;

    MessageCorrection correction;
    correction.target_id = target_id;
    return correction;
}

std::string message_correction_sender_key(
    std::string_view from_full,
    std::string_view from_bare,
    bool is_muc_channel)
{
    if (!is_muc_channel)
        return std::string(from_bare);

    const std::string resource = ::jid(nullptr, std::string(from_full).c_str()).resource;
    return resource.empty() ? std::string(from_bare) : resource;
}

std::string format_message_correction_text(std::string_view corrected_body)
{
    return fmt::format("📝 {}", corrected_body);
}

}  // namespace xmpp