// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <string_view>
#include <utility>
#include <vector>

#include <fmt/core.h>
#include <openssl/evp.h>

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

    std::pair<std::string, std::string>
    compute_pack_id(std::string_view name, std::string_view summary,
                    const std::vector<sticker_pack_item> &items)
    {
        // XEP-0449 §4.3.2 canonicalization (literal reading): each field is
        // followed by US (0x1f); name/summary elements are terminated by RS
        // (0x1e) and sorted; item strings are desc RS + sorted hash strings
        // RS-terminated, GS (0x1d) terminated, sorted; Meta and Stickers
        // sections are each FS (0x1c) terminated and concatenated.
        constexpr char kUS = '\x1f';
        constexpr char kRS = '\x1e';
        constexpr char kGS = '\x1d';
        constexpr char kFS = '\x1c';
        auto field = [](std::string_view s) {
            std::string out(s);
            out += kUS;
            return out;
        };

        std::vector<std::string> meta_elems;
        auto meta_elem = [&](std::string_view el, std::string_view content) {
            std::string s = field(el);
            s += field(""); // xml:lang (absent)
            s += field(content);
            s += kRS;
            return s;
        };
        if (!name.empty())
            meta_elems.push_back(meta_elem("name", name));
        if (!summary.empty())
            meta_elems.push_back(meta_elem("summary", summary));
        std::ranges::sort(meta_elems);

        std::vector<std::string> item_strs;
        for (const auto &it : items)
        {
            std::string s(it.desc);
            s += kRS;
            std::vector<std::string> hash_parts;
            for (const auto &[algo, b64] : it.hashes)
            {
                if (algo != "sha-256")
                    continue;
                std::string h = field(algo);
                h += field(b64);
                h += kRS;
                hash_parts.push_back(std::move(h));
            }
            std::ranges::sort(hash_parts);
            for (auto &h : hash_parts)
                s += h;
            s += kGS;
            item_strs.push_back(std::move(s));
        }
        std::ranges::sort(item_strs);

        std::string canonical;
        for (auto &e : meta_elems)
            canonical += e;
        canonical += kFS;
        for (auto &s : item_strs)
            canonical += s;
        canonical += kFS;

        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int digest_len = 0;
        EVP_Digest(canonical.data(), canonical.size(), digest, &digest_len,
                   EVP_sha256(), nullptr);
        unsigned char b64buf[128];
        const int enc_len =
            EVP_EncodeBlock(b64buf, digest, static_cast<int>(digest_len));
        std::string full(reinterpret_cast<const char *>(b64buf),
                         static_cast<size_t>(enc_len));
        // First 144 bits = first 24 Base64 characters.
        return {full.substr(0, 24), full};
    }

    std::unordered_map<std::string, std::string>
    read_pack_descs(std::string_view dir)
    {
        std::unordered_map<std::string, std::string> descs;
        std::ifstream in(std::filesystem::path(dir) / "descs.tsv");
        if (!in)
            return descs;

        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line.front() == '#')
                continue;
            const auto tab = line.find('\t');
            if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size())
                continue;
            descs[line.substr(0, tab)] = line.substr(tab + 1);
        }
        return descs;
    }

} // namespace xmpp

namespace {

    // Publish a pack item to the own PEP node (preserving its id), with
    // access_model=open (§4.3 SHOULD). Shared by fetch-import and create.
    void publish_sticker_pack(weechat::account &account,
                              const xmpp::sticker_pack &pack)
    {
        auto pack_spec = xmpp::make_pack_spec(pack);
        auto item = stanza::xep0060::item().id(pack.id).payload(pack_spec);
        auto pubsub_el = stanza::xep0060::pubsub()
            .publish(stanza::xep0060::publish("urn:xmpp:stickers:0").item(item));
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
    }

    // Register the upload request for entries[uploads_done] under slot_id
    // and send the XEP-0363 slot request (mirrors the feed-embed chain).
    void send_pack_slot_request(weechat::account &account,
                                const std::string &slot_id,
                                const xmpp::pending_sticker_pack_create &create)
    {
        const auto &entry = create.entries.at(create.uploads_done);
        std::error_code ec;
        const auto fsz = std::filesystem::file_size(entry.filepath, ec);
        std::string san_name = sanitize_upload_filename(entry.filename);
        if (san_name.empty())
            san_name = "file";

        account.upload_requests[slot_id] = {
            slot_id,
            entry.filepath,
            san_name,
            "", // channel_id unused for pack creation
            entry.item.media_type,
            static_cast<size_t>(fsz),
            {},     // hashes calculated during upload
            false   // not a MUC
        };

        struct slot_iq_spec : stanza::spec {
            slot_iq_spec(std::string_view id, std::string_view to,
                         std::string_view fname, std::size_t sz,
                         std::string_view ct) : spec("iq") {
                attr("type", "get");
                attr("id", id);
                attr("to", to);
                struct request_spec : stanza::spec {
                    request_spec(std::string_view fname, std::size_t sz,
                                 std::string_view ct) : spec("request") {
                        attr("xmlns", "urn:xmpp:http:upload:0");
                        attr("filename", fname);
                        attr("size", fmt::format("{}", sz));
                        if (!ct.empty()) attr("content-type", ct);
                    }
                } req(fname, sz, ct);
                child(req);
            }
        } slot_iq(slot_id, account.upload_service, san_name,
                  static_cast<size_t>(fsz), entry.item.media_type);
        account.connection.send(slot_iq.build(account.context).get());
    }

} // namespace

