// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sstream>
#include <fmt/core.h>
#include <weechat/weechat-plugin.h>
#include <strophe.h>

#include "plugin.hh"
#include "account.hh"
#include "config.hh"
#include "weechat/ui_port.hh"

bool account_read_cb(weechat::config_section& /* section */,
                     const char *option_name, const char *value)
{
    if (!option_name)
        return WEECHAT_CONFIG_READ_MEMORY_ERROR;
    std::istringstream breadcrumbs(option_name);
    std::string account_name, option_id;
    std::getline(breadcrumbs, account_name, '.');
    std::getline(breadcrumbs, option_id, '.');
    if (account_name.empty())
        return false;

    bool rc = true;
    weechat::account* account = nullptr;
    if (!weechat::account::search(account, account_name))
    {
        auto [it, _ins] = weechat::accounts.emplace(
            std::piecewise_construct, std::forward_as_tuple(account_name),
            std::forward_as_tuple(weechat::config::instance->file, account_name));
        auto& [_, acc] = *it;
        account = &acc;
    }
    if (account)
    {
        auto options = {
            std::ref(account->option_jid),
            std::ref(account->option_password),
            std::ref(account->option_tls),
            std::ref(account->option_nickname),
            std::ref(account->option_autoconnect),
            std::ref(account->option_resource),
            std::ref(account->option_status),
            std::ref(account->option_pgp_path),
            std::ref(account->option_pgp_keyid),
            std::ref(account->option_pgp_keys),
            std::ref(account->option_priority),
        };

        if (!account->reloading_from_config++)
        {
            account->config_read_fired_ = false;
            for (auto option : options)
                option.get().clear();
        }

        account->reloading_from_config %= options.size();

        auto rc_ok = [](int rc) {
            return rc == WEECHAT_CONFIG_OPTION_SET_OK_CHANGED
                || rc == WEECHAT_CONFIG_OPTION_SET_OK_SAME_VALUE;
        };

        if (option_id == "jid") rc &= rc_ok(account->option_jid = value);
        if (option_id == "password") rc &= rc_ok(account->option_password = value);
        if (option_id == "tls") rc &= rc_ok(account->option_tls = value);
        if (option_id == "nickname") rc &= rc_ok(account->option_nickname = value);
        if (option_id == "autoconnect") rc &= rc_ok(account->option_autoconnect = value);
        if (option_id == "resource") rc &= rc_ok(account->option_resource = value);
        if (option_id == "status") rc &= rc_ok(account->option_status = value);
        if (option_id == "pgp_path") rc &= rc_ok(account->option_pgp_path = value);
        if (option_id == "pgp_keyid") rc &= rc_ok(account->option_pgp_keyid = value);
        if (option_id == "pgp_keys") rc &= rc_ok(account->option_pgp_keys = value);
        if (option_id == "priority") rc &= rc_ok(account->option_priority = value);

        // Fire PGP loading + autoconnect exactly once per read cycle, at
        // the last option: the counter wrap (all options present) or the
        // priority callback (last line of files written before pgp_keys
        // was written at all — see config_account::write()). The historical
        // ==9/==10 stops fired mid-read and again at wrap, double-
        // connecting the account (error=-1 churn). Ancient files with
        // neither pgp_keys nor priority miss the one-time autoconnect
        // until saved once by current code.
        const bool last_option = !account->reloading_from_config
            || option_id == "priority";
        if (last_option && !account->config_read_fired_)
        {
            account->config_read_fired_ = true;
            account->load_pgp_keys();
            bool ac_global = std::stoul(std::unique_ptr<char, decltype(free)*>(
                                            weechat_info_get("auto_connect", nullptr), &free).get());
            bool ac_local = account->autoconnect();
            if (ac_local && ac_global)
                account->connect();
        }
    }
    else
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(
            fmt::format(fmt::runtime(_("%s: error adding account \"%s\"")),
                        WEECHAT_XMPP_PLUGIN_NAME, account_name));
    }

    if (!rc)
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(
            fmt::format(fmt::runtime(_("%s: error creating account option \"%s\"")),
                        WEECHAT_XMPP_PLUGIN_NAME, option_name));
    }
    return rc;
}

