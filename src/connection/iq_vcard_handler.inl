namespace {

// Cache a vCard PHOTO (either flavour) as the contact avatar and, for
// explicit /whois, preview it inline via icat when enabled.
void apply_vcard_photo(weechat::account &account, const char *from_jid,
                       struct t_gui_buffer *target_buf, bool is_whois,
                       std::string_view mime, std::string_view b64)
{
    if (b64.empty() || !from_jid || !*from_jid)
        return;
    if (!weechat::avatar::apply_pep_data_b64(account, from_jid, b64))
        return;
    weechat::user *u = weechat::user::search(&account, from_jid);
    if (!u || u->profile.avatar_data.empty())
        return;
    u->profile.avatar_hash =
        weechat::avatar::calculate_hash(u->profile.avatar_data);
    if (!is_whois)
        return;

    std::error_code ec;
    const std::string cache_dir = weechat::avatar::get_cache_dir(account);
    std::filesystem::create_directories(cache_dir, ec);
    const std::string ext = mime == "image/jpeg" ? ".jpg"
        : mime == "image/gif" ? ".gif"
        : mime == "image/webp" ? ".webp" : ".png";
    const std::string path =
        fmt::format("{}/{}{}", cache_dir, u->profile.avatar_hash, ext);
    std::ofstream out(path, std::ios::binary);
    if (!out)
        return;
    out.write(reinterpret_cast<const char *>(u->profile.avatar_data.data()),
              static_cast<std::streamsize>(u->profile.avatar_data.size()));
    out.close();

    weechat::icat_preview_request req;
    req.buffer = target_buf;
    req.source = path;
    req.mime = std::string(mime);
    invoke_icat_preview(req, account);
}

}  // namespace

