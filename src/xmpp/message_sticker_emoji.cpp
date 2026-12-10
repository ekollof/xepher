// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "message_sticker_emoji.hh"

#include <algorithm>
#include <optional>
#include <ranges>

#include <fmt/core.h>

#include "message_body.hh"
#include "message_media.hh"
#include "util.hh"

namespace xmpp {

namespace {

[[nodiscard]] bool element_is(StanzaView view, std::string_view name, std::string_view ns)
{
    if (view.name() != name)
        return false;
    const auto xmlns_attr = view.xmlns();
    return xmlns_attr && *xmlns_attr == ns;
}

struct ResolvedMedia {
    FileMetadata meta;
    std::string url;
};

[[nodiscard]] std::vector<ResolvedMedia> collect_hashed_media(StanzaView msg)
{
    std::vector<ResolvedMedia> out;

    for (const auto &share : collect_sims_shares(msg))
    {
        if (share.url.empty())
            continue;
        ResolvedMedia item;
        item.meta = share.meta;
        item.url = share.url;
        out.push_back(std::move(item));
    }

    for (const auto &sfs : collect_sfs_shares(msg))
    {
        if (sfs.encrypted || !sfs.plain_url)
            continue;
        ResolvedMedia item;
        item.meta = sfs.meta;
        item.url = *sfs.plain_url;
        out.push_back(std::move(item));
    }

    return out;
}

[[nodiscard]] std::optional<ResolvedMedia>
resolve_media_by_hash(std::string_view algo,
                      std::string_view value_b64,
                      const std::vector<ResolvedMedia> &media)
{
    if (algo.empty() || value_b64.empty())
        return std::nullopt;

    const std::string key = file_hash_key(algo, value_b64);
    for (const auto &item : media)
    {
        const bool matched = std::ranges::any_of(
            item.meta.hashes,
            [&](const FileHash &hash) {
                return file_hash_key(hash.algo, hash.value_b64) == key;
            });
        if (matched)
            return item;
    }
    return std::nullopt;
}

void collect_emoji_hashes_from_span(StanzaView span,
                                    const std::vector<ResolvedMedia> &media,
                                    std::vector<CustomEmojiPreview> &previews,
                                    std::unordered_set<std::string> &hash_keys)
{
    for (StanzaView child : span)
    {
        if (!element_is(child, "emoji", k_emoji_markup_ns))
            continue;

        const std::string name = child.attr_string("name");
        for (StanzaView hash_el : child)
        {
            if (!element_is(hash_el, "hash", k_hashes_ns))
                continue;

            const std::string algo = hash_el.attr_string("algo");
            const std::string value_b64 = hash_el.text();
            if (algo.empty() || value_b64.empty())
                continue;

            hash_keys.insert(file_hash_key(algo, value_b64));

            if (auto resolved = resolve_media_by_hash(algo, value_b64, media))
            {
                CustomEmojiPreview preview;
                preview.url = resolved->url;
                preview.mime = resolved->meta.mime;
                preview.width = resolved->meta.width;
                preview.height = resolved->meta.height;
                preview.name = name.empty() ? resolved->meta.name : name;
                previews.push_back(std::move(preview));
            }
        }
    }
}

}  // namespace

std::string file_hash_key(std::string_view algo, std::string_view value_b64)
{
    return fmt::format("{}:{}", algo, value_b64);
}

bool stanza_has_sticker(StanzaView msg)
{
    for (StanzaView child : msg)
    {
        if (element_is(child, "sticker", k_stickers_ns))
            return true;
    }
    return false;
}

std::vector<CustomEmojiPreview> collect_custom_emoji_previews(StanzaView msg)
{
    const StanzaView markup = msg.child("markup", k_markup_ns);
    if (!markup.valid())
        return {};

    const auto media = collect_hashed_media(msg);
    if (media.empty())
        return {};

    std::vector<CustomEmojiPreview> previews;
    std::unordered_set<std::string> hash_keys;

    for (StanzaView child : markup)
    {
        if (child.name() != "span")
            continue;
        collect_emoji_hashes_from_span(child, media, previews, hash_keys);
    }

    return previews;
}

std::unordered_set<std::string> collect_emoji_markup_hash_keys(StanzaView msg)
{
    const StanzaView markup = msg.child("markup", k_markup_ns);
    if (!markup.valid())
        return {};

    const auto media = collect_hashed_media(msg);
    std::vector<CustomEmojiPreview> unused;
    std::unordered_set<std::string> hash_keys;

    for (StanzaView child : markup)
    {
        if (child.name() != "span")
            continue;
        collect_emoji_hashes_from_span(child, media, unused, hash_keys);
    }

    return hash_keys;
}

std::vector<CustomEmojiRecord> collect_custom_emoji_records(StanzaView msg,
                                                            std::string_view body)
{
    const StanzaView markup = msg.child("markup", k_markup_ns);
    if (!markup.valid())
        return {};

    const auto media = collect_hashed_media(msg);
    if (media.empty())
        return {};

    // Code-point index -> byte offset table for body_text extraction.
    std::vector<std::size_t> cp_to_byte;
    {
        std::size_t byte = 0;
        while (byte <= body.size())
        {
            cp_to_byte.push_back(byte);
            if (byte == body.size())
                break;
            const auto c = static_cast<unsigned char>(body[byte]);
            const std::size_t len = (c & 0x80) == 0x00 ? 1
                : (c & 0xE0) == 0xC0 ? 2
                : (c & 0xF0) == 0xE0 ? 3
                : (c & 0xF8) == 0xF0 ? 4 : 1;
            byte += len;
        }
    }
    auto spanned_text = [&](std::string_view start_s, std::string_view end_s) {
        auto start = parse_int64(start_s);
        auto end = parse_int64(end_s);
        if (!start || !end || *start < 0 || *end <= *start)
            return std::string{};
        const auto to_byte = [&](std::int64_t cp) {
            const auto idx = static_cast<std::size_t>(cp);
            return idx < cp_to_byte.size() ? cp_to_byte[idx] : body.size();
        };
        const std::size_t b0 = to_byte(*start);
        const std::size_t b1 = to_byte(*end);
        return b1 >= b0 ? std::string(body.substr(b0, b1 - b0)) : std::string{};
    };

    std::vector<CustomEmojiRecord> records;
    for (StanzaView child : markup)
    {
        if (child.name() != "span")
            continue;
        const std::string body_text = spanned_text(
            child.attr_string("start"), child.attr_string("end"));
        for (StanzaView emoji_el : child)
        {
            if (!element_is(emoji_el, "emoji", k_emoji_markup_ns))
                continue;
            const std::string name = emoji_el.attr_string("name");
            if (name.empty())
                continue;
            for (StanzaView hash_el : emoji_el)
            {
                if (!element_is(hash_el, "hash", k_hashes_ns))
                    continue;
                const std::string algo = hash_el.attr_string("algo");
                const std::string value_b64 = hash_el.text();
                auto resolved = resolve_media_by_hash(algo, value_b64, media);
                if (!resolved)
                    continue;
                if (std::ranges::any_of(records,
                        [&](const CustomEmojiRecord &r) { return r.name == name; }))
                    break;
                CustomEmojiRecord rec;
                rec.name = name;
                rec.hash_algo = algo;
                rec.hash_b64 = value_b64;
                rec.hashes = resolved->meta.hashes;
                rec.url = resolved->url;
                rec.mime = resolved->meta.mime;
                rec.size_raw = resolved->meta.size_raw;
                rec.width = resolved->meta.width;
                rec.height = resolved->meta.height;
                rec.body_text = body_text;
                records.push_back(std::move(rec));
                break;
            }
        }
    }
    return records;
}

EmojiSubstitution substitute_custom_emojis(
    std::string_view body,
    const std::unordered_map<std::string, CustomEmojiRecord> &registry)
{
    EmojiSubstitution out;
    std::size_t cp_count = 0;
    auto append = [&](std::string_view t) {
        out.body += t;
        for (const unsigned char c : t)
            if ((c & 0xC0) != 0x80)
                ++cp_count;
    };

    std::size_t i = 0;
    while (i < body.size())
    {
        const std::size_t colon = body.find(':', i);
        if (colon == std::string_view::npos)
        {
            append(body.substr(i));
            break;
        }
        const bool at_boundary = colon == 0
            || std::isspace(static_cast<unsigned char>(body[colon - 1])) != 0;
        const std::size_t close = body.find(':', colon + 1);
        if (!at_boundary || close == std::string_view::npos || close == colon + 1)
        {
            append(body.substr(i, colon - i + 1));
            i = colon + 1;
            continue;
        }
        const std::string_view name = body.substr(colon + 1, close - colon - 1);
        const bool name_chars_ok = std::ranges::all_of(
            name, [](unsigned char c) {
                return std::isalnum(c) || c == '_' || c == '+' || c == '-';
            });
        const auto found = name_chars_ok
            ? registry.find(std::string(name)) : registry.end();
        if (!name_chars_ok || found == registry.end())
        {
            append(body.substr(i, colon - i + 1));
            i = colon + 1;
            continue;
        }
        append(body.substr(i, colon - i));
        const std::size_t start_cp = cp_count;
        const std::string &replacement = found->second.body_text.empty()
            ? std::string(body.substr(colon, close - colon + 1))
            : found->second.body_text;
        append(replacement);
        out.uses.push_back({std::string(name), start_cp, cp_count});
        i = close + 1;
    }
    return out;
}

}  // namespace xmpp