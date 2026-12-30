int command__enter([[maybe_unused]] const void *pointer,
                   [[maybe_unused]] void *data,
                   struct t_gui_buffer *buffer, int argc,
                   char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;
    const char *jid, *pres_jid, *text;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: you are not connected to server")), WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    // Parse flags and positionals. --no-switch: join without /buffer (bookmark autoconnect).
    // --password / -k: join password-protected MUCs (XEP-0045 §7.1.4).
    // --history[|-maxchars|-seconds|-since]: join history preferences (§7.2.14);
    // without them the MAM-aware auto fallback applies.
    std::string room_password;
    xmpp::muc_history_prefs history_prefs;
    bool no_switch = false;
    int jid_arg_index = -1;     // argv index of the room JID (may be comma-separated)
    int pos_arg_offset = -1;  // argv index of optional first message to send
    for (int i = 1; i < argc; ++i)
    {
        std::string_view a = argv[i];
        if (a == "--no-switch")
        {
            no_switch = true;
            continue;
        }
        if ((a == "--password" || a == "-k") && i + 1 < argc)
        {
            room_password = argv[++i];
            continue;
        }
        if (a.starts_with("--password="))
        {
            room_password = std::string(a.substr(std::strlen("--password=")));
            continue;
        }
        if (a.starts_with("-k="))
        {
            room_password = std::string(a.substr(3));
            continue;
        }
        auto history_flag_value = [&](std::string_view flag) -> std::optional<std::string> {
            if (a == flag && i + 1 < argc)
                return std::string(argv[++i]);
            const std::string pfx = fmt::format("{}=", flag);
            if (a.starts_with(pfx))
                return std::string(a.substr(pfx.size()));
            return std::nullopt;
        };
        bool consumed_history = false;
        for (auto [flag, out] : std::array<std::pair<std::string_view, int *>, 3>{
                 {{"--history", &history_prefs.maxstanzas},
                  {"--history-maxchars", &history_prefs.maxchars},
                  {"--history-seconds", &history_prefs.seconds}}})
        {
            if (auto v = history_flag_value(flag); v)
            {
                auto n = parse_int64(*v);
                if (!n || *n < 0)
                {
                    ui->printf_error(fmt::format(
                        "{}: /join: {} expects a non-negative integer (got '{}')",
                        WEECHAT_XMPP_PLUGIN_NAME, flag, *v));
                    return WEECHAT_RC_OK;
                }
                *out = static_cast<int>(*n);
                consumed_history = true;
            }
        }
        if (consumed_history)
            continue;
        if (auto v = history_flag_value("--history-since"); v)
        {
            history_prefs.since = *v;
            continue;
        }
        if (jid_arg_index < 0)
            jid_arg_index = i;
        else if (pos_arg_offset < 0)
            pos_arg_offset = i;
    }

    if (jid_arg_index >= 0)
    {
        int n_jid = 0;
        char **jids = weechat_string_split(argv[jid_arg_index], ",", nullptr, 0, 0, &n_jid);
        for (int i = 0; i < n_jid; i++)
        {
            // XEP-0045 §16.7: xmpp: join/invite action URIs.
            std::optional<xmpp::muc_action_uri> action_uri;
            std::string token_text = jids[i];
            std::string token_password = room_password;
            if (std::string_view(jids[i]).starts_with("xmpp:"))
            {
                action_uri = xmpp::parse_muc_action_uri(jids[i]);
                if (!action_uri)
                {
                    ui->printf_error(fmt::format(
                        "{}: invalid MUC action URI: {}", WEECHAT_XMPP_PLUGIN_NAME, jids[i]));
                    continue;
                }
                token_text = action_uri->jid;
                if (!action_uri->password.empty())
                    token_password = action_uri->password;
            }
            const bool is_invite_uri = action_uri
                && action_uri->kind == xmpp::muc_action_uri::action::invite;

            ::jid jid_parsed(nullptr, token_text);
            std::string jid_bare_s = jid_parsed.bare;
            jid = jid_bare_s.c_str();
            pres_jid = token_text.c_str();

            std::string pres_jid_s;
            bool defer_for_reserved = false;
            if (jid_parsed.resource.empty())
            {
                // Prefer bookmark nick (XEP-0402) when joining without an explicit resource.
                std::string_view bookmark_nick;
                if (auto bm_it = ptr_account->bookmarks.find(jid_bare_s);
                    bm_it != ptr_account->bookmarks.end())
                    bookmark_nick = bm_it->second.nick;
                // §7.12 discovery below — invite URIs join immediately so
                // the invites can follow the join presence (§16.7.2).
                if (bookmark_nick.empty() && !is_invite_uri)
                    defer_for_reserved = true;
                else
                    pres_jid_s = xmpp::muc_presence_jid(
                        jid_bare_s, bookmark_nick, ptr_account->nickname(),
                        ptr_account->jid());
            }

            std::string first_text;
            if (pos_arg_offset > 0 && argv_eol[pos_arg_offset])
                first_text = argv_eol[pos_arg_offset];

            if (defer_for_reserved)
            {
                // XEP-0045 §7.12: discover the reserved nickname before
                // joining; the disco result handler completes the join
                // (account nick fallback on error/empty result).
                const std::string qid = stanza::uuid(ptr_account->context);
                ptr_account->reserved_nick_queries[qid] =
                    {jid_bare_s, token_password, first_text, no_switch, history_prefs};
                ptr_account->connection.send(
                    stanza::iq().type("get").id(qid).from(ptr_account->jid()).to(jid_bare_s)
                        .xep0030().query(stanza::xep0030::query("x-roomuser-item"))
                        .build(ptr_account->context).get());
                continue;
            }

            ptr_channel = xmpp::join_muc_room(
                *ptr_account, jid_bare_s,
                pres_jid_s.empty() ? std::string_view(pres_jid) : std::string_view(pres_jid_s),
                token_password, history_prefs);
            if (!ptr_channel) {
                weechat_string_free_split(jids);
                return WEECHAT_RC_ERROR;
            }

            // The optional trailing positional arg is the first message to
            // send upon entering the room.
            if (pos_arg_offset > 0)
            {
                text = argv_eol[pos_arg_offset];
                ptr_channel->send_message(jid, text);
            }

            // XEP-0045 §16.7.2: invite right after the join presence.
            if (is_invite_uri)
            {
                for (const auto &invitee : action_uri->invitees)
                {
                    auto inv_msg = stanza::message()
                        .to(jid_bare_s)
                        .mediated_invite(invitee, "");
                    ptr_account->connection.send(inv_msg.build(ptr_account->context).get());
                    ui->printf_network(fmt::format(
                        "Mediated invite sent for {} to join {}", invitee, jid_bare_s));
                }
            }

            if (!no_switch)
            {
                int num = weechat::BufferPort::default_port_ref()
                              .get_integer(ptr_channel->buffer, "number");
                auto buf = fmt::format("/buffer {}", num);
                weechat_command(ptr_account->buffer, buf.c_str());
            }
        }
        weechat_string_free_split(jids);
    }
    else if (ptr_channel)
    {
        const std::string &buffer_jid = ptr_channel->id;
        std::string_view nick = ptr_channel->own_nick();
        ::jid bjid(nullptr, buffer_jid.c_str());
        std::string pres_jid_s = fmt::format("{}@{}/{}", bjid.local, bjid.domain,
                                              nick.empty() ? "" : nick.data());
        pres_jid = pres_jid_s.c_str();

        if (!ptr_account->channels.contains(buffer_jid))
        {
            auto [it_ch, _ins] = ptr_account->channels.emplace(
                std::make_pair(buffer_jid, weechat::channel {
                        *ptr_account, weechat::channel::chat_type::MUC, buffer_jid.c_str(), buffer_jid.c_str()
                    }));
            auto& [_, ch] = *it_ch;
            ptr_channel = &ch;
        }

        ptr_channel->joining = true;
        ptr_channel->join_conflict_retries = 0;
        ptr_channel->join_password = room_password;
        ptr_channel->revert_nick.clear();
        ptr_channel->pending_nick.clear();
        ptr_channel->probe_nick.clear();
        ptr_channel->rejoin_suppress_catchup = false;
        xmpp::send_muc_join_presence(*ptr_account, pres_jid, room_password);
    }

    return WEECHAT_RC_OK;
}