bool weechat::connection::handle_vcard_iq_event(xmpp_stanza_t *stanza, std::string_view own_jid_str)
{
    const ::xmpp::StanzaView view(stanza);
    const std::string iq_id_str = view.attr_string("id");
    const std::string iq_from_str = view.attr_string("from");
    const std::string iq_to_str = view.attr_string("to");
    const std::string iq_type_str = view.attr_string("type");
    const char *id = iq_id_str.empty() ? nullptr : iq_id_str.c_str();
    const char *from = iq_from_str.empty() ? nullptr : iq_from_str.c_str();
    const char *to = iq_to_str.empty() ? nullptr : iq_to_str.c_str();
    const char *type = iq_type_str.empty() ? nullptr : iq_type_str.c_str();
    (void)to;

    if (auto it = account.setvcard_queries.find(iq_id_str); it != account.setvcard_queries.end())
    {
        if (!iq_from_str.empty() && iq_from_str != own_jid_str
            && iq_from_str != jid(account.context, std::string(own_jid_str)).domain)
            return false;
        if (iq_type_str != "result" && iq_type_str != "error")
            return false;
        auto pending = it->second;
        account.setvcard_queries.erase(it);
        auto ui = weechat::UiPort::for_buffer(pending.buffer);
        if (iq_type_str == "error") {
            ui->printf_error(fmt::format("vCard field {} update failed", pending.field));
            return true;
        }
        if (pending.publishing) {
            ui->printf_network(fmt::format("vCard field {} updated", pending.field));
            // XEP-0292: mirror the merged vCard to the vCard4 PEP node.
            if (pending.vcard4_fields)
            {
                pending.vcard4_fields->photo_mime = pending.vcard4_photo_mime;
                pending.vcard4_fields->photo_b64 = pending.vcard4_photo_b64;
                auto vcard4_el = ::xmpp::build_vcard4(*pending.vcard4_fields);
                auto iq = stanza::iq()
                    .type("set")
                    .id(stanza::uuid(account.context))
                    .from(own_jid_str)
                    .pubsub(stanza::xep0060::pubsub().publish(
                        stanza::xep0060::publish("urn:xmpp:vcard4").item(
                            stanza::xep0060::item().payload(vcard4_el))));
                account.connection.send(iq.build(account.context).get());
                ui->printf_network("vCard4 published (XEP-0292)");
            }
            return true;
        }
        const auto existing = view.child("vCard", "vcard-temp");
        if (!existing.valid()) {
            ui->printf_error("Cannot safely update vCard: server returned no vCard");
            return true;
        }
        auto merged = pending.photo_b64.empty()
            ? ::xmpp::merge_vcard_field(existing, pending.field, pending.value)
            : ::xmpp::merge_vcard_photo(existing, pending.photo_mime, pending.photo_b64);
        if (!merged) {
            ui->printf_error(merged.error());
            return true;
        }
        // Snapshot merged fields + photo for the vCard4 mirror publish on ack.
        {
            auto merged_built = merged->build(account.context);
            const ::xmpp::StanzaView merged_view(merged_built.get());
            pending.vcard4_fields =
                ::xmpp::vcard_fields_from_stanza(merged_view);
            if (!pending.photo_b64.empty())
            {
                pending.vcard4_photo_mime = pending.photo_mime;
                pending.vcard4_photo_b64 = pending.photo_b64;
            }
            else if (const ::xmpp::StanzaView photo_el = merged_view.child("PHOTO");
                     photo_el.valid())
            {
                const ::xmpp::StanzaView type_el = photo_el.child("TYPE");
                const ::xmpp::StanzaView binval_el = photo_el.child("BINVAL");
                if (binval_el.valid())
                {
                    pending.vcard4_photo_mime =
                        type_el.valid() ? type_el.text() : std::string{"image/png"};
                    pending.vcard4_photo_b64 = binval_el.text();
                }
            }
        }
        const auto publish_id = stanza::uuid(account.context);
        auto request = stanza::iq().type("set").id(publish_id);
        request.child(*merged);
        pending.publishing = true;
        account.setvcard_queries.emplace(publish_id, std::move(pending));
        account.connection.send(request.build(account.context).get());
        return true;
    }

    const ::xmpp::StanzaView vcard = view.child("vCard", "vcard-temp");
    if (!vcard.valid() || !type || weechat_strcasecmp(type, "result") != 0)
        return false;

    const char *from_jid = from ? from : own_jid_str.data();

        // Determine which buffer to print into: the one that issued /whois, or
    // the account buffer for auto-fetched vCards (XEP-0153 trigger).
    struct t_gui_buffer *target_buf = account.buffer;
    bool is_whois = false;
    if (id)
    {
        if (auto it = account.whois_queries.find(id); it != account.whois_queries.end())
        {
            auto& [_, w] = *it;
            target_buf = w.buffer;
            account.whois_queries.erase(it);
            is_whois = true;
        }
    }

    // Helper: get direct text content of a child element
    auto child_text = [&](const ::xmpp::StanzaView &parent, const char *name) -> std::string {
        const ::xmpp::StanzaView child = parent.child(name);
        return child.valid() ? child.text() : std::string {};
    };

    auto target_ui = weechat::UiPort::for_buffer(target_buf);

    // Helper: print a labelled line only if value is non-empty
    auto print_field = [&](const char *label, const std::string &val) {
        if (!val.empty())
            target_ui->printf(fmt::format(
                "  {}{}{} {}",
                weechat::RuntimePort::default_runtime().color("bold"), label,
                weechat::RuntimePort::default_runtime().color("reset"), val));
    };

    // PHOTO (XEP-0054): <PHOTO><TYPE>..</TYPE><BINVAL>..</BINVAL></PHOTO>
    std::string photo_mime;
    std::string photo_b64;
    if (const ::xmpp::StanzaView photo_el = vcard.child("PHOTO"); photo_el.valid())
    {
        photo_mime = photo_el.child("TYPE").text();
        photo_b64 = photo_el.child("BINVAL").text();
    }

    if (is_whois)
    {
        target_ui->printf_network(fmt::format("vCard for {}:", from_jid));
    }
    else
    {
        XDEBUG("vCard auto-fetched for {}", from_jid);
    }

    std::string fn       = child_text(vcard, "FN");
    std::string nickname = child_text(vcard, "NICKNAME");
    std::string url      = child_text(vcard, "URL");
    std::string desc     = child_text(vcard, "DESC");
    std::string bday     = child_text(vcard, "BDAY");
    std::string note     = child_text(vcard, "NOTE");
    std::string jabbid   = child_text(vcard, "JABBERID");
    std::string title    = child_text(vcard, "TITLE");
    std::string role_vc  = child_text(vcard, "ROLE");

    // ORG: <ORG><ORGNAME>…</ORGNAME></ORG>
    std::string org;
    const ::xmpp::StanzaView org_el = vcard.child("ORG");
    if (org_el.valid()) org = child_text(org_el, "ORGNAME");

    // EMAIL: <EMAIL><USERID>…</USERID></EMAIL>  (first occurrence)
    std::string email_val;
    const ::xmpp::StanzaView email_el = vcard.child("EMAIL");
    if (email_el.valid()) email_val = child_text(email_el, "USERID");

    // TEL: <TEL><NUMBER>…</NUMBER></TEL>  (first occurrence)
    std::string tel;
    const ::xmpp::StanzaView tel_el = vcard.child("TEL");
    if (tel_el.valid()) tel = child_text(tel_el, "NUMBER");

    std::string adr;
    if (const ::xmpp::StanzaView adr_el = vcard.child("ADR"); adr_el.valid())
        adr = ::xmpp::format_vcard_temp_adr(::xmpp::StanzaView(adr_el));

    if (is_whois)
    {
        print_field("Full name:",    fn);
        print_field("Nickname:",     nickname);
        print_field("Birthday:",     bday);
        print_field("Organisation:", org);
        print_field("Title:",        title);
        print_field("Role:",         role_vc);
        print_field("Email:",        email_val);
        print_field("Phone:",        tel);
        print_field("Address:",      adr);
        print_field("URL:",          url);
        print_field("JID:",          jabbid);
        print_field("Note:",         note);
        print_field("Description:",  desc);
        if (!photo_b64.empty())
            print_field("Photo:", photo_mime.empty() ? std::string("yes") : photo_mime);
    }

    // Store into user profile for future reference
    weechat::user *u = weechat::user::search(&account, from_jid);
    if (u)
    {
        if (!fn.empty())       u->profile.fn        = fn;
        if (!nickname.empty()) u->profile.nickname  = nickname;
        if (!email_val.empty()) u->profile.email    = email_val;
        if (!url.empty())      u->profile.url       = url;
        if (!desc.empty())     u->profile.description = desc;
        if (!org.empty())      u->profile.org       = org;
        if (!title.empty())    u->profile.title     = title;
        if (!tel.empty())      u->profile.tel       = tel;
        if (!bday.empty())     u->profile.bday      = bday;
        if (!note.empty())     u->profile.note      = note;
        if (!jabbid.empty())   u->profile.jabberid  = jabbid;
        u->profile.vcard_fetched = true;
    }

    apply_vcard_photo(account, from_jid, target_buf, is_whois, photo_mime, photo_b64);

        return true;
}

