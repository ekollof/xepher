namespace {

// XEP-0045 §7.2.8: after a nickname-conflict retry we joined under a suffixed
// nick. Switch back to the original once it is free again (the stale occupant
// left or was timed out by the server).
void reclaim_muc_nick(weechat::account &account, weechat::channel &channel)
{
    if (channel.type != weechat::channel::chat_type::MUC
        || channel.revert_nick.empty() || channel.joining)
        return;
    if (channel.own_nick().size() == channel.revert_nick.size()
        && weechat_strcasecmp(std::string(channel.own_nick()).c_str(),
                             channel.revert_nick.c_str()) == 0)
    {
        channel.revert_nick.clear();
        return;
    }
    // remove_member()/set_member_offline() only clear member.present, so a
    // departed ghost still matches find_member_by_nick(); check the flag.
    const std::string ghost = channel.find_member_by_nick(channel.revert_nick);
    if (!ghost.empty())
    {
        if (auto m = channel.member_search(ghost); m && (*m)->present)
            return;
    }

    const std::string nick = channel.revert_nick;
    channel.revert_nick.clear();  // single attempt; a conflict here is reported
    channel.probe_nick = nick;  // so the error names the probed nick
    if (channel.buffer)
        weechat::UiPort::for_buffer(channel.buffer)->printf_info(fmt::format(
            "{}: nickname \"{}\" is free again — switching back",
            WEECHAT_XMPP_PLUGIN_NAME, nick));
    auto pres = stanza::presence()
        .to(fmt::format("{}/{}", channel.id, nick))
        .from(account.jid());
    account.connection.send(pres.build(account.context).get());
}

}  // namespace

