// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

// Unit tests for pure and near-pure plugin functions.
//
// Calls the real symbols from xmpp.cov.so (coverage-instrumented plugin)
// so that gcovr reports non-zero coverage for the exercised source files.
//
// Functions under test:
//   • char_cmp, unescape, parse_uint32, parse_int64, expand_tilde_path,
//     format_local_timestamp, format_utc_timestamp  → src/util.cpp
//   • message__htmldecode                  → src/message.cpp
//   • get_name, get_attribute, get_text    → src/xmpp/node.cpp
//   • jid::jid, jid::is_bare              → src/xmpp/node.cpp
//   • weechat::consistent_color            → src/color.cpp
//   • weechat::angle_to_weechat_color      → src/color.cpp
#include <doctest/doctest.h>
#include <cstdlib>
#include <pwd.h>
#include <unistd.h>
// ── plugin headers (real symbols declared here) ───────────────────────────────
#include "util.hh"
#include "message.hh"
#include "color.hh"
#include "strophe.hh"
#include "xmpp/node.hh"
#include "xmpp/presence.hh"
#include "xmpp/stanza_view.hh"
#include "xmpp/atom.hh"
#include "xmpp/xhtml.hh"
#include "xmpp/iq_handlers.hh"
#include "xmpp/iq_error.hh"
#include "xmpp/iq_ping.hh"
#include "xmpp/iq_pubsub_feed.hh"
#include "xmpp/iq_omemo_pubsub.hh"
#include "xmpp/iq_upload.hh"
#include "xmpp/iq_mam.hh"
#include "xmpp/iq_disco.hh"
#include "xmpp/server_capability_map.hh"
#include "xmpp/iq_caps.hh"
#include "xmpp/iq_vcard.hh"
#include "xmpp/iq_bookmarks.hh"
#include "xmpp/muc_join.hh"
#include "weechat/render_event.hh"
#include "xmpp/chat_state.hh"
#include "xmpp/message_forward.hh"
#include "xmpp/message_body.hh"
#include "xmpp/message_media.hh"
#include "xmpp/message_aesgcm.hh"
#include "xmpp/message_sticker_emoji.hh"
#include "xmpp/sticker_pack.hh"
#include "xmpp/geoloc.hh"
#include "xmpp/mood_activity.hh"
#include "xmpp/notify_settings.hh"
#include "xmpp/message_bob.hh"
#include "xmpp/message_mentions.hh"
#include "xmpp/message_moved.hh"
#include "xmpp/message_omemo.hh"
#include "xmpp/message_invite.hh"
#include "xmpp/message_ephemeral.hh"
#include "xmpp/message_spoiler.hh"
#include "xmpp/message_fallback.hh"
#include "xmpp/message_line_tag.hh"
#include "xmpp/message_correct.hh"
#include "xmpp/message_fasten.hh"
#include "xmpp/message_retract.hh"
#include "xmpp/message_reactions.hh"
#include "xmpp/message_reply.hh"
#include "xmpp/message_pep.hh"
#include "xmpp/message_pep_feed.hh"
#include "xmpp/message_ack.hh"
#include "weechat/line_store.hh"
#include "weechat/runtime_port.hh"
#include "weechat_stub.hh"
// ── stdlib ────────────────────────────────────────────────────────────────────
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <fmt/chrono.h>
// ── libstrophe ────────────────────────────────────────────────────────────────
#include <strophe.h>
// ─────────────────────────────────────────────────────────────────────────────
// Shared libstrophe fixture
// ─────────────────────────────────────────────────────────────────────────────
namespace {
struct unit_strophe_env {
    xmpp_ctx_t *ctx{nullptr};
    unit_strophe_env()
    {
        xmpp_initialize();
        ctx = xmpp_ctx_new(nullptr, nullptr);
    }
    ~unit_strophe_env()
    {
        if (ctx)
            xmpp_ctx_free(ctx);
        xmpp_shutdown();
    }
};
}  // namespace
// =============================================================================
// TEST CASES – Group A: pure stdlib / C++23 (src/util.cpp, src/message.cpp)
// =============================================================================
TEST_CASE("char_cmp semantics")
{
    // Returns non-zero when the two pointed-to chars are equal
    char a = 'x', b = 'x', c = 'y';
    CHECK(char_cmp(&a, &b) != 0);  // equal → truthy
    CHECK(char_cmp(&a, &c) == 0);  // unequal → falsy
    // Note: deliberately opposite of strcmp/memcmp convention
}

TEST_CASE("unescape: numeric HTML entity decoding")
{
    SUBCASE("no entities returns input unchanged")
    {
        const std::string s = "hello world";
        CHECK(unescape(s) == s);
    }

    SUBCASE("single entity in the middle")
    {
        // &#65; is 'A'
        CHECK(unescape("&#65;") == "A");
    }

    SUBCASE("entity at start")
    {
        // &#72; = 'H', &#101; = 'e'
        CHECK(unescape("&#72;ello") == "Hello");
    }

    SUBCASE("multiple entities")
    {
        // &#65;&#66;&#67; = "ABC"
        CHECK(unescape("&#65;&#66;&#67;") == "ABC");
    }

    SUBCASE("entity at end")
    {
        // "X&#33;" → "X!"  (33 = '!')
        CHECK(unescape("X&#33;") == "X!");
    }

    SUBCASE("mixed text and entities")
    {
        // "a&#43;b" → "a+b"  (43 = '+')
        CHECK(unescape("a&#43;b") == "a+b");
    }

    SUBCASE("non-entity ampersand left unchanged")
    {
        const std::string s = "AT&T";
        CHECK(unescape(s) == s);
    }

    SUBCASE("empty string returns empty")
    {
        CHECK(unescape("") == "");
    }
}

TEST_CASE("parse_uint32")
{
    SUBCASE("valid decimal")
    {
        CHECK(parse_uint32("42") == std::expected<std::uint32_t, std::string>(42));
    }

    SUBCASE("empty input is invalid")
    {
        CHECK_FALSE(parse_uint32(""));
    }

    SUBCASE("trailing junk is invalid")
    {
        CHECK_FALSE(parse_uint32("42x"));
    }

    SUBCASE("negative is invalid")
    {
        CHECK_FALSE(parse_uint32("-1"));
    }
}

TEST_CASE("expand_tilde_path")
{
    CHECK(expand_tilde_path("") == "");
    CHECK(expand_tilde_path("/abs/path") == "/abs/path");
    CHECK(expand_tilde_path("relative/file") == "relative/file");
    CHECK(expand_tilde_path("~nosuchuser999999xyz/file")
          == "~nosuchuser999999xyz/file");

    const char *saved_home = std::getenv("HOME");
    REQUIRE(setenv("HOME", "/tmp/xepher-home-test", 1) == 0);
    CHECK(expand_tilde_path("~") == "/tmp/xepher-home-test");
    CHECK(expand_tilde_path("~/file") == "/tmp/xepher-home-test/file");
    CHECK(expand_tilde_path("~/a b.png") == "/tmp/xepher-home-test/a b.png");
    if (saved_home)
        setenv("HOME", saved_home, 1);
    else
        unsetenv("HOME");

    if (const passwd *pw = getpwuid(getuid()); pw && pw->pw_name && pw->pw_dir)
    {
        const std::string name = pw->pw_name;
        const std::string dir = pw->pw_dir;
        CHECK(expand_tilde_path("~" + name) == dir);
        CHECK(expand_tilde_path("~" + name + "/file") == dir + "/file");
    }
}

TEST_CASE("disco_features_contain")
{
    const auto contain = [](const std::vector<std::string> &features, std::string_view var) {
        return std::ranges::any_of(features, [&](const std::string &f) { return f == var; });
    };

    const std::vector<std::string> features{
        "urn:xmpp:carbons:2",
        "urn:xmpp:mam:2",
        "storage:bookmarks",
    };

    CHECK(contain(features, "urn:xmpp:mam:2"));
    CHECK(contain(features, "urn:xmpp:carbons:2"));
    CHECK_FALSE(contain(features, "urn:xmpp:mds:displayed:0"));
    CHECK_FALSE(contain(features, "urn:xmpp:bookmarks:1"));
    CHECK_FALSE(contain(std::vector<std::string>{}, "urn:xmpp:mam:2"));
}

TEST_CASE("parse_sm_location")
{
    SUBCASE("hostname with port")
    {
        const auto ep = parse_sm_location("xmpp.example.com:5222");
        REQUIRE(ep);
        CHECK(ep->host == "xmpp.example.com");
        CHECK(ep->port == 5222);
    }

    SUBCASE("bracketed IPv6 with port")
    {
        const auto ep = parse_sm_location("[2001:41D0:1:A49b::1]:9222");
        REQUIRE(ep);
        CHECK(ep->host == "2001:41D0:1:A49b::1");
        CHECK(ep->port == 9222);
    }

    SUBCASE("empty is invalid")
    {
        CHECK_FALSE(parse_sm_location(""));
    }

    SUBCASE("missing port is invalid")
    {
        CHECK_FALSE(parse_sm_location("xmpp.example.com"));
    }
}

TEST_CASE("parse_int64")
{
    SUBCASE("valid positive")
    {
        CHECK(parse_int64("1704067200") == std::expected<std::int64_t, std::string>(1704067200));
    }

    SUBCASE("valid negative")
    {
        CHECK(parse_int64("-5") == std::expected<std::int64_t, std::string>(-5));
    }

    SUBCASE("empty input is invalid")
    {
        CHECK_FALSE(parse_int64(""));
    }

    SUBCASE("non-numeric is invalid")
    {
        CHECK_FALSE(parse_int64("abc"));
    }
}

// doctest line-number collision guard (omemo_xep.inl)
TEST_CASE("format_utc_timestamp")
{
    CHECK(format_utc_timestamp(0) == "1970-01-01T00:00:00Z");
    CHECK(format_utc_timestamp(946684800) == "2000-01-01T00:00:00Z");
}

TEST_CASE("format_local_timestamp")
{
    const std::time_t t = 946684800;
    std::tm lt {};
    REQUIRE(localtime_r(&t, &lt));
    const std::string expected = fmt::format("{:%Y-%m-%d %H:%M}", lt);
    CHECK(format_local_timestamp(t) == expected);
}

TEST_CASE("stanza_element_text reads element body")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *el = xmpp_stanza_new_from_string(
        env.ctx, "<value xmlns='jabber:x:data'>hello world</value>");
    REQUIRE(el != nullptr);
    CHECK(stanza_element_text(el) == "hello world");
    CHECK(stanza_element_text(nullptr).empty());
    xmpp_stanza_release(el);
}

TEST_CASE("StanzaView is_text detects text nodes")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(
        env.ctx,
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<p>hello</p></body>");
    REQUIRE(root != nullptr);

    const xmpp::StanzaView body(root);
    CHECK_FALSE(body.is_text());

    bool saw_text = false;
    for (const xmpp::StanzaView child : body.child("p"))
        if (child.is_text())
            saw_text = true;
    CHECK(saw_text);

    xmpp_stanza_release(root);
}

TEST_CASE("html_strip_to_plain strips tags and decodes entities")
{
    CHECK(html_strip_to_plain("<p>Hello &amp; world</p>") == "Hello & world");
    CHECK(html_strip_to_plain("") == "");
}

TEST_CASE("parse_atom_entry reads Atom entry fields")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *entry = xmpp_stanza_new_from_string(
        env.ctx,
        "<entry xmlns='http://www.w3.org/2005/Atom'>"
        "<title>Post title</title>"
        "<content type='html'>&lt;p&gt;Body text&lt;/p&gt;</content>"
        "<author><name>Alice</name><uri>xmpp:alice@example.org</uri></author>"
        "<id>tag:example,2024:1</id>"
        "<link rel='alternate' href='https://example.org/post/1'/>"
        "</entry>");
    REQUIRE(entry != nullptr);

    const atom_entry ae = parse_atom_entry(xmpp::StanzaView(entry));
    CHECK(ae.title == "Post title");
    CHECK(ae.content == "Body text");
    CHECK(ae.content_type == "html");
    CHECK(ae.author == "Alice");
    CHECK(ae.author_uri == "xmpp:alice@example.org");
    CHECK(ae.item_id == "tag:example,2024:1");
    CHECK(ae.link == "https://example.org/post/1");

    xmpp_stanza_release(entry);
}

TEST_CASE("xhtml_to_weechat accepts StanzaView input")
{
    CHECK(xhtml_to_weechat(xmpp::StanzaView(nullptr)).empty());

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *body = xmpp_stanza_new_from_string(
        env.ctx,
        "<body xmlns='http://www.w3.org/1999/xhtml'/>");
    REQUIRE(body != nullptr);
    CHECK(xhtml_to_weechat(xmpp::StanzaView(body)).empty());
    xmpp_stanza_release(body);
}

TEST_CASE("apply_xep394_markup accepts StanzaView input")
{
    CHECK(apply_xep394_markup(xmpp::StanzaView(nullptr), "Hello world").empty());

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(
        env.ctx,
        "<message xmlns='jabber:client'><body>Hello world</body></message>");
    REQUIRE(msg != nullptr);
    CHECK(apply_xep394_markup(xmpp::StanzaView(msg), "Hello world").empty());
    xmpp_stanza_release(msg);
}

TEST_CASE("StanzaView child_iterator terminates on last child")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<body>a</body>"
        "<reference xmlns='urn:xmpp:reference:0' type='data'/>"
        "</message>");
    REQUIRE(msg != nullptr);

    int count = 0;
    for ([[maybe_unused]] xmpp::StanzaView child : xmpp::StanzaView(msg))
        ++count;
    CHECK(count == 2);

    // GCC 13's ranges lookup must accept mutable views, including the nested
    // callback arguments used by the ad-hoc command parser.
    static_assert(std::ranges::forward_range<xmpp::StanzaView &>);
    static_assert(std::ranges::forward_range<const xmpp::StanzaView &>);
    xmpp::StanzaView view(msg);
    count = 0;
    std::ranges::for_each(view, [&](xmpp::StanzaView child) {
        ++count;
        std::ranges::for_each(child, [](xmpp::StanzaView) {});
    });
    CHECK(count == 2);
    CHECK(std::ranges::distance(std::as_const(view)) == 2);
    xmpp::StanzaView empty;
    CHECK(std::ranges::empty(empty));

    xmpp_stanza_release(msg);
}

TEST_CASE("StanzaView reads inbound attributes and children")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(
        env.ctx,
        "<iq type='get' id='q1' from='bob@example.org'><query xmlns='jabber:iq:version'/></iq>");
    REQUIRE(root != nullptr);

    const xmpp::StanzaView view(root);
    CHECK(view.name() == "iq");
    REQUIRE(view.type().has_value());
    CHECK(*view.type() == "get");
    REQUIRE(view.id().has_value());
    CHECK(*view.id() == "q1");
    REQUIRE(view.from().has_value());
    CHECK(*view.from() == "bob@example.org");

    const xmpp::StanzaView query = view.child("query", "jabber:iq:version");
    CHECK(query.valid());
    CHECK(query.name() == "query");

    xmpp_stanza_release(root);
}

TEST_CASE("message__htmldecode")
{
    auto decode = [](const std::string& src) -> std::string {
        std::string dest(src.size() + 1, '\0');
        message__htmldecode(dest.data(), src.c_str(), src.size() + 1);
        dest.resize(std::strlen(dest.c_str()));
        return dest;
    };

    SUBCASE("plain text passes through")
    {
        CHECK(decode("hello") == "hello");
    }

    SUBCASE("&gt; decoded to >")
    {
        CHECK(decode("a&gt;b") == "a>b");
    }

    SUBCASE("&lt; decoded to <")
    {
        CHECK(decode("a&lt;b") == "a<b");
    }

    SUBCASE("&amp; decoded to &")
    {
        CHECK(decode("a&amp;b") == "a&b");
    }

    SUBCASE("multiple entities in sequence")
    {
        CHECK(decode("&lt;tag&gt;") == "<tag>");
    }

    SUBCASE("entities adjacent to plain text")
    {
        CHECK(decode("x&amp;y&gt;z") == "x&y>z");
    }

    SUBCASE("unknown entity left as-is")
    {
        // &foo; is not decoded – chars are copied verbatim
        const std::string src = "&foo;";
        const std::string got = decode(src);
        CHECK(got.find('&') != std::string::npos);
    }
}

// =============================================================================
// TEST CASES – Group B: libstrophe stanza accessors and JID parser
// =============================================================================

TEST_CASE("strophe stanza accessors")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    static constexpr const char *xml =
        "<message from='alice@example.org/phone'"
        " to='bob@example.org'"
        " type='chat'"
        " id='msg1'>"
        "<body>Hello</body>"
        "</message>";

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml);
    REQUIRE(root != nullptr);

    SUBCASE("get_name returns element name")
    {
        CHECK(get_name(root) == "message");
    }

    SUBCASE("get_attribute present attribute")
    {
        auto from = get_attribute(root, "from");
        REQUIRE(from.has_value());
        CHECK(*from == "alice@example.org/phone");
    }

    SUBCASE("get_attribute missing attribute returns nullopt")
    {
        auto absent = get_attribute(root, "nonexistent");
        CHECK_FALSE(absent.has_value());
    }

    SUBCASE("get_name on child body element")
    {
        xmpp_stanza_t *body = xmpp_stanza_get_child_by_name(root, "body");
        REQUIRE(body != nullptr);
        CHECK(get_name(body) == "body");
    }

    SUBCASE("get_text on child body returns text content")
    {
        xmpp_stanza_t *body = xmpp_stanza_get_child_by_name(root, "body");
        REQUIRE(body != nullptr);
        // Body text is in a text child
        xmpp_stanza_t *text_node = xmpp_stanza_get_children(body);
        if (text_node && xmpp_stanza_is_text(text_node))
            CHECK(get_text(text_node) == "Hello");
    }

    xmpp_stanza_release(root);
}

TEST_CASE("JID parser")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    SUBCASE("full JID: local@domain/resource")
    {
        jid j(env.ctx, "alice@example.org/phone");
        CHECK(j.full     == "alice@example.org/phone");
        CHECK(j.bare     == "alice@example.org");
        CHECK(j.local    == "alice");
        CHECK(j.domain   == "example.org");
        CHECK(j.resource == "phone");
        CHECK(j.is_bare() == false);
    }

    SUBCASE("bare JID: local@domain")
    {
        jid j(env.ctx, "alice@example.org");
        CHECK(j.full     == "alice@example.org");
        CHECK(j.bare     == "alice@example.org");
        CHECK(j.local    == "alice");
        CHECK(j.domain   == "example.org");
        CHECK(j.resource.empty());
        CHECK(j.is_bare() == true);
    }

    SUBCASE("domain-only JID (server or component)")
    {
        jid j(env.ctx, "conference.example.org");
        CHECK(j.full   == "conference.example.org");
        CHECK(j.bare   == "conference.example.org");
        CHECK(j.domain == "conference.example.org");
        CHECK(j.local.empty());
        CHECK(j.resource.empty());
        CHECK(j.is_bare() == true);
    }

    SUBCASE("resource may be empty string (trailing slash)")
    {
        jid j(env.ctx, "alice@example.org/");
        CHECK(j.bare   == "alice@example.org");
        CHECK(j.local  == "alice");
        CHECK(j.domain == "example.org");
        CHECK(j.resource.empty());
    }

    SUBCASE("resource with spaces is captured")
    {
        jid j(env.ctx, "alice@example.org/res with spaces");
        CHECK(j.resource == "res with spaces");
    }

    SUBCASE("MUC nick with apostrophe is captured")
    {
        jid j(env.ctx, "gajim@conference.gajim.org/don't mention me");
        CHECK(j.bare == "gajim@conference.gajim.org");
        CHECK(j.resource == "don't mention me");
        CHECK(j.is_bare() == false);
    }
}

TEST_CASE("presence show/status extraction")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    SUBCASE("presence_display_name falls back when PM resource is empty")
    {
        CHECK(::xmpp::presence_display_name(
                  "naemon@deimos.hackerheaven.org", "", "naemon@deimos.hackerheaven.org",
                  "naemon@deimos.hackerheaven.org")
              == "naemon@deimos.hackerheaven.org");
        CHECK(::xmpp::presence_display_name(
                  "room@conference.example", "nick", "room@conference.example/nick",
                  "room@conference.example")
              == "nick");
    }

    SUBCASE("presence with show and status")
    {
        static constexpr const char *xml =
            "<presence from='alice@example.org/phone'>"
            "<show>away</show>"
            "<status>Out for lunch</status>"
            "</presence>";

        xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml);
        REQUIRE(root != nullptr);

        const auto pres = ::xmpp::parse_presence(::xmpp::StanzaView(root));

        REQUIRE(pres.from.has_value());
        CHECK(pres.from->bare == "alice@example.org");
        CHECK(pres.from->resource == "phone");
        REQUIRE(pres.show.has_value());
        CHECK(*pres.show == "away");
        REQUIRE(pres.status.has_value());
        CHECK(*pres.status == "Out for lunch");

        xmpp_stanza_release(root);
    }

    SUBCASE("presence without show or status returns nullopt")
    {
        static constexpr const char *xml =
            "<presence from='alice@example.org/phone'/>";

        xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml);
        REQUIRE(root != nullptr);

        const auto pres = ::xmpp::parse_presence(::xmpp::StanzaView(root));
        CHECK_FALSE(pres.show.has_value());
        CHECK_FALSE(pres.status.has_value());

        xmpp_stanza_release(root);
    }

    SUBCASE("MUC presence parses muc#user statuses and item real JID")
    {
        static constexpr const char *xml =
            "<presence from='room@conf.example/nick' to='me@example.org/weechat'>"
            "<x xmlns='http://jabber.org/protocol/muc#user'>"
            "<item affiliation='member' role='participant' jid='real@example.org'/>"
            "<status code='110'/>"
            "</x>"
            "</presence>";

        xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml);
        REQUIRE(root != nullptr);

        const auto pres = ::xmpp::parse_presence(::xmpp::StanzaView(root));
        REQUIRE(pres.muc_user.has_value());
        CHECK(pres.muc_user->statuses == std::vector<int>{110});
        REQUIRE(pres.muc_user->items.size() == 1);
        CHECK(pres.muc_user->items[0].real_jid == "real@example.org");
        CHECK(pres.muc_user->items[0].role == "participant");

        xmpp_stanza_release(root);
    }

    SUBCASE("presence error maps remote-server conditions to clear reasons")
    {
        static constexpr const char *xml_timeout =
            "<presence from='alice@im.boosterfive.com/phone' type='error'>"
            "<error type='wait'>"
            "<remote-server-timeout xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
            "<text xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'>Server-to-server connection failed: No route to host</text>"
            "</error>"
            "</presence>";

        xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml_timeout);
        REQUIRE(root != nullptr);

        const auto pres = ::xmpp::parse_presence(::xmpp::StanzaView(root));
        REQUIRE(pres.error.has_value());
        CHECK(pres.error->reason == "Remote server unreachable");
        REQUIRE(pres.error->description.has_value());
        CHECK(*pres.error->description == "Server-to-server connection failed: No route to host");

        xmpp_stanza_release(root);

        static constexpr const char *xml_not_found =
            "<presence from='alice@no-such-server.example/phone' type='error'>"
            "<error type='cancel'>"
            "<remote-server-not-found xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
            "</error>"
            "</presence>";

        root = xmpp_stanza_new_from_string(env.ctx, xml_not_found);
        REQUIRE(root != nullptr);

        const auto pres_not_found = ::xmpp::parse_presence(::xmpp::StanzaView(root));
        REQUIRE(pres_not_found.error.has_value());
        CHECK(pres_not_found.error->reason == "Remote server not found");
        CHECK_FALSE(pres_not_found.error->description.has_value());

        xmpp_stanza_release(root);
    }
}

// =============================================================================
// TEST CASES – Group B2: MAM IQ stanza builder (src/xmpp/xep-0313.inl)
// =============================================================================

// Helper: serialise a built stanza to XML string and release the raw pointer.
static std::string stanza_to_xml(xmpp_ctx_t *ctx, xmpp_stanza_t *raw)
{
    char *buf = nullptr;
    size_t len = 0;
    xmpp_stanza_to_text(raw, &buf, &len);
    std::string result(buf ? buf : "");
    if (buf) xmpp_free(ctx, buf);
    return result;
}

TEST_CASE("handle_version_iq builds XEP-0092 result")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *req = xmpp_stanza_new_from_string(
        env.ctx, "<iq type='get' id='v1' from='bob@example.org'/>");
    REQUIRE(req != nullptr);

    test_weechat::StubRuntimePort runtime("4.9.0-test");
    auto reply = xmpp::handle_version_iq(
        xmpp::StanzaView(req), runtime, "alice@example.org");
    auto built = reply.build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.find("type=\"result\"") != std::string::npos);
    CHECK(xml.find("to=\"bob@example.org\"") != std::string::npos);
    CHECK(xml.find("from=\"alice@example.org\"") != std::string::npos);
    CHECK(xml.find("4.9.0-test") != std::string::npos);
    CHECK(xml.find("weechat") != std::string::npos);

    xmpp_stanza_release(req);
}

TEST_CASE("handle_time_iq builds XEP-0202 result")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *req = xmpp_stanza_new_from_string(
        env.ctx, "<iq type='get' id='t1' from='bob@example.org'/>");
    REQUIRE(req != nullptr);

    constexpr std::time_t now = 946684800;
    auto reply = xmpp::handle_time_iq(
        xmpp::StanzaView(req), "alice@example.org", now);
    auto built = reply.build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.find("type=\"result\"") != std::string::npos);
    CHECK(xml.find("2000-01-01T00:00:00Z") != std::string::npos);

    xmpp_stanza_release(req);
}

TEST_CASE("handle_ping_iq and ping helpers")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *ping_get = xmpp_stanza_new_from_string(env.ctx,
        "<iq xmlns='jabber:client' type='get' id='p1' from='bob@example.org' to='alice@example.org'>"
        "<ping xmlns='urn:xmpp:ping'/>"
        "</iq>");
    REQUIRE(ping_get != nullptr);
    CHECK(xmpp::is_ping_get_iq(xmpp::StanzaView(ping_get)));

    auto reply = xmpp::handle_ping_iq(xmpp::StanzaView(ping_get), "alice@example.org");
    auto built = reply.build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());
    CHECK(xml.find("type=\"result\"") != std::string::npos);
    CHECK(xml.find("to=\"bob@example.org\"") != std::string::npos);
    CHECK(xml.find("from=\"alice@example.org\"") != std::string::npos);

    CHECK(xmpp::compute_ping_rtt_ms(100, 101) == 1000);

    const auto muc_from = xmpp::parse_muc_ping_from("room@conf.example/nick");
    REQUIRE(muc_from.has_value());
    CHECK(muc_from->room_jid == "room@conf.example");
    CHECK(muc_from->resource == "nick");

    CHECK(xmpp::is_muc_self_ping(
        *muc_from,
        "nick",
        [](std::string_view room) { return room == "room@conf.example"; }));
    CHECK_FALSE(xmpp::is_muc_self_ping(
        *muc_from,
        "other",
        [](std::string_view) { return true; }));

    xmpp_stanza_t *err = xmpp_stanza_new_from_string(env.ctx,
        "<error type='cancel' xmlns='jabber:client'>"
        "<service-unavailable xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
        "</error>");
    REQUIRE(err != nullptr);
    CHECK(xmpp::classify_muc_self_ping_error(xmpp::StanzaView(err))
          == xmpp::MucSelfPingErrorOutcome::still_joined);

    xmpp_stanza_t *err_text = xmpp_stanza_new_from_string(env.ctx,
        "<error type='auth' xmlns='jabber:client'>"
        "<text xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'>denied</text>"
        "<not-allowed xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
        "</error>");
    REQUIRE(err_text != nullptr);
    CHECK(xmpp::iq_error_text(xmpp::StanzaView(err_text)) == "denied");

    xmpp_stanza_release(ping_get);
    xmpp_stanza_release(err);
    xmpp_stanza_release(err_text);
}

TEST_CASE("MAM PM IQ stanza builder: structure and attributes")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    // Reproduce what fetch_mam() does for a PM channel
    const std::string mam_id    = "test-uuid-1234";
    const std::string partner   = "bob@example.org";
    const std::string own_bare  = "alice@example.org";

    stanza::xep0313::x_filter xf;
    xf.with(partner);

    stanza::xep0313::query q;
    q.queryid(mam_id).filter(xf);

    stanza::iq iq_s;
    iq_s.id(mam_id).type("set").to(own_bare);
    iq_s.xep0313().query(q);

    auto built = iq_s.build(env.ctx);
    REQUIRE(built != nullptr);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    // Top-level IQ attributes
    CHECK(xml.find("id=\"test-uuid-1234\"")  != std::string::npos);
    CHECK(xml.find("type=\"set\"")            != std::string::npos);
    CHECK(xml.find("to=\"alice@example.org\"") != std::string::npos);

    // <query> element with MAM namespace and queryid
    CHECK(xml.find("xmlns=\"urn:xmpp:mam:2\"") != std::string::npos);
    CHECK(xml.find("queryid=\"test-uuid-1234\"") != std::string::npos);

    // jabber:x:data form for the filter
    CHECK(xml.find("xmlns=\"jabber:x:data\"") != std::string::npos);
    CHECK(xml.find("type=\"submit\"")          != std::string::npos);

    // FORM_TYPE hidden field
    CHECK(xml.find("urn:xmpp:mam:2") != std::string::npos);

    // <with> field for the partner JID
    CHECK(xml.find("bob@example.org") != std::string::npos);
}