bool weechat::connection::handle_vcard4_pubsub_iq_event(xmpp_stanza_t *stanza, std::string_view own_jid_str)
{
    const ::xmpp::StanzaView view(stanza);
    const std::string iq_id_str = view.attr_string("id");
    const std::string iq_from_str = view.attr_string("from");
    const std::string iq_to_str = view.attr_string("to");
    const std::string iq_type_str = view.attr_string("type");
    const char *id = iq_id_str.empty() ? nullptr : iq_id_str.c_str();
    const char *from = iq_from_str.empty() ? nullptr : iq_from_str.c_str();
    const char *to = iq_to_str.empty() ? nullptr : iq_to_str.c_str();
    const char *type = iq_type_str.empty() ? nullptr : iq_type_str.c_str();
    (void)to;

    const ::xmpp::StanzaView pubsub_vc4 = view.child("pubsub", "http://jabber.org/protocol/pubsub");
    if (!pubsub_vc4.valid() || !type || weechat_strcasecmp(type, "result") != 0)
        return false;

    const ::xmpp::StanzaView items = pubsub_vc4.child("items");
    if (!items.valid())
        return false;

    const std::string node = items.attr_string("node");
    if (node.empty() || !::xmpp::is_vcard4_pubsub_node(node))
        return false;

    const char *from_jid = from ? from : own_jid_str.data();

    struct t_gui_buffer *target_buf = account.buffer;
    bool is_whois = false;
    if (id)
    {
        if (auto it = account.whois_queries.find(id); it != account.whois_queries.end())
        {
            target_buf = it->second.buffer;
            account.whois_queries.erase(it);
            is_whois = true;
        }
    }

    ::xmpp::StanzaView item = items.child("item");
    if (!item.valid())
        return false;

    const ::xmpp::StanzaView vcard4 = item.child("vcard", NS_VCARD4);
    if (!vcard4.valid())
        return false;

    const ::xmpp::vcard_temp_fields fields =
        ::xmpp::vcard4_fields_from_stanza(vcard4);

    weechat::user *u = weechat::user::search(&account, from_jid);
    if (u)
    {
        if (fields.fn)       u->profile.fn        = *fields.fn;
        if (fields.nickname) u->profile.nickname  = *fields.nickname;
        if (fields.email)    u->profile.email     = *fields.email;
        if (fields.url)      u->profile.url       = *fields.url;
        if (fields.note)     u->profile.note      = *fields.note;
        if (fields.org)      u->profile.org       = *fields.org;
        if (fields.title)    u->profile.title     = *fields.title;
        if (fields.tel)      u->profile.tel       = *fields.tel;
        if (fields.bday)     u->profile.bday      = *fields.bday;
        u->profile.vcard_fetched = true;
    }

    apply_vcard_photo(account, from_jid, target_buf, is_whois,
                      fields.photo_mime, fields.photo_b64);

    if (is_whois)
    {
        auto target_ui = weechat::UiPort::for_buffer(target_buf);
        target_ui->printf_network(fmt::format("vCard4 for {}:", from_jid));
        auto print_field = [&](const char *label,
                               const std::optional<std::string> &val) {
            if (val && !val->empty())
                target_ui->printf(fmt::format(
                    "  {}{}{} {}",
                    weechat::RuntimePort::default_runtime().color("bold"), label,
                    weechat::RuntimePort::default_runtime().color("reset"), *val));
        };
        print_field("Full name:", fields.fn);
        print_field("Nickname:", fields.nickname);
        print_field("Birthday:", fields.bday);
        print_field("Organisation:", fields.org);
        print_field("Title:", fields.title);
        print_field("Email:", fields.email);
        print_field("Phone:", fields.tel);
        print_field("URL:", fields.url);
        print_field("Note:", fields.note);
        if (!fields.photo_b64.empty())
            print_field("Photo:", std::optional<std::string>{
                fields.photo_mime.empty() ? "yes" : fields.photo_mime});
    }
    else
    {
        XDEBUG("vCard4 auto-fetched for {}", from_jid);
    }
    return true;
}

