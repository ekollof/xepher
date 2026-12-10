// XEP-0466: Ephemeral Messages — send side
// /ephemeral <seconds> <message>
// Sends a regular message stanza with <ephemeral xmlns='urn:xmpp:ephemeral:0' timer='N'/>
// and a <no-permanent-store xmlns='urn:xmpp:hints'/> hint.

int command__ephemeral(const void *pointer, void *data,
                       struct t_gui_buffer *buffer, int argc,
                       char **argv, char **argv_eol)
{
    (void) pointer;
    (void) data;
    (void) argv;

    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;
    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_channel)
    {
        ui->printf_error(fmt::format(
            "{}: /ephemeral can only be used in a chat or MUC buffer",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(
            "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (argc < 3)
    {
        ui->printf_error(fmt::format(
            "{}: /ephemeral <seconds> <message>", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    // Parse timer value (0 clears the chat's negotiated timer)
    const auto timer_parsed = parse_int64(argv[1]);
    if (!timer_parsed || *timer_parsed < 0)
    {
        ui->printf_error(fmt::format(
            "{}: /ephemeral: seconds must be a non-negative integer (0 clears the chat timer)",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }
    const long timer_secs = *timer_parsed;

    const char *text = argv_eol[2];

    // XEP-0466 §3.3: sending with a timer negotiates it for this chat, and
    // following sends include it (see channel::send_message). Route through
    // the normal send path so OMEMO/PGP, mentions, receipts, and the local
    // PM echo all apply.
    ptr_channel->negotiated_ephemeral_timer = timer_secs;
    ptr_channel->send_message(std::string(ptr_channel->name), std::string(text));

    return WEECHAT_RC_OK;
}
