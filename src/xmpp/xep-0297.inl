// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Forwarded Messages (XEP-0297) */
    struct xep0297 {

        // <forwarded xmlns='urn:xmpp:forward:0'>…inner message…</forwarded>
        struct forwarded : virtual public spec {
            explicit forwarded(spec &inner) : spec("forwarded") {
                xmlns<urn::xmpp::forward::_0>();
                child(inner);
            }
        };

        // stanza::message mixin
        struct message : virtual public spec {
            message() : spec("message") {}

            message &forwarded(spec &inner) {
                xep0297::forwarded fwd(inner);
                child(fwd);
                return *this;
            }
        };
    };

} // namespace stanza
