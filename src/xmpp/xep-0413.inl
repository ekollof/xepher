// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Order-By (XEP-0413) */
    struct xep0413 {

        // <order xmlns='urn:xmpp:order-by:1' by='creation|modification'/>
        struct order : virtual public spec {
            explicit order(std::string_view by) : spec("order") {
                xmlns<urn::xmpp::order_by::_1>();
                attr("by", by);
            }
        };
    };

}  // namespace stanza
