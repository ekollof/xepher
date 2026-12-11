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

        // One sticker inside a pack: <item><file/><sources/>[<suggest/>]</item>
        struct pack_item : virtual public spec {
            pack_item(xep0447::file f, xep0447::sources s) : spec("item") {
                child(f);
                child(s);
            }
            pack_item& suggest(std::string_view v) {
                struct sug_el : virtual public spec {
                    sug_el(std::string_view t) : spec("suggest") { text(t); }
                } se(v);
                child(se);
                return *this;
            }
        };

        // <pack xmlns='urn:xmpp:stickers:0'> (§4.3.1) — trailing <hash>
        // carries the pack id hash and must match the pubsub item id.
        struct pack : virtual public spec {
            pack() : spec("pack") { xmlns<urn::xmpp::stickers::_0>(); }
            pack& name(std::string_view v) { return add_text_child("name", v); }
            pack& summary(std::string_view v) { return add_text_child("summary", v); }
            pack& restricted() {
                struct r_el : virtual public spec {
                    r_el() : spec("restricted") {}
                };
                child(r_el{});
                return *this;
            }
            pack& add_item(pack_item i) { child(i); return *this; }
            pack& hash(std::string_view algo, std::string_view v) {
                auto h = xep0447::hash(algo, v);
                child(h);
                return *this;
            }

        private:
            pack& add_text_child(std::string_view n, std::string_view v) {
                struct el : virtual public spec {
                    el(std::string_view nn, std::string_view t) : spec(nn) { text(t); }
                };
                child(el{n, v});
                return *this;
            }
        };
    };

}  // namespace stanza
