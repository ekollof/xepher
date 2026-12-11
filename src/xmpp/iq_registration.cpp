// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <ranges>

#include <cctype>

#include <fmt/core.h>
#include <openssl/evp.h>

#include "xmpp/iq_registration.hh"

namespace {

    // Local Base64 decode (same EVP_DecodeBlock approach as message_bob.cpp).
    [[nodiscard]] std::vector<std::uint8_t> decode_b64(std::string_view encoded)
    {
        std::string clean;
        clean.reserve(encoded.size());
        for (const char c : encoded)
        {
            if (c != '\n' && c != '\r' && c != ' ' && c != '\t')
                clean += c;
        }
        if (clean.empty())
            return {};
        std::vector<std::uint8_t> buf(clean.size() * 3 / 4 + 4, 0);
        const int written = EVP_DecodeBlock(
            buf.data(), reinterpret_cast<const unsigned char *>(clean.data()),
            static_cast<int>(clean.size()));
        if (written <= 0)
            return {};
        std::size_t out_len = static_cast<std::size_t>(written);
        if (clean.back() == '=')
        {
            --out_len;
            if (clean.size() >= 2 && clean[clean.size() - 2] == '=')
                --out_len;
        }
        buf.resize(out_len);
        return buf;
    }

    [[nodiscard]] std::string_view extension_for_mime(std::string_view mime)
    {
        if (mime == "image/png")
            return ".png";
        if (mime == "image/jpeg" || mime == "image/jpg")
            return ".jpg";
        if (mime == "image/gif")
            return ".gif";
        if (mime == "image/webp")
            return ".webp";
        return ".bin";
    }

} // namespace

namespace xmpp {
auto muc_registration_form(StanzaView query, std::string_view nickname)
    -> std::expected<data_form, std::string>
{
    if (!query.valid() || query.xmlns() != "jabber:iq:register")
        return std::unexpected("Missing jabber:iq:register query");
    auto form = parse_data_form(query.child("x", "jabber:x:data"));
    if (!form) return std::unexpected(form.error());
    if (form->type != "form") return std::unexpected("Expected a room registration input form");
    if (!nickname.empty()) {
        const auto field = std::ranges::find(form->fields, "muc#register_roomnick", &data_form_field::var);
        if (field == form->fields.end())
            return std::unexpected("The server did not offer a room nickname field; run /mucregister without a nickname");
        const std::vector<std::string> values{std::string(nickname)};
        auto updated = set_data_form_values(*field, values);
        if (!updated) return std::unexpected(updated.error());
    }
    return form;
}

auto muc_registration_query(const data_form *form, bool cancel)
    -> std::expected<stanza::spec, std::string>
{
    stanza::xep0045register::query query;
    if (cancel) {
        stanza::xep0004::form cancellation("cancel");
        query.form(cancellation);
    }
    else if (form) {
        auto submission = submit_data_form(*form);
        if (!submission) return std::unexpected(submission.error());
        query.form(*submission);
    }
    return query;
}

auto registration_form(StanzaView query, std::string_view username, std::string_view password)
    -> std::expected<data_form, std::string>
{
    const auto x = query.child("x", "jabber:x:data");
    if (query.child("captcha", "urn:xmpp:captcha").valid())
        return std::unexpected("CAPTCHA registration is unsupported; use the server's web registration");
    // Data-form media challenges (FORM_TYPE urn:xmpp:captcha with a
    // <media> element) open in the form editor, which displays them.
    auto form = parse_data_form(x);
    if (!form) return std::unexpected(form.error());
    if (form->type != "form") return std::unexpected("Expected a registration input form");

    // XEP-0158 Extended IBR (e.g. ejabberd): the challenge image arrives as a
    // BoB <data> sibling of the form, referenced by the media field's cid:.
    // Registration runs pre-auth without an account, so BoB IQ fetching is
    // unavailable — materialize the inline data to a temp file instead and
    // point the media URI at it (the form editor's icat fallback reads paths).
    {
        std::string challenge =
            std::ranges::fold_left(form->fields, std::string{},
                [](std::string acc, const data_form_field &f) {
                    return f.var == "challenge" && !f.values.empty()
                        ? f.values.front() : std::move(acc);
                });
        for (char &c : challenge)
        {
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_')
                c = '_';
        }
        if (challenge.empty())
            challenge = "challenge";

        for (auto &field : form->fields)
        {
            if (!field.media_uri.starts_with("cid:"))
                continue;
            const std::string cid = field.media_uri.substr(4);
            for (const auto &child : query)
            {
                if (child.name() != "data"
                    || child.xmlns() != "urn:xmpp:bob"
                    || child.attr_string("cid") != cid)
                    continue;
                auto bytes = decode_b64(child.text());
                if (bytes.empty())
                    break;
                const std::string mime = child.attr_string("type");
                const auto path = std::filesystem::temp_directory_path()
                    / fmt::format("xepher-captcha-{}{}", challenge,
                                  extension_for_mime(mime));
                std::ofstream out(path, std::ios::binary);
                if (!out)
                    break;
                out.write(reinterpret_cast<const char *>(bytes.data()),
                          static_cast<std::streamsize>(bytes.size()));
                if (out)
                    field.media_uri = path.string();
                break;
            }
        }
    }
    for (auto &field : form->fields) {
        if (!field.editable()) continue;
        if (field.var == "password") field.type = "text-private";
        if ((field.var == "username" || field.var == "password")
            && (field.values.empty() || (field.values.size() == 1 && field.values.front().empty()))) {
            const std::vector<std::string> values{std::string(field.var == "username" ? username : password)};
            auto updated = set_data_form_values(field, values);
            if (!updated) return std::unexpected(updated.error());
        }
    }
    return form;
}

auto registration_submission(const data_form &form) -> std::expected<stanza::spec, std::string>
{
    auto submission = submit_data_form(form);
    if (!submission) return std::unexpected(submission.error());
    struct query_spec : stanza::spec {
        query_spec() : spec("query") { attr("xmlns", "jabber:iq:register"); }
    } query;
    query.child(*submission);
    return query;
}
}