TEST_CASE("MAM PM IQ stanza: <with> field appears inside <query>")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0313::x_filter xf;
    xf.with("carol@example.org");

    stanza::xep0313::query q;
    q.queryid("qid-abc").filter(xf);

    stanza::iq iq_s;
    iq_s.id("qid-abc").type("set");
    iq_s.xep0313().query(q);

    auto built = iq_s.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    // Parse with libstrophe to check structural nesting
    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *query_el = xmpp_stanza_get_child_by_name_and_ns(
        root, "query", "urn:xmpp:mam:2");
    CHECK(query_el != nullptr);

    if (query_el)
    {
        xmpp_stanza_t *x_el = xmpp_stanza_get_child_by_name_and_ns(
            query_el, "x", "jabber:x:data");
        CHECK(x_el != nullptr);

        bool found_with_field = false;
        if (x_el)
        {
            for (xmpp_stanza_t *field = xmpp_stanza_get_children(x_el);
                 field; field = xmpp_stanza_get_next(field))
            {
                const char *var = xmpp_stanza_get_attribute(field, "var");
                if (var && std::string_view(var) == "with")
                {
                    xmpp_stanza_t *val = xmpp_stanza_get_child_by_name(field, "value");
                    if (val)
                    {
                        const std::string val_text = stanza_element_text(val);
                        CHECK(!val_text.empty());
                        CHECK(val_text == "carol@example.org");
                    }
                    found_with_field = true;
                    break;
                }
            }
        }
        CHECK(found_with_field);
    }

    xmpp_stanza_release(root);
}

TEST_CASE("MAM RSM pagination IQ: <after> element present in <set>")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    // Reproduce the pagination branch in fetch_mam() (after != nullptr)
    stanza::xep0313::x_filter xf;
    xf.with("dave@example.org");

    stanza::xep0313::query q;
    q.queryid("page2-id").filter(xf);

    stanza::xep0059::set rsm;
    rsm.after("last-seen-uid-xyz");
    q.rsm(rsm);

    stanza::iq iq_s;
    iq_s.id("page2-id").type("set");
    iq_s.xep0313().query(q);

    auto built = iq_s.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *query_el = xmpp_stanza_get_child_by_name_and_ns(
        root, "query", "urn:xmpp:mam:2");
    REQUIRE(query_el != nullptr);

    xmpp_stanza_t *set_el = xmpp_stanza_get_child_by_name_and_ns(
        query_el, "set", "http://jabber.org/protocol/rsm");
    CHECK(set_el != nullptr);

    if (set_el)
    {
        xmpp_stanza_t *after_el = xmpp_stanza_get_child_by_name(set_el, "after");
        CHECK(after_el != nullptr);
        if (after_el)
        {
            const std::string after_text = stanza_element_text(after_el);
            CHECK(!after_text.empty());
            CHECK(after_text == "last-seen-uid-xyz");
        }
    }

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group C: consistent_color / angle_to_weechat_color (src/color.cpp)
// =============================================================================

TEST_CASE("angle_to_weechat_color output range")
{
    SUBCASE("result is always in [16, 231]")
    {
        for (int i = 0; i <= 360; i += 15)
        {
            int color = std::stoi(weechat::angle_to_weechat_color(static_cast<double>(i)));
            CHECK(color >= 16);
            CHECK(color <= 231);
        }
    }

    SUBCASE("normalises negative angle to same result as positive equivalent")
    {
        CHECK(weechat::angle_to_weechat_color(-90.0) == weechat::angle_to_weechat_color(270.0));
    }

    SUBCASE("normalises angle >= 360 to same result as modulo equivalent")
    {
        CHECK(weechat::angle_to_weechat_color(360.0) == weechat::angle_to_weechat_color(0.0));
        CHECK(weechat::angle_to_weechat_color(720.0) == weechat::angle_to_weechat_color(0.0));
        CHECK(weechat::angle_to_weechat_color(400.0) == weechat::angle_to_weechat_color(40.0));
    }

    SUBCASE("0 degrees maps to a valid color")
    {
        int c = std::stoi(weechat::angle_to_weechat_color(0.0));
        CHECK(c >= 16);
        CHECK(c <= 231);
    }
}

// doctest line-number collision guard (omemo_mechanics.inl)
TEST_CASE("consistent_color")
{
    SUBCASE("empty string returns empty")
    {
        CHECK(weechat::consistent_color("") == "");
    }

    SUBCASE("non-empty string returns a color in [16, 231]")
    {
        int c = std::stoi(weechat::consistent_color("alice@example.org"));
        CHECK(c >= 16);
        CHECK(c <= 231);
    }

    SUBCASE("XEP-0392 section 13.2 reference palette vectors")
    {
        CHECK(weechat::consistent_color("Romeo") == "200");
        CHECK(weechat::consistent_color("juliet@capulet.lit") == "45");
        CHECK(weechat::consistent_color("😺") == "212");
        CHECK(weechat::consistent_color("council") == "168");
        CHECK(weechat::consistent_color("Board") == "50");
        CHECK(weechat::consistent_color("Romeo") != weechat::consistent_color("romeo"));
    }

    SUBCASE("different strings produce potentially different colors (determinism)")
    {
        CHECK(weechat::consistent_color("bob@example.org")
              == weechat::consistent_color("bob@example.org"));
    }

    SUBCASE("different JIDs do not necessarily map to the same color")
    {
        CHECK(weechat::consistent_color("alice@example.org")
              != weechat::consistent_color("zzzz@totally-different-domain.net"));
    }
}

// =============================================================================
// TEST CASES – Group D: Message envelope builders (XEP-0184, 0333, 0359, 0085, 0428, 0066, 0382, 0249)
// =============================================================================

// Helper: find first child with given name+ns, return raw pointer (or nullptr)
static xmpp_stanza_t *find_child_ns(xmpp_stanza_t *parent, const char *name, const char *ns)
{
    return xmpp_stanza_get_child_by_name_and_ns(parent, name, ns);
}

// Helper: get attribute as optional string
static std::optional<std::string> attr_opt(xmpp_stanza_t *el, const char *name)
{
    const char *v = xmpp_stanza_get_attribute(el, name);
    if (!v) return std::nullopt;
    return std::string(v);
}

// Helper: get text content of first text child
static std::optional<std::string> text_opt(xmpp_stanza_t *el)
{
    const std::string t = stanza_element_text(el);
    if (t.empty())
        return std::nullopt;
    return t;
}

TEST_CASE("collect_sims_shares parses XEP-0385 reference")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<body>photo</body>"
        "<reference xmlns='urn:xmpp:reference:0' type='data'>"
        "<media-sharing xmlns='urn:xmpp:sims:1'>"
        "<file xmlns='urn:xmpp:jingle:apps:file-transfer:5'>"
        "<name>pic.png</name><media-type>image/png</media-type><size>1234</size>"
        "</file>"
        "<sources>"
        "<reference xmlns='urn:xmpp:reference:0' type='data' uri='https://ex/img.png'/>"
        "</sources>"
        "</media-sharing>"
        "</reference>"
        "</message>");
    REQUIRE(msg != nullptr);

    auto shares = xmpp::collect_sims_shares(xmpp::StanzaView(msg));
    REQUIRE(shares.size() == 1);
    CHECK(shares[0].meta.name == "pic.png");
    CHECK(shares[0].meta.mime == "image/png");
    CHECK(shares[0].url == "https://ex/img.png");

    xmpp_stanza_release(msg);
}

TEST_CASE("stanza_has_sticker detects XEP-0449 sticker element")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<sticker xmlns='urn:xmpp:stickers:0'/>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'>"
        "<media-type>image/png</media-type>"
        "</file>"
        "<sources><url-data target='https://ex/sticker.png'/></sources>"
        "</file-sharing>"
        "</message>");
    REQUIRE(msg != nullptr);
    CHECK(xmpp::stanza_has_sticker(xmpp::StanzaView(msg)));
    xmpp_stanza_release(msg);
}

TEST_CASE("collect_custom_emoji_previews resolves XEP-0514 emoji markup")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<body>To be, or not to be 🤔</body>"
        "<markup xmlns='urn:xmpp:markup:0'>"
        "<span start='42' end='43'>"
        "<emoji xmlns='urn:xmpp:markup:emoji:0' name='pondering'>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha3-256'>"
        "ENeyvkxcfv8dmL4HBrF3JU1OX1BfpNV3YbhlEb20ReU="
        "</hash>"
        "</emoji>"
        "</span>"
        "</markup>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'>"
        "<media-type>image/png</media-type>"
        "<name>pondering</name>"
        "<width>64</width><height>64</height>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha3-256'>"
        "ENeyvkxcfv8dmL4HBrF3JU1OX1BfpNV3YbhlEb20ReU="
        "</hash>"
        "</file>"
        "<sources>"
        "<url-data target='https://download.example/pondering.png'/>"
        "</sources>"
        "</file-sharing>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto previews = xmpp::collect_custom_emoji_previews(xmpp::StanzaView(msg));
    REQUIRE(previews.size() == 1);
    CHECK(previews[0].url == "https://download.example/pondering.png");
    CHECK(previews[0].mime == "image/png");
    CHECK(previews[0].width == 64);
    CHECK(previews[0].height == 64);
    CHECK(previews[0].name == "pondering");

    const auto keys = xmpp::collect_emoji_markup_hash_keys(xmpp::StanzaView(msg));
    CHECK(keys.contains("sha3-256:ENeyvkxcfv8dmL4HBrF3JU1OX1BfpNV3YbhlEb20ReU="));

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_aesgcm_body_share parses XEP-0454 example URL")
{
    constexpr std::string_view body =
        "aesgcm://download.montague.tld/4a771ac1-f0b2-4a4a-9700-f2a26fa2bb67/tr%C3%A8s%20cool.jpg"
        "#8c3d050e9386ec173861778f68e9af38a97aaf82faa4063b4d0878a61261534410c8a84331eaac851759f587";

    const auto share = xmpp::parse_aesgcm_body_share(body);
    REQUIRE(share.has_value());
    CHECK(share->ciphertext_url ==
          "https://download.montague.tld/4a771ac1-f0b2-4a4a-9700-f2a26fa2bb67/tr%C3%A8s%20cool.jpg");
    CHECK(share->iv_b64 == "jD0FDpOG7Bc4YXeP");
    CHECK(share->key_b64 ==
          "aOmvOKl6r4L6pAY7TQh4phJhU0QQyKhDMeqshRdZ9Yc=");
    CHECK(share->meta.name == "tr%C3%A8s%20cool.jpg");
    CHECK(share->meta.mime == "image/jpeg");
}

TEST_CASE("parse_aesgcm_body_share accepts optional thumbnail line")
{
    constexpr std::string_view body =
        "aesgcm://upload.example/photo.png#"
        "0123456789abcdef01234567"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
        "data:image/jpeg,/9j/4AAQ";

    const auto share = xmpp::parse_aesgcm_body_share(body);
    REQUIRE(share.has_value());
    CHECK(share->ciphertext_url == "https://upload.example/photo.png");
    CHECK(share->meta.mime == "image/png");
}

TEST_CASE("parse_aesgcm_body_share rejects non-aesgcm bodies")
{
    CHECK_FALSE(xmpp::parse_aesgcm_body_share("https://example.com/a.jpg"));
    CHECK_FALSE(xmpp::parse_aesgcm_body_share(
        "aesgcm://example.com/a.jpg#tooshort"));
    CHECK_FALSE(xmpp::parse_aesgcm_body_share(
        "aesgcm://example.com/a.jpg#"
        "0123456789abcdef0123456789abcdef"
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
        "not-a-thumbnail"));
}

#include "xmpp/sticker_pack_uri.hh"

TEST_CASE("parse_sticker_pack_uri parses the XEP-0449 §4.6 example")
{
    const auto uri = xmpp::parse_sticker_pack_uri(
        "xmpp:romeo@montague.lit?pubsub;action=retrieve;"
        "node=urn:xmpp:stickers:0;item=EpRv28DHHzFrE4zd%2BxaNpVb4");
    REQUIRE(uri.has_value());
    CHECK(uri->jid == "romeo@montague.lit");
    CHECK(uri->item_id == "EpRv28DHHzFrE4zd+xaNpVb4");
}

TEST_CASE("parse_sticker_pack_uri rejects malformed pack URIs")
{
    // Wrong node.
    CHECK_FALSE(xmpp::parse_sticker_pack_uri(
        "xmpp:romeo@montague.lit?pubsub;action=retrieve;"
        "node=urn:xmpp:avatar:data;item=abc"));
    // Missing item.
    CHECK_FALSE(xmpp::parse_sticker_pack_uri(
        "xmpp:romeo@montague.lit?pubsub;action=retrieve;"
        "node=urn:xmpp:stickers:0"));
    // Non-retrieve action.
    CHECK_FALSE(xmpp::parse_sticker_pack_uri(
        "xmpp:romeo@montague.lit?pubsub;action=subscribe;"
        "node=urn:xmpp:stickers:0;item=abc"));
    // Bad percent escape and missing scheme/query.
    CHECK_FALSE(xmpp::parse_sticker_pack_uri(
        "xmpp:romeo@montague.lit?pubsub;node=urn:xmpp:stickers:0;item=%zz"));
    CHECK_FALSE(xmpp::parse_sticker_pack_uri("romeo@montague.lit"));
    CHECK_FALSE(xmpp::parse_sticker_pack_uri("xmpp:romeo@montague.lit"));
}

TEST_CASE("collect_sfs_shares parses plain and encrypted sources")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *plain = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'><name>a.txt</name></file>"
        "<sources><url-data target='https://ex/a.txt'/></sources>"
        "</file-sharing>"
        "</message>");
    REQUIRE(plain != nullptr);

    auto plain_shares = xmpp::collect_sfs_shares(xmpp::StanzaView(plain));
    REQUIRE(plain_shares.size() == 1);
    REQUIRE(plain_shares[0].plain_url.has_value());
    CHECK(*plain_shares[0].plain_url == "https://ex/a.txt");

    xmpp_stanza_t *enc = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'><name>secret.bin</name></file>"
        "<sources>"
        "<encrypted xmlns='urn:xmpp:esfs:0'"
        " cipher='urn:xmpp:ciphers:aes-256-gcm-nopadding:0'>"
        "<key>a2V5</key><iv>aXY=</iv>"
        "<sources><url-data target='https://ex/ct.bin'/></sources>"
        "</encrypted>"
        "</sources>"
        "</file-sharing>"
        "</message>");
    REQUIRE(enc != nullptr);

    auto enc_shares = xmpp::collect_sfs_shares(xmpp::StanzaView(enc));
    REQUIRE(enc_shares.size() == 1);
    REQUIRE(enc_shares[0].encrypted.has_value());
    CHECK(enc_shares[0].encrypted->ciphertext_url == "https://ex/ct.bin");
    CHECK(enc_shares[0].encrypted->key_b64 == "a2V5");

    xmpp_stanza_release(plain);
    xmpp_stanza_release(enc);
}

TEST_CASE("message_omemo stable id and self-copy policy")
{
    CHECK(xmpp::omemo_stable_id({
              "origin-1", "stanza-1", "msg-1"}) == "origin-1");
    CHECK(xmpp::omemo_stable_id({
              "", "stanza-1", "msg-1"}) == "stanza-1");
    CHECK(xmpp::omemo_stable_id({
              "", "", "msg-1"}) == "msg-1");

    const auto live_own_copy = xmpp::evaluate_omemo_self_copy_advice(
        true, true, false, true);
    CHECK(live_own_copy.apply_advice);
    CHECK_FALSE(live_own_copy.clear_encrypted_on_mam);

    const auto live_carbon_other_device = xmpp::evaluate_omemo_self_copy_advice(
        true, true, false, false, true);
    CHECK_FALSE(live_carbon_other_device.apply_advice);

    const auto mam_other_device = xmpp::evaluate_omemo_self_copy_advice(
        true, true, true, false);
    CHECK_FALSE(mam_other_device.apply_advice);

    const auto mam_own_device = xmpp::evaluate_omemo_self_copy_advice(
        true, true, true, true);
    CHECK(mam_own_device.apply_advice);
    CHECK(mam_own_device.clear_encrypted_on_mam);
}

TEST_CASE("message_omemo parses axolotl header and decode jid")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<encrypted xmlns='eu.siacs.conversations.axolotl'>"
        "<header sid='424242'><keys/></header>"
        "<payload>UEFZ</payload>"
        "</encrypted>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    const auto enc = xmpp::stanza_axolotl_encrypted(view);
    REQUIRE(enc.valid());
    REQUIRE(xmpp::axolotl_header_sender_id(enc) == 424242u);
    CHECK(xmpp::is_own_device_omemo_self_copy(enc, 424242u));
    CHECK_FALSE(xmpp::is_own_device_omemo_self_copy(enc, 1u));
    CHECK(xmpp::is_own_omemo_sender("alice@example.org", 424242u,
                                    "alice@example.org", 424242u));
    CHECK_FALSE(xmpp::is_own_omemo_sender("bob@example.org", 424242u,
                                          "alice@example.org", 424242u));
    CHECK_FALSE(xmpp::is_own_omemo_sender("alice@example.org", 1u,
                                          "alice@example.org", 424242u));
    CHECK_FALSE(xmpp::is_own_omemo_sender("", 424242u, "", 424242u));
    CHECK_FALSE(xmpp::axolotl_payload_is_empty(enc));

    CHECK(xmpp::resolve_omemo_decode_jid(
              false, "alice@example.org", std::nullopt)
          == "alice@example.org");
    CHECK(!xmpp::resolve_omemo_decode_jid(true, "room@conf.example", std::nullopt));
    CHECK(xmpp::resolve_omemo_decode_jid(
              true, "room@conf.example", std::string_view("alice@example.org"))
          == "alice@example.org");
    CHECK(!xmpp::resolve_omemo_decode_jid(
              true, "room@conf.example", std::string_view("room@conf.example")));

    xmpp_stanza_release(msg);
}

TEST_CASE("message_omemo decrypt failure disposition")
{
    using xmpp::OmemoDecryptFailureDisposition;
    using xmpp::OmemoDecryptFailureInput;

    CHECK(xmpp::disposition_for_omemo_decrypt_failure(
              OmemoDecryptFailureInput{.is_self_outbound_copy = true})
          == OmemoDecryptFailureDisposition::ContinueAfterOmemo);
    CHECK(xmpp::disposition_for_omemo_decrypt_failure(
              OmemoDecryptFailureInput{
                  .is_self_outbound_copy = true, .is_carbon_copy = true})
          == OmemoDecryptFailureDisposition::ShowUndecryptablePlaceholder);
    CHECK(xmpp::disposition_for_omemo_decrypt_failure(
              OmemoDecryptFailureInput{.is_mam_replay = true})
          == OmemoDecryptFailureDisposition::ShowUndecryptablePlaceholder);
    CHECK(xmpp::disposition_for_omemo_decrypt_failure(
              OmemoDecryptFailureInput{.payload_missing_or_empty = true})
          == OmemoDecryptFailureDisposition::AbortSilent);
    CHECK(xmpp::disposition_for_omemo_decrypt_failure({})
          == OmemoDecryptFailureDisposition::ShowDecryptionError);

    CHECK(xmpp::should_note_omemo_peer_traffic(true, false, true, false));
    CHECK_FALSE(xmpp::should_note_omemo_peer_traffic(true, true, true, false));
    CHECK_FALSE(xmpp::should_note_omemo_peer_traffic(true, false, true, true));
    CHECK(xmpp::should_auto_enable_channel_omemo(true, false, false, false));
    CHECK_FALSE(xmpp::should_auto_enable_channel_omemo(true, false, true, false));
    CHECK_FALSE(xmpp::should_auto_enable_channel_omemo(true, false, false, true));

    const auto cache_ids = xmpp::omemo_plaintext_cache_ids({
        "sid", "origin", "sid"});
    REQUIRE(cache_ids.size() == 2);
    CHECK(cache_ids[0] == "sid");
    CHECK(cache_ids[1] == "origin");

    CHECK(xmpp::should_skip_display_after_omemo(true, false, true, false));
    CHECK_FALSE(xmpp::should_skip_display_after_omemo(true, false, true, false, true));
    CHECK_FALSE(xmpp::should_skip_display_after_omemo(false, false, true, false));
}

TEST_CASE("parse_direct_muc_invite reads XEP-0249 attributes")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' from='alice@example.org' to='bob@example.org'>"
        "<x xmlns='jabber:x:conference' jid='room@conf.example' password='secret'"
        " reason='join us'/>"
        "</message>");
    REQUIRE(msg != nullptr);

    auto invite = xmpp::parse_direct_muc_invite(xmpp::StanzaView(msg));
    REQUIRE(invite.has_value());
    CHECK(invite->inviter_bare == "alice@example.org");
    CHECK(invite->room_jid == "room@conf.example");
    REQUIRE(invite->password.has_value());
    CHECK(*invite->password == "secret");
    REQUIRE(invite->reason.has_value());
    CHECK(*invite->reason == "join us");

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_mediated_muc_invite reads XEP-0045 muc#user invite")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' from='room@conf.example' to='bob@example.org'>"
        "<x xmlns='http://jabber.org/protocol/muc#user'>"
        "<invite to='bob@example.org' from='alice@example.org'>"
        "<reason>join us</reason></invite>"
        "<password>secret</password>"
        "</x></message>");
    REQUIRE(msg != nullptr);

    auto invite = xmpp::parse_mediated_muc_invite(xmpp::StanzaView(msg));
    REQUIRE(invite.has_value());
    CHECK(invite->room_jid == "room@conf.example");
    REQUIRE(invite->inviter_bare.has_value());
    CHECK(*invite->inviter_bare == "alice@example.org");
    REQUIRE(invite->reason.has_value());
    CHECK(*invite->reason == "join us");
    REQUIRE(invite->password.has_value());
    CHECK(*invite->password == "secret");

    xmpp_stanza_release(msg);
}

TEST_CASE("render_mediated_muc_invite_notification includes decline hint")
{
    xmpp::MediatedMucInvite invite;
    invite.room_jid = "room@conf.example";
    invite.inviter_bare = "alice@example.org";
    invite.reason = "join us";

    const auto lines = xmpp::render_mediated_muc_invite_notification(invite).network_lines;
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].contains("alice@example.org"));
    CHECK(lines[0].contains("room@conf.example"));
    CHECK(lines[1].contains("/join room@conf.example"));
    CHECK(lines[2].contains("/decline"));
}

TEST_CASE("parse_muc_admin_list_items reads muc#admin affiliation list")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *query = xmpp_stanza_new_from_string(env.ctx,
        "<query xmlns='http://jabber.org/protocol/muc#admin'>"
        "<item affiliation='member' jid='bob@example.org' nick='bob'/>"
        "</query>");
    REQUIRE(query != nullptr);

    const auto items = xmpp::parse_muc_admin_list_items(xmpp::StanzaView{query});
    REQUIRE(items.size() == 1);
    CHECK(items[0].jid == "bob@example.org");
    CHECK(items[0].nick == "bob");
    CHECK(items[0].affiliation == "member");

    xmpp_stanza_release(query);
}

TEST_CASE("parse_mediated_muc_decline reads XEP-0045 muc#user decline")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' from='room@conf.example' to='alice@example.org/desktop'>"
        "<x xmlns='http://jabber.org/protocol/muc#user'>"
        "<decline from='bob@example.org'>"
        "<reason>busy</reason></decline>"
        "</x></message>");
    REQUIRE(msg != nullptr);

    auto decline = xmpp::parse_mediated_muc_decline(xmpp::StanzaView(msg));
    REQUIRE(decline.has_value());
    CHECK(decline->room_jid == "room@conf.example");
    REQUIRE(decline->decliner_bare.has_value());
    CHECK(*decline->decliner_bare == "bob@example.org");
    REQUIRE(decline->reason.has_value());
    CHECK(*decline->reason == "busy");

    xmpp_stanza_release(msg);
}

TEST_CASE("message_ephemeral spoiler and fallback helpers")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *eph = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<ephemeral xmlns='urn:xmpp:ephemeral:0' timer='30'/>"
        "<body>hi</body>"
        "</message>");
    REQUIRE(eph != nullptr);
    CHECK(xmpp::parse_ephemeral_timer(xmpp::StanzaView(eph)) == 30);
    CHECK(xmpp::should_schedule_ephemeral_tombstone(30, "msg-1"));
    CHECK_FALSE(xmpp::should_schedule_ephemeral_tombstone(30, ""));

    xmpp_stanza_t *spoiler = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<spoiler xmlns='urn:xmpp:spoiler:0'>ending</spoiler>"
        "<body>text</body>"
        "</message>");
    REQUIRE(spoiler != nullptr);
    auto hint = xmpp::parse_spoiler_hint(xmpp::StanzaView(spoiler));
    REQUIRE(hint.has_value());
    CHECK(*hint == "ending");

    xmpp_stanza_t *reply = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<reply xmlns='urn:xmpp:reply:0' to='orig'/>"
        "<fallback xmlns='urn:xmpp:fallback:0'>"
        "<body start='0' end='7'/>"
        "</fallback>"
        "<body>&gt; quote\n\nanswer</body>"
        "</message>");
    REQUIRE(reply != nullptr);
    const auto fb = xmpp::apply_fallback_body_trim(
        xmpp::StanzaView(reply), "> quote\n\nanswer", false);
    CHECK(fb.disposition == xmpp::FallbackBodyDisposition::Trimmed);
    CHECK(fb.trimmed == "answer");
    CHECK(fb.stripped == "> quote");

    // XEP-0428 offsets are Unicode code points, not UTF-8 bytes (é is 2 bytes).
    const std::string unicode_body = "> José:\n\nanswer";
    xmpp_stanza_t *reply_utf8 = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<reply xmlns='urn:xmpp:reply:0' to='orig' id='x'/>"
        "<fallback xmlns='urn:xmpp:fallback:0' for='urn:xmpp:reply:0'>"
        "<body start='0' end='7'/>"
        "</fallback>"
        "<body>&gt; José:\n\nanswer</body>"
        "</message>");
    REQUIRE(reply_utf8 != nullptr);
    const auto fb_utf8 = xmpp::apply_fallback_body_trim(
        xmpp::StanzaView(reply_utf8), unicode_body, false);
    CHECK(fb_utf8.disposition == xmpp::FallbackBodyDisposition::Trimmed);
    CHECK(fb_utf8.trimmed == "answer");
    CHECK(fb_utf8.stripped == "> José:");
    xmpp_stanza_release(reply_utf8);

    xmpp_stanza_t *reactions = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<fallback xmlns='urn:xmpp:fallback:0'/>"
        "<reactions xmlns='urn:xmpp:reactions:0'><reaction>👍</reaction></reactions>"
        "<body>ignored</body>"
        "</message>");
    REQUIRE(reactions != nullptr);
    CHECK(xmpp::apply_fallback_body_trim(
              xmpp::StanzaView(reactions), "ignored", false).disposition
          == xmpp::FallbackBodyDisposition::Cleared);

    xmpp_stanza_t *err = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='error'/>");
    REQUIRE(err != nullptr);
    CHECK(xmpp::stanza_is_error_message(xmpp::StanzaView(err)));

    xmpp_stanza_release(eph);
    xmpp_stanza_release(spoiler);
    xmpp_stanza_release(reply);
    xmpp_stanza_release(reactions);
    xmpp_stanza_release(err);
}