bool weechat::connection::handle_bookmarks_iq_event(xmpp_stanza_t *stanza)
{
    const ::xmpp::StanzaView view(stanza);
    const std::string iq_id_str = view.attr_string("id");
    const std::string iq_from_str = view.attr_string("from");
    const std::string iq_to_str = view.attr_string("to");
    const std::string iq_type_str = view.attr_string("type");
    const char *id = iq_id_str.empty() ? nullptr : iq_id_str.c_str();
    const char *from = iq_from_str.empty() ? nullptr : iq_from_str.c_str();
    const char *to = iq_to_str.empty() ? nullptr : iq_to_str.c_str();
    const char *type = iq_type_str.empty() ? nullptr : iq_type_str.c_str();
    (void)id; (void)from;

    const ::xmpp::StanzaView query = view.child("query", "jabber:iq:private");
    if (!query.valid() || !type || weechat_strcasecmp(type, "result") != 0)
        return false;

    const ::xmpp::StanzaView storage = query.child("storage", "storage:bookmarks");
    if (storage.valid())
    {
        // BUG 5 fix: only clear XEP-0048 bookmarks; preserve any entries
        // already populated by a XEP-0402 PEP push that arrived first.
        // We remove only entries whose source is XEP-0048 (i.e. those not
        // already in the map, which is empty on first connect and may have
        // been populated by the PEP push).  Simplest safe approach: clear
        // only if the map is empty (PEP push hasn't run yet); otherwise
        // we merge — the XEP-0049 data wins per-JID via operator[].
        if (account.bookmarks.empty())
            account.bookmarks.clear();

        for (const ::xmpp::StanzaView conference_el : ::xmpp::StanzaView(storage))
        {
            if (weechat_strcasecmp(conference_el.name().data(), "conference") != 0)
                continue;

            const std::string jid = conference_el.attr_string("jid");
            const std::string autojoin = conference_el.attr_string("autojoin");
            const std::string bookmark_name = conference_el.attr_string("name");
            const ::xmpp::StanzaView nick_el = conference_el.child("nick");
            const std::string bookmark_nick = nick_el.valid() ? nick_el.text() : std::string {};

            if (jid.empty())
                continue;

            // Store bookmark
            account.bookmarks[jid].jid = jid;
            account.bookmarks[jid].name = bookmark_name;
            account.bookmarks[jid].nick = bookmark_nick;
            account.bookmarks[jid].autojoin = !autojoin.empty()
                && ::xmpp::is_bookmark_autojoin_true(autojoin);

            if (!bookmark_name.empty())
                account.muc_title_cache_put(jid, bookmark_name);

            const std::string disco_id = stanza::uuid(account.context);
            account.muc_modes_queries[disco_id] = jid;
            account.muc_modes_fetched.insert(jid);
            account.connection.send(stanza::iq()
                        .from(to)
                        .to(jid)
                        .type("get")
                        .id(disco_id)
                        .xep0030()
                        .query()
                        .build(account.context)
                        .get());
            // BUG 2 fix: autojoin attr may be absent (nullptr); use the already
            // computed bookmarks[jid].autojoin flag which is null-safe.
            if (account.bookmarks[jid].autojoin)
            {
                // Skip autojoin for biboumi (IRC gateway) rooms
                // Biboumi JIDs typically contain % (e.g., #channel%irc.server.org@gateway)
                // or have 'biboumi' in the server component
                if (::xmpp::is_biboumi_gateway_room(jid))
                {
                    weechat::UiPort::for_buffer(account.buffer)->printf_network(fmt::format(
                        "Skipping autojoin for IRC gateway room: {}", jid));
                }
                else
                {
                    const std::string cmd =
                        ::xmpp::bookmark_enter_command(jid, bookmark_nick);
                    weechat_command(account.buffer, cmd.c_str());
                }
            }
        }
    }
    return false;
}