int command__open([[maybe_unused]] const void *pointer,
                  [[maybe_unused]] void *data,
                  struct t_gui_buffer *buffer, int argc,
                  char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;
    char *jid, *text;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: you are not connected to server")), WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (argc > 1)
    {
        int n_jid = 0;
        char **jids = weechat_string_split(argv[1], ",", nullptr, 0, 0, &n_jid);
        for (int i = 0; i < n_jid; i++)
        {
            const std::string bare_jid = ::jid(nullptr, jids[i]).bare;
            const char *effective_jid = bare_jid.empty() ? jids[i] : bare_jid.c_str();

            // When in a MUC and given a bare nick (no '@'), build the full JID.
            std::string full_jid_s;
            bool is_muc_occupant_jid = false;
            if (ptr_channel && !std::string_view(effective_jid).contains('@'))
            {
                ::jid ch_jid(nullptr, ptr_channel->name);
                full_jid_s = fmt::format("{}@{}/{}", ch_jid.local, ch_jid.domain,
                                         effective_jid);
                effective_jid = full_jid_s.c_str();
                is_muc_occupant_jid = (ptr_channel->type == weechat::channel::chat_type::MUC);
            }

            jid = const_cast<char*>(effective_jid);

            // Only send a directed presence when opening a plain JID PM.
            // Do NOT send presence to a MUC occupant full JID (room@service/nick):
            // the MUC server treats any presence to a full MUC JID as a join
            // request and responds with <conflict/> if you are already in the room.
            if (!is_muc_occupant_jid)
            {
                auto open_pres = stanza::presence().to(jid).from(ptr_account->jid());
                ptr_account->connection.send(open_pres.build(ptr_account->context).get());
            }

            auto channel = ptr_account->channels.find(jid);
            if (channel == ptr_account->channels.end())
            {
                // Reset MAM timestamp for this channel so history will be fetched
                // (it might be -1 if previously closed)
                ptr_account->mam_cache_set_last_timestamp(jid, 0);
                
                auto [it_ch, _ins] = ptr_account->channels.emplace(
                    std::make_pair(std::string(jid), weechat::channel {
                            *ptr_account, weechat::channel::chat_type::PM, jid, jid
                        }));
                channel = it_ch;

                // Proactively fetch OMEMO devicelist for this contact so that
                // sessions can be established before sending the first message.
                if (ptr_account->omemo)
                    ptr_account->omemo.request_axolotl_devicelist(*ptr_account, jid);
            }

            auto& [_, ch] = *channel;

            if (argc > 2)
            {
                text = argv_eol[2];

                ch.send_message(jid, text);
            }

            int num = weechat::BufferPort::default_port_ref()
                          .get_integer(ch.buffer, "number");
            auto buf = fmt::format("/buffer {}", num);
            weechat_command(ptr_account->buffer, buf.c_str());
        }
        weechat_string_free_split(jids);
    }

    return WEECHAT_RC_OK;
}