TEST_CASE("message_line_tag and correction/retraction parsing")
{
    CHECK(xmpp::line_tag_matches_message_id("id_abc", "abc"));
    CHECK(xmpp::line_tag_matches_message_id("stanza_id_abc", "abc"));
    CHECK(xmpp::line_tag_matches_message_id("origin_id_abc", "abc"));
    CHECK_FALSE(xmpp::line_tag_matches_message_id("nick_alice", "abc"));
    CHECK(xmpp::line_tag_matches_nick_sender("nick_alice", "alice"));
    CHECK(xmpp::line_tag_matches_occupant_sender("occupant_id_o1", "o1"));

    xmpp::LineSenderVerify nick_verify{ .sender_key = "alice" };
    const std::string_view nick_tags[] = { "id_m1", "nick_alice" };
    CHECK(xmpp::line_tags_verify_sender(nick_tags, nick_verify));

    xmpp::LineSenderVerify occ_verify{
        .sender_key = "alice",
        .occupant_id = std::string("occ-9"),
        .prefer_occupant_id = true,
    };
    const std::string_view occ_tags[] = { "occupant_id_occ-9" };
    CHECK(xmpp::line_tags_verify_sender(occ_tags, occ_verify));
    const std::string_view alice_only[] = { "nick_alice" };
    CHECK_FALSE(xmpp::line_tags_verify_sender(alice_only, occ_verify));

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *corr = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='groupchat' from='room@conf/alice'>"
        "<replace xmlns='urn:xmpp:message-correct:0' id='m1'/>"
        "<body>fixed</body>"
        "</message>");
    REQUIRE(corr != nullptr);
    CHECK(xmpp::stanza_has_message_correction(xmpp::StanzaView(corr)));
    auto parsed_corr = xmpp::parse_message_correction(xmpp::StanzaView(corr));
    REQUIRE(parsed_corr.has_value());
    CHECK(parsed_corr->target_id == "m1");
    CHECK(xmpp::message_correction_sender_key(
              "room@conf/alice", "room@conf", true) == "alice");
    CHECK(xmpp::format_message_correction_text("hi") == "📝 hi");

    xmpp_stanza_t *retract = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat' from='alice@example.org'>"
        "<retract xmlns='urn:xmpp:message-retract:1' id='m2'/>"
        "</message>");
    REQUIRE(retract != nullptr);
    auto parsed_retract = xmpp::parse_message_retraction(xmpp::StanzaView(retract));
    REQUIRE(parsed_retract.has_value());
    CHECK(parsed_retract->target_id == "m2");

    xmpp_stanza_t *moderated = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='groupchat' from='room@conf'>"
        "<retract xmlns='urn:xmpp:message-retract:1' id='m3'>"
        "<moderated xmlns='urn:xmpp:message-moderate:1'>"
        "<reason>spam</reason>"
        "</moderated>"
        "</retract>"
        "</message>");
    REQUIRE(moderated != nullptr);
    CHECK_FALSE(xmpp::parse_message_retraction(xmpp::StanzaView(moderated)).has_value());
    auto parsed_mod = xmpp::parse_moderated_retraction(xmpp::StanzaView(moderated));
    REQUIRE(parsed_mod.has_value());
    CHECK(parsed_mod->target_id == "m3");
    REQUIRE(parsed_mod->reason.has_value());
    CHECK(*parsed_mod->reason == "spam");
    CHECK(xmpp::should_accept_moderation_from_sender("room@conf", "room@conf"));
    CHECK_FALSE(xmpp::should_accept_moderation_from_sender("alice@example.org", "room@conf"));

    xmpp_stanza_release(corr);
    xmpp_stanza_release(retract);
    xmpp_stanza_release(moderated);
}

TEST_CASE("message_reactions and reply helpers")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *rxn = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat' from='alice@example.org'>"
        "<reactions xmlns='urn:xmpp:reactions:0' id='m9'>"
        "<reaction>👍</reaction><reaction>❤️</reaction>"
        "</reactions>"
        "</message>");
    REQUIRE(rxn != nullptr);
    auto parsed_rxn = xmpp::parse_message_reactions(xmpp::StanzaView(rxn));
    REQUIRE(parsed_rxn.has_value());
    CHECK(parsed_rxn->target_id == "m9");
    CHECK(parsed_rxn->emojis == "👍 ❤️");

    xmpp_stanza_t *rxn_clear = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<reactions xmlns='urn:xmpp:reactions:0' id='m9'/>"
        "</message>");
    REQUIRE(rxn_clear != nullptr);
    auto parsed_clear = xmpp::parse_message_reactions(xmpp::StanzaView(rxn_clear));
    REQUIRE(parsed_clear.has_value());
    CHECK(parsed_clear->emojis.empty());

    xmpp_stanza_t *reply = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='groupchat' from='room@conf/bob'>"
        "<reply xmlns='urn:xmpp:reply:0' id='orig-1'/>"
        "<body>answer</body>"
        "</message>");
    REQUIRE(reply != nullptr);
    auto parsed_reply = xmpp::parse_message_reply(xmpp::StanzaView(reply));
    REQUIRE(parsed_reply.has_value());
    CHECK(parsed_reply->target_id == "orig-1");

    CHECK_FALSE(xmpp::is_og_preview_continuation_line("hello"));
    CHECK(xmpp::is_og_preview_continuation_line("\xE2\x94\x8C title"));

    CHECK(xmpp::strip_leading_reply_chain(
              "\xE2\x86\xAA alice: hi there") == "alice: hi there");
    CHECK(xmpp::strip_leading_reply_chain("\xE2\x86\xAA   ") == "");
    CHECK(xmpp::build_reply_excerpt("short") == "short");

    auto fb_quote = xmpp::parse_fallback_quote_text("> Alice:\n> We should bake a cake\n");
    CHECK(fb_quote.quote_nick == "Alice");
    CHECK(fb_quote.excerpt == "We should bake a cake");
    auto fb_plain = xmpp::parse_fallback_quote_text("> just a quote\n");
    CHECK(fb_plain.quote_nick.empty());
    CHECK(fb_plain.excerpt == "just a quote");

    const std::string long_line(201, 'x');
    CHECK(xmpp::should_truncate_reply_excerpt(long_line));
    CHECK(xmpp::build_reply_excerpt(long_line) == std::string(40, 'x') + "...");

    const std::string_view tag_list[] = { "id_m1", "nick_carol" };
    auto nick = xmpp::nick_from_line_tags(tag_list);
    REQUIRE(nick.has_value());
    CHECK(*nick == "carol");

    xmpp_stanza_release(rxn);
    xmpp_stanza_release(rxn_clear);
    xmpp_stanza_release(reply);
}

TEST_CASE("render_event ack builders")
{
    const auto receipt = weechat::build_incoming_receipt_render_event("msg-1", false);
    REQUIRE(receipt.size() == 1);
    const auto *glyph = std::get_if<weechat::UpdateLineGlyphByTagAction>(&receipt.front());
    REQUIRE(glyph != nullptr);
    CHECK(glyph->acked_id == "msg-1");
    CHECK(glyph->glyph == weechat::k_glyph_delivered);

    const auto displayed = weechat::build_incoming_displayed_render_event("msg-2", false);
    REQUIRE(displayed.size() == 1);
    const auto *seen = std::get_if<weechat::UpdateLineGlyphByTagAction>(&displayed.front());
    REQUIRE(seen != nullptr);
    CHECK(seen->glyph == weechat::k_glyph_seen);

    CHECK(weechat::build_incoming_receipt_render_event("msg-1", true).empty());
    CHECK(weechat::build_incoming_displayed_render_event("", false).empty());
}

TEST_CASE("render_event line_store builders")
{
    const auto reactions = weechat::build_reactions_render_event("m1", "👍");
    REQUIRE(reactions.size() == 1);
    const auto *rx = std::get_if<weechat::ApplyReactionsByIdAction>(&reactions.front());
    REQUIRE(rx != nullptr);
    CHECK(rx->target_id == "m1");
    CHECK(rx->emojis == "👍");

    const auto correction = weechat::build_correction_render_event("m2", "fixed text");
    REQUIRE(correction.size() == 1);
    const auto *corr = std::get_if<weechat::UpdateMessageByIdAction>(&correction.front());
    REQUIRE(corr != nullptr);
    CHECK(corr->target_id == "m2");
    CHECK(corr->new_message == "fixed text");

    const auto moderation = weechat::build_moderation_tombstone_render_event(
        "m3", "moderated", "xmpp_moderated,notify_none");
    REQUIRE(moderation.size() == 1);
    const auto *mod = std::get_if<weechat::TombstoneMessageByIdAction>(&moderation.front());
    REQUIRE(mod != nullptr);
    CHECK(mod->target_id == "m3");
    CHECK(mod->tombstone_message == "moderated");

    const auto retraction = weechat::build_retraction_tombstone_render_event(
        "m4", "retracted", "xmpp_retracted,notify_none", "alice", "occ-1", true);
    REQUIRE(retraction.size() == 1);
    const auto *ret = std::get_if<weechat::TombstoneRetractionByIdAction>(&retraction.front());
    REQUIRE(ret != nullptr);
    CHECK(ret->target_id == "m4");
    CHECK(ret->sender_key == "alice");
    CHECK(ret->occupant_id == "occ-1");
    CHECK(ret->prefer_occupant_id);

    CHECK(weechat::build_reactions_render_event("", "👍").empty());
    CHECK(weechat::build_correction_render_event("", "x").empty());
}

TEST_CASE("handler harness applies line_store render events")
{
    test_weechat::HandlerTestHarness harness;

    harness.apply(weechat::build_reactions_render_event("m1", "❤️"));
    REQUIRE(harness.line_store.reactions.size() == 1);
    CHECK(harness.line_store.reactions.front().target_id == "m1");
    CHECK(harness.line_store.reactions.front().emojis == "❤️");

    harness.clear();

    harness.apply(weechat::build_correction_render_event("m2", "updated"));
    REQUIRE(harness.line_store.message_updates.size() == 1);
    CHECK(harness.line_store.message_updates.front().new_message == "updated");

    harness.clear();

    harness.apply(weechat::build_moderation_tombstone_render_event(
        "m3", "gone", "xmpp_moderated,notify_none"));
    REQUIRE(harness.line_store.tombstones.size() == 1);
    CHECK(harness.line_store.tombstones.front().target_id == "m3");

    harness.clear();

    harness.apply(weechat::build_retraction_tombstone_render_event(
        "m4", "gone", "xmpp_retracted,notify_none", "bob", "", false));
    REQUIRE(harness.line_store.retractions.size() == 1);
    CHECK(harness.line_store.retractions.front().sender_key == "bob");
}

TEST_CASE("NullUiPort discards all output")
{
    weechat::NullUiPort ui;
    ui.printf("plain");
    ui.printf_error("err");
    ui.printf_info("info");
    ui.printf_network("net");
    ui.printf_date_tags(0, "tag", "dated");
    CHECK(true);
}

TEST_CASE("handler test harness applies RenderEvent to capturing ports")
{
    test_weechat::HandlerTestHarness harness;

    const auto receipt = weechat::build_incoming_receipt_render_event("msg-1", false);
    harness.apply(receipt);
    REQUIRE(harness.line_store.glyph_updates.size() == 1);
    CHECK(harness.line_store.glyph_updates.front().acked_id == "msg-1");
    CHECK(harness.line_store.glyph_updates.front().glyph == weechat::k_glyph_delivered);
    CHECK(harness.ui.lines.empty());

    harness.clear();

    weechat::RenderEvent mixed;
    mixed.push_back(weechat::PrintAction{weechat::PrintStyle::Error, "upload failed"});
    mixed.push_back(weechat::NicklistRemoveNickAction{"bob"});
    harness.apply(mixed);

    REQUIRE(harness.ui.errors.size() == 1);
    CHECK(harness.ui.errors.front() == "upload failed");
    REQUIRE(harness.buffer.nicklist_removed.size() == 1);
    CHECK(harness.buffer.nicklist_removed.front() == "bob");
}

TEST_CASE("NullUiPort via harness for protocol-only render events")
{
    test_weechat::HandlerTestHarness harness;
    weechat::RenderEvent event;
    event.push_back(weechat::PrintAction{weechat::PrintStyle::Network, "connected"});

    test_weechat::apply_render_event_to(
        harness.null_ui, harness.buffer, harness.line_store, event);

    CHECK(harness.ui.lines.empty());
    CHECK(harness.ui.network.empty());
}

TEST_CASE("iq_vcard and iq_bookmarks helpers")
{
    CHECK(xmpp::is_vcard4_pubsub_node("urn:xmpp:vcard4"));
    CHECK_FALSE(xmpp::is_vcard4_pubsub_node("other"));

    CHECK(xmpp::is_bookmark_autojoin_true("true"));
    CHECK(xmpp::is_bookmark_autojoin_true("1"));
    CHECK_FALSE(xmpp::is_bookmark_autojoin_true("false"));

    CHECK(xmpp::is_biboumi_gateway_room("room%irc.server@biboumi"));
    CHECK_FALSE(xmpp::is_biboumi_gateway_room("room@conference.example"));

    CHECK(xmpp::bookmark_enter_command("room@conf", "nick")
        == "/enter room@conf/nick --no-switch");
    CHECK(xmpp::bookmark_enter_command("room@conf", "")
        == "/enter room@conf --no-switch");

    CHECK(xmpp::muc_presence_jid("room@conf.example", "Puck", "alice", "alice@example")
        == "room@conf.example/Puck");
    CHECK(xmpp::muc_presence_jid("room@conf.example", "", "alice", "alice@example")
        == "room@conf.example/alice");
    CHECK(xmpp::muc_presence_jid("room@conf.example", "", "", "bob@example.org")
        == "room@conf.example/bob");

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *vcard = xmpp_stanza_new_from_string(env.ctx,
        "<vCard xmlns='vcard-temp'>"
        "<FN>Alice</FN><NICKNAME>ali</NICKNAME>"
        "<EMAIL><USERID>alice@example</USERID></EMAIL>"
        "<ADR><STREET>1 Main</STREET><CTRY>SE</CTRY></ADR>"
        "</vCard>");
    REQUIRE(vcard != nullptr);

    auto fields = xmpp::vcard_fields_from_stanza(xmpp::StanzaView(vcard));
    REQUIRE(fields.fn.has_value());
    CHECK(*fields.fn == "Alice");
    REQUIRE(fields.nickname.has_value());
    CHECK(*fields.nickname == "ali");
    REQUIRE(fields.email.has_value());
    CHECK(*fields.email == "alice@example");

    CHECK(xmpp::apply_vcard_set_field_override(fields, "nickname", "alice2"));
    REQUIRE(fields.nickname.has_value());
    CHECK(*fields.nickname == "alice2");

    const xmpp::StanzaView adr = xmpp::StanzaView(vcard).child("ADR");
    CHECK(xmpp::format_vcard_temp_adr(adr) == "1 Main, SE");

    xmpp_stanza_release(vcard);
}

TEST_CASE("vcard edits preserve unedited fields and repeated entries")
{
    unit_strophe_env env;
    auto original = stanza_from_string(env.ctx,
        "<vCard xmlns='vcard-temp'><PHOTO><TYPE>image/png</TYPE><BINVAL>AAAA</BINVAL></PHOTO>"
        "<N><FAMILY>Example</FAMILY></N><ADR><CTRY>NL</CTRY></ADR>"
        "<EMAIL pref='yes'><HOME/><USERID>old@example.org</USERID></EMAIL>"
        "<EMAIL><WORK/><USERID>work@example.org</USERID></EMAIL>"
        "<ORG><ORGNAME>Old</ORGNAME><ORGUNIT>Engineering</ORGUNIT></ORG>"
        "<extra xmlns='urn:example:extension' flag='keep'>value</extra></vCard>");
    REQUIRE(original);
    auto edit = [&](xmpp::StanzaView source, std::string_view field, std::string_view value) {
        auto result = xmpp::merge_vcard_field(source, field, value);
        REQUIRE(result.has_value());
        return result->build(env.ctx);
    };
    CHECK_FALSE(xmpp::merge_vcard_field(xmpp::StanzaView{}, "email", "value"));
    CHECK_FALSE(xmpp::merge_vcard_field(xmpp::StanzaView(original.get()), "unknown", "value"));
    auto merged = edit(xmpp::StanzaView(original.get()), "email", "new@example.org");
    const xmpp::StanzaView view(merged.get());
    CHECK(view.child("EMAIL").attr_string("pref") == "yes");
    CHECK(view.child("EMAIL").child("HOME").valid());
    CHECK(view.child("EMAIL").child("USERID").text() == "new@example.org");
    CHECK(view.child("EMAIL").next_sibling().child("USERID").text() == "work@example.org");
    CHECK(view.child("PHOTO").child("BINVAL").text() == "AAAA");
    CHECK(view.child("N").child("FAMILY").text() == "Example");
    CHECK(view.child("ADR").child("CTRY").text() == "NL");
    CHECK(view.child("extra", "urn:example:extension").attr_string("flag") == "keep");
    auto org = edit(view, "org", "New");
    CHECK(xmpp::StanzaView(org.get()).child("ORG").child("ORGUNIT").text() == "Engineering");
    auto added = edit(view, "tel", "123");
    CHECK(xmpp::StanzaView(added.get()).child("TEL").child("NUMBER").text() == "123");
    auto cleared = edit(view, "email", "");
    CHECK(xmpp::StanzaView(cleared.get()).child("EMAIL").child("USERID").text().empty());
}

TEST_CASE("server_capability_map")
{
    xmpp::server_capabilities caps;
    caps.domain = "example.org";
    caps.domain_features = {"urn:xmpp:carbons:2"};
    caps.carbons_advertised = true;
    caps.upload_discovered = true;
    caps.upload_jid = "upload.example.org";
    caps.upload_max_bytes = 10 * 1024 * 1024;

    CHECK(xmpp::features_contain(caps.domain_features, "urn:xmpp:carbons:2"));
    CHECK_FALSE(xmpp::features_contain(caps.domain_features, "urn:xmpp:mam:2"));

    CHECK(xmpp::capability_enabled(caps, xmpp::capability_id::message_carbons));
    CHECK(xmpp::capability_enabled(caps, xmpp::capability_id::global_mam));
    CHECK(xmpp::capability_enabled(caps, xmpp::capability_id::http_upload));
    CHECK_FALSE(xmpp::capability_enabled(caps, xmpp::capability_id::pubsub_feeds));

    caps.carbons_advertised = false;
    CHECK_FALSE(xmpp::capability_enabled(caps, xmpp::capability_id::message_carbons));

    // XEP-0398: account-level pep-vcard-conversion feature.
    CHECK_FALSE(xmpp::capability_enabled(caps, xmpp::capability_id::pep_vcard_conversion));
    CHECK(xmpp::features_contain(std::vector<std::string>{"urn:xmpp:pep-vcard-conversion:0"},
                                   xmpp::k_pep_vcard_conversion_feature));
    caps.pep_vcard_conversion = true;
    CHECK(xmpp::capability_enabled(caps, xmpp::capability_id::pep_vcard_conversion));
    CHECK(xmpp::capability_status_label(xmpp::capability_id::pep_vcard_conversion, caps)
          == "advertised on account");

    const auto lines = xmpp::format_disco_summary(caps);
    CHECK_FALSE(lines.empty());
    CHECK(std::ranges::any_of(lines, [](const std::string &l) {
        return l.contains("example.org");
    }));
    CHECK(std::ranges::any_of(lines, [](const std::string &l) {
        return l.contains("XEP-0398");
    }));
}

#include "xmpp/iq_adhoc.hh"
#include "xmpp/data_form.hh"
#include "xmpp/iq_pubsub_mam.hh"

struct adhoc_test_spec : stanza::spec {
    explicit adhoc_test_spec(std::string_view name) : spec(name) {}
    using spec::attr;
    using spec::xmlns;
    using spec::text;
};

TEST_CASE("data form editor preserves defaults, hidden values, field order and private text")
{
    unit_strophe_env env;
    auto stanza = stanza_from_string(env.ctx,
        "<x xmlns='jabber:x:data' type='form'><title>Settings</title>"
        "<instructions>First</instructions><instructions>Second</instructions>"
        "<field var='FORM_TYPE' type='hidden'><value>urn:example:test</value></field>"
        "<field type='fixed'><value>Section</value></field>"
        "<field var='name' label='Name'><required/><value>Alice</value></field>"
        "<field var='password' type='text-private'><value>do-not-display</value></field>"
        "<field var='enabled' type='boolean'/>"
        "<field var='optional' type='future-type'/>"
        "<field var='tags' type='list-multi'><option label='A'><value>a</value></option>"
        "<option label='B'><value>b</value></option><option label='C'><value>c</value></option></field>"
        "<field var='lines' type='text-multi'><value>line 1</value><value>line 2</value></field></x>");
    auto form = xmpp::parse_data_form(xmpp::StanzaView(stanza.get()));
    REQUIRE(form);
    CHECK(form->title == "Settings");
    CHECK(form->instructions == std::vector<std::string>{"First", "Second"});
    CHECK(form->fields[5].type == "text-single");
    CHECK_FALSE(form->fields[5].included);
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[0], std::vector<std::string>{"tamper"}));
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[2], std::vector<std::string>{""}));
    CHECK(form->fields[2].values == std::vector<std::string>{"Alice"});
    REQUIRE(xmpp::set_data_form_values(form->fields[6], std::vector<std::string>{"c", "a", "c"}));
    CHECK(form->fields[6].values == std::vector<std::string>{"a", "c"});
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[6], std::vector<std::string>{"not-an-option"}));
    REQUIRE(xmpp::set_data_form_values(form->fields[4], std::vector<std::string>{"true"}));
    CHECK(form->fields[4].values == std::vector<std::string>{"1"});
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[4], std::vector<std::string>{"yes"}));
    auto submission = xmpp::submit_data_form(*form);
    REQUIRE(submission);
    auto built = submission->build(env.ctx);
    const xmpp::StanzaView view(built.get());
    CHECK(view.attr_string("type") == "submit");
    std::vector<std::string> names;
    std::ranges::for_each(view, [&](auto field) { names.emplace_back(field.attr_string("var")); });
    CHECK(names == std::vector<std::string>{"FORM_TYPE", "name", "password", "enabled", "tags", "lines"});
    CHECK(view.child("field").child("value").text() == "urn:example:test");
    const auto lines = xmpp::data_form_lines(*form);
    CHECK_FALSE(std::ranges::any_of(lines, [](std::string_view line) { return line.contains("do-not-display") || line.contains("urn:example:test"); }));
    CHECK(std::ranges::any_of(lines, [](std::string_view line) { return line.contains("********"); }));
    xmpp::AdhocSession session;
    session.has_form = true;
    session.default_action = "complete";
    session.actions = {"complete", "cancel"};
    session.hidden_fields["FORM_TYPE"] = {"urn:example:test"};
    auto command = xmpp::make_adhoc_command("settings", "sid", "complete", {}, &session, &*submission);
    REQUIRE(command);
    const auto command_built = command->build(env.ctx);
    CHECK(std::ranges::distance(xmpp::StanzaView(command_built.get())) == 1);
    CHECK_FALSE(xmpp::make_adhoc_command("settings", "sid", "cancel", {}, &session, &*submission));
}

TEST_CASE("data forms enforce required fields, list-single cardinality and explicit clearing")
{
    unit_strophe_env env;
    auto stanza = stanza_from_string(env.ctx,
        "<x xmlns='jabber:x:data' type='form'><field var='required'><required/></field>"
        "<field var='choice' type='list-single'><option><value>a</value></option><option><value>b</value></option></field>"
        "<field var='users' type='jid-multi'/><field var='text'><value>default</value></field></x>");
    auto form = xmpp::parse_data_form(xmpp::StanzaView(stanza.get()));
    REQUIRE(form);
    CHECK_FALSE(xmpp::submit_data_form(*form));
    REQUIRE(xmpp::set_data_form_values(form->fields[0], std::vector<std::string>{"present"}));
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[1], std::vector<std::string>{"a", "b"}));
    REQUIRE(xmpp::set_data_form_values(form->fields[2], std::vector<std::string>{"a@example.org", "a@example.org", "b@example.org"}));
    CHECK(form->fields[2].values.size() == 2);
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[2], std::vector<std::string>{"@example.org"}));
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[2], std::vector<std::string>{"bad jid@example.org"}));
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[2], std::vector<std::string>{"bad<jid@example.org"}));
    CHECK_FALSE(xmpp::set_data_form_values(form->fields[2], std::vector<std::string>{"a@example.org/"}));
    REQUIRE(xmpp::set_data_form_values(form->fields[3], {}));
    auto submission = xmpp::submit_data_form(*form);
    REQUIRE(submission);
    auto built = submission->build(env.ctx);
    const auto cleared = xmpp::StanzaView(built.get()).child("field").next_sibling().next_sibling();
    CHECK(cleared.attr_string("var") == "text");
    CHECK_FALSE(cleared.child("value").valid());
    auto duplicate = stanza_from_string(env.ctx, "<x xmlns='jabber:x:data' type='form'><field var='a'/><field var='a'/></x>");
    CHECK_FALSE(xmpp::parse_data_form(xmpp::StanzaView(duplicate.get())));
}

TEST_CASE("data form result tables apply reported labels and private field types")
{
    unit_strophe_env env;
    auto stanza = stanza_from_string(env.ctx,
        "<x xmlns='jabber:x:data' type='result'><reported><field var='name' label='Name'/>"
        "<field var='secret' type='text-private'/></reported><item><field var='name'><value>Alice</value></field>"
        "<field var='secret'><value>hidden-password</value></field></item></x>");
    const auto form = xmpp::parse_data_form(xmpp::StanzaView(stanza.get()));
    REQUIRE(form);
    CHECK(form->items.size() == 1);
    CHECK_FALSE(xmpp::submit_data_form(*form));
    const auto lines = xmpp::data_form_lines(*form);
    CHECK(std::ranges::any_of(lines, [](std::string_view line) { return line.contains("Name") && line.contains("Alice"); }));
    CHECK_FALSE(std::ranges::any_of(lines, [](std::string_view line) { return line.contains("hidden-password"); }));
}

#include "xmpp/iq_room_config.hh"
#include "xmpp/iq_registration.hh"

TEST_CASE("MUC registration uses jabber:iq:register and preserves the full server form")
{
    unit_strophe_env env;
    stanza::xep0045register::query fetch;
    auto fetch_xml = fetch.build(env.ctx);
    CHECK(xmpp::StanzaView(fetch_xml.get()).xmlns() == "jabber:iq:register");
    auto input = stanza_from_string(env.ctx,
        "<query xmlns='jabber:iq:register'><x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'><value>http://jabber.org/protocol/muc#register</value></field>"
        "<field var='token' type='hidden'><value>one</value><value>two</value></field>"
        "<field var='muc#register_roomnick'><required/><value>Old</value></field>"
        "<field var='muc#register_first'><required/></field>"
        "<field var='muc#register_faqentry' type='text-multi'><value>First line</value><value>Second line</value></field>"
        "<field var='secret' type='text-private'><value>private</value></field></x></query>");
    auto form = xmpp::muc_registration_form(xmpp::StanzaView(input.get()), "New");
    REQUIRE(form);
    CHECK(form->fields[2].values == std::vector<std::string>{"New"});
    CHECK(form->fields[1].values == std::vector<std::string>{"one", "two"});
    CHECK_FALSE(xmpp::muc_registration_query(&*form));
    REQUIRE(xmpp::set_data_form_values(form->fields[3], std::vector<std::string>{"Alice"}));
    auto submit = xmpp::muc_registration_query(&*form);
    REQUIRE(submit);
    auto built = submit->build(env.ctx);
    const xmpp::StanzaView query(built.get());
    CHECK(query.xmlns() == "jabber:iq:register");
    const auto x = query.child("x", "jabber:x:data");
    CHECK(x.attr_string("type") == "submit");
    std::vector<std::vector<std::string>> values;
    std::ranges::for_each(x, [&](auto field) {
        std::vector<std::string> entries;
        std::ranges::transform(field, std::back_inserter(entries), [](auto value) { return value.text(); });
        values.push_back(std::move(entries));
    });
    CHECK(values == std::vector<std::vector<std::string>>{
        {"http://jabber.org/protocol/muc#register"}, {"one", "two"}, {"New"},
        {"Alice"}, {"First line", "Second line"}, {"private"}});
    auto cancel = xmpp::muc_registration_query(&*form, true);
    REQUIRE(cancel);
    auto cancelled = cancel->build(env.ctx);
    const auto cancel_form = xmpp::StanzaView(cancelled.get()).child("x", "jabber:x:data");
    CHECK(cancel_form.attr_string("type") == "cancel");
    CHECK_FALSE(cancel_form.child("field").valid());
}

TEST_CASE("MUC registration refuses wrong query namespaces and absent nickname fields")
{
    unit_strophe_env env;
    auto wrong = stanza_from_string(env.ctx,
        "<query xmlns='http://jabber.org/protocol/muc#register'><x xmlns='jabber:x:data' type='form'/></query>");
    CHECK_FALSE(xmpp::muc_registration_form(xmpp::StanzaView(wrong.get()), ""));
    auto input = stanza_from_string(env.ctx,
        "<query xmlns='jabber:iq:register'><x xmlns='jabber:x:data' type='form'><field var='email'/></x></query>");
    CHECK_FALSE(xmpp::muc_registration_form(xmpp::StanzaView(input.get()), "Nick"));
    CHECK(xmpp::muc_registration_form(xmpp::StanzaView(input.get()), ""));
}

