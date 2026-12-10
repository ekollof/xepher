// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>

#include "test_export.hh"
#include "stanza_view.hh"

namespace xmpp {

// XEP-0422: a payload element fastened to an earlier stanza via
// <apply-to xmlns='urn:xmpp:fasten:0' id='target'>payload</apply-to>.
struct FastenedPayload {
    std::string target_id;
    StanzaView payload;
};

[[nodiscard]] XMPP_TEST_EXPORT std::optional<FastenedPayload>
parse_fastened_payload(StanzaView msg);

}  // namespace xmpp
