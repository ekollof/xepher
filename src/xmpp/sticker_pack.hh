// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "test_export.hh"
#include "xmpp/node.hh"
#include "xmpp/stanza_view.hh"

struct t_gui_buffer;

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

    // XEP-0449 §4.3.2 pack id: canonical Meta+Stickers string hashed with
    // SHA-256; returns {first-144-bit Base64 id (24 chars), full Base64 hash}.
    // Mirrors the moxxmpp reference implementation: both meta elements are
    // always encoded and every <hash> of each sticker participates (sorted).
    // (The spec's Example 2 id does not reproduce under this algorithm.)
    [[nodiscard]] XMPP_TEST_EXPORT std::pair<std::string, std::string>
    compute_pack_id(std::string_view name, std::string_view summary,
                    const std::vector<sticker_pack_item> &items);

    // Read optional per-file desc overrides from <dir>/descs.tsv
    // ("filename<TAB>desc" per line, '#' comments and blank lines skipped).
    // Returns an empty map when the file is absent.
    [[nodiscard]] XMPP_TEST_EXPORT std::unordered_map<std::string, std::string>
    read_pack_descs(std::string_view dir);

    // Pack creation state: sequential XEP-0363 uploads of a local directory.
    struct sticker_pack_create_entry {
        std::string       filepath;
        std::string       filename; // base name (unsanitized)
        sticker_pack_item item;     // desc/media prefilled; url+hashes on upload
    };
    struct pending_sticker_pack_create {
        std::string name;
        std::string summary;
        t_gui_buffer *buffer = nullptr;
        std::vector<sticker_pack_create_entry> entries;
        size_t uploads_done = 0;
    };

} // namespace xmpp

namespace weechat {
    class account;
}

// Start a pack creation: store pending state under a fresh slot IQ id,
// register the upload request and send the first XEP-0363 slot request.
// Returns the slot id, or empty when there is nothing to upload.
[[nodiscard]] std::string
begin_sticker_pack_create(weechat::account &account,
                          xmpp::pending_sticker_pack_create create);

// Upload completion callback (from upload_fd_cb): record the finished entry
// and either kick off the next slot request or publish the finished pack.
void handle_sticker_pack_upload_done(
    weechat::account &account, std::string_view slot_id, bool success,
    std::string_view get_url, std::string_view content_type,
    std::uint64_t file_size,
    const std::vector<std::pair<std::string, std::string>> &hashes,
    int width, int height, long http_code, std::string_view curl_error);

// Render (or import, when import_after_fetch) a sticker-pack fetch result.
// Called from the IQ handler when a /stickerpack fetch completes.
void handle_sticker_pack_fetch_result(weechat::account &account,
                                      std::string_view jid,
                                      std::string_view item_id,
                                      bool import_after_fetch,
                                      int send_index,
                                      t_gui_buffer *buffer,
                                      const xmpp::StanzaView &pubsub);