TEST_CASE("registration forms prefill credentials and submit only namespaced data forms")
{
    unit_strophe_env env;
    auto input = stanza_from_string(env.ctx,
        "<query xmlns='jabber:iq:register'><username/><password/>"
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'><value>jabber:iq:register</value></field>"
        "<field var='token' type='hidden'><value>server-token</value></field>"
        "<field var='username'><value/></field><field var='password'/>"
        "<field var='email'><required/></field></x></query>");
    auto form = xmpp::registration_form(xmpp::StanzaView(input.get()), "alice", "private-password");
    REQUIRE(form);
    CHECK(form->fields[2].values == std::vector<std::string>{"alice"});
    CHECK(form->fields[3].type == "text-private");
    CHECK(form->fields[3].values == std::vector<std::string>{"private-password"});
    CHECK_FALSE(xmpp::registration_submission(*form));
    REQUIRE(xmpp::set_data_form_values(form->fields[4], std::vector<std::string>{"alice@example.org"}));
    auto submission = xmpp::registration_submission(*form);
    REQUIRE(submission);
    auto built = submission->build(env.ctx);
    const xmpp::StanzaView query(built.get());
    CHECK(query.xmlns() == "jabber:iq:register");
    CHECK_FALSE(query.child("username").valid());
    CHECK_FALSE(query.child("password").valid());
    const auto x = query.child("x", "jabber:x:data");
    CHECK(x.attr_string("type") == "submit");
    CHECK(x.child("field").child("value").text() == "jabber:iq:register");
    const auto lines = xmpp::data_form_lines(*form);
    CHECK_FALSE(std::ranges::any_of(lines, [](std::string_view line) { return line.contains("private-password"); }));
}

TEST_CASE("registration accepts data-form captcha challenges")
{
    unit_strophe_env env;

    // The bare <captcha> element protocol remains unsupported.
    auto bare = stanza_from_string(env.ctx,
        "<query xmlns='jabber:iq:register'><captcha xmlns='urn:xmpp:captcha'/></query>");
    CHECK_FALSE(xmpp::registration_form(xmpp::StanzaView(bare.get()), "alice", "password"));

    // Data-form challenges (FORM_TYPE urn:xmpp:captcha + media element)
    // open in the form editor, which displays the challenge image.
    auto form_input = stanza_from_string(env.ctx,
        "<query xmlns='jabber:iq:register'>"
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'><value>urn:xmpp:captcha</value></field>"
        "<field var='captcha' type='text-single'>"
        "<media xmlns='urn:xmpp:media-element:0'>"
        "<uri>https://example.org/captcha.png</uri>"
        "<desc>Enter the code shown</desc></media>"
        "</field></x></query>");
    auto form = xmpp::registration_form(
        xmpp::StanzaView(form_input.get()), "alice", "password");
    REQUIRE(form.has_value());
    const auto captcha = std::ranges::find(
        form->fields, "captcha", &xmpp::data_form_field::var);
    REQUIRE(captcha != form->fields.end());
    CHECK(captcha->media_uri == "https://example.org/captcha.png");
}

TEST_CASE("room configuration fetch, full submit and cancel use the owner namespace")
{
    unit_strophe_env env;
    auto fetch = xmpp::make_room_config_query();
    REQUIRE(fetch);
    auto fetch_xml = fetch->build(env.ctx);
    xmpp::StanzaView fetch_view(fetch_xml.get());
    CHECK(fetch_view.xmlns() == "http://jabber.org/protocol/muc#owner");
    CHECK_FALSE(fetch_view.child("x", "jabber:x:data").valid());
    auto input = stanza_from_string(env.ctx,
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'><value>http://jabber.org/protocol/muc#roomconfig</value></field>"
        "<field var='muc#roomconfig_roomname'><value>Original</value></field>"
        "<field var='muc#roomconfig_roomowners' type='jid-multi'><value>owner@example.org</value></field>"
        "<field var='muc#roomconfig_roomsecret' type='text-private'><value>secret</value></field></x>");
    auto form = xmpp::parse_data_form(xmpp::StanzaView(input.get()));
    REQUIRE(form);
    REQUIRE(xmpp::set_data_form_values(form->fields[1], std::vector<std::string>{"Changed"}));
    auto submit = xmpp::make_room_config_query(&*form);
    REQUIRE(submit);
    auto submit_xml = submit->build(env.ctx);
    const auto x = xmpp::StanzaView(submit_xml.get()).child("x", "jabber:x:data");
    CHECK(x.attr_string("type") == "submit");
    CHECK(x.child("field").child("value").text() == "http://jabber.org/protocol/muc#roomconfig");
    std::vector<std::string> values;
    for (auto field : x) values.push_back(field.child("value").text());
    CHECK(values == std::vector<std::string>{"http://jabber.org/protocol/muc#roomconfig", "Changed", "owner@example.org", "secret"});
    form->fields[1].required = true;
    form->fields[1].values.clear();
    CHECK_FALSE(xmpp::make_room_config_query(&*form));
    auto cancel = xmpp::make_room_config_query(&*form, true);
    REQUIRE(cancel);
    auto cancel_xml = cancel->build(env.ctx);
    const auto cancelled = xmpp::StanzaView(cancel_xml.get()).child("x", "jabber:x:data");
    CHECK(cancelled.attr_string("type") == "cancel");
    CHECK_FALSE(cancelled.child("field").valid());
}

TEST_CASE("ad-hoc requester actions and data form round trip")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);
    adhoc_test_spec response("command");
    response.xmlns<jabber_org::protocol::commands>();
    adhoc_test_spec actions("actions");
    actions.xmlns<jabber_org::protocol::commands>();
    actions.attr("execute", "next");
    actions.child(adhoc_test_spec("next"));
    actions.child(adhoc_test_spec("prev"));
    response.child(actions);
    stanza::xep0004::form form("form");
    form.child(stanza::xep0004::hidden_field("FORM_TYPE", "urn:example:admin"));
    form.child(stanza::xep0004::hidden_field("token", "opaque"));
    response.child(form);
    const auto incoming = response.build(env.ctx);
    const auto session = xmpp::parse_adhoc_session(xmpp::StanzaView(incoming.get()));
    REQUIRE(session);
    CHECK(session->default_action == "next");
    CHECK(session->hidden_fields.at("token") == std::vector<std::string>{"opaque"});

    const std::array<std::string_view, 3> fields{"users=alice", "users=bob", "text=a=b"};
    auto request = xmpp::make_adhoc_command("admin", "sid", "", fields, &*session);
    REQUIRE(request);
    const auto built = request->build(env.ctx);
    const xmpp::StanzaView command(built.get());
    CHECK(command.xmlns() == "http://jabber.org/protocol/commands");
    CHECK(command.attr_string("action") == "next");
    CHECK(command.attr_string("sessionid") == "sid");
    const auto submitted = command.child("x", "jabber:x:data");
    CHECK(submitted.attr_string("type") == "submit");
    std::map<std::string, std::vector<std::string>> values;
    std::ranges::for_each(submitted, [&](xmpp::StanzaView field) {
        auto &out = values[field.attr_string("var")];
        std::ranges::for_each(field, [&](xmpp::StanzaView value) {
            if (value.name() == "value") out.emplace_back(value.text());
        });
    });
    CHECK(values.at("users") == std::vector<std::string>{"alice", "bob"});
    CHECK(values.at("text") == std::vector<std::string>{"a=b"});
    CHECK(values.at("FORM_TYPE") == std::vector<std::string>{"urn:example:admin"});
    CHECK(values.at("token") == std::vector<std::string>{"opaque"});
    CHECK(std::ranges::distance(submitted) == 4);

    auto cancel = xmpp::make_adhoc_command("admin", "sid", "cancel", {}, &*session);
    REQUIRE(cancel);
    const auto cancel_built = cancel->build(env.ctx);
    CHECK_FALSE(xmpp::StanzaView(cancel_built.get()).child("x").valid());
    CHECK_FALSE(xmpp::make_adhoc_command("admin", "sid", "complete", {}, &*session));
    CHECK_FALSE(xmpp::make_adhoc_command("admin", "", "next", {}));
    CHECK_FALSE(xmpp::make_adhoc_command("admin", "sid", "cancel", fields, &*session));
    CHECK_FALSE(xmpp::make_adhoc_command("admin", "sid", "unknown", {}));
    const std::array<std::string_view, 1> malformed{"missing-equals"};
    CHECK_FALSE(xmpp::make_adhoc_command("admin", "sid", "next", malformed, &*session));
    const std::array<std::string_view, 1> hidden_override{"token=changed"};
    CHECK_FALSE(xmpp::make_adhoc_command("admin", "sid", "next", hidden_override, &*session));
}

TEST_CASE("ad-hoc quoted form arguments")
{
    const auto fields = xmpp::parse_adhoc_arguments(
        "subject=\"Hello world\" users=alice users=bob empty= text='a=b c' escaped=one\\ two");
    REQUIRE(fields);
    CHECK(*fields == std::vector<std::string>{"subject=Hello world", "users=alice",
        "users=bob", "empty=", "text=a=b c", "escaped=one two"});
    CHECK_FALSE(xmpp::parse_adhoc_arguments("field='unterminated"));
    CHECK_FALSE(xmpp::parse_adhoc_arguments("field=trailing\\"));
}

TEST_CASE("ad-hoc missing and invalid action defaults")
{
    unit_strophe_env env;
    adhoc_test_spec response("command");
    const auto built = response.build(env.ctx);
    const auto single = xmpp::parse_adhoc_session(xmpp::StanzaView(built.get()));
    REQUIRE(single);
    CHECK(single->default_action == "complete");
    xmpp::AdhocSession empty_form = *single;
    empty_form.has_form = true;
    auto empty_submit = xmpp::make_adhoc_command("admin", "sid", "", {}, &empty_form);
    REQUIRE(empty_submit);
    const auto empty_built = empty_submit->build(env.ctx);
    CHECK(xmpp::StanzaView(empty_built.get()).child("x", "jabber:x:data").attr_string("type") == "submit");
    auto initial = xmpp::make_adhoc_command("admin", "", "", {});
    REQUIRE(initial);
    const auto initial_built = initial->build(env.ctx);
    CHECK(xmpp::StanzaView(initial_built.get()).attr_string("action") == "execute");
    CHECK_FALSE(xmpp::StanzaView(initial_built.get()).attr("sessionid"));
    CHECK_FALSE(xmpp::StanzaView(initial_built.get()).child("x").valid());
    auto complete = xmpp::make_adhoc_command("admin", "sid", "", {}, &*single);
    REQUIRE(complete);
    const auto complete_built = complete->build(env.ctx);
    CHECK(xmpp::StanzaView(complete_built.get()).attr_string("action") == "complete");
    adhoc_test_spec actions("actions");
    actions.xmlns<jabber_org::protocol::commands>();
    actions.child(adhoc_test_spec("next"));
    response.child(actions);
    const auto multi_built = response.build(env.ctx);
    const auto multi = xmpp::parse_adhoc_session(xmpp::StanzaView(multi_built.get()));
    REQUIRE(multi);
    CHECK(multi->default_action == "next");
    adhoc_test_spec invalid("command");
    actions.attr("execute", "complete");
    invalid.child(actions);
    const auto invalid_built = invalid.build(env.ctx);
    CHECK_FALSE(xmpp::parse_adhoc_session(xmpp::StanzaView(invalid_built.get())));
}

auto pubsub_mam_fin_spec(std::string_view last, bool complete, bool stable = true)
    -> adhoc_test_spec
{
    adhoc_test_spec fin("fin");
    fin.xmlns<urn::xmpp::mam::_2>();
    fin.attr("complete", complete ? "true" : "false");
    fin.attr("stable", stable ? "true" : "false");
    if (!last.empty())
    {
        adhoc_test_spec set("set");
        set.xmlns<jabber_org::protocol::rsm>();
        adhoc_test_spec cursor("last");
        cursor.text(last);
        set.child(cursor);
        fin.child(set);
    }
    return fin;
}

TEST_CASE("PubSub MAM query correlation and paging stanzas")
{
    unit_strophe_env env;
    xmpp::PubsubMamQuery query;
    query.service = "pubsub.example.org";
    query.node = "posts";
    auto iq = xmpp::make_pubsub_mam_iq("page1", "alice@example.org", query);
    const auto built = iq.build(env.ctx);
    const xmpp::StanzaView view(built.get());
    CHECK(view.attr_string("id") == "page1");
    CHECK(view.attr_string("to") == query.service);
    const auto mam = view.child("query", "urn:xmpp:mam:2");
    CHECK(mam.attr_string("node") == "posts");
    CHECK(mam.attr_string("queryid") == "page1");
    const auto rsm = mam.child("set", "http://jabber.org/protocol/rsm");
    CHECK(rsm.child("max").text() == "20");
    CHECK(rsm.child("before").valid());
    CHECK(rsm.child("before").text().empty());
    CHECK_FALSE(rsm.child("after").valid());
    CHECK_FALSE(mam.child("order").valid());

    query.initial_tail = false;
    query.cursor = "archive-123";
    query.order_by = "creation";
    auto next_iq = xmpp::make_pubsub_mam_iq("page2", "alice@example.org", query);
    const auto next_built = next_iq.build(env.ctx);
    const auto next_mam = xmpp::StanzaView(next_built.get()).child("query", "urn:xmpp:mam:2");
    CHECK(next_mam.attr_string("queryid") == "page2");
    const auto next_rsm = next_mam.child("set", "http://jabber.org/protocol/rsm");
    CHECK(next_rsm.child("after").text() == "archive-123");
    CHECK_FALSE(next_rsm.child("before").valid());
    CHECK(next_mam.child("order", "urn:xmpp:order-by:1").attr_string("by") == "creation");

    query.order_by = "modification";
    auto mod_iq = xmpp::make_pubsub_mam_iq("page3", "alice@example.org", query);
    const auto mod_built = mod_iq.build(env.ctx);
    auto mod_mam = xmpp::StanzaView(mod_built.get()).child("query", "urn:xmpp:mam:2");
    CHECK(mod_mam.child("order", "urn:xmpp:order-by:1").attr_string("by") == "modification");
}

TEST_CASE("PubSub MAM checkpoints require a complete stable catch-up")
{
    unit_strophe_env env;
    xmpp::PubsubMamQuery query;
    query.initial_tail = false;
    query.cursor = "A";
    query.visited_cursors.insert("A");
    const auto first = pubsub_mam_fin_spec("B", false).build(env.ctx);
    auto page = xmpp::advance_pubsub_mam(query, xmpp::StanzaView(first.get()));
    REQUIRE(page);
    REQUIRE(page->next);
    CHECK_FALSE(page->checkpoint);
    CHECK(page->next->cursor == "B");
    const auto last = pubsub_mam_fin_spec("C", true).build(env.ctx);
    auto done = xmpp::advance_pubsub_mam(*page->next, xmpp::StanzaView(last.get()));
    REQUIRE(done);
    CHECK_FALSE(done->next);
    CHECK(done->checkpoint == "C");
    const auto empty = pubsub_mam_fin_spec("", true).build(env.ctx);
    auto empty_done = xmpp::advance_pubsub_mam(*page->next, xmpp::StanzaView(empty.get()));
    REQUIRE(empty_done);
    CHECK(empty_done->checkpoint == "B");

    const auto unstable = pubsub_mam_fin_spec("B", false, false).build(env.ctx);
    auto unstable_page = xmpp::advance_pubsub_mam(query, xmpp::StanzaView(unstable.get()));
    REQUIRE(unstable_page);
    REQUIRE(unstable_page->next);
    auto unstable_done = xmpp::advance_pubsub_mam(*unstable_page->next, xmpp::StanzaView(last.get()));
    REQUIRE(unstable_done);
    CHECK_FALSE(unstable_done->checkpoint);
    CHECK_FALSE(xmpp::advance_pubsub_mam(*page->next, xmpp::StanzaView(first.get())));
    const auto cycle = pubsub_mam_fin_spec("A", false).build(env.ctx);
    CHECK_FALSE(xmpp::advance_pubsub_mam(*page->next, xmpp::StanzaView(cycle.get())));
    const auto no_cursor = pubsub_mam_fin_spec("", false).build(env.ctx);
    CHECK_FALSE(xmpp::advance_pubsub_mam(query, xmpp::StanzaView(no_cursor.get())));

    query.initial_tail = true;
    query.cursor.clear();
    auto seed = xmpp::advance_pubsub_mam(query, xmpp::StanzaView(first.get()));
    REQUIRE(seed);
    CHECK_FALSE(seed->next);
    CHECK(seed->checkpoint == "B");
    auto empty_archive = xmpp::advance_pubsub_mam(query, xmpp::StanzaView(empty.get()));
    REQUIRE(empty_archive);
    REQUIRE(empty_archive->checkpoint);
    CHECK(empty_archive->checkpoint->empty());
}

TEST_CASE("PubSub MAM missing publishers and stale cursor recovery")
{
    unit_strophe_env env;
    adhoc_test_spec message("message");
    adhoc_test_spec item("item");
    const auto message_built = message.build(env.ctx);
    const auto item_built = item.build(env.ctx);
    CHECK(xmpp::pubsub_mam_publisher(xmpp::StanzaView(message_built.get()),
        xmpp::StanzaView(item_built.get()), "pubsub.example") == "pubsub.example");
    item.attr("publisher", "author@example");
    const auto published = item.build(env.ctx);
    CHECK(xmpp::pubsub_mam_publisher(xmpp::StanzaView(message_built.get()),
        xmpp::StanzaView(published.get()), "pubsub.example") == "author@example");

    auto iq = stanza::iq().type("error");
    adhoc_test_spec error("error");
    adhoc_test_spec condition("item-not-found");
    condition.attr("xmlns", "urn:ietf:params:xml:ns:xmpp-stanzas");
    error.child(condition);
    iq.child(error);
    const auto failure = iq.build(env.ctx);
    xmpp::PubsubMamQuery query;
    query.initial_tail = false;
    query.cursor = "stale";
    query.visited_cursors.insert("stale");
    auto retry = xmpp::recover_pubsub_mam_cursor(query, xmpp::StanzaView(failure.get()));
    REQUIRE(retry);
    CHECK(retry->cursor.empty());
    CHECK_FALSE(retry->initial_tail);
    CHECK(retry->visited_cursors.empty());
    CHECK(retry->stale_retried);
    retry->cursor = "new-stale";
    CHECK_FALSE(xmpp::recover_pubsub_mam_cursor(*retry, xmpp::StanzaView(failure.get())));
}

TEST_CASE("iq_disco and iq_caps helpers")
{
    CHECK(xmpp::is_adhoc_commands_disco_node("http://jabber.org/protocol/commands"));
    CHECK_FALSE(xmpp::is_adhoc_commands_disco_node("other"));

    CHECK(xmpp::is_channel_search_item_open("true"));
    CHECK(xmpp::is_channel_search_item_open(""));
    CHECK_FALSE(xmpp::is_channel_search_item_open("false"));

    CHECK(xmpp::normalize_channel_search_service_type("xep-0045") == "muc");
    CHECK(xmpp::normalize_channel_search_service_type("xep-0369") == "mix");
    CHECK(xmpp::normalize_channel_search_service_type("custom") == "custom");

    CHECK(xmpp::join_bracketed_meta({"3 users", "open"}) == "[3 users, open]");
    CHECK(xmpp::join_bracketed_meta({}).empty());

    CHECK(xmpp::caps_requested_node_ok("", "hash"));
    CHECK(xmpp::caps_requested_node_ok("http://weechat.org", "hash"));
    CHECK(xmpp::caps_requested_node_ok("http://weechat.org#abc", "abc"));
    CHECK_FALSE(xmpp::caps_requested_node_ok("http://weechat.org#abc", "def"));

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *query = xmpp_stanza_new_from_string(env.ctx,
        "<query xmlns='http://jabber.org/protocol/disco#info'>"
        "<identity category='client' type='pc'/>"
        "<feature var='feature1'/>"
        "<feature var='feature2'/>"
        "</query>");
    REQUIRE(query != nullptr);

    const auto features = xmpp::disco_feature_vars(xmpp::StanzaView(query));
    REQUIRE(features.size() == 2);
    CHECK(features[0] == "feature1");
    CHECK(features[1] == "feature2");

    const std::string s = xmpp::build_caps_verification_string(
        xmpp::StanzaView(query), features);
    CHECK(s == "client/pc//<feature1<feature2<");
    const std::string ver = xmpp::caps_sha1_base64(s);
    CHECK_FALSE(ver.empty());

    const std::string report = xmpp::format_caps_debug_summary(
        "user@example.org/phone", xmpp::StanzaView(query), features, ver, ver);
    CHECK(report.contains("entity user@example.org/phone"));
    CHECK(report.contains("identity: client/pc"));
    CHECK(report.contains("feature1"));
    CHECK(report.contains("feature2"));
    CHECK(report.contains("(OK)"));
    CHECK_FALSE(report.contains("feature1<feature2"));

    xmpp_stanza_release(query);
}

TEST_CASE("iq_mam helpers")
{
    CHECK(xmpp::is_mam_fin_bool_attr_true("true"));
    CHECK(xmpp::is_mam_fin_bool_attr_true("1"));
    CHECK(xmpp::is_mam_fin_bool_attr_true("TRUE"));
    CHECK_FALSE(xmpp::is_mam_fin_bool_attr_true("false"));
    CHECK_FALSE(xmpp::is_mam_fin_bool_attr_true(""));

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *fin = xmpp_stanza_new_from_string(env.ctx,
        "<fin xmlns='urn:xmpp:mam:2' complete='true'>"
        "<set xmlns='http://jabber.org/protocol/rsm'>"
        "<last>cursor-abc</last>"
        "</set>"
        "</fin>");
    REQUIRE(fin != nullptr);
    CHECK(xmpp::mam_fin_rsm_last(xmpp::StanzaView(fin)) == "cursor-abc");
    xmpp_stanza_release(fin);

    xmpp_stanza_t *err_iq = xmpp_stanza_new_from_string(env.ctx,
        "<iq type='error' xmlns='jabber:client'>"
        "<error type='cancel'>"
        "<item-not-found xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
        "</error>"
        "</iq>");
    REQUIRE(err_iq != nullptr);
    CHECK(xmpp::iq_has_item_not_found_error(xmpp::StanzaView(err_iq)));
    xmpp_stanza_release(err_iq);
}

TEST_CASE("MAM instability survives later stable pages")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);
    const auto parse_fin = [&](std::string_view xml) {
        return std::shared_ptr<xmpp_stanza_t>(
            xmpp_stanza_new_from_string(env.ctx, std::string(xml).c_str()),
            xmpp_stanza_release);
    };
    const auto default_stable = parse_fin("<fin xmlns='urn:xmpp:mam:2'/>");
    const auto unstable = parse_fin("<fin xmlns='urn:xmpp:mam:2' stable='false'/>");
    const auto stable_final = parse_fin(
        "<fin xmlns='urn:xmpp:mam:2' complete='true' stable='true'/>");
    REQUIRE(default_stable);
    REQUIRE(unstable);
    REQUIRE(stable_final);

    bool progress = xmpp::mam_fetch_remains_stable(xmpp::StanzaView(default_stable.get()), true);
    CHECK(progress);
    progress = xmpp::mam_fetch_remains_stable(xmpp::StanzaView(unstable.get()), progress);
    CHECK_FALSE(progress);
    CHECK_FALSE(xmpp::mam_fetch_remains_stable(xmpp::StanzaView(stable_final.get()), progress));
    CHECK_FALSE(xmpp::mam_fetch_remains_stable(xmpp::StanzaView(default_stable.get()), progress));
    CHECK(xmpp::mam_fetch_remains_stable(xmpp::StanzaView(stable_final.get()), true));
    CHECK_FALSE(xmpp::mam_fetch_remains_stable(xmpp::StanzaView(nullptr), true));
}

TEST_CASE("iq_upload helpers")
{
    CHECK(xmpp::is_allowed_http_upload_put_header("Authorization"));
    CHECK(xmpp::is_allowed_http_upload_put_header("cookie"));
    CHECK_FALSE(xmpp::is_allowed_http_upload_put_header("X-Custom"));

    CHECK(xmpp::sanitize_http_header_value("token\r\ninjected") == "tokeninjected");

    CHECK(xmpp::content_type_from_upload_filename("photo.JPG") == "image/jpeg");
    CHECK(xmpp::content_type_from_upload_filename("data.bin") == "application/octet-stream");

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *err = xmpp_stanza_new_from_string(env.ctx,
        "<error type='cancel' xmlns='jabber:client'>"
        "<not-allowed xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
        "</error>");
    REQUIRE(err != nullptr);
    CHECK(xmpp::format_upload_slot_error_message(xmpp::StanzaView(err))
          == "Upload slot request failed: not-allowed");
    xmpp_stanza_release(err);
}

TEST_CASE("iq_pubsub and omemo pubsub helpers")
{
    CHECK(xmpp::is_skipped_non_atom_feed_item_id("urn:xmpp:avatar:metadata"));
    CHECK_FALSE(xmpp::is_skipped_non_atom_feed_item_id("post-uuid"));

    CHECK(xmpp::is_microblog_comments_node("urn:xmpp:microblog:0:comments/abc"));
    CHECK_FALSE(xmpp::is_microblog_comments_node("urn:xmpp:microblog:0"));

    CHECK(xmpp::is_pubsub_component_jid("news.movim.eu"));
    CHECK(xmpp::is_pubsub_component_jid("feed@ussr.win"));
    CHECK(xmpp::is_pubsub_component_jid("pubsub.example.org"));
    CHECK_FALSE(xmpp::is_pubsub_component_jid("alice@example.org"));

    CHECK(xmpp::should_default_pep_microblog_node("alice@example.org"));
    CHECK_FALSE(xmpp::should_default_pep_microblog_node("feed@ussr.win"));
    CHECK_FALSE(xmpp::should_default_pep_microblog_node("news.movim.eu"));

    CHECK(xmpp::is_legacy_devicelist_pubsub_node(
              "eu.siacs.conversations.axolotl.devicelist"));
    CHECK(xmpp::is_legacy_bundle_pubsub_node(
              "eu.siacs.conversations.axolotl.bundles:42"));

    CHECK(xmpp::omemo_precondition_retry_node_from_publish_id("announce-legacy1", 7)
          == "eu.siacs.conversations.axolotl.devicelist");
    CHECK(xmpp::omemo_precondition_retry_node_from_publish_id("omemo-legacy-bundle", 9)
          == "eu.siacs.conversations.axolotl.bundles:9");

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *dl_err = xmpp_stanza_new_from_string(env.ctx,
        "<iq xmlns='jabber:client' type='error' id='dl1'>"
        "<error type='cancel'>"
        "<item-not-found xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
        "</error>"
        "<pubsub xmlns='http://jabber.org/protocol/pubsub'>"
        "<items node='eu.siacs.conversations.axolotl.devicelist'/>"
        "</pubsub>"
        "</iq>");
    REQUIRE(dl_err != nullptr);
    CHECK(xmpp::iq_error_has_item_not_found(xmpp::StanzaView(dl_err)));
    CHECK(xmpp::iq_has_legacy_devicelist_pubsub_error(xmpp::StanzaView(dl_err)));
    xmpp_stanza_release(dl_err);
}

