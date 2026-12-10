bool weechat::connection::handle_ping_iq_event(xmpp_stanza_t *stanza, std::string_view own_jid_str)
{
    const ::xmpp::StanzaView view(stanza);
    const std::string iq_id_str = view.attr_string("id");
    const std::string iq_from_str = view.attr_string("from");
    const std::string iq_type_str = view.attr_string("type");
    const char *id = iq_id_str.empty() ? nullptr : iq_id_str.c_str();
    const char *from = iq_from_str.empty() ? nullptr : iq_from_str.c_str();
    const char *type = iq_type_str.empty() ? nullptr : iq_type_str.c_str();

    if (::xmpp::is_ping_get_iq(view))
    {
        auto reply = ::xmpp::handle_ping_iq(view, own_jid_str);
        account.connection.send(reply.build(account.context).get());
        return true;
    }

    if (!type
        || (weechat_strcasecmp(type, "result") != 0
            && weechat_strcasecmp(type, "error") != 0))
        return false;
    const char *stanza_id = id;
    auto ping_it = stanza_id ? account.user_ping_queries.find(stanza_id)
                             : account.user_ping_queries.end();
    if (ping_it == account.user_ping_queries.end())
        return false;

    const auto query = ping_it->second;
    const long rtt_ms = ::xmpp::compute_ping_rtt_ms(query.start, time(nullptr));
    account.user_ping_queries.erase(ping_it);

    const char *from_jid = from ? from : own_jid_str.data();

    const auto muc_from = from ? ::xmpp::parse_muc_ping_from(from) : std::nullopt;
    std::string expected_nick{account.nickname()};
    if (muc_from)
    {
        if (auto ch_it = account.channels.find(muc_from->room_jid);
            ch_it != account.channels.end())
        {
            const auto own = ch_it->second.own_nick();
            if (!own.empty())
                expected_nick = std::string(own);
        }
    }
    const bool is_muc_selfping = !query.muc_room.empty()
        || (muc_from && ::xmpp::is_muc_self_ping(
            *muc_from,
            expected_nick,
            [&](const std::string_view room) {
                return account.channels.contains(std::string(room));
            }));
    const std::string room_jid = !query.muc_room.empty()
        ? query.muc_room
        : (muc_from ? muc_from->room_jid : std::string{});

    auto ui = weechat::UiPort::for_buffer(account.buffer);

    if (weechat_strcasecmp(type, "result") == 0)
    {
        if (is_muc_selfping)
        {
            if (!query.quiet)
            {
                ui->printf_network(fmt::format(
                    "MUC self-ping OK: still in {}", room_jid));
            }
        }
        else
        {
            ui->printf_network(fmt::format(
                "Pong from {} (RTT: {} ms)", from_jid, rtt_ms));
        }
        return true;
    }

    const ::xmpp::StanzaView err_elem = view.child("error");
    const ::xmpp::StanzaView err_view(err_elem);

    if (is_muc_selfping)
    {
        switch (::xmpp::classify_muc_self_ping_error(err_view))
        {
        case ::xmpp::MucSelfPingErrorOutcome::still_joined:
            if (!query.quiet)
            {
                ui->printf_network(fmt::format(
                    "MUC self-ping: still in {} (reflected error)", room_jid));
            }
            break;
        case ::xmpp::MucSelfPingErrorOutcome::ambiguous:
        {
            const std::string etype_s = err_elem.valid()
                ? err_elem.attr_string("type") : std::string{"unknown"};
            const char *etype = etype_s.c_str();
            ui->printf_network(fmt::format(
                "MUC self-ping to {}: network error ({}), skipping rejoin",
                room_jid, etype));
            break;
        }
        case ::xmpp::MucSelfPingErrorOutcome::not_joined:
            ui->printf_error(fmt::format(
                "MUC self-ping FAILED: no longer in {} — rejoining", room_jid));
            {
                std::string nick{account.nickname()};
                if (auto ch_it = account.channels.find(room_jid);
                    ch_it != account.channels.end())
                {
                    if (auto own = ch_it->second.own_nick(); !own.empty())
                        nick = std::string(own);
                    ch_it->second.joining = true;
                    ch_it->second.join_conflict_retries = 0;
                    ch_it->second.rejoin_suppress_catchup = true;
                }
                const std::string rejoin_jid = ::xmpp::muc_presence_jid(
                    room_jid, nick, account.nickname(), account.jid());
                ::xmpp::send_muc_join_presence(account, rejoin_jid);
            }
            break;
        }
        return true;
    }

    const std::string error_type_s = err_elem.valid()
        ? err_elem.attr_string("type") : std::string{"unknown"};
    const char *error_type = error_type_s.c_str();
    ui->printf_error(fmt::format("Ping failed to {}: {}", from_jid, error_type));
    return true;
}