// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <string_view>

#include "xmpp/geoloc.hh"

namespace xmpp {

    std::optional<geoloc_data> parse_geoloc(const StanzaView &geoloc_el)
    {
        if (!geoloc_el.valid() || geoloc_el.name() != "geoloc")
            return std::nullopt;

        geoloc_data loc;
        loc.lat       = geoloc_el.child("lat").text();
        loc.lon       = geoloc_el.child("lon").text();
        loc.locality  = geoloc_el.child("locality").text();
        loc.region    = geoloc_el.child("region").text();
        loc.country   = geoloc_el.child("country").text();
        loc.countrycode = geoloc_el.child("countrycode").text();
        loc.postalcode  = geoloc_el.child("postalcode").text();
        loc.venue    = geoloc_el.child("venue").text();
        loc.building = geoloc_el.child("building").text();
        loc.floor    = geoloc_el.child("floor").text();
        loc.room     = geoloc_el.child("room").text();
        loc.street   = geoloc_el.child("street").text();
        loc.name     = geoloc_el.child("name").text();
        loc.accuracy = geoloc_el.child("accuracy").text();
        loc.area        = geoloc_el.child("area").text();
        loc.regioncode  = geoloc_el.child("regioncode").text();
        loc.description = geoloc_el.child("description").text();
        loc.alt         = geoloc_el.child("alt").text();
        loc.altaccuracy = geoloc_el.child("altaccuracy").text();
        loc.bearing     = geoloc_el.child("bearing").text();
        loc.speed       = geoloc_el.child("speed").text();
        loc.datum       = geoloc_el.child("datum").text();
        loc.tzo         = geoloc_el.child("tzo").text();
        loc.uri         = geoloc_el.child("uri").text();
        loc.text      = geoloc_el.child("text").text();
        loc.timestamp = geoloc_el.child("timestamp").text();
        return loc;
    }

    std::string format_geoloc_summary(const geoloc_data &loc)
    {
        std::string out;
        auto append = [&](std::string_view part, std::string_view sep) {
            if (part.empty())
                return;
            if (!out.empty())
                out += sep;
            out += part;
        };

        if (!loc.lat.empty() || !loc.lon.empty())
            out = loc.lat.empty() ? loc.lon
                                  : (loc.lon.empty() ? loc.lat
                                                     : loc.lat + ", " + loc.lon);
        append(loc.locality.empty() ? loc.region : loc.locality,
               out.empty() ? "" : " — ");
        append(loc.country, out.empty() ? "" : ", ");
        if (!loc.text.empty())
            append("(" + loc.text + ")", out.empty() ? "" : " ");
        return out;
    }

} // namespace xmpp