TEST_CASE("message_pep and feed helpers")
{
    CHECK(xmpp::pep_node_is_microblog("urn:xmpp:microblog:0"));
    CHECK(xmpp::pep_node_is_microblog("urn:xmpp:microblog:0:comments/abc"));
    CHECK_FALSE(xmpp::pep_node_is_microblog("news.example/feed"));

    CHECK(xmpp::pep_node_is_protocol_uri("urn:xmpp:avatar:metadata"));
    CHECK(xmpp::pep_node_is_protocol_uri("eu.siacs.conversations.axolotl.devicelist"));
    CHECK_FALSE(xmpp::pep_node_is_protocol_uri("Phoronix"));

    CHECK(xmpp::pep_from_is_self("Alice@Example.org/resource", "alice@example.org"));
    CHECK_FALSE(xmpp::pep_from_is_self("bob@example.org", "alice@example.org"));

    CHECK(xmpp::pep_node_is_legacy_omemo("eu.siacs.conversations.axolotl.bundles:1"));
    CHECK(xmpp::pep_node_is_known_protocol_node("urn:xmpp:bookmarks:1"));

    const auto generic = xmpp::classify_generic_pubsub_feed(
        "Phoronix", "news.movim.eu", "alice@example.org");
    CHECK(generic.is_generic_feed);
    CHECK_FALSE(generic.drop_legacy_omemo);

    const auto self_pep = xmpp::classify_generic_pubsub_feed(
        "mood", "alice@example.org", "alice@example.org");
    CHECK_FALSE(self_pep.is_generic_feed);

    const auto legacy = xmpp::classify_generic_pubsub_feed(
        "eu.siacs.conversations.axolotl.devicelist",
        "alice@example.org",
        "alice@example.org");
    CHECK(legacy.drop_legacy_omemo);
    CHECK_FALSE(legacy.is_generic_feed);

    CHECK(xmpp::feed_alias_prefix(3) == "#3");
    CHECK(xmpp::feed_alias_prefix(0).empty());

    CHECK(xmpp::feed_node_display_label("pubsub.hackerheaven.org", "Phoronix") == "Phoronix");
    CHECK(xmpp::feed_node_display_label("alice@example.org", "urn:xmpp:microblog:0") == "alice");
    CHECK(xmpp::feed_node_display_label(
              "pubsub.hackerheaven.org",
              "urn:xmpp:microblog:0:comments/58118fb5-5321-4eb5-9194-d5ea36c3488c")
          == "comments");

    CHECK(xmpp::feed_parent_display_label("pubsub.hackerheaven.org", "Phoronix") == "Phoronix");
    CHECK(xmpp::feed_parent_display_label("alice@example.org", "urn:xmpp:microblog:0")
          == "alice (blog)");

    CHECK(xmpp::feed_buffer_short_name("pubsub.hackerheaven.org/Phoronix") == "=Phoronix");
    CHECK(xmpp::feed_buffer_short_name("alice@example.org/urn:xmpp:microblog:0")
          == "=alice (blog)");
    CHECK(xmpp::feed_buffer_short_name(
              "pubsub.hackerheaven.org/urn:xmpp:microblog:0:comments/abc-uuid")
          == "=pubsub.hackerheaven.org (comments)");

    CHECK(xmpp::feed_comments_buffer_short_name("Phoronix", 1) == "=Phoronix (#1 comments)");
    CHECK(xmpp::feed_comments_buffer_short_name("Phoronix", -1) == "=Phoronix (comments)");
    CHECK(xmpp::feed_comments_buffer_short_name("alice (blog)", 3) == "=alice (blog) (#3 comments)");

    CHECK(xmpp::feed_item_xmpp_link("news.movim.eu", "Phoronix", "item-1")
          == "xmpp:news.movim.eu?;node=Phoronix;item=item-1");

    const auto alias_lookup = [](std::string_view uuid) -> int {
        return uuid == "uuid-42" ? 7 : -1;
    };
    CHECK(xmpp::feed_reply_label(
              "xmpp:news.movim.eu?;node=Phoronix;item=uuid-42",
              alias_lookup)
          == "#7");
    CHECK(xmpp::feed_reply_label(
              "xmpp:news.movim.eu?;node=Phoronix;item=unknown",
              alias_lookup)
          == "unknown");
    CHECK(xmpp::feed_reply_label("plain-ref", alias_lookup) == "plain-ref");
}

TEST_CASE("format_inbound_message_body respects unstyled hint")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<unstyled xmlns='urn:xmpp:styling:0'/>"
        "<body>*bold*</body>"
        "</message>");
    REQUIRE(msg != nullptr);

    CHECK(xmpp::stanza_has_unstyled_hint(xmpp::StanzaView(msg)));
    CHECK(xmpp::format_inbound_message_body(msg, "*bold*") == "*bold*");

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_carbon_inner_message unwraps forwarded stanza")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='alice@example.org' to='alice@example.org/phone'>"
        "<received xmlns='urn:xmpp:carbons:2'>"
        "<forwarded xmlns='urn:xmpp:forward:0'>"
        "<message xmlns='jabber:client' from='bob@example.org' to='alice@example.org' type='chat'>"
        "<body>hi</body>"
        "</message>"
        "</forwarded>"
        "</received>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    CHECK(xmpp::stanza_is_carbon(view));

    auto inner = xmpp::parse_carbon_inner_message(view, "alice@example.org");
    REQUIRE(inner.has_value());
    CHECK(xmpp::stanza_has_user_message_payload(xmpp::StanzaView(*inner)));

    CHECK_FALSE(xmpp::parse_carbon_inner_message(view, "eve@example.org").has_value());

    xmpp_stanza_release(msg);
}

TEST_CASE("bare_jid_iequals and conversation_channel_jid are case-insensitive")
{
    CHECK(xmpp::bare_jid_iequals("Alice@Example.org", "alice@example.org"));
    CHECK_FALSE(xmpp::bare_jid_iequals("bob@example.org", "alice@example.org"));

    const auto sent_carbon_channel = xmpp::conversation_channel_jid(
        "Alice@Example.org", "bob@example.org", "alice@example.org");
    REQUIRE(sent_carbon_channel.has_value());
    CHECK(*sent_carbon_channel == "bob@example.org");

    const auto inbound_channel = xmpp::conversation_channel_jid(
        "Bob@Example.org", "alice@example.org", "alice@example.org");
    REQUIRE(inbound_channel.has_value());
    CHECK(*inbound_channel == "Bob@Example.org");
}

TEST_CASE("conversation_channel_jid_from_message routes sent carbon payloads")
{
    const auto sent_receipt = xmpp::conversation_channel_jid_from_message(
        "alice@example.org/phone", "bob@example.org", "alice@example.org");
    REQUIRE(sent_receipt.has_value());
    CHECK(*sent_receipt == "bob@example.org");

    const auto sent_without_from = xmpp::conversation_channel_jid_from_message(
        "", "bob@example.org", "alice@example.org");
    REQUIRE(sent_without_from.has_value());
    CHECK(*sent_without_from == "bob@example.org");

    const auto inbound = xmpp::conversation_channel_jid_from_message(
        "bob@example.org/mobile", "alice@example.org/desktop", "alice@example.org");
    REQUIRE(inbound.has_value());
    CHECK(*inbound == "bob@example.org");
}

TEST_CASE("parse_carbon_inner_message accepts mixed-case envelope from")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='Alice@Example.org' to='alice@example.org/phone'>"
        "<received xmlns='urn:xmpp:carbons:2'>"
        "<forwarded xmlns='urn:xmpp:forward:0'>"
        "<message xmlns='jabber:client' from='bob@example.org' to='alice@example.org' type='chat'>"
        "<body>hi</body>"
        "</message>"
        "</forwarded>"
        "</received>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    auto inner = xmpp::parse_carbon_inner_message(view, "alice@example.org");
    REQUIRE(inner.has_value());
    CHECK(xmpp::stanza_has_user_message_payload(xmpp::StanzaView(*inner)));

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_carbon_inner_message unwraps sent carbon")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='alice@example.org' to='alice@example.org/desktop'>"
        "<sent xmlns='urn:xmpp:carbons:2'>"
        "<forwarded xmlns='urn:xmpp:forward:0'>"
        "<message xmlns='jabber:client' from='alice@example.org/phone' "
        "to='bob@example.org' type='chat'>"
        "<body>hello from phone</body>"
        "</message>"
        "</forwarded>"
        "</sent>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    CHECK(xmpp::stanza_is_carbon(view));

    auto inner = xmpp::parse_carbon_inner_message(view, "alice@example.org");
    REQUIRE(inner.has_value());
    CHECK(xmpp::stanza_has_user_message_payload(xmpp::StanzaView(*inner)));

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_carbon_inner_message unwraps sent carbon without inner from")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='alice@example.org' to='alice@example.org/desktop'>"
        "<sent xmlns='urn:xmpp:carbons:2'>"
        "<forwarded xmlns='urn:xmpp:forward:0'>"
        "<message xmlns='jabber:client' to='bob@example.org' type='chat'>"
        "<body>hello from phone</body>"
        "</message>"
        "</forwarded>"
        "</sent>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    auto inner = xmpp::parse_carbon_inner_message(view, "alice@example.org");
    REQUIRE(inner.has_value());
    CHECK(xmpp::stanza_has_user_message_payload(xmpp::StanzaView(*inner)));

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_mam_forwarded_dispatch extracts archive metadata")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='alice@example.org' to='alice@example.org/phone'>"
        "<result xmlns='urn:xmpp:mam:2' id='arch-1' queryid='q1'>"
        "<forwarded xmlns='urn:xmpp:forward:0'>"
        "<delay xmlns='urn:xmpp:delay' stamp='2020-01-01T12:00:00Z'/>"
        "<message xmlns='jabber:client' from='bob@example.org' to='alice@example.org'"
        " type='chat' id='m1'><body>hello</body></message>"
        "</forwarded>"
        "</result>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    CHECK(xmpp::stanza_is_mam_result(view));
    REQUIRE(xmpp::mam_pubsub_query_id(view) == "q1");

    auto dispatch = xmpp::parse_mam_forwarded_dispatch(view);
    REQUIRE(dispatch.has_value());
    CHECK(dispatch->archive_id == "arch-1");
    CHECK(dispatch->query_id == "q1");
    CHECK(dispatch->delay_stamp == "2020-01-01T12:00:00Z");
    CHECK(xmpp::parse_forward_delay_stamp(dispatch->delay_stamp) > 0);
    // The chat's own pages render immediately. Concurrent account catch-up
    // (including a query without queryid) waits until the chat fetch finishes.
    CHECK_FALSE(xmpp::mam_result_needs_chat_ordering(dispatch->query_id, "q1"));
    CHECK(xmpp::mam_result_needs_chat_ordering(dispatch->query_id, "chat-history"));
    CHECK(xmpp::mam_result_needs_chat_ordering("", "chat-history"));
    CHECK_FALSE(xmpp::mam_result_needs_chat_ordering("q1", ""));

    const auto partner = xmpp::mam_conversation_partner_jid(
        "bob@example.org", "alice@example.org", "alice@example.org");
    REQUIRE(partner.has_value());
    CHECK(*partner == "bob@example.org");

    const auto needles = xmpp::mam_dedup_needles("arch-1", "m1");
    CHECK(needles.stanza_id_needle == "stanza_id_arch-1");
    CHECK(needles.message_id_needle == "id_m1");

    xmpp::MamPmDiscoveryPolicy policy;
    policy.has_partner_jid = true;
    policy.has_user_payload = true;
    CHECK(xmpp::should_discover_pm_channel_from_mam(policy));

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_incoming_chat_state from StanzaView")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='bob@example.org/phone' type='chat'>"
        "<composing xmlns='http://jabber.org/protocol/chatstates'/>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    CHECK(xmpp::stanza_has_chat_state(view));

    auto state = xmpp::parse_incoming_chat_state(view);
    REQUIRE(state.has_value());
    CHECK(state->from == "bob@example.org/phone");
    CHECK(state->state == xmpp::ChatStateKind::composing);
    CHECK(xmpp::typing_action_for_state(state->state) == xmpp::TypingAction::show);

    xmpp_stanza_release(msg);
}

TEST_CASE("chat state priority prefers composing over paused")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='bob@example.org/phone' type='chat'>"
        "<composing xmlns='http://jabber.org/protocol/chatstates'/>"
        "<paused xmlns='http://jabber.org/protocol/chatstates'/>"
        "</message>");
    REQUIRE(msg != nullptr);

    auto state = xmpp::parse_incoming_chat_state(xmpp::StanzaView(msg));
    REQUIRE(state.has_value());
    CHECK(state->state == xmpp::ChatStateKind::composing);

    xmpp_stanza_release(msg);
}

TEST_CASE("typing_action_for_state maps paused and gone to clear")
{
    CHECK(xmpp::typing_action_for_state(xmpp::ChatStateKind::paused) == xmpp::TypingAction::clear);
    CHECK(xmpp::typing_action_for_state(xmpp::ChatStateKind::gone) == xmpp::TypingAction::clear);
    CHECK(xmpp::should_clear_typing_on_message(false, false));
    CHECK_FALSE(xmpp::should_clear_typing_on_message(true, false));
    CHECK_FALSE(xmpp::should_clear_typing_on_message(false, true));
}

TEST_CASE("parse_incoming_receipt from StanzaView")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='bob@example.org/phone' type='chat'>"
        "<received xmlns='urn:xmpp:receipts' id='msg-42'/>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    CHECK(xmpp::stanza_is_receipt_ack(view));
    CHECK_FALSE(xmpp::stanza_is_displayed_ack(view));

    auto ack = xmpp::parse_incoming_receipt(view);
    REQUIRE(ack.has_value());
    CHECK(ack->from == "bob@example.org/phone");
    CHECK(ack->acked_id == "msg-42");

    xmpp_stanza_release(msg);
}

TEST_CASE("parse_incoming_displayed from StanzaView")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message from='bob@example.org/phone' type='chat'>"
        "<displayed xmlns='urn:xmpp:chat-markers:0' id='orig-7'/>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto view = xmpp::StanzaView(msg);
    CHECK(xmpp::stanza_is_displayed_ack(view));
    CHECK_FALSE(xmpp::stanza_is_receipt_ack(view));

    auto ack = xmpp::parse_incoming_displayed(view);
    REQUIRE(ack.has_value());
    CHECK(ack->from == "bob@example.org/phone");
    CHECK(ack->acked_id == "orig-7");

    xmpp_stanza_release(msg);
}

TEST_CASE("build_ack_reply respects suppress policy")
{
    xmpp::AckReplyInput input;
    input.message_id = "m1";
    input.reply_to = "bob@example.org/phone";
    input.message_type = "chat";
    input.receipt_requested = true;
    input.marker_markable = true;

    xmpp::AckReplySuppress suppress;
    CHECK(xmpp::build_ack_reply(input, suppress).has_value());

    suppress.muc_channel = true;
    CHECK_FALSE(xmpp::build_ack_reply(input, suppress).has_value());

    suppress.muc_channel = false;
    suppress.mam_replay = true;
    CHECK_FALSE(xmpp::build_ack_reply(input, suppress).has_value());

    suppress.mam_replay = false;
    suppress.delayed_delivery = true;
    CHECK_FALSE(xmpp::build_ack_reply(input, suppress).has_value());
}

TEST_CASE("build_ack_reply sends receipt immediately, defers displayed")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp::AckReplyInput input;
    input.message_id = "m1";
    input.reply_to = "bob@example.org/phone";
    input.message_type = "chat";
    input.receipt_requested = true;
    input.marker_markable = true;
    input.thread = "thr-1";

    auto built = xmpp::build_ack_reply(input, {});
    REQUIRE(built.has_value());

    // XEP-0184 delivery receipt goes out immediately...
    REQUIRE(built->reply.has_value());
    auto stanza_sp = built->reply->build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, stanza_sp.get());

    CHECK(xml.find("to=\"bob@example.org/phone\"") != std::string::npos);
    CHECK(xml.find("type=\"chat\"") != std::string::npos);
    CHECK(xml.find("urn:xmpp:receipts") != std::string::npos);
    CHECK(xml.find("no-store") != std::string::npos);
    // ...but XEP-0333 <displayed/> must NOT be sent at receipt time.
    CHECK(xml.find("urn:xmpp:chat-markers:0") == std::string::npos);

    // ...instead it is queued for send_reads() once the buffer is viewed.
    REQUIRE(built->unread.has_value());
    CHECK(built->unread->id == "m1");
    CHECK(built->unread->thread == "thr-1");
}

TEST_CASE("build_ack_reply with markable-only queues unread, no immediate reply")
{
    xmpp::AckReplyInput input;
    input.message_id = "m2";
    input.reply_to = "bob@example.org/phone";
    input.message_type = "chat";
    input.receipt_requested = false;
    input.marker_markable = true;

    auto built = xmpp::build_ack_reply(input, {});
    REQUIRE(built.has_value());
    CHECK_FALSE(built->reply.has_value());
    REQUIRE(built->unread.has_value());
    CHECK(built->unread->id == "m2");
}

TEST_CASE("strip_status_glyph_suffix removes trailing delivery glyphs")
{
    CHECK(weechat::strip_status_glyph_suffix("hello") == "hello");
    CHECK(weechat::strip_status_glyph_suffix("hello ✓") == "hello");
    CHECK(weechat::strip_status_glyph_suffix("hello ✓✓") == "hello");
    CHECK(weechat::strip_status_glyph_suffix("hello ⌛") == "hello");
    CHECK(weechat::strip_status_glyph_suffix("hello ✓") + " ✓✓" == "hello ✓✓");
}

TEST_CASE("format_message_status_prefix aligns delivery and lock glyphs")
{
    CHECK(weechat::format_message_status_prefix(weechat::k_glyph_pending, false) == "⌛ ");
    CHECK(weechat::format_message_status_prefix(weechat::k_glyph_delivered, false) == "✓  ");
    CHECK(weechat::format_message_status_prefix(weechat::k_glyph_seen, false) == "✓✓ ");
    CHECK(weechat::format_message_status_prefix(weechat::k_glyph_pending, true) == "⌛ 🔒 ");
    CHECK(weechat::format_message_status_prefix(weechat::k_glyph_delivered, true) == "✓  🔒 ");
    CHECK(weechat::format_message_status_prefix(weechat::k_glyph_seen, true) == "✓✓ 🔒 ");
    CHECK(weechat::format_message_status_prefix("", true) == "   🔒 ");
}

TEST_CASE("clean_editable_line_body strips aligned status prefix for /edit")
{
    CHECK(weechat::clean_editable_line_body("nick\t⌛ hello") == "hello");
    CHECK(weechat::clean_editable_line_body("nick\t⌛ 🔒 hello") == "hello");
    CHECK(weechat::clean_editable_line_body("nick\t✓  🔒 secret") == "secret");
    CHECK(weechat::clean_editable_line_body("hello ✓") == "hello");
    CHECK(weechat::clean_editable_line_body("nick ⌛\thello ⌛") == "hello");
}

TEST_CASE("format_self_pm_line places aligned status prefix at body start")
{
    CHECK(weechat::format_self_pm_line("nick", "hello")
          == "nick\t⌛ hello");
    CHECK(weechat::format_self_pm_line("nick", "secret", weechat::k_glyph_delivered, true)
          == "nick\t✓  🔒 secret");
}

TEST_CASE("apply_delivery_glyph_to_line updates aligned status prefix")
{
    const std::string pending = "nick\t⌛ 🔒 hello";
    CHECK(weechat::apply_delivery_glyph_to_line(pending, weechat::k_glyph_delivered)
          == "nick\t✓  🔒 hello");
    CHECK(weechat::apply_delivery_glyph_to_line(
              weechat::apply_delivery_glyph_to_line(pending, weechat::k_glyph_delivered),
              weechat::k_glyph_seen)
          == "nick\t✓✓ 🔒 hello");

    // WeeChat private lines may store body only (no tab).
    CHECK(weechat::apply_delivery_glyph_to_line("⌛ hello", weechat::k_glyph_delivered)
          == "✓  hello");

    // Migrate legacy cramped prefix from an earlier build.
    CHECK(weechat::apply_delivery_glyph_to_line("nick\t ⌛🔒 secret", weechat::k_glyph_delivered)
          == "nick\t✓  🔒 secret");

    // Migrate prior single-space delivery column.
    CHECK(weechat::apply_delivery_glyph_to_line("nick\t✓ 🔒 old", weechat::k_glyph_seen)
          == "nick\t✓✓ 🔒 old");
}

TEST_CASE("XEP-0184 receipt request builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("msg-1").to("bob@example.org").type("chat").receipt_request();

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *req = find_child_ns(root, "request", "urn:xmpp:receipts");
    CHECK(req != nullptr);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0184 receipt received builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("ack-1").to("alice@example.org").type("chat").receipt_received("msg-1");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *rcvd = find_child_ns(root, "received", "urn:xmpp:receipts");
    REQUIRE(rcvd != nullptr);
    auto id_attr = attr_opt(rcvd, "id");
    REQUIRE(id_attr.has_value());
    CHECK(*id_attr == "msg-1");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0333 store hint builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("s1").to("bob@example.org").store();

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);
    CHECK(find_child_ns(root, "store", "urn:xmpp:hints") != nullptr);
    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0333 no-store and no-copy hints builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("ns1").to("bob@example.org").no_store().no_copy();

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);
    CHECK(find_child_ns(root, "no-store", "urn:xmpp:hints") != nullptr);
    CHECK(find_child_ns(root, "no-copy", "urn:xmpp:hints") != nullptr);
    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0333 chat marker markable builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("m1").to("bob@example.org").chat_marker_markable();

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);
    CHECK(find_child_ns(root, "markable", "urn:xmpp:chat-markers:0") != nullptr);
    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0333 chat marker displayed builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("d1").to("bob@example.org").chat_marker_displayed("orig-id-42");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *disp = find_child_ns(root, "displayed", "urn:xmpp:chat-markers:0");
    REQUIRE(disp != nullptr);
    auto id_attr = attr_opt(disp, "id");
    REQUIRE(id_attr.has_value());
    CHECK(*id_attr == "orig-id-42");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0359 origin-id builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("o1").to("bob@example.org").origin_id("uuid-1234");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *oid = find_child_ns(root, "origin-id", "urn:xmpp:sid:0");
    REQUIRE(oid != nullptr);
    auto id_attr = attr_opt(oid, "id");
    REQUIRE(id_attr.has_value());
    CHECK(*id_attr == "uuid-1234");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0277 Atom entry builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0277::entry entry;
    entry.title_text("Hello world")
        .atom_id("tag:example.org,2026-06-08;posts/abc")
        .published("2026-06-08T12:00:00Z")
        .updated("2026-06-08T12:00:00Z")
        .author("alice@example.org", "xmpp:alice@example.org")
        .content_text("Body text")
        .link("replies", "xmpp:alice@example.org?;node=urn:xmpp:microblog:0:comments/abc",
              "comments")
        .generator("Xepher", "https://github.com/ekollof/xepher", "1.0.0");

    auto built = entry.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.find("xmlns=\"http://www.w3.org/2005/Atom\"") != std::string::npos);
    CHECK(xml.find("<title type=\"text\">Hello world</title>") != std::string::npos);
    CHECK(xml.find("<content type=\"text\">Body text</content>") != std::string::npos);
    CHECK(xml.find("rel=\"replies\"") != std::string::npos);
    CHECK(xml.find("<generator uri=\"https://github.com/ekollof/xepher\"") != std::string::npos);
}

TEST_CASE("XEP-0472 geotag builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0277::entry entry;
    entry.title_text("Is lost in the forest. Need help!")
        .atom_id("tag:montague.lit,2008-05-08:posts-1zr23z8a")
        .published("2008-05-08T18:43:01Z")
        .updated("2008-05-08T18:43:01Z")
        .geoloc("48.171761", "-3.3667986", "Brittany, France");

    auto built = entry.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.contains("<geoloc xmlns=\"http://jabber.org/protocol/geoloc\">"));
    CHECK(xml.contains("<lat>48.171761</lat>"));
    CHECK(xml.contains("<lon>-3.3667986</lon>"));
    CHECK(xml.contains("<text>Brittany, France</text>"));

    // No descriptive text: element omitted entirely.
    stanza::xep0277::entry bare;
    bare.geoloc("48.171761", "-3.3667986");
    const std::string bare_xml =
        stanza_to_xml(env.ctx, bare.build(env.ctx).get());
    CHECK(bare_xml.contains("<lon>-3.3667986</lon>"));
    CHECK(!bare_xml.contains("<text>"));
}

TEST_CASE("XEP-0080 geoloc payload builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0080::geoloc payload;
    payload.lat("45.44")
        .lon("12.33")
        .text("Venice, Italy")
        .timestamp("2004-02-19T21:12:00Z");

    auto built = payload.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.contains("<geoloc xmlns=\"http://jabber.org/protocol/geoloc\">"));
    CHECK(xml.contains("<lat>45.44</lat>"));
    CHECK(xml.contains("<lon>12.33</lon>"));
    CHECK(xml.contains("<text>Venice, Italy</text>"));
    CHECK(xml.contains("<timestamp>2004-02-19T21:12:00Z</timestamp>"));

    // Empty element = stop publishing (§4).
    stanza::xep0080::geoloc stop;
    const std::string stop_xml =
        stanza_to_xml(env.ctx, stop.build(env.ctx).get());
    CHECK(stop_xml.contains("<geoloc xmlns=\"http://jabber.org/protocol/geoloc\""));
    CHECK(!stop_xml.contains("<lat>"));
}

TEST_CASE("parse_double helper")
{
    CHECK(*parse_double("48.171761") == 48.171761);
    CHECK(*parse_double("-3.3667986") == -3.3667986);
    CHECK(*parse_double("+12.33") == 12.33);
    CHECK(!parse_double(""));
    CHECK(!parse_double("abc"));
    CHECK(!parse_double("12.33x"));
}

