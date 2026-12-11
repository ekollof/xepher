// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>

#include "test_export.hh"
#include "xmpp/stanza_view.hh"

namespace xmpp {

    // Parsed XEP-0107 <mood> payload. Empty mood = cleared.
    struct mood_data {
        std::string mood;
        std::string text;

        [[nodiscard]] bool empty() const { return mood.empty(); }
    };

    // Parsed XEP-0108 <activity> payload. Empty category = cleared.
    struct activity_data {
        std::string category;
        std::string specific;
        std::string text;

        [[nodiscard]] bool empty() const { return category.empty(); }
    };

    [[nodiscard]] XMPP_TEST_EXPORT std::optional<mood_data>
    parse_mood(const StanzaView &mood_el);

    [[nodiscard]] XMPP_TEST_EXPORT std::optional<activity_data>
    parse_activity(const StanzaView &activity_el);

    // One-line summaries: "happy — text" / "working/coding — text"
    // (empty string for cleared/empty payloads).
    [[nodiscard]] XMPP_TEST_EXPORT std::string
    format_mood_summary(const mood_data &mood);

    [[nodiscard]] XMPP_TEST_EXPORT std::string
    format_activity_summary(const activity_data &activity);

} // namespace xmpp
