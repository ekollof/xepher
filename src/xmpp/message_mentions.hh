// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "test_export.hh"

namespace xmpp {

// XEP-0372: occupant nicks @-mentioned in body, in first-mention order
// with the occupant's canonical spelling. Own nick is excluded.
[[nodiscard]] XMPP_TEST_EXPORT std::vector<std::string> find_mentioned_nicks(
    std::string_view body,
    std::span<const std::string> occupant_nicks,
    std::string_view own_nick);

}  // namespace xmpp
