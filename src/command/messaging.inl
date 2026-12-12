int command__msg(const void *pointer, void *data,
                 struct t_gui_buffer *buffer, int argc,
                 char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;
    (void) argv;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_channel)
    {
        weechat::UiPort::for_buffer(ptr_account->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: \"{}\" command can not be executed on a account buffer")), WEECHAT_XMPP_PLUGIN_NAME, "msg"));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: you are not connected to server")), WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (argc > 1)
    {
        const char *text = argv_eol[1];
        const char *msg_type = ptr_channel->type == weechat::channel::chat_type::MUC
                               ? "groupchat" : "chat";

        auto msg_s = stanza::message().type(msg_type).to(ptr_channel->name).body(text);
        ptr_account->connection.send(msg_s.build(ptr_account->context).get());
        if (ptr_channel->type != weechat::channel::chat_type::MUC)
            weechat::UiPort::for_buffer(ptr_channel->buffer)->printf_date_tags(
                0, "xmpp_message,message,private,notify_none,self_msg,log1",
                fmt::format("{}\t{}",
                            weechat::user::search(ptr_account,
                                ptr_account->jid().data())->as_prefix_raw().data(),
                            text));
    }

    return WEECHAT_RC_OK;
}

int command__me(const void *pointer, void *data,
                struct t_gui_buffer *buffer, int argc,
                char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;
    (void) argv;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_channel)
    {
        weechat::UiPort::for_buffer(ptr_account->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: \"{}\" command can not be executed on a account buffer")), WEECHAT_XMPP_PLUGIN_NAME, "me"));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: you are not connected to server")), WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (argc > 1)
    {
        std::string me_text = fmt::format("/me {}", argv_eol[1]);
        return ptr_channel->send_message(ptr_channel->name, me_text);
    }

    return WEECHAT_RC_OK;
}

