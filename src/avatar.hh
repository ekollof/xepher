// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <optional>
#include <expected>
#include <span>

namespace weechat
{
    class account;
    
    class avatar
    {
    public:
        struct metadata
        {
            std::string id;           // SHA-1 hash of image data
            std::string type;         // MIME type (image/png, image/jpeg)
            uint32_t bytes = 0;       // Image size in bytes
            uint32_t width = 0;       // Image width
            uint32_t height = 0;      // Image height
        };
        
        struct data
        {
            std::vector<uint8_t> image_data;  // Raw image bytes
            metadata meta;
            std::string rendered;              // Cached Unicode block rendering
        };
        
        // Render avatar to colored Unicode symbol (deterministic based on image hash)
        // Returns a single colored geometric shape character (●, ★, ◆, etc.)
        static std::string render_unicode_blocks(std::span<const uint8_t> image_data,
                                                  std::string_view mime_type,
                                                  int target_width = 2,
                                                  int target_height = 2);
        
        // Calculate SHA-1 hash of image data (for verification)
        static std::string calculate_hash(std::span<const uint8_t> data);
        
        // Get avatar cache directory for account
        static std::string get_cache_dir(const account& acc);
        
        // Load avatar from cache
        static std::expected<data, std::string> load_from_cache(const account& acc,
                                                    std::string_view hash);
        
        // Save avatar to cache
        static bool save_to_cache(const account& acc,
                                  std::string_view hash,
                                  const data& avatar_data);
        
        // Request avatar from remote JID
        static void request_metadata(account& acc, const char *jid);
        static void request_data(account& acc, const char *jid, std::string_view hash);

        // Apply XEP-0084 avatar <data> payload (base64) to cache + user profile.
        [[nodiscard]] static bool apply_pep_data_b64(account& acc,
                                                     const char *jid,
                                                     std::string_view b64_data);
        
        // Load avatar for user from cache (called on user creation/presence)
        static void load_for_user(account& acc, class user& user);

        // Publish a local image file as own avatar via XEP-0084 PEP.
        // Reads the file, base64-encodes it, publishes data + metadata nodes,
        // and updates the self user's avatar_hash so XEP-0153 presences carry
        // the correct <photo> element.
        // Returns true on success (IQs sent), false on error.
        static bool publish(account& acc, std::string_view filepath);

        // XEP-0398 §5.1: after own avatar changes, resend directed available
        // presence to joined MUCs so a converting service injects the new
        // vCard photo hash (§4) for occupants without presence subscription.
        // No-op unless the service advertised
        // urn:xmpp:pep-vcard-conversion:0 on the account disco#info.
        static void resend_muc_presences(account& acc);
    };
}
