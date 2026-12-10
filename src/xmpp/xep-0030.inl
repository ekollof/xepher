// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Service Discovery */
    struct xep0030 {
        struct query : virtual public spec {
            query() : spec("query") {
                xmlns<jabber_org::protocol::disco::info>();
            }
            query(std::string_view node_sv) : spec("query") {
                xmlns<jabber_org::protocol::disco::info>();
                if (!node_sv.empty()) attr("node", node_sv);
            }
        };

        struct query_items : virtual public spec {
            query_items() : spec("query") {
                xmlns<jabber_org::protocol::disco::items>();
            }
            query_items(std::string_view node_sv) : spec("query") {
                xmlns<jabber_org::protocol::disco::items>();
                if (!node_sv.empty()) attr("node", node_sv);
            }
        };

        struct iq : virtual public spec {
            iq() : spec("iq") {}

            iq& xep0030() { return *this; }

            iq& query(xep0030::query q = {}) { child(q); return *this; }
            iq& query_items(xep0030::query_items q = {}) { child(q); return *this; }
        };
    };

}
