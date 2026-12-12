// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "test_export.hh"

namespace xmpp {

// XEP-0449 §4.6: a shared sticker pack is referenced by an xmpp: URI of
// the form xmpp:<jid>?pubsub;action=retrieve;node=urn:xmpp:stickers:0;item=<id>
struct sticker_pack_uri {
    std::string jid;
    std::string item_id;
};

// Percent-decode a URI component ('%XX' -> byte, '+' stays literal).
// Malformed escapes yield std::nullopt. Shared by the xmpp: URI parsers
// (XEP-0449 §4.6 packs, XEP-0045 §16.7 MUC actions).
[[nodiscard]] XMPP_TEST_EXPORT std::optional<std::string>
percent_decode(std::string_view in);

// Parse a §4.6 pack URI. Percent-decoding is applied to the JID and the
// query values; anything malformed (wrong scheme/node, non-retrieve
// action, missing item, bad %-escape) yields std::nullopt.
[[nodiscard]] XMPP_TEST_EXPORT std::optional<sticker_pack_uri>
parse_sticker_pack_uri(std::string_view uri);

}  // namespace xmpp
