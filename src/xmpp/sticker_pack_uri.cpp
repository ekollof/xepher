// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "sticker_pack_uri.hh"

#include <charconv>
#include <ranges>
#include <string>
#include <vector>

namespace xmpp {

namespace {

inline constexpr std::string_view k_scheme = "xmpp:";
inline constexpr std::string_view k_stickers_node = "urn:xmpp:stickers:0";

}  // namespace

[[nodiscard]] std::optional<std::string> percent_decode(std::string_view in)
{
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i)
    {
        if (in[i] != '%')
        {
            out += in[i];
            continue;
        }
        if (i + 2 >= in.size())
            return std::nullopt;
        unsigned value = 0;
        const auto [ptr, ec] = std::from_chars(
            in.data() + i + 1, in.data() + i + 3, value, 16);
        if (ec != std::errc{})
            return std::nullopt;
        out += static_cast<char>(value);
        i += 2;
    }
    return out;
}

[[nodiscard]] std::optional<sticker_pack_uri> parse_sticker_pack_uri(std::string_view uri)
{
    if (!uri.starts_with(k_scheme))
        return std::nullopt;

    const std::size_t qmark = uri.find('?', k_scheme.size());
    if (qmark == std::string_view::npos)
        return std::nullopt;

    auto decoded_jid = percent_decode(uri.substr(k_scheme.size(), qmark - k_scheme.size()));
    if (!decoded_jid || decoded_jid->empty())
        return std::nullopt;
    // A resource, if present, does not identify the pubsub service.
    if (const std::size_t slash = decoded_jid->find('/'); slash != std::string::npos)
        decoded_jid->resize(slash);
    if (!decoded_jid->contains('@'))
        return std::nullopt;

    std::optional<std::string> node;
    std::optional<std::string> item;
    std::string action;
    const std::string_view query = uri.substr(qmark + 1);
    for (auto token_r : query | std::views::split(';'))
    {
        const std::string_view token(token_r.begin(), token_r.end());
        if (token.empty())
            continue;
        const std::size_t eq = token.find('=');
        const std::string key{token.substr(0, eq)};
        const std::string_view raw_value =
            eq == std::string_view::npos ? std::string_view{} : token.substr(eq + 1);
        auto value = percent_decode(raw_value);
        if (!value)
            return std::nullopt;
        if (key == "node")
            node = std::move(*value);
        else if (key == "item")
            item = std::move(*value);
        else if (key == "action")
            action = std::move(*value);
    }

    if (action != "" && action != "retrieve")
        return std::nullopt;
    if (!node || *node != k_stickers_node)
        return std::nullopt;
    if (!item || item->empty())
        return std::nullopt;

    return sticker_pack_uri{std::move(*decoded_jid), std::move(*item)};
}

}  // namespace xmpp