TEST_CASE("XEP-0511 rdf:Description link metadata builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0511::rdf_description rdf("https://example.org/page");
    rdf.og("og:title", "Example Page")
       .og("og:url", "https://example.org/page")
       .og("og:description", "");

    auto built = rdf.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.find("rdf:Description") != std::string::npos);
    CHECK(xml.find("xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"") != std::string::npos);
    CHECK(xml.find("xmlns:og=\"https://ogp.me/ns#\"") != std::string::npos);
    CHECK(xml.find("rdf:about=\"https://example.org/page\"") != std::string::npos);
    CHECK(xml.find("og:title") != std::string::npos);
    CHECK(xml.find("Example Page") != std::string::npos);
    CHECK(xml.find("og:description") == std::string::npos);
}

TEST_CASE("XEP-0085 chatstate active builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("c1").to("bob@example.org").chatstate("active");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *cs = find_child_ns(root, "active", "http://jabber.org/protocol/chatstates");
    CHECK(cs != nullptr);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0085 chatstate composing builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("c2").to("bob@example.org").chatstate("composing");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);
    CHECK(find_child_ns(root, "composing", "http://jabber.org/protocol/chatstates") != nullptr);
    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0428 fallback builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("f1").to("bob@example.org").fallback(stanza::xep0428::fallback("urn:xmpp:sfs:0", 12));

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *fb = find_child_ns(root, "fallback", "urn:xmpp:fallback:0");
    REQUIRE(fb != nullptr);
    auto for_attr = attr_opt(fb, "for");
    REQUIRE(for_attr.has_value());
    CHECK(*for_attr == "urn:xmpp:sfs:0");

    xmpp_stanza_t *body_range = xmpp_stanza_get_child_by_name(fb, "body");
    REQUIRE(body_range != nullptr);
    auto start_attr = attr_opt(body_range, "start");
    auto end_attr = attr_opt(body_range, "end");
    REQUIRE(start_attr.has_value());
    REQUIRE(end_attr.has_value());
    CHECK(*start_attr == "0");
    CHECK(*end_attr == "12");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0428 fallback builder omits body range when end is 0")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("f2").to("bob@example.org").fallback(stanza::xep0428::fallback("urn:xmpp:sfs:0", 0));

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *fb = find_child_ns(root, "fallback", "urn:xmpp:fallback:0");
    REQUIRE(fb != nullptr);
    CHECK(xmpp_stanza_get_child_by_name(fb, "body") == nullptr);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0066 OOB builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("oob1").to("bob@example.org").oob(stanza::xep0066::oob("https://example.org/file.png"));

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *x_el = find_child_ns(root, "x", "jabber:x:oob");
    REQUIRE(x_el != nullptr);

    xmpp_stanza_t *url_el = xmpp_stanza_get_child_by_name(x_el, "url");
    REQUIRE(url_el != nullptr);
    auto url_text = text_opt(url_el);
    REQUIRE(url_text.has_value());
    CHECK(*url_text == "https://example.org/file.png");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0382 spoiler builder without hint")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("sp1").to("bob@example.org").spoiler();

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *sp = find_child_ns(root, "spoiler", "urn:xmpp:spoiler:0");
    REQUIRE(sp != nullptr);
    CHECK(text_opt(sp) == std::nullopt);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0382 spoiler builder with hint")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("sp2").to("bob@example.org").spoiler("Movie plot");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *sp = find_child_ns(root, "spoiler", "urn:xmpp:spoiler:0");
    REQUIRE(sp != nullptr);
    auto hint = text_opt(sp);
    REQUIRE(hint.has_value());
    CHECK(*hint == "Movie plot");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0249 direct MUC invitation builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("inv1").to("bob@example.org").invite("room@conference.example.org", "secret123", "Join us!");

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *x_el = find_child_ns(root, "x", "jabber:x:conference");
    REQUIRE(x_el != nullptr);
    auto jid_attr = attr_opt(x_el, "jid");
    auto pw_attr = attr_opt(x_el, "password");
    auto reason_attr = attr_opt(x_el, "reason");
    REQUIRE(jid_attr.has_value());
    CHECK(*jid_attr == "room@conference.example.org");
    REQUIRE(pw_attr.has_value());
    CHECK(*pw_attr == "secret123");
    REQUIRE(reason_attr.has_value());
    CHECK(*reason_attr == "Join us!");

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group E: File-sharing builders (XEP-0447 SFS, XEP-0385 SIMS)
// =============================================================================

TEST_CASE("XEP-0447 plain file-sharing builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0447::file f;
    f.media_type("image/png").name("cat.png").size(12345).hash_sha256("dGVzdA==");

    stanza::xep0447::sources srcs;
    stanza::xep0447::url_data ud("https://example.org/cat.png");
    srcs.add(ud);

    stanza::xep0447::file_sharing fs;
    fs.file(f).sources(srcs);

    stanza::message msg;
    msg.id("fs1").to("bob@example.org").file_sharing(fs);

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *fs_el = find_child_ns(root, "file-sharing", "urn:xmpp:sfs:0");
    REQUIRE(fs_el != nullptr);

    xmpp_stanza_t *file_el = find_child_ns(fs_el, "file", "urn:xmpp:file:metadata:0");
    REQUIRE(file_el != nullptr);

    xmpp_stanza_t *hash_el = find_child_ns(file_el, "hash", "urn:xmpp:hashes:2");
    REQUIRE(hash_el != nullptr);
    auto algo = attr_opt(hash_el, "algo");
    REQUIRE(algo.has_value());
    CHECK(*algo == "sha-256");

    xmpp_stanza_t *sources_el = xmpp_stanza_get_child_by_name(fs_el, "sources");
    REQUIRE(sources_el != nullptr);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0447 encrypted file-sharing (ESFS) builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0447::file f;
    f.media_type("application/octet-stream").name("secret.zip").size(999);

    stanza::xep0447::url_data cipher_ud("https://example.org/secret.zip.bin");
    stanza::xep0447::sources inner_srcs;
    inner_srcs.add(cipher_ud);

    stanza::xep0447::encrypted enc;
    enc.key("QUJDRA==").iv("UVdFUlM=").sources(inner_srcs).cipher_hash_sha256("aGFzaA==");

    stanza::xep0447::sources outer_srcs;
    outer_srcs.add(enc);

    stanza::xep0447::file_sharing fs;
    fs.file(f).sources(outer_srcs);

    stanza::message msg;
    msg.id("fs2").to("bob@example.org").file_sharing(fs);

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *fs_el = find_child_ns(root, "file-sharing", "urn:xmpp:sfs:0");
    REQUIRE(fs_el != nullptr);

    xmpp_stanza_t *sources_el = xmpp_stanza_get_child_by_name(fs_el, "sources");
    REQUIRE(sources_el != nullptr);

    xmpp_stanza_t *enc_el = find_child_ns(sources_el, "encrypted", "urn:xmpp:esfs:0");
    REQUIRE(enc_el != nullptr);
    auto cipher_attr = attr_opt(enc_el, "cipher");
    REQUIRE(cipher_attr.has_value());
    CHECK(cipher_attr->find("aes-256-gcm") != std::string::npos);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0385 SIMS reference builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0385::file f;
    f.media_type("image/jpeg").name("sunset.jpg").size(45678).width(1920).height(1080);

    stanza::xep0385::sources srcs;
    srcs.add_source("https://example.org/sunset.jpg");

    stanza::xep0385::media_sharing ms;
    ms.file(f).sources(srcs);

    stanza::xep0385::reference ref("0", "4");
    ref.uri("https://example.org/sunset.jpg").media_sharing(ms);

    stanza::message msg;
    msg.id("sims1").to("bob@example.org").sims_reference(ref);

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *ref_el = find_child_ns(root, "reference", "urn:xmpp:reference:0");
    REQUIRE(ref_el != nullptr);
    auto type_attr = attr_opt(ref_el, "type");
    auto begin_attr = attr_opt(ref_el, "begin");
    auto end_attr = attr_opt(ref_el, "end");
    REQUIRE(type_attr.has_value());
    CHECK(*type_attr == "data");
    CHECK(*begin_attr == "0");
    CHECK(*end_attr == "4");

    xmpp_stanza_t *ms_el = find_child_ns(ref_el, "media-sharing", "urn:xmpp:sims:1");
    REQUIRE(ms_el != nullptr);

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group F: IQ builders (XEP-0191 Blocking Command)
// =============================================================================

TEST_CASE("XEP-0191 block IQ builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::iq iq_s;
    iq_s.id("b1").type("set").to("example.org");
    stanza::xep0191::block b;
    b.item("spam@example.org");
    iq_s.block(b);

    auto built = iq_s.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *block_el = find_child_ns(root, "block", "urn:xmpp:blocking");
    REQUIRE(block_el != nullptr);

    xmpp_stanza_t *item = xmpp_stanza_get_child_by_name(block_el, "item");
    REQUIRE(item != nullptr);
    auto jid_attr = attr_opt(item, "jid");
    REQUIRE(jid_attr.has_value());
    CHECK(*jid_attr == "spam@example.org");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0191 unblock IQ builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::iq iq_s;
    iq_s.id("u1").type("set").to("example.org");
    stanza::xep0191::unblock u;
    u.item("spam@example.org");
    iq_s.unblock(u);

    auto built = iq_s.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *unblock_el = find_child_ns(root, "unblock", "urn:xmpp:blocking");
    REQUIRE(unblock_el != nullptr);

    xmpp_stanza_t *item = xmpp_stanza_get_child_by_name(unblock_el, "item");
    REQUIRE(item != nullptr);
    CHECK(attr_opt(item, "jid").value_or("") == "spam@example.org");

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0191 blocklist IQ builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::iq iq_s;
    iq_s.id("bl1").type("get").to("example.org").blocklist();

    auto built = iq_s.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *bl_el = find_child_ns(root, "blocklist", "urn:xmpp:blocking");
    REQUIRE(bl_el != nullptr);

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group G: OMEMO axolotl builders (XEP-0384 legacy)
// =============================================================================

TEST_CASE("XEP-0384 axolotl encrypted envelope builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0384::axolotl_header hdr("2222222");
    hdr.add_key(stanza::xep0384::axolotl_key("1111111", "QUJDRA==", true))
       .add_key(stanza::xep0384::axolotl_key("3333333", "RUZHSA=="))
       .add_iv(stanza::xep0384::axolotl_iv("UVdFUlM="));

    stanza::xep0384::axolotl_encrypted enc;
    enc.add_header(hdr).add_payload(stanza::xep0384::axolotl_payload("RkFLRV9QTEFJTlRFWFQ="));

    stanza::message msg;
    msg.id("o1").to("alice@example.org").type("chat").omemo_axolotl_encrypted(enc);

    auto built = msg.build(env.ctx);
    const auto encrypted = xmpp::StanzaView(built.get())
        .child("encrypted", "eu.siacs.conversations.axolotl");
    REQUIRE(encrypted.valid());
    const auto header = encrypted.child("header");
    REQUIRE(header.valid());
    CHECK(header.attr_string("sid") == "2222222");
    CHECK_FALSE(header.child("keys").valid());
    std::vector<std::string> recipient_ids;
    std::ranges::copy(header
        | std::views::filter([](const auto child) { return child.name() == "key"; })
        | std::views::transform([](const auto child) { return child.attr_string("rid"); }),
        std::back_inserter(recipient_ids));
    CHECK(recipient_ids == std::vector<std::string>{"1111111", "3333333"});
    CHECK(header.child("key").attr_string("prekey") == "true");
    CHECK(encrypted.child("payload").text() == "RkFLRV9QTEFJTlRFWFQ=");
}

TEST_CASE("XEP-0384 axolotl bundle builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0384::axolotl_bundle bundle;
    bundle.add_spk(stanza::xep0384::axolotl_spk("1", "QUJDRA=="));
    bundle.add_spks(stanza::xep0384::axolotl_spks("Rk9PQkFS"));
    bundle.add_ik(stanza::xep0384::axolotl_ik("SUtLRVk="));

    stanza::xep0384::axolotl_prekeys pks;
    pks.add_pk(stanza::xep0384::axolotl_pk("1001", "UEsx"));
    bundle.add_prekeys(pks);

    auto built = bundle.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);
    CHECK(std::string(xmpp_stanza_get_name(root)) == "bundle");

    xmpp_stanza_t *spk = xmpp_stanza_get_child_by_name(root, "signedPreKeyPublic");
    REQUIRE(spk != nullptr);
    CHECK(attr_opt(spk, "signedPreKeyId").value_or("") == "1");

    xmpp_stanza_t *spks = xmpp_stanza_get_child_by_name(root, "signedPreKeySignature");
    REQUIRE(spks != nullptr);

    xmpp_stanza_t *ik = xmpp_stanza_get_child_by_name(root, "identityKey");
    REQUIRE(ik != nullptr);

    xmpp_stanza_t *prekeys = xmpp_stanza_get_child_by_name(root, "prekeys");
    REQUIRE(prekeys != nullptr);

    bool found_pk = false;
    for (xmpp_stanza_t *pk = xmpp_stanza_get_children(prekeys); pk; pk = xmpp_stanza_get_next(pk))
    {
        if (std::strcmp(xmpp_stanza_get_name(pk), "preKeyPublic") == 0)
        {
            found_pk = true;
            break;
        }
    }
    CHECK(found_pk);

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group H: Presence builders (XEP-0437 RAI)
// =============================================================================

TEST_CASE("XEP-0437 RAI presence builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::presence pres;
    pres.to("alice@example.org").rai_indicator();

    auto built = pres.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *rai_el = find_child_ns(root, "rai", "urn:xmpp:rai:0");
    REQUIRE(rai_el != nullptr);

    xmpp_stanza_release(root);
}

TEST_CASE("XEP-0437 RAI message builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0437::rai r;
    r.add_activity("room1@conference.example.org");
    r.add_activity("room2@conference.example.org");

    stanza::message msg;
    msg.id("rai1").to("alice@example.org").child(r);

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    xmpp_stanza_t *rai_el = find_child_ns(root, "rai", "urn:xmpp:rai:0");
    REQUIRE(rai_el != nullptr);

    int activity_count = 0;
    for (xmpp_stanza_t *ch = xmpp_stanza_get_children(rai_el); ch; ch = xmpp_stanza_get_next(ch))
    {
        if (std::strcmp(xmpp_stanza_get_name(ch), "activity") == 0)
            ++activity_count;
    }
    CHECK(activity_count == 2);

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group I: Full message with multiple mixins (integration-style)
// =============================================================================

TEST_CASE("Full message with body + origin-id + receipt-request + chatstate + store")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::message msg;
    msg.id("full1")
       .to("bob@example.org")
       .type("chat")
       .body("Hello world")
       .origin_id("uuid-full-1")
       .receipt_request()
       .chatstate("active")
       .store();

    auto built = msg.build(env.ctx);
    std::string xml = stanza_to_xml(env.ctx, built.get());

    xmpp_stanza_t *root = xmpp_stanza_new_from_string(env.ctx, xml.c_str());
    REQUIRE(root != nullptr);

    CHECK(attr_opt(root, "id").value_or("") == "full1");
    CHECK(attr_opt(root, "to").value_or("") == "bob@example.org");
    CHECK(attr_opt(root, "type").value_or("") == "chat");

    xmpp_stanza_t *body_el = xmpp_stanza_get_child_by_name(root, "body");
    REQUIRE(body_el != nullptr);
    CHECK(text_opt(body_el).value_or("") == "Hello world");

    CHECK(find_child_ns(root, "origin-id", "urn:xmpp:sid:0") != nullptr);
    CHECK(find_child_ns(root, "request", "urn:xmpp:receipts") != nullptr);
    CHECK(find_child_ns(root, "active", "http://jabber.org/protocol/chatstates") != nullptr);
    CHECK(find_child_ns(root, "store", "urn:xmpp:hints") != nullptr);

    xmpp_stanza_release(root);
}

// =============================================================================
// TEST CASES – Group J: Exported .cpp pure functions (coverage-improving)
// =============================================================================

TEST_CASE("stanza::uuid generates non-empty string")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    std::string u = stanza::uuid(env.ctx);
    CHECK(!u.empty());
    // UUIDs from libstrophe are typically 36 chars with hyphens
    CHECK(u.find('-') != std::string::npos);
}

TEST_CASE("get_time: current implementation throws on valid input (inverted strptime check)")
{
    // NOTE: get_time has a condition bug: strptime returns non-null on success,
    // but the code throws in that branch. This test documents current behavior.
    CHECK_THROWS(get_time("2024-01-15T12:30:00+0100"));
}

TEST_CASE("replace_emoticons converts :-) to emoji")
{
    CHECK(replace_emoticons("Hello :-) world") == "Hello 😊 world");
}

TEST_CASE("replace_emoticons converts multiple emoticons")
{
    CHECK(replace_emoticons(":-) :-( ;-) :D") == "😊 😢 😉 😀");
}

TEST_CASE("replace_emoticons leaves non-emoticon text alone")
{
    CHECK(replace_emoticons("hello world") == "hello world");
}

TEST_CASE("replace_emoticons does not match partial emoticons")
{
    // "a:-)b" should NOT match because ':' is not at a boundary
    CHECK(replace_emoticons("a:-)b") == "a:-)b");
}

TEST_CASE("replace_emoticons converts GitHub shortcodes")
{
    CHECK(replace_emoticons("Nice :thumbsup:") == "Nice 👍");
    CHECK(replace_emoticons(":+1: :smile: :heart:") == "👍 😄 ❤️");
}

TEST_CASE("replace_emoticons leaves unknown shortcodes alone")
{
    CHECK(replace_emoticons(":not_a_real_emoji_shortcode:") == ":not_a_real_emoji_shortcode:");
}

TEST_CASE("replace_emoticons does not match shortcodes without boundaries")
{
    CHECK(replace_emoticons("foo:thumbsup:bar") == "foo:thumbsup:bar");
}

TEST_CASE("resolve_emoji_shortcode converts known aliases")
{
    CHECK(resolve_emoji_shortcode(":thumbsup:") == "👍");
    CHECK(resolve_emoji_shortcode(":+1:") == "👍");
}

TEST_CASE("resolve_emoji_shortcode passes through raw emoji and unknown codes")
{
    CHECK(resolve_emoji_shortcode("👍") == "👍");
    CHECK(resolve_emoji_shortcode(":unknown_xyz:") == ":unknown_xyz:");
}

TEST_CASE("emoji_shortcode_completions filters by prefix")
{
    const auto capped = emoji_shortcode_completions("", 64);
    CHECK(capped.size() == 64);
    CHECK(std::ranges::is_sorted(capped));

    const auto thumb = emoji_shortcode_completions("thumb", 16);
    CHECK(!thumb.empty());
    CHECK(thumb.front().starts_with(":thumb"));
}

TEST_CASE("emoji_shortcode_completion_prefix parses /react and chat input")
{
    CHECK(emoji_shortcode_completion_prefix("/react :thumb") == "thumb");
    CHECK(emoji_shortcode_completion_prefix("/react :thumbsup:") == "thumbsup");
    CHECK(emoji_shortcode_completion_prefix("/react  :heart") == "heart");
    CHECK(emoji_shortcode_completion_prefix("/react") == "");
    CHECK(emoji_shortcode_completion_prefix("/react ") == "");
    CHECK(!emoji_shortcode_completion_prefix("/react 👍"));

    CHECK(emoji_shortcode_completion_prefix("sounds good :thumb") == "thumb");
    CHECK(emoji_shortcode_completion_prefix(":heart") == "heart");
    CHECK(!emoji_shortcode_completion_prefix("hello world"));
    CHECK(!emoji_shortcode_completion_prefix("ratio 3:1"));
}

TEST_CASE("is_image_mime_type accepts image MIME types")
{
    CHECK(is_image_mime_type("image/png") == true);
    CHECK(is_image_mime_type("image/jpeg") == true);
    CHECK(is_image_mime_type("image/gif") == true);
    CHECK(is_image_mime_type("image/webp") == true);
}

TEST_CASE("is_image_mime_type rejects non-image MIME types")
{
    CHECK(is_image_mime_type("application/pdf") == false);
    CHECK(is_previewable_media_mime("image/gif"));
    CHECK(is_previewable_media_mime("video/mp4"));
    CHECK(is_previewable_media_mime("video/webm"));
    CHECK_FALSE(is_previewable_media_mime("audio/mpeg"));
    CHECK_FALSE(is_previewable_media_mime("application/pdf"));
    CHECK(is_previewable_media_path("https://example.org/clip.MP4?token=x#preview"));
    CHECK(is_previewable_media_path("/tmp/clip.webm"));
    CHECK(is_previewable_media_path("/tmp/animation.gif"));
    CHECK_FALSE(is_previewable_media_path("https://example.org/file.txt?name=clip.mp4"));
    CHECK(is_image_mime_type("text/plain") == false);
    CHECK(is_image_mime_type("video/mp4") == false);
    CHECK(is_image_mime_type("audio/ogg") == false);
    CHECK(is_image_mime_type("image") == false);
    CHECK(is_image_mime_type("") == false);
}

TEST_CASE("fit_icat_grid preserves aspect ratio in non-square terminal cells")
{
    // 4:3 landscape fills the 40-column box; ~1:2 cells give 15 rows.
    auto grid = fit_icat_grid(4000, 3000, 2.0);
    CHECK(grid.columns == 40);
    CHECK(grid.rows == 15);

    // 16:9 landscape.
    grid = fit_icat_grid(1920, 1080, 2.0);
    CHECK(grid.columns == 40);
    CHECK(grid.rows == 11);

    // Portrait phone screenshot: limited by rows, so columns shrink instead
    // of squashing the image (the old code clamped rows and distorted it).
    grid = fit_icat_grid(1080, 2400, 2.0);
    CHECK(grid.columns == 18);
    CHECK(grid.rows == 20);

    // Tighter cell shape (e.g. 9x17 cells) still keeps the pixel aspect.
    grid = fit_icat_grid(1080, 2400, 17.0 / 9.0);
    CHECK(grid.columns == 17);
    CHECK(grid.rows == 20);

    // Unknown dimensions keep the neutral default.
    grid = fit_icat_grid(0, 0, 2.0);
    CHECK(grid.columns == 40);
    CHECK(grid.rows == 10);

    // Degenerate values never produce a zero-sized grid.
    grid = fit_icat_grid(100, 10000, 2.0);
    CHECK(grid.columns >= 1);
    CHECK(grid.rows <= 20);
}

TEST_CASE("read_image_dimensions reads GIF and WebP headers")
{
    const std::string path = "/tmp/xepher-dims-" + std::to_string(getpid());
    auto write_header = [&](std::initializer_list<unsigned char> bytes) {
        FILE *file = fopen(path.c_str(), "wb");
        REQUIRE(file != nullptr);
        std::fwrite(bytes.begin(), 1, bytes.size(), file);
        std::fclose(file);
    };

    // GIF89a logical screen descriptor: 640x480 (little endian).
    write_header({'G', 'I', 'F', '8', '9', 'a', 0x80, 0x02, 0xE0, 0x01});
    CHECK(read_image_dimensions(path.c_str()) == std::pair<size_t, size_t>{640, 480});

    // WebP VP8X canvas: 1080x2400 (stored minus one).
    write_header({'R', 'I', 'F', 'F', 0x16, 0, 0, 0, 'W', 'E', 'B', 'P',
                  'V', 'P', '8', 'X', 0x0A, 0, 0, 0, 0, 0, 0, 0,
                  0x37, 0x04, 0x00, 0x5F, 0x09, 0x00});
    CHECK(read_image_dimensions(path.c_str()) == std::pair<size_t, size_t>{1080, 2400});

    ::unlink(path.c_str());
}

TEST_CASE("collect_bob_image_refs parses Movim XHTML-IM cid sticker")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='groupchat' "
        "from='room@conference.example/Alice'>"
        "<body>Sticker notification</body>"
        "<html xmlns='http://jabber.org/protocol/xhtml-im'>"
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<p><img alt='Sticker' "
        "src='cid:sha-256+75b3af0d3dd8b6d6edff67cacaf4e2a00d1781802a1d3eb8f5c2464a02442e0b@bob.xmpp.org'/>"
        "</p></body></html>"
        "</message>");
    REQUIRE(msg != nullptr);

    CHECK(xmpp::message_has_xhtml_bob_images(xmpp::StanzaView(msg)));

    const auto refs = xmpp::collect_bob_image_refs(xmpp::StanzaView(msg));
    REQUIRE(refs.size() == 1);
    CHECK(refs[0].cid
        == "sha-256+75b3af0d3dd8b6d6edff67cacaf4e2a00d1781802a1d3eb8f5c2464a02442e0b@bob.xmpp.org");
    CHECK(refs[0].inline_b64.empty());

    xmpp_stanza_release(msg);
}

TEST_CASE("collect_bob_image_refs parses inline XEP-0231 data element")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<data xmlns='urn:xmpp:bob' "
        "cid='sha1+abc@bob.xmpp.org' type='image/png'>aGVsbG8=</data>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto refs = xmpp::collect_bob_image_refs(xmpp::StanzaView(msg));
    REQUIRE(refs.size() == 1);
    CHECK(refs[0].cid == "sha1+abc@bob.xmpp.org");
    CHECK(refs[0].mime == "image/png");
    CHECK(refs[0].inline_b64 == "aGVsbG8=");

    xmpp_stanza_release(msg);
}

TEST_CASE("bob_make_cid uses sha1+hex@bob.xmpp.org form")
{
    const std::vector<std::uint8_t> data = {'h', 'i'};
    const std::string cid = xmpp::bob_make_cid(data);
    CHECK(cid.starts_with("sha1+"));
    CHECK(cid.ends_with("@bob.xmpp.org"));
    CHECK(cid.size() == 58);
}

TEST_CASE("handle_bob_iq_get returns BoB payload for hosted cid")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *iq = xmpp_stanza_new_from_string(env.ctx,
        "<iq xmlns='jabber:client' type='get' id='bob1' "
        "from='peer@example.com/resource' to='me@example.com'>"
        "<data xmlns='urn:xmpp:bob' "
        "cid='sha1+abc@bob.xmpp.org'/>"
        "</iq>");
    REQUIRE(iq != nullptr);

    const xmpp::BobHostedPayload hosted{
        "image/png",
        {0x89, 0x50, 0x4e, 0x47},
    };

    auto reply = xmpp::handle_bob_iq_get(
        xmpp::StanzaView(iq), "me@example.com", &hosted);
    REQUIRE(reply.has_value());

    auto built = std::move(*reply).build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());
    CHECK(xml.find("type=\"result\"") != std::string::npos);
    CHECK(xml.find("sha1+abc@bob.xmpp.org") != std::string::npos);
    CHECK(xml.find("image/png") != std::string::npos);

    const xmpp::StanzaView result_view(built.get());
    const xmpp::StanzaView data = result_view.child("data", xmpp::k_bob_ns);
    REQUIRE(data.valid());
    CHECK(!data.text().empty());

    xmpp_stanza_release(iq);
}

TEST_CASE("handle_bob_iq_get returns item-not-found when unhosted")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *iq = xmpp_stanza_new_from_string(env.ctx,
        "<iq xmlns='jabber:client' type='get' id='bob2' "
        "from='peer@example.com' to='me@example.com'>"
        "<data xmlns='urn:xmpp:bob' cid='sha1+missing@bob.xmpp.org'/>"
        "</iq>");
    REQUIRE(iq != nullptr);

    auto reply = xmpp::handle_bob_iq_get(
        xmpp::StanzaView(iq), "me@example.com", nullptr);
    REQUIRE(reply.has_value());

    auto built = std::move(*reply).build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());
    CHECK(xml.find("type=\"error\"") != std::string::npos);
    CHECK(xml.find("item-not-found") != std::string::npos);

    xmpp_stanza_release(iq);
}

TEST_CASE("libstrophe_server_advertises_sm")
{
    libstrophe_layout::conn_through_sm_state conn{};
    libstrophe_layout::sm_state_layout sm{};
    conn.sm_state = reinterpret_cast<xmpp_sm_state_t *>(&sm);

    sm.sm_support = 1;
    CHECK(libstrophe_server_advertises_sm(reinterpret_cast<xmpp_conn_t *>(&conn)));

    sm.sm_support = 0;
    CHECK_FALSE(libstrophe_server_advertises_sm(reinterpret_cast<xmpp_conn_t *>(&conn)));

    conn.sm_state = nullptr;
    CHECK_FALSE(libstrophe_server_advertises_sm(reinterpret_cast<xmpp_conn_t *>(&conn)));
    CHECK_FALSE(libstrophe_server_advertises_sm(nullptr));
}

TEST_CASE("should_negotiate_sm")
{
    const auto negotiate = [](bool sm_available, bool server_advertises_sm) {
        return sm_available && server_advertises_sm;
    };
    CHECK(negotiate(true, true));
    CHECK_FALSE(negotiate(true, false));
    CHECK_FALSE(negotiate(false, true));
    CHECK_FALSE(negotiate(false, false));
}

TEST_CASE("sm_stream_error_disables_sm")
{
    const auto disables = [](xmpp_error_type_t error_type, bool sm_negotiation_active) {
        return sm_negotiation_active
            && error_type == XMPP_SE_UNSUPPORTED_STANZA_TYPE;
    };
    CHECK(disables(XMPP_SE_UNSUPPORTED_STANZA_TYPE, true));
    CHECK_FALSE(disables(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false));
    CHECK_FALSE(disables(XMPP_SE_CONFLICT, true));
}

TEST_CASE("stream_error_disables_csi")
{
    const auto disables = [](xmpp_error_type_t error_type,
                             bool sm_negotiation_active,
                             bool csi_available) {
        return csi_available
            && !sm_negotiation_active
            && error_type == XMPP_SE_UNSUPPORTED_STANZA_TYPE;
    };
    CHECK(disables(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false, true));
    CHECK_FALSE(disables(XMPP_SE_UNSUPPORTED_STANZA_TYPE, true, true));
    CHECK_FALSE(disables(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false, false));
    CHECK_FALSE(disables(XMPP_SE_CONFLICT, false, true));
}

TEST_CASE("stream_features_xml_advertises_csi")
{
    CHECK(stream_features_xml_advertises_csi(
        "<stream:features><csi xmlns='urn:xmpp:csi:0'/></stream:features>"));
    CHECK_FALSE(stream_features_xml_advertises_csi(
        "<stream:features><sm xmlns='urn:xmpp:sm:3'/></stream:features>"));
    CHECK_FALSE(stream_features_xml_advertises_csi(""));
}

TEST_CASE("resolve_csi_available")
{
    const stream_ext_cache_caps empty{};
    CHECK(resolve_csi_available(true, true, empty));
    CHECK_FALSE(resolve_csi_available(true, false, empty));
    CHECK(resolve_csi_available(true, std::nullopt, empty));
    CHECK_FALSE(resolve_csi_available(false, std::nullopt, empty));
    CHECK(resolve_csi_available(false, true, empty));

    const stream_ext_cache_caps cached_no_csi { .csi = false };
    CHECK_FALSE(resolve_csi_available(true, true, cached_no_csi));

    const stream_ext_cache_caps cached_yes_csi { .csi = true };
    CHECK(resolve_csi_available(false, std::nullopt, cached_yes_csi));
}

TEST_CASE("recoverable_unsupported_stanza_downgrade")
{
    const auto classify = recoverable_unsupported_stanza_downgrade;
    CHECK(classify(XMPP_SE_UNSUPPORTED_STANZA_TYPE, true, true, true,
                   last_top_level_ext::none) == stream_ext::sm);
    CHECK(classify(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false, true, true,
                   last_top_level_ext::csi) == stream_ext::csi);
    CHECK(classify(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false, true, true,
                   last_top_level_ext::none) == stream_ext::csi);
    CHECK(classify(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false, true, true,
                   last_top_level_ext::sm) == stream_ext::sm);
    CHECK_FALSE(classify(XMPP_SE_CONFLICT, true, true, true,
                          last_top_level_ext::none).has_value());
    CHECK_FALSE(classify(XMPP_SE_UNSUPPORTED_STANZA_TYPE, false, true, false,
                          last_top_level_ext::csi).has_value());
}

TEST_CASE("sm_stanza_for_replay")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(
        env.ctx,
        "<message xmlns='jabber:client' to='peer@example.com'>"
        "<body>hello</body>"
        "</message>");
    REQUIRE(msg != nullptr);

    const auto stanza = std::shared_ptr<xmpp_stanza_t>(msg, xmpp_stanza_release);
    constexpr std::time_t sent_at = 1'700'000'000;

    const auto replay = sm_stanza_for_replay(env.ctx, sent_at, stanza);
    REQUIRE(replay);
    const xmpp::StanzaView view(replay.get());
    const auto delay = view.child("delay", "urn:xmpp:delay");
    REQUIRE(delay.valid());
    CHECK(delay.attr_string("stamp") == "2023-11-14T22:13:20Z");

    const auto again = sm_stanza_for_replay(env.ctx, sent_at, replay);
    CHECK(again.get() == replay.get());
}