int command__invite(const void *pointer, void *data,
                    struct t_gui_buffer *buffer, int argc,
                    char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;
    (void) argv_eol;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    // XEP-0045 §16.7.2: an invite action URI works from any buffer —
    // join the room first when not already occupying it.
    if (argc >= 2 && std::string_view{argv[1]}.starts_with("xmpp:"))
    {
        auto uri_action = ::xmpp::parse_muc_action_uri(argv[1]);
        if (!uri_action
            || uri_action->kind != ::xmpp::muc_action_uri::action::invite)
        {
            ui->printf_error(fmt::format(
                "{}: usage: /invite [--mediated] <jid> [<reason>] | <xmpp: invite URI>",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        if (!ptr_account->connected())
        {
            ui->printf_error(fmt::format(
                "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }

        weechat::channel *room_channel = nullptr;
        if (auto ch_it = ptr_account->channels.find(uri_action->jid);
            ch_it != ptr_account->channels.end())
            room_channel = &ch_it->second;
        if (!room_channel || room_channel->joining
            || room_channel->own_nick().empty())
        {
            const std::string pres_jid = ::xmpp::muc_presence_jid(
                uri_action->jid, {}, ptr_account->nickname(), ptr_account->jid());
            room_channel = ::xmpp::join_muc_room(
                *ptr_account, uri_action->jid, pres_jid, uri_action->password);
            if (!room_channel)
                return WEECHAT_RC_OK;
        }
        for (const auto &invitee : uri_action->invitees)
        {
            auto inv_msg = stanza::message()
                .to(uri_action->jid)
                .mediated_invite(invitee, "");
            ptr_account->connection.send(inv_msg.build(ptr_account->context).get());
            ui->printf_network(fmt::format(
                "Mediated invite sent for {} to join {}", invitee, uri_action->jid));
        }
        return WEECHAT_RC_OK;
    }

    if (!ptr_channel || ptr_channel->type != weechat::channel::chat_type::MUC)
    {
        ui->printf_error(fmt::format(
            "{}: \"invite\" command can only be executed in a MUC buffer",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(
            "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    bool mediated = false;
    int invitee_arg = 1;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string_view{argv[i]} == "--mediated")
            mediated = true;
        else
        {
            invitee_arg = i;
            break;
        }
    }

    if (argc < 2 || invitee_arg >= argc
        || std::string_view{argv[invitee_arg]} == "--mediated")
    {
        ui->printf_error(fmt::format(
            "{}: usage: /invite [--mediated] <jid> [<reason>]",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    const std::string_view invitee_jid{argv[invitee_arg]};
    const std::string_view reason = (invitee_arg + 1 < argc)
        ? std::string_view{argv_eol[invitee_arg + 1]}
        : std::string_view{};

    if (mediated)
    {
        auto inv_msg = stanza::message().to(ptr_channel->id).mediated_invite(
            invitee_jid, reason);
        ptr_account->connection.send(inv_msg.build(ptr_account->context).get());

        ui->printf_network(fmt::format(
            "Mediated invite sent for {} to join {}",
            invitee_jid, ptr_channel->name));
    }
    else
    {
        auto inv_msg = stanza::message().to(invitee_jid);
        static_cast<stanza::xep0249::message&>(inv_msg).invite(
            ptr_channel->name.data(), nullptr,
            reason.empty() ? nullptr : reason.data());
        ptr_account->connection.send(inv_msg.build(ptr_account->context).get());

        ui->printf_network(fmt::format(
            "Invited {} to {}", invitee_jid, ptr_channel->name));
    }

    return WEECHAT_RC_OK;
}

// XEP-0045 §7.9: convert a 1-1 chat into a multi-user conference.
// Joins (creating if needed) the target room and sends mediated
// invitations with <continue/> to the PM peer and any extra JIDs.
// Chat history is intentionally not copied (discretionary per spec;
// copying could leak content to the new room audience).
int command__convert(const void *pointer, void *data,
                     struct t_gui_buffer *buffer, int argc,
                     char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;
    (void) argv_eol;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_channel || ptr_channel->type != weechat::channel::chat_type::PM)
    {
        ui->printf_error(fmt::format(
            "{}: \"convert\" command can only be executed in a PM buffer",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(
            "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (argc < 2)
    {
        ui->printf_error(fmt::format(
            "{}: usage: /convert <room@service> [extra-jid...]",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    const std::string room_bare = ::jid(nullptr, std::string(argv[1])).bare;
    if (room_bare.empty() || !room_bare.contains('@'))
    {
        ui->printf_error(fmt::format(
            "{}: /convert: <room@service> must be a bare JID (room@service)",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    const std::string peer_bare = ::jid(nullptr, ptr_channel->id).bare;
    const std::string pres_jid = ::xmpp::muc_presence_jid(
        room_bare, {}, ptr_account->nickname(), ptr_account->jid());
    auto *joined = ::xmpp::join_muc_room(*ptr_account, room_bare, pres_jid, {});
    if (!joined)
    {
        ui->printf_error(fmt::format(
            "{}: /convert: could not create/join {}",
            WEECHAT_XMPP_PLUGIN_NAME, room_bare));
        return WEECHAT_RC_OK;
    }

    auto send_continue_invite = [&](std::string_view invitee) {
        auto inv_msg = stanza::message()
            .type("groupchat")
            .to(room_bare);
        inv_msg.from(ptr_account->jid());
        inv_msg.id(stanza::uuid(ptr_account->context));
        inv_msg.mediated_invite_continue(invitee);
        ptr_account->connection.send(inv_msg.build(ptr_account->context).get());
    };
    if (!peer_bare.empty())
        send_continue_invite(peer_bare);
    for (int i = 2; i < argc; ++i)
    {
        const std::string extra_bare = ::jid(nullptr, std::string(argv[i])).bare;
        if (!extra_bare.empty())
            send_continue_invite(extra_bare);
    }

    ui->printf_network(fmt::format(
        "Converting chat with {} to {} (history is not copied)",
        peer_bare, room_bare));

    if (joined->buffer)
    {
        const int num = weechat::BufferPort::default_port_ref()
            .get_integer(joined->buffer, "number");
        weechat_command(ptr_account->buffer, fmt::format("/buffer {}", num).c_str());
    }
    return WEECHAT_RC_OK;
}

int command__decline(const void *pointer, void *data,
                     struct t_gui_buffer *buffer, int argc,
                     char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);
    (void) ptr_channel;

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(
            "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (ptr_account->pending_mediated_invites.empty())
    {
        ui->printf_error(fmt::format(
            "{}: no pending mediated MUC invitations", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    std::optional<std::size_t> match_idx;
    std::string_view reason;

    if (argc < 2)
    {
        match_idx = ptr_account->pending_mediated_invites.size() - 1;
    }
    else if (argc == 2)
    {
        const std::string_view arg1{argv[1]};
        if (arg1.contains('@'))
        {
            ui->printf_error(fmt::format(
                "{}: usage: /decline [<room> <inviter> [<reason>]]",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        match_idx = ptr_account->pending_mediated_invites.size() - 1;
        reason = argv_eol[1];
    }
    else
    {
        const std::string_view room_jid{argv[1]};
        const std::string_view inviter{argv[2]};
        match_idx = ptr_account->find_pending_mediated_invite(room_jid, inviter);
        if (!match_idx)
        {
            ui->printf_error(fmt::format(
                "{}: no pending invite from {} for {}",
                WEECHAT_XMPP_PLUGIN_NAME, inviter, room_jid));
            return WEECHAT_RC_OK;
        }
        if (argc >= 4)
            reason = argv_eol[3];
    }

    const auto pending = ptr_account->pending_mediated_invites[*match_idx];
    auto dec_msg = stanza::message().to(pending.room_jid).mediated_decline(
        pending.inviter_bare, reason);
    ptr_account->connection.send(dec_msg.build(ptr_account->context).get());

    ptr_account->erase_pending_mediated_invite(*match_idx);

    ui->printf_network(fmt::format(
        "Declined invitation to {} from {}",
        pending.room_jid, pending.inviter_bare));
    return WEECHAT_RC_OK;
}

