// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "message_retract.hh"

#include <fmt/core.h>
#include <weechat/weechat-plugin.h>

#include "plugin.hh"
#include "weechat/runtime_port.hh"
#include "xmpp/message_correct.hh"
#include "xmpp/message_fasten.hh"
#include "xmpp/node.hh"

namespace xmpp {

std::optional<MessageRetraction> parse_message_retraction(StanzaView msg)
{
    std::string target_id;
    if (const StanzaView retract = msg.child("retract", k_message_retract_ns);
        retract.valid())
    {
        if (retract.child("moderated", k_message_moderate_ns).valid())
            return std::nullopt;
        target_id = retract.attr_string("id");
    }
    else if (auto fastened = parse_fastened_payload(msg);
             fastened && fastened->payload.name() == "retract"
             && fastened->payload.xmlns().value_or("") == k_message_retract_ns)
    {
        // XEP-0422 fastened form: target comes from <apply-to id>.
        target_id = fastened->target_id;
        if (target_id.empty())
            target_id = fastened->payload.attr_string("id");
    }
    else
        return std::nullopt;

    if (target_id.empty())
        return std::nullopt;

    MessageRetraction retraction;
    retraction.target_id = target_id;
    return retraction;
}

std::optional<ModeratedRetraction> parse_moderated_retraction(StanzaView msg)
{
    const StanzaView retract = msg.child("retract", k_message_retract_ns);
    if (retract.valid())
    {
        const StanzaView moderated = retract.child("moderated", k_message_moderate_ns);
        if (!moderated.valid())
            return std::nullopt;

        const std::string target_id = retract.attr_string("id");
        if (target_id.empty())
            return std::nullopt;

        ModeratedRetraction moderation;
        moderation.target_id = target_id;

        const std::string reason = moderated.child("reason").text();
        if (!reason.empty())
            moderation.reason = reason;

        return moderation;
    }

    // XEP-0422/0425 direct form: <moderate> fastened via <apply-to>
    // (client-to-client, before any server transform to <retract>).
    if (auto fastened = parse_fastened_payload(msg);
        fastened && fastened->payload.name() == "moderate"
        && fastened->payload.xmlns().value_or("") == k_message_moderate_ns
        && !fastened->target_id.empty())
    {
        ModeratedRetraction moderation;
        moderation.target_id = fastened->target_id;
        const std::string reason = fastened->payload.child("reason").text();
        if (!reason.empty())
            moderation.reason = reason;
        return moderation;
    }
    return std::nullopt;
}

std::optional<VoiceRequestForm> parse_voice_request_form(StanzaView msg)
{
    const StanzaView x = msg.child("x", "jabber:x:data");
    if (!x.valid())
        return std::nullopt;

    VoiceRequestForm out;
    bool is_request_form = false;
    bool has_allow_field = false;
    for (const StanzaView field : x)
    {
        if (field.name() != "field")
            continue;
        const std::string var = field.attr_string("var");
        const StanzaView value_el = field.child("value");
        const std::string value = value_el.valid() ? value_el.text() : std::string{};
        if (var == "FORM_TYPE"
            && value == "http://jabber.org/protocol/muc#request")
            is_request_form = true;
        else if (var == "muc#request_allow")
            has_allow_field = true;
        else if (var == "muc#jid")
            out.jid = value;
        else if (var == "muc#roomnick")
            out.roomnick = value;
    }
    if (!is_request_form || !has_allow_field)
        return std::nullopt;
    return out;
}

std::optional<RegistrationRequestForm> parse_registration_request_form(StanzaView msg)
{
    const StanzaView x = msg.child("x", "jabber:x:data");
    if (!x.valid())
        return std::nullopt;

    RegistrationRequestForm out;
    bool is_register_form = false;
    bool has_allow_field = false;
    for (const StanzaView field : x)
    {
        if (field.name() != "field")
            continue;
        const std::string var = field.attr_string("var");
        const StanzaView value_el = field.child("value");
        const std::string value = value_el.valid() ? value_el.text() : std::string{};
        if (var == "FORM_TYPE"
            && value == "http://jabber.org/protocol/muc#register")
            is_register_form = true;
        else if (var == "muc#register_allow")
            has_allow_field = true;
        else if (var == "muc#register_first")
            out.first = value;
        else if (var == "muc#register_last")
            out.last = value;
        else if (var == "muc#register_roomnick")
            out.roomnick = value;
        else if (var == "muc#register_email")
            out.email = value;
    }
    if (!is_register_form || !has_allow_field)
        return std::nullopt;
    return out;
}

bool should_accept_moderation_from_sender(
    std::string_view from_bare,
    std::string_view channel_id)
{
    return !from_bare.empty() && from_bare == channel_id;
}

std::optional<std::string> parse_retraction_occupant_id(StanzaView msg)
{
    const StanzaView occupant = msg.child("occupant-id", k_occupant_id_ns);
    if (!occupant.valid())
        return std::nullopt;

    const std::string id = occupant.attr_string("id");
    if (id.empty())
        return std::nullopt;
    return id;
}

std::string retraction_sender_key(
    std::string_view from_full,
    std::string_view from_bare,
    bool is_muc_channel)
{
    return message_correction_sender_key(from_full, from_bare, is_muc_channel);
}

std::string format_retraction_tombstone()
{
    return fmt::format("{}[Message deleted]{}",
                       weechat::RuntimePort::default_runtime().color("darkgray"),
                       weechat::RuntimePort::default_runtime().color("resetcolor"));
}

std::string format_moderation_tombstone(std::optional<std::string_view> reason)
{
    if (reason && !reason->empty())
    {
        return fmt::format("{}[Message moderated: {}]{}",
                           weechat::RuntimePort::default_runtime().color("darkgray"),
                           *reason,
                           weechat::RuntimePort::default_runtime().color("resetcolor"));
    }
    return fmt::format("{}[Message moderated by room moderator]{}",
                       weechat::RuntimePort::default_runtime().color("darkgray"),
                       weechat::RuntimePort::default_runtime().color("resetcolor"));
}

}  // namespace xmpp