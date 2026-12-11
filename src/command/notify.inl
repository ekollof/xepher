// XEP-0492: Chat Notification Settings — /notify command
// /notify [<jid>] [always|on-mention|never]
//
// Without arguments: shows the current setting for the active buffer.
// With JID only: shows the current setting for that JID.
// With JID + level: sets the notification preference, stores it in the
// bookmark's <extensions><notify> and re-publishes via XEP-0402.

int command__notify(const void *pointer, void *data,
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

    // Determine target JID: from argument or from current channel.
    std::string target_jid;
    std::string level;

    if (argc >= 2)
    {
        target_jid = argv[1];
    }
    else if (ptr_channel)
    {
        target_jid = ptr_channel->name;
    }
    else
    {
        weechat::UiPort::for_buffer(ptr_account->buffer)->printf_error(fmt::format("{}: /notify [<jid>] [always|on-mention|never]", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (argc >= 3)
    {
        level = argv[2];
        // Validate level
        if (level != "always" && level != "on-mention" && level != "never")
        {
        weechat::UiPort::for_buffer(ptr_account->buffer)->printf_error(fmt::format("{}: /notify: level must be 'always', 'on-mention', or 'never'", WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
    }

    // Show current setting if no level given
    if (level.empty())
    {
        std::string setting = "(default)";
        if (auto it = ptr_account->bookmarks.find(target_jid); it != ptr_account->bookmarks.end())
        {
            auto& [_, bm] = *it;
            if (!bm.notify_setting.empty())
                setting = bm.notify_setting;
        }
        weechat::UiPort::for_buffer(ptr_account->buffer)->printf_network(fmt::format("{}: notification setting for {}: {}", WEECHAT_XMPP_PLUGIN_NAME, target_jid.c_str(), setting.c_str()));
        return WEECHAT_RC_OK;
    }

    // Apply the setting to the bookmark and re-publish.
    if (!ptr_account->bookmarks.contains(target_jid))
    {
        // Create a minimal bookmark entry so we can persist the setting.
        ptr_account->bookmarks[target_jid].jid = target_jid;
    }

    auto &bm = ptr_account->bookmarks[target_jid];
    // XEP-0492 §3: update the fallback element (creating it if absent) and
    // our own client/pc-scoped element if present; other identities'
    // elements and <advanced/> subtrees are preserved on republish.
    bool have_fallback = false;
    std::ranges::for_each(bm.notify_elements, [&](xmpp::notify_element &el) {
        if (el.category.empty() && el.type.empty())
        {
            el.level = level;
            have_fallback = true;
        }
        else if (el.category == "client" && el.type == "pc")
        {
            el.level = level;
        }
    });
    if (!have_fallback)
        bm.notify_elements.push_back({level, "", "", ""});
    bm.notify_setting = level;

        weechat::UiPort::for_buffer(ptr_account->buffer)->printf_network(fmt::format("{}: notification setting for {} set to '{}'", WEECHAT_XMPP_PLUGIN_NAME, target_jid.c_str(), level.c_str()));

    ptr_account->send_bookmarks();

    return WEECHAT_RC_OK;
}
