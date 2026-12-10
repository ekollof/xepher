// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Emoji Markup (XEP-0514) */
    struct xep0514 {

        // <emoji xmlns='urn:xmpp:markup:emoji:0' name='…'>
        //   <hash xmlns='urn:xmpp:hashes:2' algo='…'>b64</hash>
        // </emoji>
        struct emoji : virtual public spec {
            emoji(std::string_view name, std::string_view algo, std::string_view b64)
                : spec("emoji")
            {
                xmlns<urn::xmpp::markup_emoji::_0>();
                attr("name", name);
                struct hash_el : virtual public spec {
                    hash_el(std::string_view a, std::string_view v) : spec("hash") {
                        xmlns<urn::xmpp::hashes::_2>();
                        attr("algo", a);
                        text(v);
                    }
                } h(algo, b64);
                child(h);
            }
        };
    };

}  // namespace stanza
