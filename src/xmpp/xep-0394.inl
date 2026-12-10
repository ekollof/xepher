// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include "node.hh"
#pragma GCC visibility push(default)
#include "ns.hh"
#pragma GCC visibility pop

namespace stanza {

    /* Message Markup (XEP-0394) */
    struct xep0394 {

        // <span start='N' end='M'><emphasis/></span> (offsets in code points)
        struct span : virtual public spec {
            span(std::size_t start, std::size_t end) : spec("span") {
                attr("start", std::to_string(start));
                attr("end", std::to_string(end));
            }

            span& emphasis()
            {
                struct el : virtual public spec { el() : spec("emphasis") {} } e;
                child(e);
                return *this;
            }
            span& strong()
            {
                struct el : virtual public spec { el() : spec("strong") {} } e;
                child(e);
                return *this;
            }
            span& code()
            {
                struct el : virtual public spec { el() : spec("code") {} } e;
                child(e);
                return *this;
            }
            span& deleted()
            {
                struct el : virtual public spec { el() : spec("deleted") {} } e;
                child(e);
                return *this;
            }
        };

        // <bcode start='N' end='M'/>
        struct bcode : virtual public spec {
            bcode(std::size_t start, std::size_t end) : spec("bcode") {
                attr("start", std::to_string(start));
                attr("end", std::to_string(end));
            }
        };

        // <bquote start='N' end='M'/>
        struct bquote : virtual public spec {
            bquote(std::size_t start, std::size_t end) : spec("bquote") {
                attr("start", std::to_string(start));
                attr("end", std::to_string(end));
            }
        };

        // <markup xmlns='urn:xmpp:markup:0'>…</markup>
        struct markup : virtual public spec {
            markup() : spec("markup") { xmlns<urn::xmpp::markup::_0>(); }

            markup& span(span s) { child(s); return *this; }
            markup& bcode(bcode b) { child(b); return *this; }
            markup& bquote(bquote b) { child(b); return *this; }
        };
    };

}  // namespace stanza
