// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Moved (XEP-0283) */
    struct xep0283 {

        // <moved xmlns='urn:xmpp:moved:1'><new-jid>…</new-jid></moved>
        // Moved statement payload, published on the old account's PEP node.
        struct moved_statement : virtual public spec {
            explicit moved_statement(std::string_view new_jid) : spec("moved") {
                xmlns<urn::xmpp::moved::_1>();
                struct new_jid_el : virtual public spec {
                    new_jid_el(std::string_view j) : spec("new-jid") { text(j); }
                } el(new_jid);
                child(el);
            }
        };

        // <moved xmlns='urn:xmpp:moved:1'><old-jid>…</old-jid></moved>
        // Moved notification payload inside a subscription request.
        struct moved_notification : virtual public spec {
            explicit moved_notification(std::string_view old_jid) : spec("moved") {
                xmlns<urn::xmpp::moved::_1>();
                struct old_jid_el : virtual public spec {
                    old_jid_el(std::string_view j) : spec("old-jid") { text(j); }
                } el(old_jid);
                child(el);
            }
        };
    };

}  // namespace stanza
