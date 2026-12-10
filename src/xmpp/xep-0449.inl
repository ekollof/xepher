// This Source Code Form is subject to the terms of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Stickers (XEP-0449) */
    struct xep0449 {

        // <sticker xmlns='urn:xmpp:stickers:0'/>
        struct sticker : virtual public spec {
            sticker() : spec("sticker") { xmlns<urn::xmpp::stickers::_0>(); }
        };
    };

}  // namespace stanza