bool weechat::connection::presence_handler(xmpp_stanza_t *stanza, bool top_level)
{
    // SM counter incremented in libstrophe wrapper, not here
    // top_level parameter kept for nested/recursive calls

    (void) top_level;
    append_raw_xml_trace(account, "RECV", stanza);

    weechat::user *user;
    weechat::channel *channel;

    const auto pres = ::xmpp::parse_presence(::xmpp::StanzaView(stanza));
    if (!pres.from)
        return 1;

    std::string clientid;
    if (pres.caps)
    {
        const auto &caps = *pres.caps;
        clientid = fmt::format("{}#{}", caps.node, caps.verification);

        // Check if we have this capability hash cached (XEP-0115)
        std::vector<std::string> cached_features;
        if (account.caps_cache_get(caps.verification, cached_features))
        {
            // We have cached features, no need to query
            // Could use cached_features here if needed
        }
        else
        {
            // Not cached, send disco query and mark for caching.
            // Only query full JIDs (with a non-empty resource) — caps are
            // per-client.  A bare JID or a trailing-slash JID (empty resource)
            // is invalid as a disco target and causes the server to return an
            // error that disconnects us.
            const bool has_resource = !pres.from->resource.empty();
            if (has_resource)
            {
                std::string disco_id = stanza::uuid(account.context);
                account.caps_disco_queries[disco_id] = caps.verification;

                account.connection.send(stanza::iq()
                            .from(pres.to ? pres.to->full : "")
                            .to(pres.from->full)
                            .type("get")
                            .id(disco_id)
                            .xep0030()
                            .query()
                            .build(account.context)
                            .get());
            }
        }
    }

    {
        channel = nullptr;
        if (auto ch_it = account.channels.find(pres.from->bare); ch_it != account.channels.end())
        {
            auto& [_, ch] = *ch_it;
            channel = &ch;
        }
    }
    
    // Note: We don't auto-create PM channels from presence anymore.
    // PM channels are only created when:
    // - User explicitly opens with /query
    // - We receive a message from them
    // This allows roster contacts to appear in account nicklist instead of creating buffers

    // Error presences without an <error/> child carry no reason to act on,
    // but must still release a stuck join below.
    if (pres.type && *pres.type == "error" && channel && !pres.error)
    {
        if (channel->type == weechat::channel::chat_type::MUC && channel->joining)
        {
            channel->joining = false;
            channel->join_conflict_retries = 0;
            channel->join_password.clear();
            channel->rejoin_suppress_catchup = false;
        }
        weechat::UiPort::for_buffer(account.buffer)->printf_network(
            fmt::format("[DEBUG] Received error presence without payload from {} (presence)",
                        pres.from->full.c_str()));
        return 1;
    }

    if (pres.type && *pres.type == "error" && channel && pres.error)
    {
        const auto &error = *pres.error;
        const char *error_reason = error.reason.c_str();
        const char *from_str = pres.from->full.c_str();

        const bool muc_channel =
            channel->type == weechat::channel::chat_type::MUC;
        // Any error answered to a room we are joining ends the join attempt:
        // a stale `joining` makes self-ping skip the room forever.
        const bool was_joining = muc_channel && channel->joining;
        bool join_retry_sent = false;

        // Only log if the error has meaningful information
        // Skip generic "Unspecified" errors that don't have useful context
        if (error.reason != "Unspecified" || error.description)
        {
            const bool nick_conflict =
                pres.has_muc && muc_channel
                && error.reason == "Nickname Conflict";
            const bool join_conflict = nick_conflict && channel->joining;
            const bool membership_required =
                pres.has_muc && error.reason == "Not on Member List";
            auto ui = weechat::UiPort::for_buffer(channel->buffer);

            // Conflicts and nick-change refusals print their own line below.
            if (!join_conflict && !nick_conflict)
            {
                const bool remote_not_found = error.reason == "Remote server not found";
                const bool remote_unreachable = error.reason == "Remote server unreachable";
                std::string msg;
                if (remote_unreachable || remote_not_found)
                {
                    // Name the unreachable domain and the consequence instead
                    // of a bare "(Server-to-server connection failed: …)".
                    const std::string_view from_bare = pres.from->bare;
                    const auto at = from_bare.find('@');
                    const std::string_view domain =
                        at == std::string_view::npos ? std::string_view{} : from_bare.substr(at + 1);
                    std::string_view detail;
                    if (error.description)
                    {
                        detail = *error.description;
                        constexpr std::string_view prefix = "Server-to-server connection failed: ";
                        if (detail.starts_with(prefix))
                            detail.remove_prefix(prefix.size());
                    }
                    const std::string detail_part =
                        detail.empty() ? std::string{} : fmt::format(" ({})", detail);
                    if (domain.empty())
                    {
                        msg = fmt::format("[!]\t{}{}{}",
                                          weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str(),
                                          remote_not_found ? "Remote server not found" : "Remote server unreachable",
                                          detail_part);
                    }
                    else if (remote_not_found)
                    {
                        msg = fmt::format("[!]\t{}Remote server not found — no reachable XMPP service for {} via server-to-server{}; delivery to users on that server may fail until it returns",
                                          weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str(),
                                          domain, detail_part);
                    }
                    else
                    {
                        msg = fmt::format("[!]\t{}Remote server unreachable — could not reach {} via server-to-server{}; delivery to users on that server may fail until it returns",
                                          weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str(),
                                          domain, detail_part);
                    }
                }
                else
                {
                    msg = fmt::format("[!]\t{}{}{}{}{}{}",
                                      weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str(),
                                      pres.has_muc ? "MUC " : "",
                                      error_reason,
                                      error.description ? " (" : "",
                                      error.description ? error.description->c_str() : "",
                                      error.description ? ")" : "");
                }
                ui->printf(msg);
            }

            if (join_conflict)
            {
                const std::string attempted = !pres.from->resource.empty()
                    ? pres.from->resource : std::string(channel->own_nick());

                if (channel->join_conflict_retries == 0 && !attempted.empty())
                {
                    // XEP-0045 §7.2.8: the desired nick is already in use,
                    // often by our own stale session after a drop or reload.
                    // Retry once with a suffixed nick instead of giving up.
                    channel->join_conflict_retries = 1;
                    if (channel->revert_nick.empty())
                        channel->revert_nick = attempted;
                    const std::string retry_nick = attempted + "_";
                    ui->printf_info(fmt::format(
                        "{}: nickname \"{}\" is in use — retrying as \"{}\"",
                        WEECHAT_XMPP_PLUGIN_NAME, attempted, retry_nick));
                    ::xmpp::send_muc_join_presence(
                        account, fmt::format("{}/{}", channel->id, retry_nick),
                        channel->join_password);
                    join_retry_sent = true;
                }
                else
                {
                    channel->join_conflict_retries = 0;
                    channel->join_password.clear();
                    channel->revert_nick.clear();
                    ui->printf_error(fmt::format(
                        "{}: nickname is still in use — a previous session may "
                        "still be joined; join with another nick: /join {}/<nick>",
                        WEECHAT_XMPP_PLUGIN_NAME, channel->id));
                }
            }
            else if (nick_conflict)
            {
                // Refused /nick, or a reclaim probe that lost the race. The
                // error's from is the old nick (XEP-0045 Example 52), so
                // name the nick that was actually requested: the probe
                // first (it predates any /nick issued after it), then the
                // tracked /nick, then the from as a last resort.
                std::string attempted;
                if (!channel->probe_nick.empty())
                {
                    attempted = channel->probe_nick;
                    channel->probe_nick.clear();
                }
                else if (!channel->pending_nick.empty())
                {
                    attempted = channel->pending_nick;
                    channel->pending_nick.clear();
                }
                else
                    attempted = !pres.from->resource.empty()
                        ? pres.from->resource : std::string(channel->own_nick());
                const std::string current{channel->own_nick()};
                ui->printf_error(fmt::format(
                    "{}: nickname \"{}\" is already in use in this room — "
                    "staying as \"{}\"",
                    WEECHAT_XMPP_PLUGIN_NAME, attempted, current));
            }
            else if (membership_required)
            {
                ui->printf_error(fmt::format(
                    "{}: this room may require membership — "
                    "try /mucregister [nick] or /mucregister query",
                    WEECHAT_XMPP_PLUGIN_NAME));
                channel->pending_nick.clear();
            }
            else
            {
                // Any other refusal (not-acceptable, forbidden, …) answers
                // an outstanding nick request, if any: drop it like the
                // conflict path does rather than leaving it stale.
                channel->pending_nick.clear();
            }
        }
        else
        {
            // Debug: log unspecified errors with JID
            weechat::UiPort::for_buffer(account.buffer)->printf_network(
                fmt::format("[DEBUG] Received unspecified error from {} (presence)", from_str));
        }

        // Any failed join attempt (password required, banned, max users, a
        // second conflict, an undescribed or payload-less error, …) must not
        // leave us stuck in the joining state: self-ping skips rooms while
        // it is set. A conflict retry keeps joining until its own result
        // arrives.
        if (was_joining && !join_retry_sent)
        {
            channel->joining = false;
            channel->join_conflict_retries = 0;
            channel->join_password.clear();
            channel->rejoin_suppress_catchup = false;
        }
        return 1;
    }

    if (pres.muc_user)
    {
        const auto &x = *pres.muc_user;
        bool is_nick_change = false;
        bool is_new_room = false;
        bool is_server_nick = false;
        bool presence_is_self = false;
        bool saw_removal_status = false;
        std::string self_real_jid_storage;
        const std::string removal_nick = pres.from ? pres.from->resource : std::string{};
        std::string removal_reason;
        if (!x.items.empty() && !x.items.front().reason.empty())
            removal_reason = x.items.front().reason;
        else if (pres.status)
            removal_reason = *pres.status;
        for (int status : x.statuses)
        {
            switch (status)
            {
                case 100: // Non-Anonymous: [message | Entering a room]: Inform user that any occupant is allowed to see the user's full JID
                    break;
                case 101: // Affiliation change: room visibility changed, JID now visible to all
                    if (channel)
                    {
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Your affiliation changed; your full JID is now visible to all occupants",
                                weechat::RuntimePort::default_runtime().xmpp_color("gray")));
                    }
                    break;
                case 102: // : [message | Configuration change]: Inform occupants that room now shows unavailable members
                    if (channel)
                        channel->set_show_unavailable_members(true);
                    break;
                case 103: // : [message | Configuration change]: Inform occupants that room now does not show unavailable members
                    if (channel)
                        channel->set_show_unavailable_members(false);
                    break;
                case 104: // : [message | Configuration change]: Inform occupants that a non-privacy-related room configuration change has occurred
                    // Re-fetch disco#info so the buffer's "modes" string reflects
                    // the new configuration. Drop the idempotency marker so the
                    // query actually goes out (the in-flight map is keyed by IQ id,
                    // not room JID, so concurrent queries for the same room are
                    // already de-duplicated there).
                    if (channel && channel->type == weechat::channel::chat_type::MUC)
                    {
                        account.muc_modes_fetched.erase(channel->id);
                        std::string modes_id = stanza::uuid(account.context);
                        account.muc_modes_queries[modes_id] = channel->id;
                        account.muc_modes_fetched.insert(channel->id);
                        account.connection.send(
                            stanza::iq()
                                .type("get")
                                .to(channel->id)
                                .id(modes_id)
                                .xep0030()
                                .query()
                                .build(account.context)
                                .get()
                        );
                    }
                    break;
                case 110: // Self-Presence: [presence | Any room presence]: Inform user that presence refers to one of its own room occupants
                    presence_is_self = true;
                    if (channel && !pres.from->resource.empty())
                        channel->set_self_nick(pres.from->resource);
                    // Status 110 is sent last in the initial presence flood — clear joining flag.
                    // Status 110 is also delivered when any other resource joins the same room
                    // (the server re-sends the full occupant list to all members).  Guard against
                    // spurious re-triggering by only running the MAM catch-up when we were
                    // actually in the joining state (joining == true means this is the first
                    // status-110 for this session).  If joining is already false we are already
                    // in the room and this is just a roster update — do nothing.
                    // Quiet self-ping rejoins restore presence only: fetch just
                    // new messages and skip the first-join replay/disco work, so
                    // a slow network cannot trigger a full history replay.
                    if (channel)
                    {
                        const bool was_joining = channel->joining;
                        const bool quiet_rejoin = channel->rejoin_suppress_catchup;
                        channel->joining = false;
                        channel->rejoin_suppress_catchup = false;
                        if (was_joining)
                        {
                            channel->join_conflict_retries = 0;
                            channel->join_password.clear();
                            reclaim_muc_nick(account, *channel);
                        }

                        // MAM catch-up for MUC: fetch messages missed since last
                        // disconnect.  Mirror the same pattern used for PM channels
                        // in channel.cpp so we recover missed messages on reconnect.
                        if (was_joining && channel->type == weechat::channel::chat_type::MUC)
                        {
                            time_t now = time(nullptr);
                            time_t start;

                            // Load persisted last-fetch timestamp from LMDB.
                            if (channel->last_mam_fetch == 0)
                                channel->last_mam_fetch =
                                    account.mam_cache_get_last_timestamp(channel->id);

                            // -1 means "channel was closed cleanly" — treat as fresh.
                            if (channel->last_mam_fetch == static_cast<time_t>(-1))
                            {
                                channel->last_mam_fetch = 0;
                                account.mam_cache_set_last_timestamp(channel->id, 0);
                            }

                            // Replay LMDB-cached messages only for a real first
                            // join; a quiet self-ping rejoin already showed them.
                            if (!quiet_rejoin && channel->last_mam_fetch > 0)
                                account.mam_cache_load_messages(channel->id, channel->buffer);

                            // Quiet rejoin: we were in the room, so only ask for
                            // messages since the last fetch. With no known
                            // fetch point there is nothing targeted to ask
                            // for — skip rather than replaying the full
                            // window. Real joins always do the full
                            // configured history fetch.
                            const bool skip_fetch = quiet_rejoin
                                && channel->last_mam_fetch <= 0;
                            if (!skip_fetch)
                            {
                                if (quiet_rejoin && channel->last_mam_fetch > 0)
                                    start = channel->last_mam_fetch;
                                else if (channel->last_mam_fetch > 0 &&
                                    (now - channel->last_mam_fetch) < 300 &&
                                    !was_joining)
                                    start = channel->last_mam_fetch;
                                else {
                                    time_t fetch_days = weechat::config::instance
                                        ? static_cast<time_t>(weechat::config::instance->look.mam_fetch_days.integer())
                                        : 3;
                                    start = now - (fetch_days * 86400);
                                }
                            }

                            time_t end = now;
                            std::string mam_uuid = stanza::uuid(account.context);
                            if (!mam_uuid.empty() && !skip_fetch)
                                channel->fetch_mam(mam_uuid.c_str(), &start, &end, nullptr);
                        }

                        // docs/planning-muc-omemo.md §2.2: After initial self-presence (110)
                        // on MUC join, kick off member list discovery so we can obtain
                        // real JIDs for all occupants (required for MUC OMEMO).
                        // We use disco#items here; results are handled in iq_handler.
                        if (was_joining && !quiet_rejoin
                            && channel->type == weechat::channel::chat_type::MUC)
                        {
                            std::string disco_id = stanza::uuid(account.context);
                            account.connection.send(
                                stanza::iq()
                                    .type("get")
                                    .to(channel->id)
                                    .id(disco_id)
                                    .xep0030()
                                    .query_items()
                                    .build(account.context)
                                    .get()
                            );

                            // docs/planning-muc-omemo.md §2.2: Send XEP-0045 muc#admin affiliation
                            // queries (member/admin/owner) as fallback to obtain real JIDs for
                            // more occupants. Results are handled by the muc#admin handler in
                            // iq_handler (which feeds them through add_member + centralized
                            // devicelist request).
                            {
                                for (const char *aff : {"member", "admin", "owner"}) {
                                    std::string admin_id = stanza::uuid(account.context);
                                    stanza::xep0045admin::query q;
                                    stanza::xep0045admin::item_by_affiliation it(aff);
                                    q.item(it);

                                    auto adm_iq = stanza::iq()
                                        .type("get")
                                        .to(channel->id)
                                        .id(admin_id);
                                    adm_iq.muc_admin(q);
                                    account.connection.send(adm_iq.build(account.context).get());
                                }
                            }

                            // XEP-0045 §6.4 / §6.5: discover the room's mode flags
                            // (muc_moderated, muc_membersonly, …) and muc#roominfo
                            // metadata so we can render the buffer's "modes" property
                            // IRC-style. Idempotent: only one in-flight query per room
                            // at a time. Mark the room as "fetched" once we have sent
                            // the request so subsequent joins don't re-query.
                            if (!account.muc_modes_fetched.contains(channel->id))
                            {
                                std::string modes_id = stanza::uuid(account.context);
                                account.muc_modes_queries[modes_id] = channel->id;
                                account.muc_modes_fetched.insert(channel->id);
                                account.connection.send(
                                    stanza::iq()
                                        .type("get")
                                        .to(channel->id)
                                        .id(modes_id)
                                        .xep0030()
                                        .query()
                                        .build(account.context)
                                        .get()
                                );
                            }
                        }
                        // §7.7: re-apply directed room presence after (re)join.
                        if (was_joining
                            && (!channel->room_presence_show.empty()
                                || !channel->room_presence_status.empty()))
                        {
                            auto room_pres = stanza::presence()
                                .to(fmt::format("{}/{}", channel->id, pres.from->resource))
                                .from(account.jid())
                                .id(stanza::uuid(account.context));
                            if (!channel->room_presence_show.empty())
                                room_pres.show(channel->room_presence_show);
                            if (!channel->room_presence_status.empty())
                                room_pres.status(channel->room_presence_status);
                            account.connection.send(room_pres.build(account.context).get());
                        }
                    }
                    break;
                case 170: // Logging Active: room logging enabled — privacy notice
                    if (channel)
                    {
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Warning: room logging is now {}enabled{} — messages are being stored",
                                weechat::RuntimePort::default_runtime().xmpp_color("yellow"),
                                weechat::RuntimePort::default_runtime().xmpp_color("yellow,bold"),
                                weechat::RuntimePort::default_runtime().xmpp_color("reset")));
                    }
                    break;
                case 171: // Logging disabled
                    if (channel)
                    {
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Room logging is now disabled",
                                weechat::RuntimePort::default_runtime().xmpp_color("gray")));
                    }
                    break;
                case 172: // Room is now non-anonymous (full JIDs visible)
                    if (channel)
                    {
                        channel->set_muc_anonymity(
                            weechat::channel::muc_info::anonymity::nonanonymous);
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Room is now {}non-anonymous{} — full JIDs are visible to all occupants",
                                weechat::RuntimePort::default_runtime().xmpp_color("yellow"),
                                weechat::RuntimePort::default_runtime().xmpp_color("yellow,bold"),
                                weechat::RuntimePort::default_runtime().xmpp_color("reset")));
                    }
                    break;
                case 173: // Room is now semi-anonymous
                    if (channel)
                    {
                        channel->set_muc_anonymity(
                            weechat::channel::muc_info::anonymity::semianonymous);
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Room is now semi-anonymous — full JIDs visible to moderators only",
                                weechat::RuntimePort::default_runtime().xmpp_color("gray")));
                    }
                    break;
                case 174: // Room is now fully-anonymous
                    if (channel)
                    {
                        channel->set_muc_anonymity(
                            weechat::channel::muc_info::anonymity::anonymous);
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Room is now fully-anonymous — JIDs are hidden from all occupants",
                                weechat::RuntimePort::default_runtime().xmpp_color("gray")));
                    }
                    break;
                case 201: // New room created — must accept default config to unlock it
                    is_new_room = true;
                    if (channel)
                    {
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] New room created; accepting default configuration",
                                weechat::RuntimePort::default_runtime().xmpp_color("gray")));
                    }
                    break;
                case 210: // Server assigned/modified nick
                    is_server_nick = true;
                    break;
                case 301: // : [presence | Removal from room]: Inform user that he or she has been banned from the room
                    saw_removal_status = true;
                    if (channel)
                    {
                        std::string msg = fmt::format("[!]\t{}Banned from Room", weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str());
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags(
    0, "xmpp_presence,notify_none,no_trigger", msg);
                    }
                    break;
                case 303: // Nick change — this unavailable presence means occupant is changing nick
                    is_nick_change = true;
                    break;
                case 307: // : [presence | Removal from room]: Inform user that he or she has been kicked from the room
                    saw_removal_status = true;
                    if (channel)
                    {
                        std::string msg = fmt::format("[!]\t{}Kicked from room", weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str());
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags(
    0, "xmpp_presence,notify_none,no_trigger", msg);
                    }
                    break;
                case 321: // : [presence | Removal from room]: Inform user that he or she is being removed from the room because of an affiliation change
                    saw_removal_status = true;
                    if (channel)
                    {
                        std::string msg = fmt::format("[!]\t{}Room Affiliation changed, kicked", weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str());
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags(
    0, "xmpp_presence,notify_none,no_trigger", msg);
                    }
                    break;
                case 322: // : [presence | Removal from room]: Inform user that he or she is being removed from the room because the room has been changed to members-only and the user is not a member
                    saw_removal_status = true;
                    if (channel)
                    {
                        std::string msg = fmt::format("[!]\t{}Room now members-only, kicked", weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str());
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags(
    0, "xmpp_presence,notify_none,no_trigger", msg);
                    }
                    break;
                case 332: // : [presence | Removal from room]: Inform user that he or she is being removed from the room because of a system shutdown
                    saw_removal_status = true;
                    if (channel)
                    {
                        std::string msg = fmt::format("[!]\t{}Room Shutdown", weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str());
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags(
    0, "xmpp_presence,notify_none,no_trigger", msg);
                    }
                    break;
                case 333: // §11.1: [presence | Removal from room]: removed by the service because of a technical problem
                    saw_removal_status = true;
                    if (channel)
                    {
                        std::string msg = fmt::format("[!]\t{}Removed by service (error){}{}",
                                                      weechat::RuntimePort::default_runtime().xmpp_color("gray").c_str(),
                                                      removal_nick.empty() ? std::string{} : fmt::format(": {}", removal_nick),
                                                      removal_reason.empty() ? std::string{} : fmt::format(" — {}", removal_reason));
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags(
    0, "xmpp_presence,notify_none,no_trigger", msg);
                    }
                    break;
                default:
                    break;
            }
        }

        for (const auto &item : x.items)
        {
            const std::string role = item.role.value_or("");
            const std::string affiliation = item.affiliation.value_or("");
            const std::string client_jid = item.real_jid ? *item.real_jid : clientid;

            user = weechat::user::search(&account, pres.from->full);
            if (!user)
            {
                const std::string name = pres.from->full;
                const std::string nick = ::xmpp::presence_display_name(
                    pres.from->bare, pres.from->resource, pres.from->full,
                    channel ? std::string_view(channel->id) : std::string_view{});
                auto [it_u, _ins_u] = account.users.emplace(std::piecewise_construct,
                                              std::forward_as_tuple(name),
                                              std::forward_as_tuple(&account, channel, name, nick));
                auto& [_, u] = *it_u;
                user = &u;
            }
            user->profile.status_text = pres.status;
            user->profile.status = pres.show;
            user->profile.idle = pres.idle_since
                ? fmt::format("{}", *pres.idle_since) : std::string();
            user->is_away = pres.show && *pres.show == "away";
            user->profile.role = role.empty() ? std::nullopt : std::optional<std::string>(role);
            user->profile.affiliation = (!affiliation.empty() && affiliation != "none")
                ? std::optional<std::string>(affiliation) : std::nullopt;

            // XEP-0384 §5.8.1: drop banned / de-affiliated users from encrypt targets.
            if (channel
                && channel->type == weechat::channel::chat_type::MUC
                && item.real_jid
                && (affiliation == "none" || affiliation == "outcast"))
            {
                channel->unregister_omemo_recipient(*item.real_jid);
            }

            if (channel)
            {
                if (pres.signature && channel->type != weechat::channel::chat_type::MUC)
                {
                    // XEP-0027: signature is over <status/> CDATA (may be empty).
                    const std::string_view status_text =
                        pres.status ? std::string_view(*pres.status)
                                    : std::string_view{};
                    user->profile.pgp_id = account.pgp.verify(
                        channel->buffer, status_text, *pres.signature);
                    if (user->profile.pgp_id.has_value())
                        channel->pgp.ids.emplace(user->profile.pgp_id.value());
                }

                if (weechat_strcasecmp(role.c_str(), "none") == 0)
                {
                    if (is_nick_change && channel)
                    {
                        // Status 303: nick change — print rename notice instead of "left".
                        // Drop the old occupant from members + nicklist so the ghost
                        // nick does not linger until the next full presence flood.
                        const char *old_nick = !pres.from->resource.empty()
                            ? pres.from->resource.c_str() : pres.from->full.c_str();
                        const std::string new_nick = item.nick.value_or(std::string{});
                        if (!new_nick.empty())
                        {
                            const char *nick_tags = channel->smart_filter_nick(old_nick)
                                ? "xmpp_presence,nick,log4,xmpp_smart_filter,no_trigger"
                                : "xmpp_presence,nick,log4,no_trigger";
                            weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                                0, nick_tags,
                                fmt::format("{}{}{} is now known as {}{}",
                                    weechat::RuntimePort::default_runtime().xmpp_color("irc.color.nick_change"),
                                    old_nick,
                                    weechat::RuntimePort::default_runtime().xmpp_color("reset"),
                                    weechat::RuntimePort::default_runtime().xmpp_color("irc.color.nick_change"),
                                    new_nick));
                        }
                        channel->finish_nick_change(pres.from->full, new_nick);
                        // Self nick change: keep account default nick in sync so
                        // subsequent joins (and /nick with no args) show the new nick.
                        // A server may omit 110 on the self 303; match the
                        // change against the nick we requested as a fallback so
                        // a pending revert cannot later undo a nick we chose.
                        const bool self_change = presence_is_self
                            || (!new_nick.empty()
                                && !channel->pending_nick.empty()
                                && weechat_strcasecmp(new_nick.c_str(),
                                    channel->pending_nick.c_str()) == 0
                                && !pres.from->resource.empty()
                                && channel->own_nick().size() == pres.from->resource.size()
                                && weechat_strcasecmp(
                                    std::string(channel->own_nick()).c_str(),
                                    pres.from->resource.c_str()) == 0);
                        if (self_change && !new_nick.empty())
                        {
                            account.nickname(new_nick);
                            if (channel)
                            {
                                channel->set_self_nick(new_nick);
                                // An explicit /nick succeeded; it supersedes a
                                // pending conflict-retry revert.
                                channel->revert_nick.clear();
                            }
                            channel->pending_nick.clear();
                        }
                        // user pointer may be invalidated by finish_nick_change
                        user = nullptr;
                    }
                    else if (user->profile.affiliation.has_value())
                        channel->set_member_offline(pres.from->full, user);
                    else
                        channel->remove_member(pres.from->full,
                                               pres.status.value_or(""));
                }
                else
                {
                    std::optional<std::string_view> real_jid_sv;
                    if (item.real_jid)
                        real_jid_sv = *item.real_jid;
                    else if (presence_is_self)
                    {
                        self_real_jid_storage = account.jid();
                        if (!self_real_jid_storage.empty())
                            real_jid_sv = self_real_jid_storage;
                    }

                    channel->add_member(pres.from->full, client_jid,
                                        real_jid_sv,
                                        user,
                                        {.announce_join = true, .online = true});

                    if (is_server_nick && channel)
                    {
                        const char *assigned = !pres.from->resource.empty()
                            ? pres.from->resource.c_str() : pres.from->full.c_str();
                        if (presence_is_self && assigned && *assigned)
                            channel->set_self_nick(assigned);
                        weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                            0, "xmpp_presence,notify_none,no_trigger",
                            fmt::format("{}[Room] Server assigned you the nick: {}{}{}",
                                weechat::RuntimePort::default_runtime().xmpp_color("gray"),
                                weechat::RuntimePort::default_runtime().xmpp_color("irc.color.nick_change"),
                                assigned,
                                weechat::RuntimePort::default_runtime().xmpp_color("reset")));
                    }
                }
            }
        }

        if (is_new_room && channel)
        {
            // Status 201: new room was created.
            const std::string room_jid = pres.from->bare;

            // XEP-0045 §10.1 reserved room flow: /create --reserved suppresses
            // the auto-empty submit so the room stays locked. The user is
            // expected to run /setmodes (or /affiliation, /destroy) to
            // configure it before anyone else joins.
            if (account.muc_reserved_pending.contains(room_jid))
            {
                account.muc_reserved_pending.erase(room_jid);
                // Trigger a form fetch so /setmodes --confirm has something
                // to mutate immediately on the first invocation.
                std::string get_id = stanza::uuid(account.context);
                weechat::account::muc_owner_query_info info{
                    room_jid,
                    channel->buffer,
                    weechat::account::muc_owner_kind::config_get
                };
                account.muc_owner_queries[get_id] = info;
                stanza::xep0045::xep0045owner::query q;
                auto get_iq = stanza::iq().type("get").to(room_jid).id(get_id);
                get_iq.muc_owner(q);
                account.connection.send(get_iq.build(account.context).get());
                weechat::UiPort::for_buffer(channel->buffer)->printf_date_tags_network(
                    0, "xmpp_presence,notify_none,no_trigger",
                    fmt::format("{}[Room] reserved room created (locked) — use /setmodes, "
                        "/affiliation, or /destroy to configure",
                        weechat::RuntimePort::default_runtime().xmpp_color("yellow")));
            }
            else
            {
                // Instant room: send empty config submit to unlock it with
                // server defaults.
                struct x_data_submit : stanza::spec {
                    x_data_submit() : spec("x") {
                        xmlns<jabber::x::data>();
                        attr("type", "submit");
                    }
                };

                struct muc_owner_query : stanza::spec {
                    muc_owner_query(x_data_submit &x) : spec("query") {
                        xmlns<jabber_org::protocol::muc::owner>();
                        child(x);
                    }
                };

                struct room_unlock_iq : stanza::spec {
                    room_unlock_iq(std::string_view to_, std::string_view id_,
                                   muc_owner_query &q) : spec("iq") {
                        attr("type", "set");
                        attr("to", to_);
                        attr("id", id_);
                        child(q);
                    }
                };

                x_data_submit xd;
                muc_owner_query owner_q(xd);
                std::string unlock_id = stanza::uuid(account.context);
                room_unlock_iq unlock_iq(room_jid, unlock_id, owner_q);
                account.connection.send(unlock_iq.build(account.context).get());
            }
        }

        // The preferred nick may have just become free (occupant left, timed
        // out, or changed nick); reclaim it if so. Runs after both the
        // set_member_offline and remove_member paths. Skipped when we were
        // just removed ourselves (kick/ban/…): firing there would waste the
        // single reclaim attempt while we are already out of the room.
        if (channel)
        {
            if (presence_is_self && saw_removal_status)
            {
                channel->revert_nick.clear();
                channel->pending_nick.clear();
                channel->probe_nick.clear();
            }
            else
                reclaim_muc_nick(account, *channel);
        }
    }
    else
    {
        user = user::search(&account, pres.from->full);
        if (!user)
        {
            const std::string name = pres.from->full;
            const std::string nick = ::xmpp::presence_display_name(
                pres.from->bare, pres.from->resource, pres.from->full,
                channel ? std::string_view(channel->id) : std::string_view{});
            auto [it_u, _ins_u] = account.users.emplace(std::piecewise_construct,
                                          std::forward_as_tuple(name),
                                          std::forward_as_tuple(&account, channel, name, nick));
            auto& [_, u] = *it_u;
            user = &u;
        }
        user->profile.status_text = pres.status;
        user->profile.status = pres.show;
        user->profile.idle = pres.idle_since
            ? fmt::format("{}", *pres.idle_since) : std::string();
        user->is_away = pres.show && *pres.show == "away";
        user->profile.role = std::nullopt;
        user->profile.affiliation = std::nullopt;

        // For roster contacts (not in a MUC), manage account buffer nicklist
        if (!channel)
        {
            const std::string &bare_jid = pres.from->bare;
            const bool unavailable = pres.type && *pres.type == "unavailable";

            if (!unavailable)
            {
                user->is_online = true;
                user->is_away = pres.show && *pres.show == "away";
            }
            else
            {
                user->is_online = false;
            }

            if (account.roster.contains(bare_jid)
                && account.roster[bare_jid].subscription != "none")
            {
                account.update_roster_nicklist_entry(bare_jid);
            }
            else if (!unavailable)
            {
                user->nicklist_remove(&account, nullptr);
                user->nicklist_add(&account, nullptr);
            }
            else
            {
                user->nicklist_remove(&account, nullptr);
            }
        }
        
        if (channel)
        {
            if (pres.signature && channel->type != weechat::channel::chat_type::MUC)
            {
                // XEP-0027: signature is over <status/> CDATA (may be empty).
                const std::string_view status_text =
                    pres.status ? std::string_view(*pres.status)
                                : std::string_view{};
                user->profile.pgp_id = account.pgp.verify(
                    channel->buffer, status_text, *pres.signature);
                if (user->profile.pgp_id.has_value())
                    channel->pgp.ids.emplace(user->profile.pgp_id.value());
            }

            if (user->profile.role.has_value())
                channel->remove_member(pres.from->full, pres.status.value_or(""));
            else
                channel->add_member(pres.from->full, clientid, std::nullopt, user);
        }
    }

    // XEP-0283: Moved — detect JID migration notice in subscription requests.
    // Per §4.3, when we receive <presence type='subscribe'> containing
    // <moved xmlns='urn:xmpp:moved:1'><old-jid>…</old-jid></moved>, the
    // sender's new JID is pres.from->bare and the old JID is in <old-jid>.
    // When the old JID is a roster contact with an approved subscription,
    // verify by fetching its published moved statement (PEP); the result
    // is reported in the account buffer. Migration completes via the
    // normal manual subscription approval — no automatic roster changes.
    if (pres.type && *pres.type == "subscribe")
    {
        const auto presence_view = ::xmpp::StanzaView(stanza);
        const auto moved_elem = presence_view.child("moved", "urn:xmpp:moved:1");
        if (moved_elem.valid())
        {
            const std::string old_jid_str = moved_elem.child("old-jid").text();
            const char *new_jid = pres.from->bare.c_str();
            if (!old_jid_str.empty() && new_jid)
            {
                weechat::UiPort::for_buffer(account.buffer)->printf_date_tags_network(
                    0, "xmpp_presence,notify_highlight",
                    fmt::format("{}Contact {}{}{} has moved to {}{}{} — verify and update your roster",
                        weechat::RuntimePort::default_runtime().xmpp_color("yellow"),
                        weechat::RuntimePort::default_runtime().xmpp_color("bold"),
                        old_jid_str,
                        weechat::RuntimePort::default_runtime().xmpp_color("reset"),
                        weechat::RuntimePort::default_runtime().xmpp_color("bold"),
                        new_jid,
                        weechat::RuntimePort::default_runtime().xmpp_color("reset")));

                if (auto roster_it = account.roster.find(old_jid_str);
                    roster_it != account.roster.end()
                    && (roster_it->second.subscription == "from"
                        || roster_it->second.subscription == "both"))
                {
                    const std::string verify_id = stanza::uuid(account.context);
                    account.moved_queries[verify_id] =
                        {std::string(new_jid), old_jid_str, account.buffer};
                    auto iq = stanza::iq()
                        .type("get")
                        .from(account.jid())
                        .to(old_jid_str)
                        .id(verify_id)
                        .pubsub(stanza::xep0060::pubsub().items(
                            stanza::xep0060::items("urn:xmpp:moved:1")
                                .item(stanza::xep0060::item().id("current"))));
                    account.connection.send(iq.build(account.context).get());
                }
            }
        }
    }

    // XEP-0153: vCard-Based Avatars — parse photo hash from presence <x>
    {
        const auto presence_view = ::xmpp::StanzaView(stanza);
        const auto vcard_x = presence_view.child("x", "vcard-temp:x:update");
        bool is_muc_presence = channel && channel->type == weechat::channel::chat_type::MUC;
        if (vcard_x.valid() && user)
        {
            const auto photo = vcard_x.child("photo");
            const std::string photo_hash_str = photo.valid() ? photo.text() : std::string{};
            const std::string_view photo_hash = photo_hash_str;
            if (!photo_hash.empty() && !is_muc_presence)
            {
                // Store the vCard avatar hash if we don't already have one
                // from XEP-0084 (prefer PEP avatar over legacy vCard avatar)
                if (user->profile.avatar_hash.empty())
                    user->profile.avatar_hash = photo_hash;
                // Auto-fetch vCard to retrieve the photo and profile info if
                // we haven't fetched it yet, or if the hash changed.
                bool hash_changed = (user->profile.avatar_hash != photo_hash);
                if (!user->profile.vcard_fetched || hash_changed)
                {
                    // Use the bare JID for the vCard request
                    if (auto from_full = presence_view.from())
                    {
                        std::string bare = jid(nullptr, from_full->data()).bare;
                        if (!bare.empty())
                        {
                            std::shared_ptr<xmpp_stanza_t> iq {
                                ::xmpp::xep0054::vcard_request(account.context, bare.c_str()),
                                xmpp_stanza_release};
                            send(iq.get());
                        }
                    }
                }
            }
            else if (!photo_hash.empty() && is_muc_presence)
            {
                // XEP-0398 §4/§5.1: a converting service injects the vCard
                // photo hash into directed MUC presences, and occupants
                // have no mutual presence subscription — XEP-0153 is the
                // download path. Address the occupant's real JID (known in
                // non-anonymous rooms); asking the room bare JID for a
                // vCard is meaningless. Anonymous/semi-anonymous occupants
                // expose no real JID, so there is nothing to fetch.
                std::string target_bare;
                // Self-presence also lands here: add_member seeds the self
                // member's real_jid with our own JID, so no special case.
                if (auto m = channel->member_search(pres.from->full);
                    m && (*m)->real_jid)
                    target_bare = ::jid(nullptr, *(*m)->real_jid).bare;

                if (!target_bare.empty() && target_bare != pres.from->bare)
                {
                    const bool hash_changed = user->profile.avatar_hash != photo_hash;
                    if (hash_changed)
                        user->profile.avatar_hash = std::string(photo_hash);

                    weechat::user *real_user =
                        weechat::user::search(&account, target_bare);
                    const bool real_current = real_user
                        && real_user->profile.avatar_hash == photo_hash
                        && !real_user->profile.avatar_data.empty();
                    if (real_current)
                    {
                        user->profile.avatar_data = real_user->profile.avatar_data;
                        user->profile.avatar_rendered = real_user->profile.avatar_rendered;
                        user->cached_prefix_raw.clear();
                    }
                    else
                    {
                        // The cache may already hold the bytes (earlier
                        // PEP/vCard fetch for the real JID); load_for_user
                        // is a no-op on a miss.
                        if (hash_changed)
                            weechat::avatar::load_for_user(account, *user);
                        const bool real_fetched = real_user
                            && real_user->profile.vcard_fetched
                            && real_user->profile.avatar_hash == photo_hash;
                        if (user->profile.avatar_data.empty() && !real_fetched
                            && (hash_changed || !user->profile.vcard_fetched))
                        {
                            std::shared_ptr<xmpp_stanza_t> iq {
                                ::xmpp::xep0054::vcard_request(account.context, target_bare.c_str()),
                                xmpp_stanza_release};
                            send(iq.get());
                        }
                    }
                }
            }
        }
    }

    return true;
}

// XEP-0071: XHTML-IM rendering utilities — now in src/xmpp/xhtml.hh/.cpp.
#include "xmpp/xhtml.hh"

// css_color_to_weechat, css_style_to_weechat, and xhtml_to_weechat are now
// defined in src/xmpp/xhtml.cpp and declared in src/xmpp/xhtml.hh above.

