// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <array>
#include <ranges>
#include <string_view>

#include "xmpp/notify_settings.hh"

namespace xmpp {

    namespace {
        constexpr std::array<std::string_view, 3> kLevels{
            "always", "on-mention", "never"};

        bool is_level(std::string_view name)
        {
            return std::ranges::contains(kLevels, name);
        }

        std::string serialize_stanza(xmpp_ctx_t *ctx, const StanzaView &view)
        {
            if (!ctx || !view.valid())
                return {};
            char *buf = nullptr;
            size_t len = 0;
            xmpp_stanza_to_text(view.raw(), &buf, &len);
            std::string out(buf ? buf : "");
            if (buf)
                xmpp_free(ctx, buf);
            return out;
        }
    } // namespace

    std::vector<notify_element>
    parse_notify_elements(const StanzaView &notify_el, xmpp_ctx_t *ctx)
    {
        std::vector<notify_element> out;
        if (!notify_el.valid())
            return out;

        for (const auto &ch : notify_el)
        {
            if (!is_level(ch.name()))
                continue;
            notify_element el;
            el.level = std::string(ch.name());
            el.category = ch.attr_string("identity-category");
            el.type = ch.attr_string("identity-type");
            if (const StanzaView advanced = ch.child("advanced");
                advanced.valid())
                el.advanced_xml = serialize_stanza(ctx, advanced);
            out.push_back(std::move(el));
        }
        return out;
    }

    std::optional<std::string>
    effective_notify_setting(const std::vector<notify_element> &elements,
                             std::string_view category, std::string_view type)
    {
        auto find_tier = [&](auto pred) -> std::optional<std::string> {
            for (const auto &el : elements)
            {
                if (pred(el))
                    return el.level;
            }
            return std::nullopt;
        };
        if (auto exact = find_tier([&](const notify_element &el) {
                return el.category == category && el.type == type;
            }))
            return exact;
        if (auto cat = find_tier([&](const notify_element &el) {
                return el.category == category && el.type.empty();
            }))
            return cat;
        return find_tier(
            [](const notify_element &el) { return el.category.empty(); });
    }

    stanza::spec make_notify_spec(xmpp_ctx_t *ctx,
                                  const std::vector<notify_element> &elements,
                                  std::string_view fallback_level)
    {
        struct element_spec : stanza::spec {
            element_spec(const notify_element &el, xmpp_ctx_t *c)
                : spec(el.level)
            {
                if (!el.category.empty())
                    attr("identity-category", el.category);
                if (!el.type.empty())
                    attr("identity-type", el.type);
                if (c && !el.advanced_xml.empty())
                {
                    if (xmpp_stanza_t *raw =
                            xmpp_stanza_new_from_string(c, el.advanced_xml.c_str()))
                        child(std::shared_ptr<xmpp_stanza_t>{raw,
                                                             &xmpp_stanza_release});
                }
            }
        };
        struct notify_spec : stanza::spec {
            notify_spec() : spec("notify")
            {
                xmlns<urn::xmpp::notification_settings::_1>();
            }
        };

        notify_spec spec;
        if (elements.empty())
        {
            if (!fallback_level.empty())
            {
                notify_element fallback;
                fallback.level = std::string(fallback_level);
                spec.child(element_spec(fallback, ctx));
            }
            return spec;
        }
        for (const auto &el : elements)
            spec.child(element_spec(el, ctx));
        return spec;
    }

} // namespace xmpp
