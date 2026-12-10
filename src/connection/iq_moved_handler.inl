// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

bool weechat::connection::handle_moved_iq_event(xmpp_stanza_t *stanza)
{
    const ::xmpp::StanzaView view(stanza);
    const std::string iq_id_str = view.attr_string("id");
    auto it = account.moved_queries.find(iq_id_str);
    if (it == account.moved_queries.end())
        return false;

    auto info = it->second;
    account.moved_queries.erase(it);

    // The statement must come from the old JID itself.
    const std::string iq_from_str = view.attr_string("from");
    const std::string from_bare_str =
        iq_from_str.empty() ? std::string{}
                            : ::jid(nullptr, iq_from_str).bare;
    if (from_bare_str.empty()
        || weechat_strcasecmp(from_bare_str.c_str(), info.old_jid.c_str()) != 0)
        return true;  // someone else's IQ id collision: ignore silently

    const std::string iq_type_str = view.attr_string("type");
    auto ui = weechat::UiPort::for_buffer(
        info.buffer ? info.buffer : account.buffer);

    std::optional<std::string> statement_jid;
    if (iq_type_str == "error")
        statement_jid = ::xmpp::moved_new_jid_from_gone(view);
    else if (iq_type_str == "result")
        statement_jid = ::xmpp::moved_new_jid_from_statement(view);

    if (statement_jid
        && weechat_strcasecmp(statement_jid->c_str(), info.new_jid.c_str()) == 0)
    {
        ui->printf_network(fmt::format(
            "Verified move: {} → {} (statement on old account matches). "
            "Approve the subscription request from {} to complete the migration.",
            info.old_jid, info.new_jid, info.new_jid));
    }
    else
    {
        ui->printf_error(fmt::format(
            "Moved verification failed for {} → {}: no matching moved "
            "statement on the old account. Treat the subscription request as unverified.",
            info.old_jid, info.new_jid));
    }
    return true;
}
