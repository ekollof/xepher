// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "test_export.hh"
#include "xmpp/node.hh"
#include "xmpp/stanza_view.hh"

namespace xmpp {

    // One XEP-0492 notification element (<always>/<on-mention>/<never>),
    // optionally identity-scoped, with any <advanced/> subtree preserved
    // verbatim (serialized XML) across bookmark republishes (Business
    // Rules: unsupported settings MUST NOT be deleted or altered).
    struct notify_element {
        std::string level;    // always | on-mention | never
        std::string category; // identity-category (empty = fallback)
        std::string type;     // identity-type (empty = category-wide)
        std::string advanced_xml;
    };

    // Parse all notification elements from a <notify> element.
    [[nodiscard]] XMPP_TEST_EXPORT std::vector<notify_element>
    parse_notify_elements(const StanzaView &notify_el, xmpp_ctx_t *ctx);

    // Effective setting for the given disco identity, most specific first:
    // exact category+type, then category-only, then fallback (§3).
    [[nodiscard]] XMPP_TEST_EXPORT std::optional<std::string>
    effective_notify_setting(const std::vector<notify_element> &elements,
                             std::string_view category,
                             std::string_view type);

    // Build the <notify> spec from stored elements (advanced subtrees are
    // re-parsed and re-emitted verbatim). When elements is empty, a single
    // fallback element with fallback_level is emitted (if non-empty).
    [[nodiscard]] XMPP_TEST_EXPORT stanza::spec
    make_notify_spec(xmpp_ctx_t *ctx,
                     const std::vector<notify_element> &elements,
                     std::string_view fallback_level);

} // namespace xmpp
