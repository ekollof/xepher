// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <stdint.h>
#include <string.h>
#include <memory>
#include <strophe.h>
#include <fmt/core.h>
#include <weechat/weechat-plugin.h>

#include "plugin.hh"
#include "weechat/buffer_port.hh"
#include "xmpp/stanza.hh"
#include "xmpp/node.hh"
#include "account.hh"
#include "channel.hh"
#include "buffer.hh"

void buffer__get_account_and_channel(struct t_gui_buffer *buffer,
                                     weechat::account **account,
                                     weechat::channel **channel)
{
    // Null outputs first: callers test them even on the !buffer path.
    if (account)
        *account = nullptr;
    if (channel)
        *channel = nullptr;

    if (!buffer)
        return;

    auto &bp = weechat::BufferPort::default_port_ref();
    if (bp.get_pointer(buffer, "plugin") != weechat_plugin)
        return;

    if (auto *ch = static_cast<weechat::channel *>(
            bp.get_pointer(buffer, XMPP_BUFFER_CHANNEL_PTR)))
    {
        if (account)
            *account = &ch->account;
        if (channel)
            *channel = ch;
        return;
    }

    if (auto *acc = static_cast<weechat::account *>(
            bp.get_pointer(buffer, XMPP_BUFFER_ACCOUNT_PTR)))
    {
        if (account)
            *account = acc;
        return;
    }

    /* Fallback: linear scan (buffers without cached pointers). */
    for (auto& [_, acc] : weechat::accounts)
    {
        if (acc.buffer == buffer)
        {
            if (account)
                *account = &acc;
            return;
        }

        for (auto& [_, ch] : acc.channels)
        {
            if (ch.buffer == buffer)
            {
                if (account)
                    *account = &acc;
                if (channel)
                    *channel = &ch;
                return;
            }
        }
    }
}

char *buffer__encryption_bar_cb(const void *pointer, void *data,
                                struct t_gui_bar_item *item,
                                struct t_gui_window *window,
                                struct t_gui_buffer *buffer,
                                struct t_hashtable *extra_info)
{
    weechat::account *account;
    weechat::channel *channel;

    (void) pointer;
    (void) data;
    (void) item;
    (void) window;
    (void) extra_info;

    account = nullptr;
    channel = nullptr;

    buffer__get_account_and_channel(buffer, &account, &channel);

    if (!channel)
    {
        auto buf = std::make_unique<char[]>(1);
        buf[0] = '\0';
        return buf.release();
    }

    // Check encryption status
    if (channel->omemo.enabled)
    {
        std::string status = channel->omemo_status();
        if (status.empty())
            status = "🔒OMEMO";

        auto buf = std::make_unique<char[]>(status.size() + 1);
        status.copy(buf.get(), status.size());
        buf[status.size()] = '\0';
        return buf.release();
    }
    else if (channel->pgp.enabled)
    {
        std::string_view sv = "🔒PGP";
        auto buf = std::make_unique<char[]>(sv.size() + 1);
        sv.copy(buf.get(), sv.size());
        buf[sv.size()] = '\0';
        return buf.release();
    }
    else if (channel->transport != weechat::channel::transport::PLAIN)
    {
        std::string status = "🔒";
        status += weechat::channel::transport_name(channel->transport);
        auto buf = std::make_unique<char[]>(status.size() + 1);
        status.copy(buf.get(), status.size());
        buf[status.size()] = '\0';
        return buf.release();
    }
    else
    {
        auto buf = std::make_unique<char[]>(1);
        buf[0] = '\0';
        return buf.release();
    }
}

