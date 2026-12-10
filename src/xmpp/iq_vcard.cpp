// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include "iq_vcard.hh"

#include <algorithm>
#include <cctype>
#include <ranges>

namespace xmpp {

namespace {
struct preserved_element : stanza::spec {
    explicit preserved_element(StanzaView view) : spec(view.name()) {
        std::ranges::for_each(view.attributes(), [&](const auto &entry) {
            const auto &[key, value] = entry;
            attr(key, value);
        });
    }
    preserved_element(std::string_view name, std::string_view value) : spec(name) { text(value); }
    void append_text(std::string_view value) { text(value); }
};

stanza::spec replace_child(StanzaView parent, std::string_view name,
                           std::string_view nested, std::string_view value)
{
    preserved_element out(parent);
    bool replaced = false;
    std::ranges::for_each(parent, [&](StanzaView child) {
        if (child.is_text()) { out.append_text(child.text()); return; }
        if (!replaced && child.name() == name && child.xmlns() == parent.xmlns()) {
            replaced = true;
            if (nested.empty()) {
                preserved_element replacement(child);
                replacement.append_text(value);
                out.child(replacement);
            }
            else out.child(replace_child(child, nested, {}, value));
        } else {
            // Adding a stanza changes its sibling links; preserve the inbound tree
            // with a deep copy, rather than sharing its child nodes.
            out.child(std::shared_ptr<xmpp_stanza_t>(xmpp_stanza_copy(child.raw()), xmpp_stanza_release));
        }
    });
    if (!replaced) {
        preserved_element leaf(nested.empty() ? name : nested, value);
        if (nested.empty()) out.child(leaf);
        else {
            struct container : stanza::spec { explicit container(std::string_view tag) : spec(tag) {} } node(name);
            node.child(leaf);
            out.child(node);
        }
    }
    return out;
}
}

std::expected<stanza::spec, std::string> merge_vcard_field(StanzaView vcard, std::string_view field, std::string_view value)
{
    static const std::map<std::string_view, std::pair<std::string_view, std::string_view>> names{
        {"fn", {"FN", ""}}, {"nickname", {"NICKNAME", ""}}, {"email", {"EMAIL", "USERID"}},
        {"url", {"URL", ""}}, {"desc", {"DESC", ""}}, {"org", {"ORG", "ORGNAME"}},
        {"title", {"TITLE", ""}}, {"tel", {"TEL", "NUMBER"}}, {"bday", {"BDAY", ""}}, {"note", {"NOTE", ""}}};
    if (!vcard.valid() || !names.contains(field))
        return std::unexpected("Invalid vCard or unsupported field");
    const auto &[name, nested] = names.find(field)->second;
    return replace_child(vcard, name, nested, value);
}

std::expected<stanza::spec, std::string> merge_vcard_photo(StanzaView vcard, std::string_view mime, std::string_view b64)
{
    if (!vcard.valid() || mime.empty() || b64.empty())
        return std::unexpected("Invalid vCard or empty photo");
    preserved_element out(vcard);
    std::ranges::for_each(vcard, [&](StanzaView child) {
        if (child.is_text()) { out.append_text(child.text()); return; }
        if (child.name() == "PHOTO" && child.xmlns() == vcard.xmlns())
            return;  // replaced by the new PHOTO appended below
        out.child(std::shared_ptr<xmpp_stanza_t>(xmpp_stanza_copy(child.raw()), xmpp_stanza_release));
    });
    preserved_element photo("PHOTO", std::string_view{});
    photo.child(preserved_element("TYPE", mime));
    photo.child(preserved_element("BINVAL", b64));
    out.child(photo);
    return out;
}

namespace {

[[nodiscard]] std::string child_text(const StanzaView parent, const std::string_view name)
{
    const StanzaView child = parent.child(std::string(name));
    return child.valid() ? child.text() : std::string {};
}

}  // namespace

vcard_temp_fields vcard_fields_from_stanza(const StanzaView vcard)
{
    vcard_temp_fields f;
    if (!vcard.valid())
        return f;

    f.fn       = child_text(vcard, "FN");
    f.nickname = child_text(vcard, "NICKNAME");
    f.url      = child_text(vcard, "URL");
    f.desc     = child_text(vcard, "DESC");
    f.bday     = child_text(vcard, "BDAY");
    f.note     = child_text(vcard, "NOTE");
    f.title    = child_text(vcard, "TITLE");

    const StanzaView org_el = vcard.child("ORG");
    if (org_el.valid())
        f.org = child_text(org_el, "ORGNAME");

    const StanzaView email_el = vcard.child("EMAIL");
    if (email_el.valid())
        f.email = child_text(email_el, "USERID");

    const StanzaView tel_el = vcard.child("TEL");
    if (tel_el.valid())
        f.tel = child_text(tel_el, "NUMBER");

    return f;
}

bool apply_vcard_set_field_override(
    vcard_temp_fields &fields,
    const std::string_view field,
    const std::string_view value)
{
    const std::string val(value);
    if (field == "fn")       { fields.fn       = val; return true; }
    if (field == "nickname") { fields.nickname = val; return true; }
    if (field == "email")    { fields.email    = val; return true; }
    if (field == "url")      { fields.url      = val; return true; }
    if (field == "desc")     { fields.desc     = val; return true; }
    if (field == "org")      { fields.org      = val; return true; }
    if (field == "title")    { fields.title    = val; return true; }
    if (field == "tel")      { fields.tel      = val; return true; }
    if (field == "bday")     { fields.bday     = val; return true; }
    if (field == "note")     { fields.note     = val; return true; }
    return false;
}

std::string format_vcard_temp_adr(const StanzaView adr)
{
    if (!adr.valid())
        return {};

    std::string out;
    static constexpr std::string_view k_parts[] = {
        "STREET", "LOCALITY", "REGION", "PCODE", "CTRY",
    };
    for (const std::string_view part : k_parts)
    {
        const std::string p = child_text(adr, part);
        if (p.empty())
            continue;
        if (!out.empty())
            out += ", ";
        out += p;
    }
    return out;
}

bool is_vcard4_pubsub_node(const std::string_view node)
{
    return node == "urn:xmpp:vcard4";
}

namespace {

// vCard4 text properties wrap values in <text> (RFC 6351); tel/email may
// instead carry a <uri> (tel:/mailto:). Accept either, plus bare text.
[[nodiscard]] std::string vcard4_value_text(const StanzaView el)
{
    if (!el.valid())
        return {};
    if (const StanzaView t = el.child("text"); t.valid() && !t.text().empty())
        return t.text();
    if (const StanzaView u = el.child("uri"); u.valid())
    {
        std::string v = u.text();
        for (const std::string_view scheme : {"mailto:", "tel:"})
        {
            if (v.starts_with(scheme))
            {
                v.erase(0, scheme.size());
                break;
            }
        }
        return v;
    }
    return el.text();
}

[[nodiscard]] std::string vcard4_named_text(const StanzaView parent,
                                            std::string_view name)
{
    return vcard4_value_text(parent.child(std::string(name)));
}

struct vcard4_named_el : stanza::spec {
    vcard4_named_el(std::string_view name, std::string_view value) : spec(name)
    {
        struct text_el : virtual public stanza::spec {
            text_el(std::string_view v) : spec("text") { text(v); }
        } t(value);
        child(t);
    }
};

struct vcard4_root : stanza::spec {
    vcard4_root() : spec("vcard") { xmlns<::vcard4>(); }
};

}  // namespace

vcard_temp_fields vcard4_fields_from_stanza(const StanzaView vcard)
{
    vcard_temp_fields f;
    if (!vcard.valid())
        return f;

    auto set_if_present = [](std::optional<std::string> &slot, std::string v) {
        if (!v.empty())
            slot = std::move(v);
    };
    set_if_present(f.fn, vcard4_named_text(vcard, "fn"));
    set_if_present(f.nickname, vcard4_named_text(vcard, "nickname"));
    set_if_present(f.email, vcard4_named_text(vcard, "email"));
    set_if_present(f.url, vcard4_named_text(vcard, "url"));
    set_if_present(f.note, vcard4_named_text(vcard, "note"));
    set_if_present(f.title, vcard4_named_text(vcard, "title"));
    set_if_present(f.tel, vcard4_named_text(vcard, "tel"));

    if (const StanzaView bday = vcard.child("bday"); bday.valid())
    {
        std::string v = vcard4_value_text(bday.child("date"));
        if (v.empty())
            v = bday.text();
        set_if_present(f.bday, std::move(v));
    }
    if (const StanzaView org = vcard.child("org"); org.valid())
        set_if_present(f.org, vcard4_named_text(org, "name"));

    if (const StanzaView photo = vcard.child("photo"); photo.valid())
    {
        if (const StanzaView data = photo.child("data"); data.valid())
            f.photo_b64 = data.text();
        if (const StanzaView params = photo.child("parameters"); params.valid())
            f.photo_mime = params.child("mediatype").text();
        if (f.photo_mime.empty())
            f.photo_mime = photo.child("mediatype").text();
    }
    return f;
}

stanza::spec build_vcard4(const vcard_temp_fields &fields)
{
    vcard4_root root;

    auto add_text_prop = [&](std::string_view name, const std::string &value) {
        if (!value.empty())
            root.child(vcard4_named_el(name, value));
    };

    const std::string fn_value = fields.fn && !fields.fn->empty()
        ? *fields.fn
        : (fields.nickname ? *fields.nickname : std::string{});
    add_text_prop("fn", fn_value);
    if (fields.nickname)
        add_text_prop("nickname", *fields.nickname);
    if (fields.email)
        add_text_prop("email", *fields.email);
    if (fields.url)
        add_text_prop("url", *fields.url);
    const std::string note_value = fields.note && !fields.note->empty()
        ? *fields.note
        : (fields.desc ? *fields.desc : std::string{});
    add_text_prop("note", note_value);
    if (fields.title)
        add_text_prop("title", *fields.title);
    if (fields.tel)
        add_text_prop("tel", *fields.tel);
    if (fields.bday && !fields.bday->empty())
    {
        struct bday_el : virtual public stanza::spec {
            bday_el(std::string_view v) : spec("bday")
            {
                struct date_el : virtual public stanza::spec {
                    date_el(std::string_view d) : spec("date") { text(d); }
                } d(v);
                child(d);
            }
        } el(*fields.bday);
        root.child(el);
    }
    if (fields.org && !fields.org->empty())
    {
        struct org_el : virtual public stanza::spec {
            org_el(std::string_view v) : spec("org")
            {
                struct name_el : virtual public stanza::spec {
                    name_el(std::string_view n) : spec("name") { text(n); }
                } ne(v);
                child(ne);
            }
        } el(*fields.org);
        root.child(el);
    }
    if (!fields.photo_b64.empty())
    {
        struct photo_el : virtual public stanza::spec {
            photo_el(std::string_view mime, std::string_view b64) : spec("photo")
            {
                struct params_el : virtual public stanza::spec {
                    params_el(std::string_view m) : spec("parameters")
                    {
                        struct mt_el : virtual public stanza::spec {
                            mt_el(std::string_view v) : spec("mediatype") { text(v); }
                        } mt(m);
                        child(mt);
                    }
                } params(mime.empty() ? std::string_view{"image/png"} : mime);
                child(params);
                struct data_el : virtual public stanza::spec {
                    data_el(std::string_view v) : spec("data") { text(v); }
                } data(b64);
                child(data);
            }
        } el(fields.photo_mime, fields.photo_b64);
        root.child(el);
    }
    return root;
}

}  // namespace xmpp
