// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <optional>
#include <string>

#include "test_export.hh"
#include "xmpp/stanza_view.hh"

namespace xmpp {

    // Parsed XEP-0080 <geoloc> payload (fields we render).
    struct geoloc_data {
        std::string lat;
        std::string lon;
        std::string locality;
        std::string region;
        std::string country;
        std::string countrycode;
        std::string postalcode;
        std::string venue;
        std::string building;
        std::string floor;
        std::string room;
        std::string street;
        std::string name;
        std::string accuracy;
        std::string area;
        std::string regioncode;
        std::string description;
        std::string alt;
        std::string altaccuracy;
        std::string bearing;
        std::string speed;
        std::string datum;
        std::string tzo;
        std::string uri;
        std::string text;
        std::string timestamp;

        [[nodiscard]] bool empty() const
        {
            return lat.empty() && lon.empty() && locality.empty()
                && region.empty() && country.empty() && countrycode.empty()
                && postalcode.empty() && venue.empty() && building.empty()
                && floor.empty() && room.empty() && street.empty()
                && name.empty() && accuracy.empty() && area.empty()
                && regioncode.empty() && description.empty() && alt.empty()
                && altaccuracy.empty() && bearing.empty() && speed.empty()
                && datum.empty() && tzo.empty() && uri.empty()
                && text.empty();
        }
    };

    // Parse a <geoloc xmlns='http://jabber.org/protocol/geoloc'> element.
    // Nullopt when the element is absent/invalid; an empty element (the
    // "stop publishing" signal) parses to an empty geoloc_data.
    [[nodiscard]] XMPP_TEST_EXPORT std::optional<geoloc_data>
    parse_geoloc(const StanzaView &geoloc_el);

    // One-line summary: "lat, lon — locality, country (text)" with missing
    // parts omitted (locality preferred over region, as in Atom rendering).
    [[nodiscard]] XMPP_TEST_EXPORT std::string
    format_geoloc_summary(const geoloc_data &loc);

} // namespace xmpp