int buffer__switch_cb(const void *pointer, void *data,
                      const char *signal, const char *type_data,
                      void *signal_data)
{
    (void) pointer;
    (void) data;
    (void) signal;
    (void) type_data;

    // Update encryption bar item when switching buffers
    weechat_bar_item_update("xmpp_encryption");

    struct t_gui_buffer *new_buffer = static_cast<struct t_gui_buffer*>(signal_data);

    // Track the previously-active buffer so we can send <inactive> to it
    static struct t_gui_buffer *prev_buffer = nullptr;

    // Send <inactive> to the channel we just left (if it was an XMPP channel)
    if (prev_buffer && prev_buffer != new_buffer)
    {
        weechat::account *prev_account = nullptr;
        weechat::channel *prev_channel = nullptr;
        buffer__get_account_and_channel(prev_buffer, &prev_account, &prev_channel);
        if (prev_account && prev_channel && prev_account->connected())
        {
            auto *self_user = weechat::user::search(prev_account,
                                                    prev_account->jid_device().data());
            prev_channel->send_inactive(self_user);
            // XEP-0333 dwell: a visit shorter than look.displayed_delay does
            // not count as reading — drop the pending timer and keep markers
            // queued (e.g. quick cycling through buffers). Longer visits
            // already flushed on timer fire, so this is then a no-op.
            // XEP-0490: flush unread markers when leaving the buffer so that
            // other devices know we have read all pending messages here.
            if (!prev_channel->cancel_displayed_flush())
                prev_channel->send_reads();
        }
    }

    // Send <active> to the channel we just switched into (if it is an XMPP channel)
    if (new_buffer)
    {
        weechat::account *new_account = nullptr;
        weechat::channel *new_channel = nullptr;
        buffer__get_account_and_channel(new_buffer, &new_account, &new_channel);
        if (new_account && new_channel && new_account->connected())
        {
            auto *self_user = weechat::user::search(new_account,
                                                    new_account->jid_device().data());
            new_channel->send_active(self_user);
            // Read-marker repair: when WeeChat's line pruning
            // (history.max_buffer_lines_number, default 4096) removes the
            // marker line itself, first_line_not_read sticks at 1 — no
            // separator is drawn and /window scroll_unread jumps to the
            // very first line. Re-place the marker from our own pending
            // displayed-marker queue (PMs), or clear the broken state
            // (MUCs have no per-message count); core re-establishes the
            // marker when the buffer is left again.
            {
                static struct t_hdata *hd_buffer = weechat_hdata_get("buffer");
                static struct t_hdata *hd_lines = weechat_hdata_get("lines");
                if (hd_buffer && hd_lines && new_channel->buffer)
                {
                    void *lines = weechat_hdata_pointer(hd_buffer, new_buffer, "lines");
                    if (lines
                        && weechat_hdata_integer(hd_lines, lines, "first_line_not_read"))
                    {
                        auto &bp = weechat::BufferPort::default_port_ref();
                        if (!new_channel->unreads.empty())
                            bp.set(new_buffer, "unread",
                                   fmt::format("{}", new_channel->unreads.size()));
                        else
                            bp.set(new_buffer, "unread", "0");
                    }
                }
            }
            // XEP-0333 dwell: the user is now viewing this buffer — arm the
            // timer that flushes pending <displayed/> markers once the
            // buffer has been open for look.displayed_delay seconds.
            // No-op when nothing is pending.
            new_channel->schedule_displayed_flush();
        }
    }

    prev_buffer = new_buffer;

    return WEECHAT_RC_OK;
}

int buffer__nickcmp_cb(const void *pointer, void *data,
                       struct t_gui_buffer *buffer,
                       const char *nick1,
                       const char *nick2)
{
    weechat::account *account;

    (void) data;

    if (pointer)
        account = (weechat::account *)pointer;
    else
        buffer__get_account_and_channel(buffer, &account, nullptr);

    if (account)
    {
        return weechat_strcasecmp(nick1, nick2);
    }
    else
    {
        return weechat_strcasecmp(nick1, nick2);
    }
}

int buffer__close_cb(const void *pointer, void *data,
                     struct t_gui_buffer *buffer)
{
    struct t_weechat_plugin *buffer_plugin = nullptr;
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;

    // Safety check: if plugin instance is gone, we're shutting down
    if (!weechat::plugin::instance || !weechat::plugin::instance->ptr())
        return WEECHAT_RC_OK;