bool account_write_cb(weechat::config_section& section, const char *section_name)
{
    if (!weechat_config_write_line(section.file, section_name, nullptr))
        return WEECHAT_CONFIG_WRITE_ERROR;

    for (auto& [_, acc] : weechat::accounts)
    {
        acc.save_pgp_keys();
        if (!acc.write())
            return WEECHAT_CONFIG_WRITE_ERROR;
    }

    return WEECHAT_CONFIG_WRITE_OK;
}

bool config_reload(weechat::config_file &file)
{
    // Drop live accounts safely before re-reading config. begin_teardown stops
    // libstrophe disconnect callbacks from re-entering disconnect() while
    // account members are being destroyed (see account::~account).
    for (auto &[_, acc] : weechat::accounts)
        acc.begin_teardown();
    weechat::account::disconnect_all();
    weechat::accounts.clear();

    return weechat_config_reload(file);
}

weechat::config::config()
    : file{*this, "xmpp", &config_reload}
    , section_account_default{file, "account_default", 0, 0, {}, {}, {}, {}, {}}
    , section_account{file, "account", 0, 0, &account_read_cb, &account_write_cb, {}, {}, {}}
    , section_look{file, "look", 0, 0, {}, {}, {}, {}, {}}
    , account_default{file, section_account_default}
    , look{
            .debug{file, section_look, "debug", "boolean",
                "enable debug mode: print verbose protocol messages (PEP events, avatar "
                "updates, vCard dumps, OMEMO device lists, stream management, client state) "
                "to the xmpp.debug buffer instead of account buffers",
                nullptr, 0, 0,
                "off", nullptr, false,
                {}, {}, {}},
            .raw_xml_log{file, section_look, "raw_xml_log", "boolean",
                "log all raw inbound and outbound XML stanzas to a per-account file "
                "($weechat_data_dir/xmpp/raw_xml_<account>.log); useful for protocol debugging",
                nullptr, 0, 0,
                "off", nullptr, false,
                {}, {}, {}},
            .nick_completion_smart{file, section_look, "nick_completion_smart", "integer",
                ("smart completion for nicks (completes first with last speakers): "
                 "speakers = all speakers (including highlights), "
                 "speakers_highlights = only speakers with highlight"),
                "off|speakers|speakers_highlights", 0, 0,
                "speakers", nullptr, false,
                {}, {}, {}},
            .outgoing_link_preview{file, section_look, "outgoing_link_preview", "boolean",
                "fetch and send OpenGraph link preview metadata for URLs in outgoing messages (XEP-0511)",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .incoming_link_preview{file, section_look, "incoming_link_preview", "boolean",
                "display OpenGraph link preview metadata received from other users (XEP-0511)",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .send_chat_states{file, section_look, "send_chat_states", "boolean",
                "send XEP-0085 chat state notifications (active/composing/paused/inactive/gone)",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .smart_filter{file, section_look, "smart_filter", "boolean",
                "hide join/leave/nick-change messages for users who have not spoken recently "
                "(suppress initial MUC presence flood); see also look.smart_filter_delay",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .smart_filter_delay{file, section_look, "smart_filter_delay", "integer",
                "number of minutes a user must have been silent before their join/leave/nick "
                "messages are tagged for hiding (0 = always tag)",
                nullptr, 0, 10080,
                "5", nullptr, false,
                {}, {}, {}},
            .displayed_delay{file, section_look, "displayed_delay", "integer",
                "seconds a buffer must stay focused before pending XEP-0333 displayed "
                "(read) markers are sent — brief visits while cycling buffers do not "
                "mark messages as read (0 = send immediately on entering the buffer)",
                nullptr, 0, 3600,
                "3", nullptr, false,
                {}, {}, {}},
            .share_os_info{file, section_look, "share_os_info", "boolean",
                "include OS name and version in XEP-0092 software version responses "
                "and XEP-0115 capability discovery; disable to protect privacy "
                "(XEP-0092 §5 requires an opt-out mechanism)",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .mam_fetch_days{file, section_look, "mam_fetch_days", "integer",
                "number of days of message archive to fetch on connect in channels "
                "that have no prior MAM history (1-365, default 3)",
                nullptr, 1, 365,
                "3", nullptr, false,
                {}, {}, {}},
            .mam_order{file, section_look, "mam_order", "string",
                "archive query ordering when the service advertises XEP-0413 "
                "order-by support: creation (default) or modification",
                nullptr, 0, 0,
                "creation", nullptr, false,
                {}, {}, {}},
            .mam_max_concurrent{file, section_look, "mam_max_concurrent", "integer",
                "maximum number of concurrent MAM history fetches allowed during initial sync or bulk joins (1-20, default 4). "
                "Higher values increase server load and risk of rate limiting or timeouts.",
                nullptr, 1, 20,
                "4", nullptr, false,
                {}, {}, {}},
            .highlight_words{file, section_look, "highlight_words", "boolean",
                "automatically add the account nickname as a highlight word to PM and "
                "FEED buffers so messages containing it trigger a notification "
                "(MUC buffers rely on WeeChat's native nick highlighting instead)",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .emoticons{file, section_look, "emoticons", "boolean",
                "replace text emoticons like :) ;) :D <3 and GitHub-style shortcodes "
                "like :thumbsup: :smile: with their Unicode emoji equivalents in "
                "incoming messages and outgoing message bodies",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .consistent_colors{file, section_look, "consistent_colors", "boolean",
                "use XEP-0392 consistent nickname colors; when off, use WeeChat's "
                "chat_nick_colors palette (set it to one color for static coloring). "
                "Reconnect after changing to refresh cached nickname colors.",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .icat{file, section_look, "icat", "boolean",
                "display shared images inline using weechat-icat (Kitty graphics protocol), "
                "including XEP-0449 stickers, XEP-0514 custom emoji markup, "
                "and XEP-0231 BoB images (Movim XHTML-IM cid stickers); "
                "requires the icat.py script to be loaded in WeeChat",
                nullptr, 0, 0,
                "off", nullptr, false,
                {}, {}, {}},
            .rai_enabled{file, section_look, "rai_enabled", "boolean",
                "subscribe to MUC room activity indicators (XEP-0437) on connect; "
                "when off, a plain presence unsubscribes instead",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}},
            .feeds{file, section_look, "feeds", "boolean",
                "enable PubSub microblog feed buffers (/feed, XEP-0060 / XEP-0472); "
                "when off, no feed buffers are created or restored and /feed is disabled "
                "(except /feed close to dismiss existing buffers)",
                nullptr, 0, 0,
                "on", nullptr, false,
                {}, {}, {}}}
{
}

weechat::config::~config() {
    // Safety check: if plugin is destroyed, skip cleanup
    if (!weechat::plugin::instance || !weechat::plugin::instance->ptr())
        return;
}

std::optional<weechat::config> weechat::config::instance;

bool weechat::config::init() { instance.emplace(); return true; }
bool weechat::config::read() { return instance->file.read(); }
bool weechat::config::write() { return instance->file.write(); }

// Used by debug.hh XDEBUG macro — defined here to avoid circular header deps.
bool xmpp_debug_is_on()
{
    if (!weechat::config::instance)
        return false;
    return weechat_config_boolean(weechat::config::instance->look.debug);
}

bool xmpp_raw_xml_log_is_on()
{
    if (!weechat::config::instance)
        return false;
    return weechat_config_boolean(weechat::config::instance->look.raw_xml_log);
}

bool weechat::xmpp_feeds_enabled()
{
    if (!weechat::config::instance)
        return true;
    return weechat_config_boolean(weechat::config::instance->look.feeds);
}
