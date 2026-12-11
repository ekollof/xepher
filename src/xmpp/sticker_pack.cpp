// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <ranges>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/core.h>

#include "account.hh"
#include "plugin.hh"
#include "util.hh"
#include "weechat/ui_port.hh"
#include "xmpp/sticker_pack.hh"

namespace {

    [[nodiscard]] bool name_iequals(std::string_view a, std::string_view b)
    {
        return a.size() == b.size()
            && std::ranges::equal(a, b, [](const char ca, const char cb) {
                   return std::tolower(static_cast<unsigned char>(ca))
                       == std::tolower(static_cast<unsigned char>(cb));
               });
    }

} // namespace

namespace xmpp {

    std::optional<sticker_pack> parse_sticker_pack(const StanzaView &item_el)
    {
        const StanzaView pack_el = item_el.child("pack");
        if (!pack_el.valid())
            return std::nullopt;

        sticker_pack pack;
        pack.id = item_el.attr_string("id");

        for (const auto &ch : pack_el)
        {
            const std::string_view name = ch.name();
            if (name_iequals(name, "name"))
            {
                if (pack.name.empty())
                    pack.name = ch.text();
            }
            else if (name_iequals(name, "summary"))
            {
                if (pack.summary.empty())
                    pack.summary = ch.text();
            }
            else if (name_iequals(name, "restricted"))
            {
                pack.restricted = true;
            }
            else if (name_iequals(name, "hash"))
            {
                pack.hash_algo  = ch.attr_string("algo");
                pack.hash_value = ch.text();
            }
            else if (name_iequals(name, "item"))
            {
                sticker_pack_item it;
                if (const StanzaView file_el = ch.child("file"); file_el.valid())
                {
                    it.desc       = file_el.child("desc").text();
                    it.media_type = file_el.child("media-type").text();
                    it.name       = file_el.child("name").text();
                    if (auto sz = parse_int64(file_el.child("size").text()); sz && *sz > 0)
                        it.size = static_cast<std::uint64_t>(*sz);
                    if (auto w = parse_int64(file_el.child("width").text()); w && *w > 0)
                        it.width = static_cast<int>(*w);
                    if (auto h = parse_int64(file_el.child("height").text()); h && *h > 0)
                        it.height = static_cast<int>(*h);
                    if (it.width == 0 && it.height == 0)
                    {
                        // XEP-0446 <dimensions>WxH</dimensions> form.
                        const std::string dims = file_el.child("dimensions").text();
                        if (const auto x = dims.find('x'); x != std::string::npos)
                        {
                            if (auto w = parse_int64(
                                    std::string_view(dims).substr(0, x)))
                                it.width = static_cast<int>(*w);
                            if (auto h = parse_int64(
                                    std::string_view(dims).substr(x + 1)))
                                it.height = static_cast<int>(*h);
                        }
                    }
                    for (const auto &hch : file_el)
                    {
                        if (name_iequals(hch.name(), "hash"))
                            it.hashes.emplace_back(hch.attr_string("algo"),
                                                   hch.text());
                    }
                }
                if (const StanzaView sources_el = ch.child("sources");
                    sources_el.valid())
                {
                    for (const auto &sch : sources_el)
                    {
                        if (name_iequals(sch.name(), "url-data"))
                        {
                            std::string target = sch.attr_string("target");
                            if (!target.empty())
                                it.sources.push_back(std::move(target));
                        }
                    }
                }
                it.suggest = ch.child("suggest").text();
                pack.items.push_back(std::move(it));
            }
        }
        return pack;
    }

    stanza::xep0449::pack make_pack_spec(const sticker_pack &pack)
    {
        stanza::xep0449::pack spec;
        if (!pack.name.empty())
            spec.name(pack.name);
        if (!pack.summary.empty())
            spec.summary(pack.summary);
        if (pack.restricted)
            spec.restricted();

        for (const auto &it : pack.items)
        {
            auto file = stanza::xep0447::file();
            if (!it.media_type.empty())
                file.media_type(it.media_type);
            if (!it.name.empty())
                file.name(it.name);
            if (!it.desc.empty())
                file.desc(it.desc);
            if (it.size > 0)
                file.size(it.size);
            if (it.width > 0)
                file.width(it.width);
            if (it.height > 0)
                file.height(it.height);
            for (const auto &[algo, b64] : it.hashes)
                file.add_hash(stanza::xep0447::hash(algo, b64));

            auto sources = stanza::xep0447::sources();
            for (const auto &url : it.sources)
                sources.add(stanza::xep0447::url_data(url));

            auto item = stanza::xep0449::pack_item(file, sources);
            if (!it.suggest.empty())
                item.suggest(it.suggest);
            spec.add_item(item);
        }

        if (!pack.hash_value.empty())
            spec.hash(pack.hash_algo, pack.hash_value);
        return spec;
    }

} // namespace xmpp