    buffer_plugin = static_cast<struct t_weechat_plugin *>(
        weechat::BufferPort::default_port_ref().get_pointer(buffer, "plugin"));
    if (buffer_plugin != weechat_plugin)
        return WEECHAT_RC_OK;
    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (ptr_account && !ptr_channel)
    {
        if (ptr_account->connected())
        {
            ptr_account->disconnect(0);
        }

        if (ptr_account->buffer)
            weechat::BufferPort::default_port_ref().set_pointer(
                ptr_account->buffer, XMPP_BUFFER_ACCOUNT_PTR, nullptr);
        ptr_account->buffer = nullptr;
    }
    else if (ptr_account && ptr_channel)
    {
        if (ptr_account->connected())
        {
            switch (ptr_channel->type)
            {
                case weechat::channel::chat_type::MUC:
                {
                    // Send unavailable presence to leave MUC under the nick we
                    // are actually using (a conflict retry may have suffixed it).
                    std::string_view nick = ptr_channel->own_nick();
                    std::string to_jid;
                    if (!nick.empty())
                    {
                        ::jid ch(nullptr, ptr_channel->id);
                        to_jid = fmt::format("{}@{}/{}", ch.local, ch.domain, nick);
                    }
                    else
                        to_jid = std::string(ptr_channel->id);

                    auto pres = stanza::presence()
                        .type("unavailable")
                        .to(to_jid)
                        .from(ptr_account->jid());
                    ptr_account->connection.send(pres.build(ptr_account->context).get());
                    break;
                }
                case weechat::channel::chat_type::PM:
                {
                    // Send "gone" chat state when closing PM
                    auto *user = weechat::user::search(ptr_account, ptr_account->jid_device().data());
                    ptr_channel->send_gone(user);
                    break;
                }
                case weechat::channel::chat_type::FEED:
                    // Drop feed-open state and cancel pending pubsub/MAM fetches.
                    ptr_account->feed_dismiss(ptr_channel->name);
                    break;
            }
        }

        if (ptr_channel->buffer)
            weechat::BufferPort::default_port_ref().set_pointer(
                ptr_channel->buffer, XMPP_BUFFER_CHANNEL_PTR, nullptr);
        ptr_account->invalidate_channel_key_cache(ptr_channel->name);
        ptr_account->cancel_channel_mam(ptr_channel->id);
        ptr_account->channels.erase(ptr_channel->name);
    }

    return WEECHAT_RC_OK;
}

bool buffer__update_line_by_id(struct t_gui_buffer *buffer,
                                const char *id_tag,
                                const char *new_message)
{
    if (!buffer || !id_tag || !*id_tag || !new_message)
        return false;

    static struct t_hdata *hdata_buffer   = weechat_hdata_get("buffer");
    static struct t_hdata *hdata_lines    = weechat_hdata_get("lines");
    static struct t_hdata *hdata_line     = weechat_hdata_get("line");
    static struct t_hdata *hdata_line_data = weechat_hdata_get("line_data");

    void *lines = weechat_hdata_pointer(hdata_buffer, buffer, "lines");
    if (!lines) return false;

    void *cur = weechat_hdata_pointer(hdata_lines, lines, "last_line");
    while (cur)
    {
        void *line_data = weechat_hdata_pointer(hdata_line, cur, "data");
        if (line_data)
        {
            int tags_count = weechat_hdata_integer(hdata_line_data,
                                                    line_data, "tags_count");
            for (int n_tag = 0; n_tag < tags_count; n_tag++)
            {
                std::string str_tag = fmt::format("{}|tags_array", n_tag);
                const char *tag = weechat_hdata_string(hdata_line_data,
                                                        line_data, str_tag.c_str());
                if (tag && std::string_view(tag).starts_with("id_") &&
                    weechat_strcasecmp(tag + 3, id_tag) == 0)
                {
                    struct t_hashtable *ht = weechat_hashtable_new(4,
                        WEECHAT_HASHTABLE_STRING, WEECHAT_HASHTABLE_STRING,
                        nullptr, nullptr);
                    weechat_hashtable_set(ht, "message", new_message);
                    weechat_hdata_update(hdata_line_data, line_data, ht);
                    weechat_hashtable_free(ht);
                    return true;
                }
            }
        }
        cur = weechat_hdata_pointer(hdata_line, cur, "prev_line");
    }
    return false;
}

namespace weechat {

namespace {

constexpr double k_weechat_timer_interval_sec = 0.01;
constexpr int k_focus_core_debounce_ticks = 50;  // 0.5s after last schedule

struct t_hook *g_focus_core_timer = nullptr;

int focus_core_timer_cb(const void * /*pointer*/, void * /*data*/,
                        int /*remaining_calls*/)
{
    g_focus_core_timer = nullptr;
    if (!g_plugin_unloading)
        focus_core_buffer();
    return WEECHAT_RC_OK;
}

}  // namespace

void focus_core_buffer()
{
    if (struct t_gui_buffer *core = weechat_buffer_search_main())
        weechat::BufferPort::default_port_ref().set(core, "display", "1");
}

void schedule_focus_core_buffer()
{
    if (g_plugin_unloading)
        return;
    if (g_focus_core_timer)
        weechat_unhook(g_focus_core_timer);
    g_focus_core_timer = weechat_hook_timer(
        k_weechat_timer_interval_sec * k_focus_core_debounce_ticks,
        0, 1, focus_core_timer_cb, nullptr, nullptr);
}

void cancel_focus_core_buffer_timer()
{
    if (g_focus_core_timer)
    {
        weechat_unhook(g_focus_core_timer);
        g_focus_core_timer = nullptr;
    }
}

}  // namespace weechat