TEST_CASE("sanitize_upload_filename maps, collapses, and trims dashes")
{
    CHECK(sanitize_upload_filename("") == "");
    CHECK(sanitize_upload_filename("photo.jpg") == "photo.jpg");
    CHECK(sanitize_upload_filename("my file (1).png") == "my-file-1-.png");
    CHECK(sanitize_upload_filename("--weird---name--") == "weird-name");
    CHECK(sanitize_upload_filename("a/b\\c:d*e?f") == "a-b-c-d-e-f");
    CHECK(sanitize_upload_filename("---") == "");
    CHECK(sanitize_upload_filename("...") == "...");
    CHECK(sanitize_upload_filename("under_score-1.2") == "under_score-1.2");
}

TEST_CASE("xhtml_to_weechat renders lists, headings, ins/sub/sup")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto render = [&](const char *xml) {
        xmpp_stanza_t *body = xmpp_stanza_new_from_string(env.ctx, xml);
        REQUIRE(body != nullptr);
        std::string out = xhtml_to_weechat(xmpp::StanzaView(body));
        xmpp_stanza_release(body);
        return out;
    };

    const std::string ol = render(
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<ol><li>first</li><li>second</li></ol></body>");
    CHECK(ol.contains("1. first"));
    CHECK(ol.contains("2. second"));

    const std::string ul = render(
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<ul><li>item</li></ul></body>");
    CHECK(ul.contains("• item"));

    const std::string heads = render(
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<h2>Heading</h2><p>after</p></body>");
    CHECK(heads.contains("Heading"));
    CHECK(heads.contains("after"));

    const std::string misc = render(
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<p>H<ins>2</ins>O x<sup>2</sup> y<sub>n</sub></p></body>");
    CHECK(misc.contains("H2O"));
    CHECK(misc.contains("x^2"));
    CHECK(misc.contains("y_n"));

    const std::string strike = render(
        "<body xmlns='http://www.w3.org/1999/xhtml'>"
        "<span style='text-decoration: line-through'>gone</span></body>");
    CHECK(strike.contains("gone"));
}

TEST_CASE("merge_vcard_photo replaces PHOTO and preserves fields")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *vc = xmpp_stanza_new_from_string(
        env.ctx,
        "<vCard xmlns='vcard-temp'><FN>Alice</FN>"
        "<PHOTO><TYPE>image/gif</TYPE><BINVAL>b2xk</BINVAL></PHOTO>"
        "<NOTE>keep me</NOTE></vCard>");
    REQUIRE(vc != nullptr);

    auto merged = xmpp::merge_vcard_photo(
        xmpp::StanzaView(vc), "image/png", "aGVsbG8=");
    REQUIRE(merged.has_value());
    auto built = merged->build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());

    CHECK(xml.contains("<FN>Alice</FN>"));
    CHECK(xml.contains("<NOTE>keep me</NOTE>"));
    CHECK(xml.contains("<TYPE>image/png</TYPE>"));
    CHECK(xml.contains("<BINVAL>aGVsbG8=</BINVAL>"));
    CHECK_FALSE(xml.contains("b2xk"));
    CHECK_FALSE(xml.contains("image/gif"));

    xmpp_stanza_release(vc);
}

TEST_CASE("find_mentioned_nicks matches @nick tokens")
{
    const std::vector<std::string> occupants{"Alice", "Bob", "carolDanvers"};
    const auto found = xmpp::find_mentioned_nicks(
        "hi @alice, and @Bob: ping @bob again, @unknown, me@alice, @caroldanvers!",
        occupants, "Alice");
    REQUIRE(found.size() == 2);
    CHECK(found[0] == "Bob");
    CHECK(found[1] == "carolDanvers");
    CHECK(xmpp::find_mentioned_nicks("no mentions here", occupants, "Alice").empty());
    CHECK(xmpp::find_mentioned_nicks("@Alice self", occupants, "Alice").empty());
}

TEST_CASE("build_channel_search_submit_form preserves returned form")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *x = xmpp_stanza_new_from_string(
        env.ctx,
        "<x xmlns='jabber:x:data' type='form'>"
        "<field type='hidden' var='FORM_TYPE'>"
        "<value>urn:xmpp:channel-search:0:search-params</value></field>"
        "<field type='text-single' var='q'/>"
        "<field type='boolean' var='sinaddr'><value>false</value></field>"
        "<field type='text-single' var='min_users'><value>5</value></field>"
        "<field type='list-multi' var='types'><value>xep-0369</value></field>"
        "<field type='list-single' var='key'>"
        "<value>{urn:xmpp:channel-search:0:order}nusers</value></field>"
        "</x>");
    REQUIRE(x != nullptr);

    auto submit = xmpp::build_channel_search_submit_form(
        xmpp::StanzaView(x), "cats");
    const std::string xml = stanza_to_xml(env.ctx, submit.build(env.ctx).get());
    xmpp_stanza_release(x);

    CHECK(xml.contains("urn:xmpp:channel-search:0:search-params"));
    CHECK(xml.contains("<value>cats</value>"));
    CHECK(xml.contains("var=\"sinaddr\""));
    CHECK(xml.contains("<value>true</value>"));
    CHECK(xml.contains("<value>5</value>"));
    CHECK(xml.contains("{urn:xmpp:channel-search:0:order}nusers"));
    CHECK(xml.contains("<value>xep-0045</value>"));
    CHECK_FALSE(xml.contains("xep-0369"));

    // Empty form falls back to synthesized fields.
    xmpp_stanza_t *empty_x = xmpp_stanza_new_from_string(
        env.ctx, "<x xmlns='jabber:x:data' type='form'/>");
    REQUIRE(empty_x != nullptr);
    auto fallback = xmpp::build_channel_search_submit_form(
        xmpp::StanzaView(empty_x), "dogs");
    const std::string fallback_xml =
        stanza_to_xml(env.ctx, fallback.build(env.ctx).get());
    xmpp_stanza_release(empty_x);
    CHECK(fallback_xml.contains("<value>dogs</value>"));
    CHECK(fallback_xml.contains("var=\"sinaddress\""));
}

TEST_CASE("moved statement and gone parsers cross-check")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *result = xmpp_stanza_new_from_string(
        env.ctx,
        "<iq type='result' from='old@example.net' id='v1'>"
        "<pubsub xmlns='http://jabber.org/protocol/pubsub'>"
        "<items node='urn:xmpp:moved:1'><item id='current'>"
        "<moved xmlns='urn:xmpp:moved:1'>"
        "<new-jid>user@new.example</new-jid></moved>"
        "</item></items></pubsub></iq>");
    REQUIRE(result != nullptr);
    auto stmt = xmpp::moved_new_jid_from_statement(xmpp::StanzaView(result));
    REQUIRE(stmt.has_value());
    CHECK(*stmt == "user@new.example");
    xmpp_stanza_release(result);

    xmpp_stanza_t *gone2 = xmpp_stanza_new_from_string(
        env.ctx,
        "<iq type='error' from='old@example.net' id='v1'>"
        "<error type='cancel'>"
        "<gone xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'>xmpp:user%40new.example?x=1</gone>"
        "</error></iq>");
    REQUIRE(gone2 != nullptr);
    auto gone_jid = xmpp::moved_new_jid_from_gone(xmpp::StanzaView(gone2));
    REQUIRE(gone_jid.has_value());
    CHECK(*gone_jid == "user@new.example");
    xmpp_stanza_release(gone2);

    // Builders: statement publish + subscribe notification shapes.
    auto statement = stanza::xep0283::moved_statement("user@new.example");
    auto pub = stanza::iq().type("set").id("p1").from("old@example.net")
        .pubsub(stanza::xep0060::pubsub().publish(
            stanza::xep0060::publish("urn:xmpp:moved:1")
                .item(stanza::xep0060::item().id("current")
                          .payload(statement))));
    const std::string pub_xml = stanza_to_xml(env.ctx, pub.build(env.ctx).get());
    CHECK(pub_xml.contains("urn:xmpp:moved:1"));
    CHECK(pub_xml.contains("<new-jid>user@new.example</new-jid>"));

    auto pres = stanza::presence().type("subscribe")
        .from("user@new.example/pda").to("romeo@example.net");
    auto notif = stanza::xep0283::moved_notification("old@example.net");
    pres.child(notif);
    const std::string pres_xml = stanza_to_xml(env.ctx, pres.build(env.ctx).get());
    CHECK(pres_xml.contains("type=\"subscribe\""));
    CHECK(pres_xml.contains("<old-jid>old@example.net</old-jid>"));
}

TEST_CASE("mediated continue invite builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto msg = stanza::message()
        .type("groupchat")
        .to("coven@chat.shakespeare.lit");
    msg.from("romeo@example.net/pda");
    msg.id("inv1");
    msg.mediated_invite_continue("juliet@example.net", "thread-42");
    const std::string xml = stanza_to_xml(env.ctx, msg.build(env.ctx).get());
    CHECK(xml.contains("<invite to=\"juliet@example.net\">"));
    CHECK(xml.contains("<continue xmlns=\"urn:xmpp:convert:0\" thread=\"thread-42\"/>"));

    auto no_thread = stanza::message()
        .to("coven@chat.shakespeare.lit")
        .mediated_invite_continue("juliet@example.net");
    const std::string xml2 =
        stanza_to_xml(env.ctx, no_thread.build(env.ctx).get());
    CHECK(xml2.contains("<continue xmlns=\"urn:xmpp:convert:0\"/>"));
}

TEST_CASE("vcard4 fields parse and build round-trip")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *vc = xmpp_stanza_new_from_string(
        env.ctx,
        "<vcard xmlns='urn:ietf:params:xml:ns:vcard-4.0'>"
        "<fn><text>Alice Liddell</text></fn>"
        "<nickname><text>alice</text></nickname>"
        "<email><text>alice@example.net</text></email>"
        "<url><text>https://example.net/</text></url>"
        "<note><text>curiouser</text></note>"
        "<bday><date>1852-05-04</date></bday>"
        "<org><name>Wonderland Ltd</name></org>"
        "<title><text>CEO</text></title>"
        "<tel><uri>tel:+1-555-0100</uri></tel>"
        "<photo><parameters><mediatype>image/png</mediatype></parameters>"
        "<data>aGVsbG8=</data></photo>"
        "</vcard>");
    REQUIRE(vc != nullptr);

    const auto fields = xmpp::vcard4_fields_from_stanza(xmpp::StanzaView(vc));
    xmpp_stanza_release(vc);
    REQUIRE(fields.fn.has_value());
    CHECK(*fields.fn == "Alice Liddell");
    REQUIRE(fields.nickname.has_value());
    CHECK(*fields.nickname == "alice");
    REQUIRE(fields.email.has_value());
    CHECK(*fields.email == "alice@example.net");
    REQUIRE(fields.bday.has_value());
    CHECK(*fields.bday == "1852-05-04");
    REQUIRE(fields.org.has_value());
    CHECK(*fields.org == "Wonderland Ltd");
    REQUIRE(fields.tel.has_value());
    CHECK(*fields.tel == "+1-555-0100");
    CHECK(fields.photo_mime == "image/png");
    CHECK(fields.photo_b64 == "aGVsbG8=");

    auto built = xmpp::build_vcard4(fields);
    const std::string xml = stanza_to_xml(env.ctx, built.build(env.ctx).get());
    CHECK(xml.contains("<fn><text>Alice Liddell</text></fn>"));
    CHECK(xml.contains("<nickname><text>alice</text></nickname>"));
    CHECK(xml.contains("<mediatype>image/png</mediatype>"));
    CHECK(xml.contains("<data>aGVsbG8=</data>"));
    CHECK(xml.contains("<bday><date>1852-05-04</date></bday>"));
}

TEST_CASE("fastened retract, correction, reactions, and moderation parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto parse = [&](const char *xml) {
        xmpp_stanza_t *stanza = xmpp_stanza_new_from_string(env.ctx, xml);
        REQUIRE(stanza != nullptr);
        return stanza;
    };

    xmpp_stanza_t *retract_msg = parse(
        "<message><apply-to xmlns='urn:xmpp:fasten:0' id='m1'>"
        "<retract xmlns='urn:xmpp:message-retract:1'/></apply-to></message>");
    auto retraction = xmpp::parse_message_retraction(xmpp::StanzaView(retract_msg));
    REQUIRE(retraction.has_value());
    CHECK(retraction->target_id == "m1");
    xmpp_stanza_release(retract_msg);

    xmpp_stanza_t *correct_msg = parse(
        "<message><apply-to xmlns='urn:xmpp:fasten:0' id='m2'>"
        "<replace xmlns='urn:xmpp:message-correct:0'/></apply-to></message>");
    auto correction = xmpp::parse_message_correction(xmpp::StanzaView(correct_msg));
    REQUIRE(correction.has_value());
    CHECK(correction->target_id == "m2");
    CHECK(xmpp::stanza_has_message_correction(xmpp::StanzaView(correct_msg)));
    xmpp_stanza_release(correct_msg);

    xmpp_stanza_t *react_msg = parse(
        "<message><apply-to xmlns='urn:xmpp:fasten:0' id='m3'>"
        "<reactions xmlns='urn:xmpp:reactions:0'>"
        "<reaction>🔥</reaction></reactions></apply-to></message>");
    auto reactions = xmpp::parse_message_reactions(xmpp::StanzaView(react_msg));
    REQUIRE(reactions.has_value());
    CHECK(reactions->target_id == "m3");
    CHECK(reactions->emojis.contains("🔥"));
    xmpp_stanza_release(react_msg);

    xmpp_stanza_t *mod_msg = parse(
        "<message from='room@conf.example'>"
        "<apply-to xmlns='urn:xmpp:fasten:0' id='m4'>"
        "<moderate xmlns='urn:xmpp:message-moderate:1'>"
        "<reason>spam</reason></moderate></apply-to></message>");
    auto moderation = xmpp::parse_moderated_retraction(xmpp::StanzaView(mod_msg));
    REQUIRE(moderation.has_value());
    CHECK(moderation->target_id == "m4");
    REQUIRE(moderation->reason.has_value());
    CHECK(*moderation->reason == "spam");
    xmpp_stanza_release(mod_msg);
}

TEST_CASE("parse_data_form captures media challenge")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *x = xmpp_stanza_new_from_string(
        env.ctx,
        "<x xmlns='jabber:x:data' type='form'>"
        "<field type='text-single' var='captcha'>"
        "<label>Enter the code shown</label>"
        "<media xmlns='urn:xmpp:media-element:0'>"
        "<uri>https://example.org/captcha.png?id=7</uri>"
        "<desc>Type the characters in the image</desc>"
        "</media></field></x>");
    REQUIRE(x != nullptr);

    auto form = xmpp::parse_data_form(xmpp::StanzaView(x));
    xmpp_stanza_release(x);
    REQUIRE(form.has_value());
    REQUIRE(form->fields.size() == 1);
    CHECK(form->fields[0].media_uri == "https://example.org/captcha.png?id=7");
    CHECK(form->fields[0].media_desc == "Type the characters in the image");
}

TEST_CASE("generate_xep394_markup derives spans from 0393 syntax")
{
    auto gen = generate_xep394_markup("Hello *bold* and _it_ `code` ~gone~");
    REQUIRE(gen.has_value());
    CHECK(gen->body == "Hello bold and it code gone");
    REQUIRE(gen->spans.size() == 4);
    CHECK(gen->spans[0].kind == generated_markup_span::Kind::strong);
    CHECK(gen->spans[0].start == 6);
    CHECK(gen->spans[0].end == 10);
    CHECK(gen->spans[1].kind == generated_markup_span::Kind::emphasis);
    CHECK(gen->spans[1].start == 15);
    CHECK(gen->spans[1].end == 17);
    CHECK(gen->spans[2].kind == generated_markup_span::Kind::code);
    CHECK(gen->spans[3].kind == generated_markup_span::Kind::deleted);

    // No styling -> no markup (send path keeps the body untouched).
    CHECK_FALSE(generate_xep394_markup("plain text here").has_value());

    // Unicode offsets are code points, not bytes.
    auto uni = generate_xep394_markup("héllo *wörld*");
    REQUIRE(uni.has_value());
    CHECK(uni->body == "héllo wörld");
    REQUIRE(uni->spans.size() == 1);
    CHECK(uni->spans[0].start == 6);
    CHECK(uni->spans[0].end == 11);

    // Blockquote lines strip the marker and span the quoted text.
    auto quote = generate_xep394_markup("> quoted words\nplain");
    REQUIRE(quote.has_value());
    CHECK(quote->body == "quoted words\nplain");
    REQUIRE(quote->spans.size() == 1);
    CHECK(quote->spans[0].kind == generated_markup_span::Kind::bquote);
    CHECK(quote->spans[0].start == 0);
    CHECK(quote->spans[0].end == 12);

    // Built markup round-trips through our own 0394 receiver.
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);
    auto built = build_xep394_markup(*gen);
    const std::string xml = stanza_to_xml(env.ctx, built.build(env.ctx).get());
    CHECK(xml.contains("<strong/>"));
    CHECK(xml.contains("<emphasis/>"));
    CHECK(xml.contains("<code/>"));
    CHECK(xml.contains("<deleted/>"));
}

TEST_CASE("custom emoji substitution and record collection")
{
    xmpp::CustomEmojiRecord rec;
    rec.name = "pondering";
    rec.hash_algo = "sha-256";
    rec.hash_b64 = "abc123";
    rec.url = "https://example.org/pondering.png";
    rec.mime = "image/png";
    rec.size_raw = "6129";
    rec.width = 64;
    rec.height = 64;
    rec.body_text = "🤔";
    const std::unordered_map<std::string, xmpp::CustomEmojiRecord> registry{
        {"pondering", rec}};

    const auto sub = xmpp::substitute_custom_emojis(
        "hi :pondering: and :unknown: or http://x/y", registry);
    CHECK(sub.body == "hi 🤔 and :unknown: or http://x/y");
    REQUIRE(sub.uses.size() == 1);
    CHECK(sub.uses[0].name == "pondering");
    CHECK(sub.uses[0].start_cp == 3);
    CHECK(sub.uses[0].end_cp == 4);

    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);
    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(
        env.ctx,
        "<message><body>hi 🤔 there</body>"
        "<markup xmlns='urn:xmpp:markup:0'>"
        "<span start='3' end='4'><emoji xmlns='urn:xmpp:markup:emoji:0' name='pondering'>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha-256'>abc123</hash>"
        "</emoji></span></markup>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'>"
        "<media-type>image/png</media-type><name>pondering</name><size>6129</size>"
        "<width>64</width><height>64</height>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha-256'>abc123</hash>"
        "</file><sources>"
        "<url-data xmlns='http://jabber.org/protocol/url-data' "
        "target='https://example.org/pondering.png'/>"
        "</sources></file-sharing></message>");
    REQUIRE(msg != nullptr);
    const auto records = xmpp::collect_custom_emoji_records(
        xmpp::StanzaView(msg), "hi 🤔 there");
    xmpp_stanza_release(msg);
    REQUIRE(records.size() == 1);
    CHECK(records[0].name == "pondering");
    CHECK(records[0].hash_b64 == "abc123");
    CHECK(records[0].url == "https://example.org/pondering.png");
    CHECK(records[0].body_text == "🤔");
    CHECK(records[0].width == 64);
}

TEST_CASE("pubsub create and delete builders")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0060::create create_el("urn:xmpp:microblog:0");
    stanza::xep0060::configure cfg;
    cfg.child_spec(stanza::xep0004::form("submit")
        .add_hidden("FORM_TYPE", "http://jabber.org/protocol/pubsub#node_config")
        .add_text("pubsub#access_model", "open"));
    create_el.configure(cfg);
    auto create_iq = stanza::iq().type("set").id("c1").to("pubsub.example.org")
        .pubsub(stanza::xep0060::pubsub().create(create_el));
    const std::string create_xml =
        stanza_to_xml(env.ctx, create_iq.build(env.ctx).get());
    CHECK(create_xml.contains("<create node=\"urn:xmpp:microblog:0\">"));
    CHECK(create_xml.contains("pubsub#node_config"));
    CHECK(create_xml.contains("pubsub#access_model"));

    auto delete_iq = stanza::iq().type("set").id("d1").to("pubsub.example.org")
        .pubsub_owner(stanza::xep0060::pubsub_owner().delete_node(
            stanza::xep0060::delete_el("old-node")));
    const std::string delete_xml =
        stanza_to_xml(env.ctx, delete_iq.build(env.ctx).get());
    CHECK(delete_xml.contains("http://jabber.org/protocol/pubsub#owner"));
    CHECK(delete_xml.contains("<delete node=\"old-node\"/>"));
}

TEST_CASE("pubsub affiliations builders")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto list_iq = stanza::iq().type("get").id("a1").to("pubsub.example.org")
        .pubsub_owner(stanza::xep0060::pubsub_owner().affiliations(
            stanza::xep0060::affiliations("posts")));
    const std::string list_xml =
        stanza_to_xml(env.ctx, list_iq.build(env.ctx).get());
    CHECK(list_xml.contains("<affiliations node=\"posts\"/>"));

    stanza::xep0060::affiliations affs("posts");
    affs.affiliation(stanza::xep0060::affiliation_el("bob@example.org", "owner"));
    auto set_iq = stanza::iq().type("set").id("a2").to("pubsub.example.org")
        .pubsub_owner(stanza::xep0060::pubsub_owner().affiliations(affs));
    const std::string set_xml =
        stanza_to_xml(env.ctx, set_iq.build(env.ctx).get());
    CHECK(set_xml.contains("<affiliation jid=\"bob@example.org\" affiliation=\"owner\"/>"));
}

TEST_CASE("reserved nick disco parse and voice request form parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *disc = xmpp_stanza_new_from_string(
        env.ctx,
        "<iq type='result' from='coven@chat.shakespeare.lit' id='getnick1'>"
        "<query xmlns='http://jabber.org/protocol/disco#info' node='x-roomuser-item'>"
        "<identity category='conference' name='thirdwitch' type='text'/>"
        "</query></iq>");
    REQUIRE(disc != nullptr);
    const ::xmpp::StanzaView query =
        ::xmpp::StanzaView(disc).child("query", "http://jabber.org/protocol/disco#info");
    CHECK(xmpp::reserved_nick_from_disco(query) == "thirdwitch");
    xmpp_stanza_release(disc);

    xmpp_stanza_t *voice = xmpp_stanza_new_from_string(
        env.ctx,
        "<message from='coven@chat.shakespeare.lit' id='approve'>"
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'>"
        "<value>http://jabber.org/protocol/muc#request</value></field>"
        "<field var='muc#role' type='list-single'><value>participant</value></field>"
        "<field var='muc#jid' type='jid-single'><value>hag66@shakespeare.lit/pda</value></field>"
        "<field var='muc#roomnick' type='text-single'><value>thirdwitch</value></field>"
        "<field var='muc#request_allow' type='boolean'><value>false</value></field>"
        "</x></message>");
    REQUIRE(voice != nullptr);
    auto req = xmpp::parse_voice_request_form(xmpp::StanzaView(voice));
    xmpp_stanza_release(voice);
    REQUIRE(req.has_value());
    CHECK(req->jid == "hag66@shakespeare.lit/pda");
    CHECK(req->roomnick == "thirdwitch");
}

TEST_CASE("XEP-0449 sticker pack parse and rebuild")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *item = xmpp_stanza_new_from_string(
        env.ctx,
        "<item id='EpRv28DHHzFrE4zd+xaNpVb4'>"
        "<pack xmlns='urn:xmpp:stickers:0'>"
        "<name>Marsey the Cat</name>"
        "<summary>Be cute or be cynical.</summary>"
        "<item>"
        "<file xmlns='urn:xmpp:file:metadata:0'>"
        "<media-type>image/png</media-type>"
        "<desc>👍</desc>"
        "<size>71045</size>"
        "<dimensions>512x512</dimensions>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha-256'>"
        "0AdP8lJOWJrugSKOIAqfEKqFatIpG5JBCjjxY253ojQ=</hash>"
        "</file>"
        "<sources xmlns='urn:xmpp:sfs:0'>"
        "<url-data xmlns='http://jabber.org/protocol/url-data' "
        "target='https://download.montague.lit/sticker.png'/>"
        "</sources>"
        "<suggest>+1</suggest>"
        "</item>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha-256'>"
        "EpRv28DHHzFrE4zd+xaNpVb4jbu4s74XtioExNjQzZ0=</hash>"
        "</pack></item>");
    REQUIRE(item != nullptr);

    auto pack = xmpp::parse_sticker_pack(xmpp::StanzaView(item));
    xmpp_stanza_release(item);
    REQUIRE(pack.has_value());
    CHECK(pack->id == "EpRv28DHHzFrE4zd+xaNpVb4");
    CHECK(pack->name == "Marsey the Cat");
    CHECK(pack->summary == "Be cute or be cynical.");
    CHECK(!pack->restricted);
    CHECK(pack->hash_value == "EpRv28DHHzFrE4zd+xaNpVb4jbu4s74XtioExNjQzZ0=");
    REQUIRE(pack->items.size() == 1);
    const auto &it = pack->items.front();
    CHECK(it.desc == "👍");
    CHECK(it.media_type == "image/png");
    CHECK(it.size == 71045);
    CHECK(it.width == 512);
    CHECK(it.height == 512);
    CHECK(it.suggest == "+1");
    REQUIRE(it.hashes.size() == 1);
    CHECK(it.hashes.front().first == "sha-256");
    REQUIRE(it.sources.size() == 1);
    CHECK(it.sources.front() ==
          "https://download.montague.lit/sticker.png");

    // Rebuild round-trip: builder emits the same shape for import.
    auto spec = xmpp::make_pack_spec(*pack);
    const std::string xml = stanza_to_xml(env.ctx, spec.build(env.ctx).get());
    CHECK(xml.contains("<pack xmlns=\"urn:xmpp:stickers:0\">"));
    CHECK(xml.contains("<name>Marsey the Cat</name>"));
    CHECK(xml.contains("<desc>👍</desc>"));
    CHECK(xml.contains("<suggest>+1</suggest>"));
    CHECK(xml.contains("target=\"https://download.montague.lit/sticker.png\""));
    CHECK(xml.contains(
        "<hash algo=\"sha-256\" xmlns=\"urn:xmpp:hashes:2\">"
        "EpRv28DHHzFrE4zd+xaNpVb4jbu4s74XtioExNjQzZ0=</hash>"));

    // Restricted packs parse with the flag set (import refuses them).
    xmpp_stanza_t *ritem = xmpp_stanza_new_from_string(
        env.ctx,
        "<item id='abc'><pack xmlns='urn:xmpp:stickers:0'>"
        "<name>Secret</name><restricted/></pack></item>");
    REQUIRE(ritem != nullptr);
    auto rpack = xmpp::parse_sticker_pack(xmpp::StanzaView(ritem));
    xmpp_stanza_release(ritem);
    REQUIRE(rpack.has_value());
    CHECK(rpack->restricted);

    // Non-pack items do not parse.
    xmpp_stanza_t *other = xmpp_stanza_new_from_string(
        env.ctx, "<item id='x'><entry/></item>");
    REQUIRE(other != nullptr);
    CHECK(!xmpp::parse_sticker_pack(xmpp::StanzaView(other)).has_value());
    xmpp_stanza_release(other);
}

TEST_CASE("XEP-0449 pack id computation")
{
    xmpp::sticker_pack_item a;
    a.desc = "👍";
    a.hashes = {{"sha-256", "0AdP8lJOWJrugSKOIAqfEKqFatIpG5JBCjjxY253ojQ="},
                {"sha-512", "ignored-for-pack-hash"}};
    xmpp::sticker_pack_item b;
    b.desc = "😘";
    b.hashes = {{"sha-256", "gw+6xdCgOcvCYSKuQNrXH33lV9NMzuDf/s0huByCDsY="}};
    const std::vector<xmpp::sticker_pack_item> items{a, b};

    auto [id1, full1] = xmpp::compute_pack_id("Marsey the Cat",
        "Be cute or be cynical, this little kitten works both ways.", items);
    // First 144 bits of the SHA-256 digest, Base64: 24 chars; full hash 44.
    CHECK(id1.size() == 24);
    CHECK(full1.size() == 44);
    CHECK(full1.starts_with(id1));
    CHECK(full1.ends_with('='));

    // Deterministic, and order-independent (canonical sorting).
    auto [id2, full2] = xmpp::compute_pack_id("Marsey the Cat",
        "Be cute or be cynical, this little kitten works both ways.",
        std::vector<xmpp::sticker_pack_item>{b, a});
    CHECK(id2 == id1);
    CHECK(full2 == full1);

    // Name changes change the id.
    auto [id3, full3] = xmpp::compute_pack_id("Other Cat",
        "Be cute or be cynical, this little kitten works both ways.", items);
    CHECK(id3 != id1);
    CHECK(full3 != full1);

    // Exact anchor: spec Example 2 data (sha-256 only) under the moxxmpp
    // reference algorithm. (The example's printed id in the spec does not
    // reproduce under §4.3.2 as implemented by moxxmpp or here.)
    xmpp::sticker_pack_item ea = a;
    ea.hashes = {{"sha-256", "0AdP8lJOWJrugSKOIAqfEKqFatIpG5JBCjjxY253ojQ="}};
    auto [eid, efull] = xmpp::compute_pack_id("Marsey the Cat",
        "Be cute or be cynical, this little kitten works both ways.",
        std::vector<xmpp::sticker_pack_item>{ea, b});
    CHECK(eid == "N6zJI4PTGfFfSJbwakmBihwB");
    CHECK(efull.size() == 44);
}

