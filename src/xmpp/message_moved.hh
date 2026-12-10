// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "test_export.hh"
#include "stanza_view.hh"

namespace xmpp {

inline constexpr std::string_view k_moved_ns = "urn:xmpp:moved:1";

// New JID from a moved statement result:
// <pubsub><items><item><moved><new-jid>…</new-jid></moved></item></items></pubsub>
[[nodiscard]] XMPP_TEST_EXPORT std::optional<std::string>
moved_new_jid_from_statement(StanzaView iq);

// New JID from a <gone>xmpp:user@domain</gone> error response, if present.
[[nodiscard]] XMPP_TEST_EXPORT std::optional<std::string>
moved_new_jid_from_gone(StanzaView iq);

}  // namespace xmpp
