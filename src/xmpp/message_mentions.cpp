// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "message_mentions.hh"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace xmpp {

namespace {

[[nodiscard]] bool equal_case_insensitive(std::string_view a, std::string_view b)
{
    return a.size() == b.size()
        && std::ranges::equal(a, b, [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x))
                   == std::tolower(static_cast<unsigned char>(y));
           });
}

[[nodiscard]] bool is_space(char c)
{
    return std::isspace(static_cast<unsigned char>(c)) != 0;
}

}  // namespace

std::vector<std::string> find_mentioned_nicks(
    std::string_view body,
    std::span<const std::string> occupant_nicks,
    std::string_view own_nick)
{
    std::vector<std::string> mentioned;
    size_t i = 0;
    while (i < body.size())
    {
        while (i < body.size() && is_space(body[i]))
            ++i;
        const size_t start = i;
        while (i < body.size() && !is_space(body[i]))
            ++i;
        if (start >= i)
            break;

        std::string_view token = body.substr(start, i - start);
        if (token.front() != '@')
            continue;
        token.remove_prefix(1);
        while (!token.empty()
               && std::string_view(".,;:!?)]}\"'").contains(token.back()))
            token.remove_suffix(1);
        if (token.empty() || equal_case_insensitive(token, own_nick))
            continue;

        for (const std::string &nick : occupant_nicks)
        {
            if (equal_case_insensitive(token, nick)
                && !std::ranges::contains(mentioned, nick))
            {
                mentioned.push_back(nick);
                break;
            }
        }
    }
    return mentioned;
}

}  // namespace xmpp
