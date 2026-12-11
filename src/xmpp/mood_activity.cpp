// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "xmpp/mood_activity.hh"

namespace xmpp {

    std::optional<mood_data> parse_mood(const StanzaView &mood_el)
    {
        if (!mood_el.valid() || mood_el.name() != "mood")
            return std::nullopt;

        mood_data mood;
        for (const auto &ch : mood_el)
        {
            if (ch.name() == "text")
                mood.text = ch.text();
            else if (mood.mood.empty())
                mood.mood = std::string(ch.name());
        }
        return mood;
    }

    std::optional<activity_data> parse_activity(const StanzaView &activity_el)
    {
        if (!activity_el.valid() || activity_el.name() != "activity")
            return std::nullopt;

        activity_data activity;
        for (const auto &ch : activity_el)
        {
            if (ch.name() == "text")
            {
                activity.text = ch.text();
            }
            else if (activity.category.empty())
            {
                activity.category = std::string(ch.name());
                // <category><specific-element/></category>: the specific
                // value is the child element name (e.g. <partying/>).
                for (const auto &sch : ch)
                {
                    activity.specific = std::string(sch.name());
                    break;
                }
            }
        }
        return activity;
    }

    std::string format_mood_summary(const mood_data &mood)
    {
        if (mood.empty())
            return {};
        return mood.text.empty() ? mood.mood
                                  : mood.mood + " — " + mood.text;
    }

    std::string format_activity_summary(const activity_data &activity)
    {
        if (activity.empty())
            return {};
        std::string out = activity.category;
        if (!activity.specific.empty())
            out += "/" + activity.specific;
        if (!activity.text.empty())
            out += " — " + activity.text;
        return out;
    }

} // namespace xmpp
