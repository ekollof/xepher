// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "test_export.hh"
#include "xmpp/message_media.hh"
#include "xmpp/stanza_view.hh"

namespace xmpp {

// XEP-0449: <sticker xmlns='urn:xmpp:stickers:0'/> present.
[[nodiscard]] XMPP_TEST_EXPORT bool stanza_has_sticker(StanzaView msg);

struct CustomEmojiPreview {
    std::string url;
    std::string mime;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string name;
};

// XEP-0514: resolve <markup><span><emoji/></span></markup> hashes against
// sibling SFS/SIMS media elements.
[[nodiscard]] XMPP_TEST_EXPORT std::vector<CustomEmojiPreview>
collect_custom_emoji_previews(StanzaView msg);

// Hash keys (algo:value_b64) referenced by XEP-0514 emoji markup — used to
// suppress generic file-share suffixes when icat displays the images inline.
[[nodiscard]] XMPP_TEST_EXPORT std::unordered_set<std::string>
collect_emoji_markup_hash_keys(StanzaView msg);

[[nodiscard]] XMPP_TEST_EXPORT std::string file_hash_key(std::string_view algo,
                                                         std::string_view value_b64);

// XEP-0514 send registry entry: everything needed to re-emit an emoji
// span + file-sharing stanza for a shortcode learned from a peer.
struct CustomEmojiRecord {
    std::string name;
    std::string hash_algo;   // the <hash> the markup span referenced
    std::string hash_b64;
    std::vector<FileHash> hashes;  // all hashes from the source file metadata
    std::string url;
    std::string mime;
    std::string size_raw;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string body_text;  // spanned substring of the sender's body
};

// Resolve markup emoji spans against sibling SFS/SIMS media and return
// full records (for the outgoing registry). `body` is the message body
// the spans index into (code-point offsets).
[[nodiscard]] XMPP_TEST_EXPORT std::vector<CustomEmojiRecord>
collect_custom_emoji_records(StanzaView msg, std::string_view body);

struct EmojiSpanUse {
    std::string name;
    std::size_t start_cp = 0;
    std::size_t end_cp = 0;
};

struct EmojiSubstitution {
    std::string body;
    std::vector<EmojiSpanUse> uses;
};

// Replace :shortcode: tokens found in `registry` with their recorded
// body text, reporting code-point spans in the substituted body.
[[nodiscard]] XMPP_TEST_EXPORT EmojiSubstitution substitute_custom_emojis(
    std::string_view body,
    const std::unordered_map<std::string, CustomEmojiRecord> &registry);

}  // namespace xmpp