std::string begin_sticker_pack_create(weechat::account &account,
                                      xmpp::pending_sticker_pack_create create)
{
    if (create.entries.empty())
        return {};
    const std::string slot_id = stanza::uuid(account.context);
    account.pending_sticker_pack_creates[slot_id] = std::move(create);
    send_pack_slot_request(account, slot_id,
                           account.pending_sticker_pack_creates[slot_id]);
    return slot_id;
}

void handle_sticker_pack_upload_done(
    weechat::account &account, std::string_view slot_id, bool success,
    std::string_view get_url, std::string_view content_type,
    std::uint64_t file_size,
    const std::vector<std::pair<std::string, std::string>> &hashes,
    int width, int height, long http_code, std::string_view curl_error)
{
    auto it = account.pending_sticker_pack_creates.find(std::string(slot_id));
    if (it == account.pending_sticker_pack_creates.end())
        return;
    auto &create = it->second;
    auto ui = weechat::UiPort::for_buffer(create.buffer);

    if (!success)
    {
        ui->printf_error(fmt::format(
            "{}: sticker pack upload failed (HTTP {}): {}",
            WEECHAT_XMPP_PLUGIN_NAME, http_code,
            curl_error.empty() ? "unknown error" : curl_error));
        account.pending_sticker_pack_creates.erase(it);
        return;
    }

    auto &entry = create.entries.at(create.uploads_done);
    entry.item.sources = {std::string(get_url)};
    entry.item.hashes =
        hashes | std::views::filter([](const auto &h) {
            return h.first == "sha-256";
        }) | std::ranges::to<std::vector>();
    entry.item.size = file_size;
    entry.item.width = width;
    entry.item.height = height;
    if (!content_type.empty())
        entry.item.media_type = std::string(content_type);
    create.uploads_done++;

    if (create.uploads_done < create.entries.size())
    {
        const std::string new_id = stanza::uuid(account.context);
        xmpp::pending_sticker_pack_create moved = std::move(create);
        account.pending_sticker_pack_creates.erase(it);
        account.pending_sticker_pack_creates[new_id] = std::move(moved);
        send_pack_slot_request(account, new_id,
                               account.pending_sticker_pack_creates[new_id]);
        return;
    }

    xmpp::pending_sticker_pack_create finished = std::move(create);
    account.pending_sticker_pack_creates.erase(it);

    xmpp::sticker_pack pack;
    pack.name = finished.name;
    pack.summary = finished.summary;
    for (const auto &e : finished.entries)
        pack.items.push_back(e.item);
    auto [pack_id, full_hash] =
        xmpp::compute_pack_id(pack.name, pack.summary, pack.items);
    pack.id = pack_id;
    pack.hash_algo = "sha-256";
    pack.hash_value = full_hash;

    publish_sticker_pack(account, pack);
    ui->printf_network(fmt::format(
        "Created sticker pack '{}' ({}) with {} stickers",
        pack.name, pack.id, pack.items.size()));
}

void handle_sticker_pack_fetch_result(weechat::account &account,
                                      std::string_view jid,
                                      std::string_view item_id,
                                      bool import_after_fetch,
                                      int send_index,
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

    if (send_index > 0)
    {
        // XEP-0449 §4.4: send sticker N using the pack item's <file/> and
        // <sources/> as the template (first source is used as the URL).
        weechat::channel *target = nullptr;
        for (auto &[cid, ch] : account.channels)
        {
            if (ch.buffer == buffer)
            {
                target = &ch;
                break;
            }
        }
        if (!target
            || (target->type != weechat::channel::chat_type::PM
                && target->type != weechat::channel::chat_type::MUC))
        {
            ui->printf_error(fmt::format(
                "{}: /stickerpack send must run in a PM or MUC buffer",
                WEECHAT_XMPP_PLUGIN_NAME));
            return;
        }

        const xmpp::sticker_pack &pack = packs.front();
        if (static_cast<size_t>(send_index) > pack.items.size())
        {
            ui->printf_error(fmt::format(
                "{}: sticker pack '{}' has {} stickers (index {} out of range)",
                WEECHAT_XMPP_PLUGIN_NAME, pack.name, pack.items.size(),
                send_index));
            return;
        }
        const xmpp::sticker_pack_item &st = pack.items[send_index - 1];
        if (st.sources.empty())
        {
            ui->printf_error(fmt::format(
                "{}: sticker {} in pack '{}' has no sources",
                WEECHAT_XMPP_PLUGIN_NAME, send_index, pack.name));
            return;
        }

        weechat::channel::file_metadata meta;
        meta.content_type = st.media_type.empty() ? "image/png" : st.media_type;
        if (!st.name.empty())
            meta.filename = st.name;
        else if (meta.content_type.starts_with("image/"))
            meta.filename = fmt::format("{}.{}", st.desc,
                                        meta.content_type.substr(6));
        else
            meta.filename = st.desc;
        meta.size = static_cast<size_t>(st.size);
        meta.hashes = st.hashes;
        meta.width = st.width > 0 ? static_cast<size_t>(st.width) : 0;
        meta.height = st.height > 0 ? static_cast<size_t>(st.height) : 0;
        meta.is_sticker = true;

        const std::string body = st.desc.empty() ? "🖼️" : st.desc;
        target->send_message(target->id, body, st.sources.front(), meta);

        ui->printf_network(fmt::format(
            "Sent sticker {} from pack '{}'", send_index, pack.name));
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

        publish_sticker_pack(account, pack);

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
