// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "iq_disco.hh"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace xmpp {

namespace {

[[nodiscard]] bool attr_iequals(std::string_view a, std::string_view b)
{
    return a.size() == b.size()
        && std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
            return std::tolower(x) == std::tolower(y);
        });
}

}  // namespace

bool is_adhoc_commands_disco_node(const std::string_view node)
{
    return node == "http://jabber.org/protocol/commands";
}

bool is_channel_search_item_open(const std::string_view open_raw)
{
    return open_raw.empty()
        || attr_iequals(open_raw, "true")
        || open_raw == "1";
}

std::string normalize_channel_search_service_type(const std::string_view service_type)
{
    if (service_type == "xep-0045")
        return "muc";
    if (service_type == "xep-0369")
        return "mix";
    return std::string(service_type);
}

std::string join_bracketed_meta(const std::vector<std::string> &parts)
{
    if (parts.empty())
        return {};

    std::string out = "[";
    bool first = true;
    std::ranges::for_each(parts, [&](const std::string &part) {
        if (!first)
            out += ", ";
        first = false;
        out += part;
    });
    out += "]";
    return out;
}

std::vector<std::string> disco_feature_vars(const StanzaView query)
{
    std::vector<std::string> features;
    if (!query.valid())
        return features;

    for (const StanzaView feature : query)
    {
        if (feature.name() != "feature")
            continue;
        const std::string var = feature.attr_string("var");
        if (!var.empty())
            features.push_back(var);
    }
    return features;
}

stanza::spec build_channel_search_submit_form(StanzaView x_form,
                                              std::string_view keywords)
{
    auto submit_form = stanza::xep0004::form("submit")
        .add_hidden("FORM_TYPE", "urn:xmpp:channel-search:0:search-params");
    bool saw_any_field = false;
    if (x_form.valid())
    {
        for (const StanzaView field_el : x_form)
        {
            if (field_el.name() != "field")
                continue;
            saw_any_field = true;
            const std::string var = field_el.attr_string("var");
            if (var == "FORM_TYPE" || var.empty())
                continue;
            std::vector<std::string> values;
            for (const StanzaView v : field_el)
                if (v.name() == "value")
                    values.push_back(v.text());

            const bool is_sin = var == "sinname" || var == "sindescription"
                || var == "sinaddress" || var == "sinaddr";
            if (var == "q" && !keywords.empty())
                values = {std::string(keywords)};
            else if (is_sin && !keywords.empty())
                values = {"true"};
            else if (var == "types"
                     && !std::ranges::contains(values, std::string{"xep-0045"}))
                values = {"xep-0045"};

            stanza::xep0004::field out_field(var);
            const std::string ftype = field_el.attr_string("type");
            if (!ftype.empty())
                out_field.type(ftype);
            for (const auto &val : values)
                out_field.value(val);
            submit_form.add_field(out_field);
        }
    }
    if (!saw_any_field)
    {
        if (!keywords.empty())
        {
            stanza::xep0004::field q_field("q");
            q_field.type("text-single").value(keywords);
            submit_form.add_field(q_field);
            for (const char *sin_var : {"sinname", "sindescription", "sinaddress"})
            {
                stanza::xep0004::field sin_field(sin_var);
                sin_field.type("boolean").value("true");
                submit_form.add_field(sin_field);
            }
        }
        stanza::xep0004::field key_field("key");
        key_field.type("list-single")
            .value("{urn:xmpp:channel-search:0:order}address");
        submit_form.add_field(key_field);
        stanza::xep0004::field types_field("types");
        types_field.type("list-multi").value("xep-0045");
        submit_form.add_field(types_field);
    }
    return submit_form;
}

}  // namespace xmpp