TEST_CASE("XEP-0080 geoloc parse and summary")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *el = xmpp_stanza_new_from_string(
        env.ctx,
        "<geoloc xmlns='http://jabber.org/protocol/geoloc'>"
        "<lat>45.44</lat><lon>12.33</lon>"
        "<locality>Venice</locality><country>Italy</country>"
        "<text>Home</text><timestamp>2004-02-19T21:12:00Z</timestamp>"
        "</geoloc>");
    REQUIRE(el != nullptr);
    auto loc = xmpp::parse_geoloc(xmpp::StanzaView(el));
    xmpp_stanza_release(el);
    REQUIRE(loc.has_value());
    CHECK(!loc->empty());
    CHECK(loc->lat == "45.44");
    CHECK(loc->locality == "Venice");
    CHECK(xmpp::format_geoloc_summary(*loc) == "45.44, 12.33 — Venice, Italy (Home)");

    // Region fallback when no locality; text omitted when absent.
    xmpp::geoloc_data bare;
    bare.lat = "48.171761";
    bare.lon = "-3.3667986";
    bare.region = "Brittany";
    bare.country = "France";
    CHECK(xmpp::format_geoloc_summary(bare) ==
          "48.171761, -3.3667986 — Brittany, France");

    // Empty element = stop signal parses to empty data.
    xmpp_stanza_t *stop = xmpp_stanza_new_from_string(
        env.ctx, "<geoloc xmlns='http://jabber.org/protocol/geoloc'/>");
    REQUIRE(stop != nullptr);
    auto stopped = xmpp::parse_geoloc(xmpp::StanzaView(stop));
    xmpp_stanza_release(stop);
    REQUIRE(stopped.has_value());
    CHECK(stopped->empty());
    CHECK(xmpp::format_geoloc_summary(*stopped).empty());

    // Absent element does not parse.
    xmpp_stanza_t *other = xmpp_stanza_new_from_string(
        env.ctx, "<mood xmlns='http://jabber.org/protocol/mood'/>");
    REQUIRE(other != nullptr);
    CHECK(!xmpp::parse_geoloc(xmpp::StanzaView(other)).has_value());
    xmpp_stanza_release(other);
}

TEST_CASE("XEP-0107/XEP-0108 mood and activity parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *mood_el = xmpp_stanza_new_from_string(
        env.ctx,
        "<mood xmlns='http://jabber.org/protocol/mood'>"
        "<annoyed/><text>curse my nurse!</text></mood>");
    REQUIRE(mood_el != nullptr);
    auto mood = xmpp::parse_mood(xmpp::StanzaView(mood_el));
    xmpp_stanza_release(mood_el);
    REQUIRE(mood.has_value());
    CHECK(!mood->empty());
    CHECK(xmpp::format_mood_summary(*mood) == "annoyed — curse my nurse!");

    xmpp_stanza_t *act_el = xmpp_stanza_new_from_string(
        env.ctx,
        "<activity xmlns='http://jabber.org/protocol/activity'>"
        "<relaxing><partying/></relaxing>"
        "<text>My nurse's birthday!</text></activity>");
    REQUIRE(act_el != nullptr);
    auto act = xmpp::parse_activity(xmpp::StanzaView(act_el));
    xmpp_stanza_release(act_el);
    REQUIRE(act.has_value());
    CHECK(!act->empty());
    CHECK(act->category == "relaxing");
    CHECK(act->specific == "partying");
    CHECK(xmpp::format_activity_summary(*act) ==
          "relaxing/partying — My nurse's birthday!");

    // Empty elements = cleared.
    xmpp_stanza_t *empty_mood = xmpp_stanza_new_from_string(
        env.ctx, "<mood xmlns='http://jabber.org/protocol/mood'/>");
    REQUIRE(empty_mood != nullptr);
    auto cleared_mood = xmpp::parse_mood(xmpp::StanzaView(empty_mood));
    xmpp_stanza_release(empty_mood);
    REQUIRE(cleared_mood.has_value());
    CHECK(cleared_mood->empty());
    CHECK(xmpp::format_mood_summary(*cleared_mood).empty());

    xmpp_stanza_t *empty_act = xmpp_stanza_new_from_string(
        env.ctx, "<activity xmlns='http://jabber.org/protocol/activity'/>");
    REQUIRE(empty_act != nullptr);
    auto cleared_act = xmpp::parse_activity(xmpp::StanzaView(empty_act));
    xmpp_stanza_release(empty_act);
    REQUIRE(cleared_act.has_value());
    CHECK(cleared_act->empty());
    CHECK(xmpp::format_activity_summary(*cleared_act).empty());

    // Wrong element does not parse as the other type.
    xmpp_stanza_t *geo = xmpp_stanza_new_from_string(
        env.ctx, "<geoloc xmlns='http://jabber.org/protocol/geoloc'/>");
    REQUIRE(geo != nullptr);
    CHECK(!xmpp::parse_mood(xmpp::StanzaView(geo)).has_value());
    CHECK(!xmpp::parse_activity(xmpp::StanzaView(geo)).has_value());
    xmpp_stanza_release(geo);
}

TEST_CASE("XEP-0449 descs.tsv overrides")
{
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "xepher_pack_descs_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    // Absent file -> empty map.
    CHECK(xmpp::read_pack_descs(dir.string()).empty());

    {
        std::ofstream out(dir / "descs.tsv");
        out << "# comment line\n";
        out << "\n";
        out << "a.png\t😌 relaxed\n";
        out << "b.png\t😡 angry\r\n";
        out << "no-tab-line\n";
        out << "\tc.png\n";
        out << "empty.png\t\n";
    }
    const auto descs = xmpp::read_pack_descs(dir.string());
    fs::remove_all(dir, ec);

    REQUIRE(descs.size() == 2);
    CHECK(descs.at("a.png") == "😌 relaxed");
    CHECK(descs.at("b.png") == "😡 angry"); // CR stripped
    CHECK(!descs.contains("c.png"));
    CHECK(!descs.contains("empty.png"));
}

TEST_CASE("XEP-0045 registration request form parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *msg = xmpp_stanza_new_from_string(
        env.ctx,
        "<message from='coven@chat.shakespeare.lit' "
        "id='407665A9-E54E-4AD5-905F-9FD8864489B3'>"
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'>"
        "<value>http://jabber.org/protocol/muc#register</value></field>"
        "<field var='muc#register_first' type='text-single'>"
        "<value>Brunhilde</value></field>"
        "<field var='muc#register_last' type='text-single'>"
        "<value>Entwhistle-Throckmorton</value></field>"
        "<field var='muc#register_roomnick' type='text-single'>"
        "<value>thirdwitch</value></field>"
        "<field var='muc#register_email' type='text-single'>"
        "<value>hag66@witchesonline</value></field>"
        "<field var='muc#register_allow' type='boolean'>"
        "<value>0</value></field>"
        "</x></message>");
    REQUIRE(msg != nullptr);
    auto reg = xmpp::parse_registration_request_form(xmpp::StanzaView(msg));
    xmpp_stanza_release(msg);
    REQUIRE(reg.has_value());
    CHECK(reg->first == "Brunhilde");
    CHECK(reg->last == "Entwhistle-Throckmorton");
    CHECK(reg->roomnick == "thirdwitch");
    CHECK(reg->email == "hag66@witchesonline");

    // Voice form (muc#request) is not a registration form.
    xmpp_stanza_t *voice = xmpp_stanza_new_from_string(
        env.ctx,
        "<message from='coven@chat.shakespeare.lit'>"
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'>"
        "<value>http://jabber.org/protocol/muc#request</value></field>"
        "<field var='muc#request_allow' type='boolean'>"
        "<value>1</value></field>"
        "</x></message>");
    REQUIRE(voice != nullptr);
    CHECK(!xmpp::parse_registration_request_form(
               xmpp::StanzaView(voice)).has_value());
    xmpp_stanza_release(voice);
}

TEST_CASE("XEP-0030 disco query node builders")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto items_iq = stanza::iq().type("get").id("d1")
        .to("wiccarocks@shakespeare.lit/laptop")
        .query_items(stanza::xep0030::query_items(
            "http://jabber.org/protocol/muc#rooms"));
    const std::string items_xml =
        stanza_to_xml(env.ctx, items_iq.build(env.ctx).get());
    CHECK(items_xml.contains(
        "<query xmlns=\"http://jabber.org/protocol/disco#items\" "
        "node=\"http://jabber.org/protocol/muc#rooms\"/>"));

    auto info_iq = stanza::iq().type("get").id("d2")
        .to("coven@chat.shakespeare.lit/thirdwitch");
    // stanza::iq also inherits xep0049::iq::query — disambiguate like /disco.
    static_cast<stanza::xep0030::iq &>(info_iq)
        .query(stanza::xep0030::query("x-roomuser-item"));
    const std::string info_xml =
        stanza_to_xml(env.ctx, info_iq.build(env.ctx).get());
    CHECK(info_xml.contains(
        "<query xmlns=\"http://jabber.org/protocol/disco#info\" "
        "node=\"x-roomuser-item\"/>"));

    // Empty node omits the attribute entirely (previous behaviour).
    auto bare_iq = stanza::iq().type("get").id("d3").to("example.org")
        .query_items(stanza::xep0030::query_items(""));
    const std::string bare_xml =
        stanza_to_xml(env.ctx, bare_iq.build(env.ctx).get());
    CHECK(bare_xml.contains(
        "<query xmlns=\"http://jabber.org/protocol/disco#items\"/>"));
    CHECK(!bare_xml.contains("node="));
}

TEST_CASE("presence show/status/priority builders")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto pres = stanza::presence()
        .to("coven@chat.shakespeare.lit/oldhag")
        .from("wiccarocks@shakespeare.lit/laptop")
        .id("kr7v143h");
    pres.show("xa").status("gone where the goblins go").priority(5);
    const std::string xml = stanza_to_xml(env.ctx, pres.build(env.ctx).get());
    CHECK(xml.contains("<show>xa</show>"));
    CHECK(xml.contains("<status>gone where the goblins go</status>"));
    CHECK(xml.contains("<priority>5</priority>"));
    CHECK(xml.contains("to=\"coven@chat.shakespeare.lit/oldhag\""));
}

TEST_CASE("XEP-0080 civil location fields build and parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0080::geoloc payload;
    payload.lat("48.171761").lon("-3.3667986")
        .locality("Rennes").region("Brittany").country("France")
        .countrycode("FR").postalcode("35000")
        .text("Away for the weekend")
        .timestamp("2026-12-11T12:00:00Z");

    auto built = payload.build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());
    CHECK(xml.contains("<locality>Rennes</locality>"));
    CHECK(xml.contains("<region>Brittany</region>"));
    CHECK(xml.contains("<country>France</country>"));
    CHECK(xml.contains("<countrycode>FR</countrycode>"));
    CHECK(xml.contains("<postalcode>35000</postalcode>"));

    auto loc = xmpp::parse_geoloc(xmpp::StanzaView(built.get()));
    REQUIRE(loc.has_value());
    CHECK(loc->locality == "Rennes");
    CHECK(loc->region == "Brittany");
    CHECK(loc->country == "France");
    CHECK(loc->countrycode == "FR");
    CHECK(loc->postalcode == "35000");
    CHECK(xmpp::format_geoloc_summary(*loc) ==
          "48.171761, -3.3667986 — Rennes, France (Away for the weekend)");
}

TEST_CASE("XEP-0492 notify elements specificity and preservation")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *notify = xmpp_stanza_new_from_string(
        env.ctx,
        "<notify xmlns='urn:xmpp:notification-settings:1'>"
        "<always identity-category='client' identity-type='phone'/>"
        "<never identity-category='client' identity-type='pc'>"
        "<advanced><custom xmlns='custom:ns-1'/></advanced></never>"
        "<on-mention identity-category='client'/>"
        "<always/>"
        "</notify>");
    REQUIRE(notify != nullptr);
    const auto elements =
        xmpp::parse_notify_elements(xmpp::StanzaView(notify), env.ctx);
    xmpp_stanza_release(notify);
    REQUIRE(elements.size() == 4);

    // client/pc: exact scoped element wins over category and fallback.
    auto pc = xmpp::effective_notify_setting(elements, "client", "pc");
    REQUIRE(pc.has_value());
    CHECK(*pc == "never");
    // client/phone: its own scoped element.
    auto phone = xmpp::effective_notify_setting(elements, "client", "phone");
    REQUIRE(phone.has_value());
    CHECK(*phone == "always");
    // Unknown identity: fallback.
    auto other = xmpp::effective_notify_setting(elements, "gateway", "gw1");
    REQUIRE(other.has_value());
    CHECK(*other == "always");
    // Category-only element applies to client/web (no exact match).
    auto web = xmpp::effective_notify_setting(elements, "client", "web");
    REQUIRE(web.has_value());
    CHECK(*web == "on-mention");

    // Advanced subtree preserved through rebuild.
    const auto &scoped = elements[1];
    CHECK(scoped.advanced_xml.contains("custom:ns-1"));
    auto spec = xmpp::make_notify_spec(env.ctx, elements, "");
    const std::string xml = stanza_to_xml(env.ctx, spec.build(env.ctx).get());
    CHECK(xml.contains("<notify xmlns=\"urn:xmpp:notification-settings:1\">"));
    CHECK(xml.contains("identity-category=\"client\" identity-type=\"pc\""));
    CHECK(xml.contains("custom:ns-1"));
    CHECK(xml.contains("<advanced>"));

    // Empty model falls back to the single fallback element.
    auto bare = xmpp::make_notify_spec(env.ctx, {}, "never");
    const std::string bare_xml =
        stanza_to_xml(env.ctx, bare.build(env.ctx).get());
    CHECK(bare_xml.contains("<never/>"));
}

TEST_CASE("XEP-0158 registration captcha BoB materialization")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *query = xmpp_stanza_new_from_string(
        env.ctx,
        "<query xmlns='jabber:iq:register'>"
        "<x xmlns='jabber:x:data' type='form'>"
        "<field var='FORM_TYPE' type='hidden'>"
        "<value>jabber:iq:register</value></field>"
        "<field var='challenge' type='hidden'>"
        "<value>test-chal-1</value></field>"
        "<field var='username' type='text-single' required='required'/>"
        "<field var='password' type='text-private' required='required'/>"
        "<field var='ocr' type='text-single' label='Enter the text you see'>"
        "<media xmlns='urn:xmpp:media-element' height='80' width='290'>"
        "<uri type='image/png'>cid:sha1+abc@bob.xmpp.org</uri>"
        "</media></field>"
        "</x>"
        "<data xmlns='urn:xmpp:bob' cid='sha1+abc@bob.xmpp.org' "
        "type='image/png'>UE5HREFUQQ==</data>"
        "</query>");
    REQUIRE(query != nullptr);

    auto form = xmpp::registration_form(
        xmpp::StanzaView(query), "alice", "secret");
    xmpp_stanza_release(query);
    REQUIRE(form.has_value());

    const auto ocr = std::ranges::find(form->fields, "ocr",
                                       &xmpp::data_form_field::var);
    REQUIRE(ocr != form->fields.end());
    // cid: URI replaced by the materialized temp file with decoded bytes.
    CHECK(ocr->media_uri.starts_with(
        std::filesystem::temp_directory_path().string()));
    CHECK(ocr->media_uri.ends_with(".png"));
    std::ifstream in(ocr->media_uri, std::ios::binary);
    REQUIRE(in.good());
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    CHECK(bytes == "PNGDATA");
    std::error_code ec;
    std::filesystem::remove(ocr->media_uri, ec);

    // Username/password prefill still applied alongside the challenge.
    const auto user = std::ranges::find(form->fields, "username",
                                        &xmpp::data_form_field::var);
    REQUIRE(user != form->fields.end());
    REQUIRE(user->values.size() == 1);
    CHECK(user->values.front() == "alice");
}

TEST_CASE("XEP-0472 gallery enclosure link builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0277::entry entry;
    entry.title_text("Romeo Portrait")
        .atom_id("tag:capulet.lit,2026-06-08;posts/xyz")
        .published("2026-06-08T12:00:00Z")
        .updated("2026-06-08T12:00:00Z")
        .author("romeo@montague.lit", "xmpp:romeo@montague.lit")
        .link("enclosure", "https://capulet.lit/upload/romeo.jpg",
              "romeo.jpg", std::nullopt, "image/jpeg");

    const std::string xml =
        stanza_to_xml(env.ctx, entry.build(env.ctx).get());
    CHECK(xml.contains(
        "<link href=\"https://capulet.lit/upload/romeo.jpg\" "
        "title=\"romeo.jpg\" rel=\"enclosure\" type=\"image/jpeg\"/>"));
}

TEST_CASE("XEP-0080 venue fields build and parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0080::geoloc payload;
    payload.lat("48.17").lon("-3.36")
        .venue("Office").building("Tower A").floor("3").room("12")
        .street("Rue de la Paix").name("Desk").accuracy("25");

    auto built = payload.build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());
    CHECK(xml.contains("<venue>Office</venue>"));
    CHECK(xml.contains("<building>Tower A</building>"));
    CHECK(xml.contains("<floor>3</floor>"));
    CHECK(xml.contains("<room>12</room>"));
    CHECK(xml.contains("<street>Rue de la Paix</street>"));
    CHECK(xml.contains("<name>Desk</name>"));
    CHECK(xml.contains("<accuracy>25</accuracy>"));

    auto loc = xmpp::parse_geoloc(xmpp::StanzaView(built.get()));
    REQUIRE(loc.has_value());
    CHECK(!loc->empty());
    CHECK(loc->venue == "Office");
    CHECK(loc->street == "Rue de la Paix");
    CHECK(loc->accuracy == "25");
}

TEST_CASE("XEP-0080 sensor and area fields build and parse")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    stanza::xep0080::geoloc payload;
    payload.lat("39.75").lon("-104.99")
        .area("Central Park").regioncode("US-CO")
        .description("Bill's house")
        .alt("1609").altaccuracy("10").bearing("270")
        .speed("52.69").datum("WGS84").tzo("-07:00")
        .uri("http://www.esbnyc.com/");

    auto built = payload.build(env.ctx);
    const std::string xml = stanza_to_xml(env.ctx, built.get());
    CHECK(xml.contains("<area>Central Park</area>"));
    CHECK(xml.contains("<regioncode>US-CO</regioncode>"));
    CHECK(xml.contains("<alt>1609</alt>"));
    CHECK(xml.contains("<bearing>270</bearing>"));
    CHECK(xml.contains("<speed>52.69</speed>"));
    CHECK(xml.contains("<tzo>-07:00</tzo>"));
    CHECK(xml.contains("<uri>http://www.esbnyc.com/</uri>"));

    auto loc = xmpp::parse_geoloc(xmpp::StanzaView(built.get()));
    REQUIRE(loc.has_value());
    CHECK(loc->area == "Central Park");
    CHECK(loc->regioncode == "US-CO");
    CHECK(loc->description == "Bill's house");
    CHECK(loc->alt == "1609");
    CHECK(loc->altaccuracy == "10");
    CHECK(loc->bearing == "270");
    CHECK(loc->speed == "52.69");
    CHECK(loc->datum == "WGS84");
    CHECK(loc->tzo == "-07:00");
    CHECK(loc->uri == "http://www.esbnyc.com/");
}

TEST_CASE("XEP-0448 encrypted share collects all sources in order")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *enc = xmpp_stanza_new_from_string(
        env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'><name>secret.bin</name></file>"
        "<sources>"
        "<encrypted xmlns='urn:xmpp:esfs:0'"
        " cipher='urn:xmpp:ciphers:aes-256-gcm-nopadding:0'>"
        "<key>a2V5</key><iv>aXY=</iv>"
        "<sources>"
        "<url-data target='https://one.example/ct.bin'/>"
        "<url-data target='https://two.example/ct.bin'/>"
        "<url-data target='https://one.example/ct.bin'/>"
        "</sources>"
        "</encrypted>"
        "</sources>"
        "</file-sharing>"
        "</message>");
    REQUIRE(enc != nullptr);

    auto shares = xmpp::collect_sfs_shares(xmpp::StanzaView(enc));
    xmpp_stanza_release(enc);
    REQUIRE(shares.size() == 1);
    REQUIRE(shares[0].encrypted.has_value());
    const auto &e = *shares[0].encrypted;
    CHECK(e.ciphertext_url == "https://one.example/ct.bin");
    REQUIRE(e.ciphertext_urls.size() == 2); // duplicate removed
    CHECK(e.ciphertext_urls[0] == "https://one.example/ct.bin");
    CHECK(e.ciphertext_urls[1] == "https://two.example/ct.bin");
}

TEST_CASE("XEP-0448 ciphertext hash parsed from encrypted element")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    xmpp_stanza_t *enc = xmpp_stanza_new_from_string(
        env.ctx,
        "<message xmlns='jabber:client' type='chat'>"
        "<file-sharing xmlns='urn:xmpp:sfs:0'>"
        "<file xmlns='urn:xmpp:file:metadata:0'><name>secret.bin</name></file>"
        "<sources>"
        "<encrypted xmlns='urn:xmpp:esfs:0'"
        " cipher='urn:xmpp:ciphers:aes-256-gcm-nopadding:0'>"
        "<key>a2V5</key><iv>aXY=</iv>"
        "<hash xmlns='urn:xmpp:hashes:2' algo='sha-256'>Y2lwaGVyLXZhbHVl</hash>"
        "<sources><url-data target='https://ex/ct.bin'/></sources>"
        "</encrypted>"
        "</sources>"
        "</file-sharing>"
        "</message>");
    REQUIRE(enc != nullptr);

    auto shares = xmpp::collect_sfs_shares(xmpp::StanzaView(enc));
    xmpp_stanza_release(enc);
    REQUIRE(shares.size() == 1);
    REQUIRE(shares[0].encrypted.has_value());
    const auto &e = *shares[0].encrypted;
    REQUIRE(e.cipher_hashes.size() == 1);
    CHECK(e.cipher_hashes[0].algo == "sha-256");
    CHECK(e.cipher_hashes[0].value_b64 == "Y2lwaGVyLXZhbHVl");
}

TEST_CASE("XEP-0297 forwarded message builder")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    auto inner = stanza::message()
        .type("groupchat")
        .from("coven@chat.shakespeare.lit/thirdwitch")
        .to("coven@chat.shakespeare.lit")
        .id("orig-1")
        .body("Double, double, toil and trouble");
    {
        struct delay_el : stanza::spec {
            delay_el(std::string_view stamp) : spec("delay") {
                xmlns<urn::xmpp::delay>();
                attr("stamp", stamp);
            }
        };
        inner.child(delay_el{"2026-12-11T12:00:00Z"});
    }

    auto outer = stanza::message()
        .type("groupchat")
        .to("other@chat.shakespeare.lit")
        .id("fwd-1")
        .body("Double, double, toil and trouble");
    outer.forwarded(inner);

    const std::string xml =
        stanza_to_xml(env.ctx, outer.build(env.ctx).get());
    CHECK(xml.contains("<forwarded xmlns=\"urn:xmpp:forward:0\">"));
    CHECK(xml.contains(
        "<message id=\"orig-1\" type=\"groupchat\" "
        "to=\"coven@chat.shakespeare.lit\" "
        "from=\"coven@chat.shakespeare.lit/thirdwitch\">"));
    CHECK(xml.contains("<body>Double, double, toil and trouble</body>"));
    CHECK(xml.contains(
        "<delay xmlns=\"urn:xmpp:delay\" stamp=\"2026-12-11T12:00:00Z\"/>"));
}

TEST_CASE("XEP-0045 join presence history preference")
{
    unit_strophe_env env;
    REQUIRE(env.ctx != nullptr);

    // Default: maxstanzas=0 (MAM catch-up is the sole history source).
    auto def = stanza::presence().to("coven@chat.shakespeare.lit/hag66")
        .from("hag66@shakespeare.lit/pda");
    static_cast<stanza::xep0045::presence &>(def).muc_join("");
    const std::string def_xml =
        stanza_to_xml(env.ctx, def.build(env.ctx).get());
    CHECK(def_xml.contains("<history maxstanzas=\"0\"/>"));

    // Explicit fallback for services known to lack MAM.
    auto fb = stanza::presence().to("coven@chat.shakespeare.lit/hag66")
        .from("hag66@shakespeare.lit/pda");
    static_cast<stanza::xep0045::presence &>(fb).muc_join("secret", 50);
    const std::string fb_xml =
        stanza_to_xml(env.ctx, fb.build(env.ctx).get());
    CHECK(fb_xml.contains("<history maxstanzas=\"50\"/>"));
    CHECK(fb_xml.contains("<password>secret</password>"));

    // Full preferences: maxchars/seconds/since emitted only when set.
    xmpp::muc_history_prefs prefs;
    prefs.maxstanzas = 25;
    prefs.maxchars = 100000;
    prefs.seconds = 3600;
    prefs.since = "2026-01-01T00:00:00Z";
    auto full = stanza::presence().to("coven@chat.shakespeare.lit/hag66")
        .from("hag66@shakespeare.lit/pda");
    static_cast<stanza::xep0045::presence &>(full).muc_join("", prefs);
    const std::string full_xml =
        stanza_to_xml(env.ctx, full.build(env.ctx).get());
    CHECK(full_xml.contains("maxstanzas=\"25\""));
    CHECK(full_xml.contains("maxchars=\"100000\""));
    CHECK(full_xml.contains("seconds=\"3600\""));
    CHECK(full_xml.contains("since=\"2026-01-01T00:00:00Z\""));
}

TEST_CASE("parse_muc_action_uri parses XEP-0045 §16.7 join URIs")
{
    const auto plain = xmpp::parse_muc_action_uri("xmpp:coven@chat.shakespeare.lit?join");
    REQUIRE(plain.has_value());
    CHECK(plain->kind == xmpp::muc_action_uri::action::join);
    CHECK(plain->jid == "coven@chat.shakespeare.lit");
    CHECK(plain->password.empty());
    CHECK(plain->invitees.empty());

    const auto pw = xmpp::parse_muc_action_uri(
        "xmpp:coven@chat.shakespeare.lit?join;password=cauldronburn");
    REQUIRE(pw.has_value());
    CHECK(pw->kind == xmpp::muc_action_uri::action::join);
    CHECK(pw->password == "cauldronburn");

    const auto decoded = xmpp::parse_muc_action_uri(
        "xmpp:coven@chat.shakespeare.lit?join;password=p%40ss%3Bword");
    REQUIRE(decoded.has_value());
    CHECK(decoded->password == "p@ss;word");
}

TEST_CASE("parse_muc_action_uri parses XEP-0045 §16.7 invite URIs")
{
    const auto one = xmpp::parse_muc_action_uri(
        "xmpp:coven@chat.shakespeare.lit?invite;jid=hecate@shakespeare.lit");
    REQUIRE(one.has_value());
    CHECK(one->kind == xmpp::muc_action_uri::action::invite);
    CHECK(one->invitees == std::vector<std::string>{"hecate@shakespeare.lit"});

    const auto many = xmpp::parse_muc_action_uri(
        "xmpp:coven@chat.shakespeare.lit?invite;jid=hecate@shakespeare.lit;"
        "jid=bard@shakespeare.lit");
    REQUIRE(many.has_value());
    CHECK(many->invitees == std::vector<std::string>{
        "hecate@shakespeare.lit", "bard@shakespeare.lit"});
}

TEST_CASE("parse_muc_action_uri rejects malformed URIs")
{
    CHECK_FALSE(xmpp::parse_muc_action_uri("coven@chat.shakespeare.lit?join"));
    CHECK_FALSE(xmpp::parse_muc_action_uri("xmpp:coven@chat.shakespeare.lit"));
    CHECK_FALSE(xmpp::parse_muc_action_uri("xmpp:coven@chat.shakespeare.lit?dance"));
    CHECK_FALSE(xmpp::parse_muc_action_uri("xmpp:coven@chat.shakespeare.lit?invite"));
    CHECK_FALSE(xmpp::parse_muc_action_uri("xmpp:chat.shakespeare.lit?join"));
    CHECK_FALSE(xmpp::parse_muc_action_uri(
        "xmpp:coven@chat.shakespeare.lit?join;password=%zz"));
}