void handle_sticker_pack_fetch_result(weechat::account &account,
                                      std::string_view jid,
                                      std::string_view item_id,
                                      bool import_after_fetch,
                                      t_gui_buffer *buffer,
                                      const xmpp::StanzaView &pubsub)
{
    auto ui = weechat::UiPort::for_buffer(buffer);

    std::vector<xmpp::sticker_pack> packs;
    if (const xmpp::StanzaView items_el = pubsub.child("items"); items_el.valid())
    {
        for (const auto &item_el : items_el)
        {
            if (!name_iequals(item_el.name(), "item"))
                continue;
            if (auto parsed = xmpp::parse_sticker_pack(item_el); parsed)
                packs.push_back(std::move(*parsed));
        }
    }

    if (packs.empty())
    {
        ui->printf_error(fmt::format(
            "{}: no sticker packs found at {} (node urn:xmpp:stickers:0)",
            WEECHAT_XMPP_PLUGIN_NAME, jid));
        return;
    }

    if (import_after_fetch)
    {
        const xmpp::sticker_pack &pack = packs.front();
        if (pack.restricted)
        {
            ui->printf_error(fmt::format(
                "{}: sticker pack '{}' ({}) is marked restricted; not imported",
                WEECHAT_XMPP_PLUGIN_NAME, pack.name, pack.id));
            return;
        }

        auto pack_spec = xmpp::make_pack_spec(pack);
        auto item = stanza::xep0060::item().id(pack.id).payload(pack_spec);
        auto pubsub_el = stanza::xep0060::pubsub()
            .publish(stanza::xep0060::publish("urn:xmpp:stickers:0").item(item));
        // §4.3: pack nodes SHOULD use access model 'open' so others can fetch.
        auto form = stanza::xep0004::form("submit")
            .add_hidden("FORM_TYPE",
                        "http://jabber.org/protocol/pubsub#publish-options")
            .add_text("pubsub#access_model", "open");
        pubsub_el.publish_options(
            stanza::xep0060::publish_options().child_spec(form));

        const std::string bare_jid = ::jid(nullptr, account.jid()).bare;
        auto iq = stanza::iq()
            .type("set")
            .id(stanza::uuid(account.context))
            .from(account.jid())
            .to(bare_jid)
            .pubsub(pubsub_el);
        account.connection.send(iq.build(account.context).get());

        ui->printf_network(fmt::format(
            "Imported sticker pack '{}' ({}) to your PEP node ({} stickers)",
            pack.name, pack.id, pack.items.size()));
        return;
    }

    const bool list_mode = item_id.empty();
    if (list_mode)
    {
        ui->printf_network(fmt::format(
            "Sticker packs at {}:", jid));
        for (const auto &pack : packs)
        {
            ui->printf_network(fmt::format(
                "  [{}] {}{} ({} stickers{})",
                pack.id, pack.name,
                pack.summary.empty() ? "" : fmt::format(" — {}", pack.summary),
                pack.items.size(),
                pack.restricted ? ", restricted" : ""));
        }
        ui->printf_network(
            "Show one pack with: /stickerpack show <jid> <item-id>");
        return;
    }

    // show mode: single pack detail
    const xmpp::sticker_pack &pack = packs.front();
    ui->printf_network(fmt::format(
        "Sticker pack '{}' ({}){}:",
        pack.name, pack.id, pack.restricted ? " [restricted]" : ""));
    if (!pack.summary.empty())
        ui->printf_network(fmt::format("  {}", pack.summary));
    size_t idx = 0;
    for (const auto &it : pack.items)
    {
        ++idx;
        std::string url;
        if (!it.sources.empty())
            url = fmt::format(" {}", it.sources.front());
        ui->printf_network(fmt::format(
            "  {}. {} {}{}",
            idx,
            it.desc.empty() ? it.name : it.desc,
            it.media_type.empty() ? "" : fmt::format("({}) ", it.media_type),
            url));
    }
}
