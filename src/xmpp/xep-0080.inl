// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <string_view>

#include "node.hh"

namespace stanza {

    /* User Location (XEP-0080) — <geoloc> payload builder for PEP publish.
     * An empty <geoloc/> element is the "stop publishing" signal (§4). */
    struct xep0080 {

        struct geoloc : virtual public spec {
            geoloc() : spec("geoloc") {
                xmlns<jabber_org::protocol::geoloc>();
            }

            geoloc& lat(std::string_view v) { return add_child_text("lat", v); }
            geoloc& lon(std::string_view v) { return add_child_text("lon", v); }
            geoloc& locality(std::string_view v) { return add_child_text("locality", v); }
            geoloc& region(std::string_view v) { return add_child_text("region", v); }
            geoloc& country(std::string_view v) { return add_child_text("country", v); }
            geoloc& countrycode(std::string_view v) { return add_child_text("countrycode", v); }
            geoloc& postalcode(std::string_view v) { return add_child_text("postalcode", v); }
            geoloc& venue(std::string_view v) { return add_child_text("venue", v); }
            geoloc& building(std::string_view v) { return add_child_text("building", v); }
            geoloc& floor(std::string_view v) { return add_child_text("floor", v); }
            geoloc& room(std::string_view v) { return add_child_text("room", v); }
            geoloc& street(std::string_view v) { return add_child_text("street", v); }
            geoloc& name(std::string_view v) { return add_child_text("name", v); }
            geoloc& accuracy(std::string_view v) { return add_child_text("accuracy", v); }
            geoloc& area(std::string_view v) { return add_child_text("area", v); }
            geoloc& regioncode(std::string_view v) { return add_child_text("regioncode", v); }
            geoloc& description(std::string_view v) { return add_child_text("description", v); }
            geoloc& alt(std::string_view v) { return add_child_text("alt", v); }
            geoloc& altaccuracy(std::string_view v) { return add_child_text("altaccuracy", v); }
            geoloc& bearing(std::string_view v) { return add_child_text("bearing", v); }
            geoloc& speed(std::string_view v) { return add_child_text("speed", v); }
            geoloc& datum(std::string_view v) { return add_child_text("datum", v); }
            geoloc& tzo(std::string_view v) { return add_child_text("tzo", v); }
            geoloc& uri(std::string_view v) { return add_child_text("uri", v); }
            geoloc& text(std::string_view v) { return add_child_text("text", v); }
            geoloc& timestamp(std::string_view v) { return add_child_text("timestamp", v); }

        private:
            geoloc& add_child_text(std::string_view name, std::string_view v) {
                struct el : virtual public spec {
                    el(std::string_view n, std::string_view t) : spec(n) { text(t); }
                };
                child(el{name, v});
                return *this;
            }
        };
    };

} // namespace stanza
