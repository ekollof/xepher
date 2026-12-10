// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* References (XEP-0372) */
    struct xep0372 {

        // <reference xmlns='urn:xmpp:reference:0' type='mention' uri='xmpp:...'/>
        struct mention_reference : virtual public spec {
            mention_reference(std::string_view uri) : spec("reference") {
                xmlns<urn::xmpp::reference::_0>();
                attr("type", "mention");
                attr("uri", uri);
            }
        };
    };

}  // namespace stanza