// /fetch-history [days] — fetch older MAM history for the current PM/MUC buffer,
// extending backwards from the last-fetch checkpoint. Without arguments
// uses xmpp.look.mam_fetch_days. The checkpoint itself only ever moves
// forward, so this never rewinds it; the fetched range is
// [now-days, checkpoint] (or [now-days, now] before any fetch).
int command__history(const void *pointer, void *data,
                     struct t_gui_buffer *buffer, int argc,
                     char **argv, char **argv_eol)
{
    (void) pointer;
    (void) data;
    (void) argv_eol;

    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_channel
        || (ptr_channel->type != weechat::channel::chat_type::PM
            && ptr_channel->type != weechat::channel::chat_type::MUC))
    {
        ui->printf_error(fmt::format(
            "{}: /fetch-history must be executed in a PM or MUC buffer",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(
            "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    long long days = weechat::config::instance
        ? static_cast<long long>(
              weechat::config::instance->look.mam_fetch_days.integer())
        : 3;
    if (argc >= 2)
    {
        auto parsed = parse_int64(argv[1]);
        if (!parsed || *parsed <= 0)
        {
            ui->printf_error(fmt::format(
                "{}: usage: /fetch-history [days]", WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        days = *parsed;
    }

    const time_t now = time(nullptr);
    time_t start = now - static_cast<time_t>(days * 86400LL);
    time_t end = ptr_channel->last_mam_fetch > 0
        ? ptr_channel->last_mam_fetch : now;
    if (end <= start)
    {
        ui->printf_network(fmt::format(
            "History already fetched back to {} (checkpoint); "
            "pass a larger day count to go further back",
            format_local_timestamp(end)));
        return WEECHAT_RC_OK;
    }

    const std::string mam_uuid = stanza::uuid(ptr_account->context);
    ptr_channel->fetch_mam(mam_uuid.c_str(), &start, &end, nullptr);
    return WEECHAT_RC_OK;
}

