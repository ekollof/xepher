// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "test_export.hh"
#include "xmpp/node.hh"
#include "xmpp/stanza_view.hh"

namespace xmpp {

    // One sticker in a pack (XEP-0449 §4.3.1 <item>).
    struct sticker_pack_item {
        std::string desc;        // textual fallback (emoji), no xml:lang
        std::string media_type;
        std::string name;
        std::uint64_t size = 0;
        int         width  = 0;
        int         height = 0;
        std::vector<std::pair<std::string, std::string>> hashes; // (algo, b64)
        std::vector<std::string> sources; // url-data targets
        std::string suggest;
    };

    // A parsed sticker pack pubsub item.
    struct sticker_pack {
        std::string id;          // pubsub item id (= trailing <hash> content)
        std::string name;
        std::string summary;
        bool        restricted = false;
        std::string hash_algo;
        std::string hash_value;
        std::vector<sticker_pack_item> items;
    };

    // Parse one pubsub <item id='…'> whose payload is a <pack/>. Nullopt when
    // the item carries no <pack> child.
    [[nodiscard]] XMPP_TEST_EXPORT std::optional<sticker_pack>
    parse_sticker_pack(const StanzaView &item_el);

    // Rebuild the <pack> spec from parsed data (used to import a pack to the
    // own PEP node, preserving the pack id).
    [[nodiscard]] XMPP_TEST_EXPORT stanza::xep0449::pack
    make_pack_spec(const sticker_pack &pack);

} // namespace xmpp

namespace weechat {
    class account;
}

struct t_gui_buffer;

// Render (or import, when import_after_fetch) a sticker-pack fetch result.
// Called from the IQ handler when a /stickerpack fetch completes.
void handle_sticker_pack_fetch_result(weechat::account &account,
                                      std::string_view jid,
                                      std::string_view item_id,
                                      bool import_after_fetch,
                                      t_gui_buffer *buffer,
                                      const xmpp::StanzaView &pubsub);
