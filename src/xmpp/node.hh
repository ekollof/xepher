// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <algorithm>
#include <chrono>
#include <expected>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <strophe.h>

#include "strophe_compat.hh"
#include "test_export.hh"

XMPP_TEST_EXPORT std::string get_name(xmpp_stanza_t *stanza);

XMPP_TEST_EXPORT std::optional<std::string> get_attribute(xmpp_stanza_t *stanza, const char *name);

XMPP_TEST_EXPORT std::string get_text(xmpp_stanza_t *stanza);

// Text content of an element node (<value>…</value>, <name>…</name>, etc.).
// xmpp_stanza_get_text_ptr only works on raw text nodes; this uses
// xmpp_stanza_get_text which concatenates child text (libstrophe allocates).
[[nodiscard]] XMPP_TEST_EXPORT std::string stanza_element_text(xmpp_stanza_t *stanza);

std::chrono::system_clock::time_point get_time(std::string_view text);

class XMPP_TEST_EXPORT jid {
public:
    jid(xmpp_ctx_t *context, std::string s);

    operator std::string&() { return full; }

    std::string full;

    std::string bare;
    std::string local;
    std::string domain;
    std::string resource;

    bool is_bare() const;
};

class xmlns;

namespace xml {

    class node {
    protected:
        explicit node();

    public:
        virtual ~node() = default;

        inline node(xmpp_ctx_t *context) : context(context) {}

        inline node(xmpp_ctx_t *context, xmpp_stanza_t *stanza) : context(context) {
            bind(context, stanza);
        }

        xmpp_ctx_t *context;

        std::optional<std::string> name;

        std::optional<std::string> id;
        std::optional<std::string> ns;

        std::map<std::string, std::string> attributes;
        std::vector<node> children;

        std::string text;

        virtual void bind(xmpp_ctx_t *context, xmpp_stanza_t *stanza);

        inline std::optional<std::string>
        get_attr(std::string_view name) {
            if (auto attribute = attributes.find(std::string(name));
                attribute != attributes.end())
                return attribute->second;
            return {};
        }

        template<typename X, std::enable_if_t<std::is_base_of<xmlns,X>::value, int> = 0>
        inline std::vector<std::reference_wrapper<node>>
        get_children(std::string_view name) {
            std::vector<std::reference_wrapper<node>> list;
            std::ranges::copy_if(children, std::back_inserter(list),
                         [&](node& x) {
                             return x.name == name
                                 && x.ns == std::string_view(X());
                         });
            return list;
        }

        inline std::vector<std::reference_wrapper<node>>
        get_children(std::string_view name) {
            std::vector<std::reference_wrapper<node>> list;
            std::ranges::copy_if(children, std::back_inserter(list),
                         [&](node& x) {
                             return x.name == name;
                         });
            return list;
        }
    };

}

namespace stanza {
    template<class... Fs> struct overloaded : Fs... {
        overloaded(const Fs& ...ts) : Fs{ts}... {}
        overloaded(Fs&& ...ts) : Fs{ts}... {}
        using Fs::operator()...;
    };
    template<class... Ts> overloaded(Ts&&...) -> overloaded<std::decay_t<Ts>...>;

    XMPP_TEST_EXPORT extern std::string uuid(xmpp_ctx_t *context);

    XMPP_TEST_EXPORT std::chrono::system_clock::time_point get_time(std::string_view text);

    class spec {
    protected:
        explicit spec(std::string_view tag): tag(tag) {}

        void attr(std::string k, std::string_view v) {
            attributes[k] = v;
        }

        void text(std::string_view s) {
            children.push_back(std::string(s));
        }

        template<typename X, std::enable_if_t<std::is_base_of<xmlns,X>::value, int> = 0>
        void xmlns() {
            attr("xmlns", X().ns());
        }

    public:
        void child(spec& ch) {
            children.push_back(ch);
        }

        void child(spec&& ch) {
            children.push_back(std::move(ch));
        }

        void child(std::shared_ptr<xmpp_stanza_t> raw) {
            children.push_back(raw);
        }

    private:
        const std::string tag;
        std::map<std::string, std::string> attributes;
        std::vector<std::variant<spec, std::string, std::shared_ptr<xmpp_stanza_t>>> children;

    public:
        std::shared_ptr<xmpp_stanza_t> build(xmpp_ctx_t *context) {
            auto stanza = xmpp_stanza_new(context);
            xmpp_stanza_set_name(stanza, tag.data());
            for (auto& at : attributes) {
                xmpp_stanza_set_attribute(stanza, at.first.data(), at.second.data());
            }
            for (auto& ch : children) {
                std::visit(overloaded {
                    [&](spec& child) {
                        xmpp_stanza_add_child(stanza, child.build(context).get());
                    },
                    [&](std::string& s) {
                        auto child = xmpp_stanza_new(context);
                        xmpp_stanza_set_text(child, s.data());
                        xmpp_stanza_add_child(stanza, child);
                        xmpp_stanza_release(child);
                    },
                    [&](std::shared_ptr<xmpp_stanza_t>& raw) {
                        xmpp_stanza_add_child(stanza, raw.get());
                    }
                }, ch);
            }
            return { stanza, &xmpp_stanza_release };
        }
    };
};

#include "xep-0004.inl"
#include "xep-0027.inl"
#include "xep-0066.inl"
#include "xep-0080.inl"
#include "xep-0085.inl"
#include "xep-0030.inl"
#include "xep-0045.inl"
#include "xep-0045-admin.inl"
#include "xep-0045-register.inl"
#include "xep-0049.inl"
#include "xep-0059.inl"
#include "xep-0060.inl"
#include "xep-0092.inl"
#include "xep-0115.inl"
#include "xep-0184.inl"
#include "xep-0191.inl"
#include "xep-0198.inl"
#include "xep-0199.inl"
#include "xep-0202.inl"
#include "xep-0224.inl"
#include "xep-0249.inl"
#include "xep-0280.inl"
#include "xep-0283.inl"
#include "xep-0297.inl"
#include "xep-0308.inl"
#include "xep-0313.inl"
#include "xep-0319.inl"
#include "xep-0333.inl"
#include "xep-0352.inl"
#include "xep-0359.inl"
#include "xep-0372.inl"
#include "xep-0380.inl"
#include "xep-0382.inl"
#include "xep-0384.inl"
#include "xep-0385.inl"
#include "xep-0394.inl"
#include "xep-0514.inl"
#include "xep-0421.inl"
#include "xep-0422.inl"
#include "xep-0424.inl"
#include "xep-0425.inl"
#include "xep-0428.inl"
#include "xep-0437.inl"
#include "xep-0444.inl"
#include "xep-0447.inl"
#include "xep-0449.inl"
#include "xep-0277.inl"
#include "xep-0511.inl"
#include "xep-0461.inl"
#include "xep-0466.inl"
#include "xep-0413.inl"
#include "rfc-6121.inl"

namespace stanza {
    struct body : virtual public spec {
        body() : body("") {}
        body(std::string_view s) : spec("body") {
            text(s);
        }
    };

    struct subject : virtual public spec {
        subject() : spec("subject") {}
        subject(std::string_view s) : spec("subject") {
            text(s);
        }
    };

    struct thread : virtual public spec {
        thread() : spec("thread") {}
        thread(std::string_view s) : spec("thread") {
            text(s);
        }
    };

    struct message : virtual public spec,
                     public xep0027::message,
                     public xep0066::message,
                     public xep0085::message,
                     public xep0184::message,
                     public xep0224::message,
                     public xep0249::message,
                     public xep0308::message,
                     public xep0297::message,
                     public xep0333::message,
                     public xep0359::message,
                     public xep0380::message,
                     public xep0382::message,
                     public xep0385::message,
                     public xep0421::message,
                     public xep0422::message,
                     public xep0424::message,
                     public xep0425::message,
                     public xep0428::message,
                     public xep0444::message,
                     public xep0447::message,
                     public xep0461::message,
                     public xep0466::message {
        message() : spec("message") {}

        message& id(std::string_view s) { attr("id", s); return *this; }
        message& from(std::string_view s) { attr("from", s); return *this; }
        message& to(std::string_view s) { attr("to", s); return *this; }
        message& type(std::string_view s) { attr("type", s); return *this; }

        message& body(stanza::body b) { child(b); return *this; }
        message& body(std::string_view s) { return body(stanza::body(s)); }

        message& subject(stanza::subject s) { child(s); return *this; }
        message& subject(std::string_view s) { return subject(stanza::subject(s)); }
        message& subject() { stanza::subject s; child(s); return *this; }

        message& thread(std::string_view s) { stanza::thread t(s); child(t); return *this; }

        // Legacy axolotl encrypted child (sole supported OMEMO namespace)
        message& omemo_axolotl_encrypted(xep0384::axolotl_encrypted e) { child(e); return *this; }
        // XEP-0334 store hint
        message& omemo_store_hint(xep0384::store_hint h) { child(h); return *this; }

        // Fluent wrappers for cross-mixin chaining (return stanza::message&)
        message& chatstate(std::string_view state) {
            xep0085::message::chatstate(state);
            return *this;
        }
        message& receipt_request() {
            xep0184::message::receipt_request();
            return *this;
        }
        message& receipt_received(std::string_view msg_id) {
            xep0184::message::receipt_received(msg_id);
            return *this;
        }
        message& store() {
            xep0333::message::store();
            return *this;
        }
        message& no_store() {
            xep0333::message::no_store();
            return *this;
        }
        message& no_copy() {
            xep0333::message::no_copy();
            return *this;
        }
        message& no_permanent_store() {
            xep0333::message::no_permanent_store();
            return *this;
        }
        message& chat_marker_markable() {
            xep0333::message::chat_marker_markable();
            return *this;
        }
        message& chat_marker_displayed(std::string_view msg_id) {
            xep0333::message::chat_marker_displayed(msg_id);
            return *this;
        }
        message& origin_id(xep0359::origin_id o) {
            xep0359::message::origin_id(std::move(o));
            return *this;
        }
        message& origin_id(std::string_view id_val) {
            xep0359::message::origin_id(xep0359::origin_id(id_val));
            return *this;
        }
        message& stanza_id(xep0359::stanza_id s) {
            xep0359::message::stanza_id(std::move(s));
            return *this;
        }
        message& fallback(xep0428::fallback f) {
            xep0428::message::fallback(std::move(f));
            return *this;
        }
        message& file_sharing(xep0447::file_sharing fs) {
            xep0447::message::file_sharing(std::move(fs));
            return *this;
        }
        message& oob(xep0066::oob o) {
            xep0066::message::oob(std::move(o));
            return *this;
        }
        message& eme(xep0380::eme e) {
            xep0380::message::eme(std::move(e));
            return *this;
        }
        message& sims_reference(xep0385::reference r) {
            xep0385::message::sims_reference(std::move(r));
            return *this;
        }
        message& pgp_encrypted(xep0027::encrypted e) {
            xep0027::message::pgp_encrypted(std::move(e));
            return *this;
        }
        message& muc_user(xep0045::muc_user_x x) {
            child(x);
            return *this;
        }
        message& mediated_invite(std::string_view to_jid, std::string_view invite_reason = {}) {
            xep0045::muc_user_x ux;
            xep0045::invite_to inv(to_jid);
            if (!invite_reason.empty())
                inv.reason(invite_reason);
            ux.invite(inv);
            child(ux);
            return *this;
        }
        // XEP-0045 §7.9: mediated invitation continuing a 1-1 chat.
        message& mediated_invite_continue(std::string_view to_jid,
                                          std::string_view thread = {}) {
            xep0045::muc_user_x ux;
            xep0045::invite_to inv(to_jid);
            inv.continue_thread(thread);
            ux.invite(inv);
            child(ux);
            return *this;
        }
        message& mediated_decline(std::string_view to_jid, std::string_view decline_reason = {}) {
            xep0045::muc_user_x ux;
            xep0045::decline_to dec(to_jid);
            if (!decline_reason.empty())
                dec.reason(decline_reason);
            ux.decline(dec);
            child(ux);
            return *this;
        }
    };

    struct presence : virtual public spec,
                      public xep0045::presence,
                      public xep0421::presence,
                      public xep0437::presence {
        presence() : spec("presence") {}

        presence& id(std::string_view s) { attr("id", s); return *this; }
        presence& from(std::string_view s) { attr("from", s); return *this; }
        presence& to(std::string_view s) { attr("to", s); return *this; }
        presence& type(std::string_view s) { attr("type", s); return *this; }
        presence& lang(std::string_view s) { attr("lang", s); return *this; }

        presence& show(std::string_view s) { return add_text_child("show", s); }
        presence& status(std::string_view s) { return add_text_child("status", s); }
        presence& priority(int p) {
            return add_text_child("priority", std::to_string(p));
        }

    private:
        presence& add_text_child(std::string_view name, std::string_view s) {
            struct el : virtual public spec {
                el(std::string_view n, std::string_view t) : spec(n) { text(t); }
            };
            child(el{name, s});
            return *this;
        }
    };

    struct iq : virtual public spec,
                public xep0030::iq,
                public xep0045::xep0045owner::iq,
                public xep0045admin::iq,
                public xep0045register::iq,
                public xep0049::iq,
                public xep0060::iq,
                public xep0092::iq,
                public xep0191::iq,
                public xep0199::iq,
                public xep0202::iq,
                public xep0280::iq,
                public xep0313::iq,
                public rfc6121::iq {
        iq() : spec("iq") {}

        iq& id(std::string_view s) { attr("id", s); return *this; }
        iq& from(std::string_view s) { attr("from", s); return *this; }
        iq& to(std::string_view s) { attr("to", s); return *this; }
        iq& type(std::string_view s) { attr("type", s); return *this; }

        iq& version_query(xep0092::query q) {
            xep0092::iq::version_query(std::move(q));
            return *this;
        }
        iq& time_element(xep0202::time t) {
            xep0202::iq::time_element(std::move(t));
            return *this;
        }
    };

    struct error : virtual public spec {
        error() : spec("error") {}
    };
}

namespace xml {

    class message : virtual public node,
                    public xep0027,
                    public xep0437 {
    public:
        inline message(xmpp_ctx_t *context, xmpp_stanza_t *stanza) : node(context) {
            bind(context, stanza);
        }
        ~message() override;

        std::optional<jid> from;
        std::optional<jid> to;

        std::optional<std::string> type;

        void bind(xmpp_ctx_t *context, xmpp_stanza_t *stanza) override;
    };

    class presence : virtual public node,
                     public xep0027, public xep0045, public xep0115, public xep0319 {
    public:
        inline presence(xmpp_ctx_t *context, xmpp_stanza_t *stanza) : node(context) {
            bind(context, stanza);
        }
        ~presence() override;

        std::optional<jid> from;
        std::optional<jid> to;

        std::optional<std::string> type;

        std::optional<std::string> show();
        std::optional<std::string> status();

        void bind(xmpp_ctx_t *context, xmpp_stanza_t *stanza) override;
    };

    class iq : virtual public node {
    public:
        inline iq(xmpp_ctx_t *context, xmpp_stanza_t *stanza) : node(context) {
            bind(context, stanza);
        }
        ~iq() override;

        std::optional<jid> from;
        std::optional<jid> to;

        std::optional<std::string> type;

        void bind(xmpp_ctx_t *context, xmpp_stanza_t *stanza) override;
    };

    class error : virtual public node {
    public:
        inline error(xmpp_ctx_t *context, xmpp_stanza_t *stanza) : node(context) {
            bind(context, stanza);
        }

        std::optional<jid> from;
        std::optional<jid> to;

        void bind(xmpp_ctx_t *context, xmpp_stanza_t *stanza) override;
    };

}

// Build a simple element <name xmlns="ns" attr1="val1" .../>
// Returns a shared_ptr that owns one reference (caller may add as child or send).
// Implemented via stanza::spec — no raw xmpp_stanza_new() calls outside node.hh.
inline std::shared_ptr<xmpp_stanza_t> stanza_node(
    xmpp_ctx_t *ctx,
    const char *name,
    const char *ns = nullptr,
    std::initializer_list<std::pair<const char*, const char*>> attrs = {})
{
    struct elem_spec : virtual public stanza::spec {
        elem_spec(const char *n, const char *ns_,
                  std::initializer_list<std::pair<const char*,const char*>> as)
            : spec(n)
        {
            if (ns_) attr("xmlns", ns_);
            for (auto& [k, v] : as) attr(k, v);
        }
    };
    elem_spec es(name, ns, attrs);
    return es.build(ctx);
}

// Build a <name xmlns="ns">text</name> element (single text child).
// Returns a shared_ptr owning one reference.
inline std::shared_ptr<xmpp_stanza_t> stanza_text_node(
    xmpp_ctx_t *ctx,
    const char *name,
    const char *text_content,
    const char *ns = nullptr,
    std::initializer_list<std::pair<const char*, const char*>> attrs = {})
{
    struct text_elem_spec : virtual public stanza::spec {
        text_elem_spec(const char *n, const char *tx, const char *ns_,
                       std::initializer_list<std::pair<const char*,const char*>> as)
            : spec(n)
        {
            if (ns_) attr("xmlns", ns_);
            for (auto& [k, v] : as) attr(k, v);
            text(tx ? tx : "");
        }
    };
    text_elem_spec ts(name, text_content, ns, attrs);
    return ts.build(ctx);
}

// Build a <field var="..." type="..."><value>...</value></field> stanza.
// Caller owns the returned stanza (call xmpp_stanza_release when done).
// Implemented via the stanza::spec builder — no raw xmpp_stanza_new() calls.
inline xmpp_stanza_t *stanza_make_field(xmpp_ctx_t *ctx,
                                        const char *var, const char *val,
                                        const char *type_attr = nullptr)
{
    struct value_spec : virtual public stanza::spec {
        explicit value_spec(const char *v) : spec("value") { text(v); }
    };
    struct field_spec : virtual public stanza::spec {
        field_spec(const char *var_, const char *val_, const char *type_)
            : spec("field")
        {
            attr("var", var_);
            if (type_) attr("type", type_);
            value_spec vs(val_);
            child(vs);
        }
    };

    field_spec fs(var, val, type_attr);
    auto sp = fs.build(ctx);
    xmpp_stanza_clone(sp.get());
    return sp.get();
}

// Attach a built child stanza to an existing parent (caller retains child ownership via shared_ptr).
inline void stanza_attach_child(xmpp_stanza_t *parent,
                                const std::shared_ptr<xmpp_stanza_t> &child)
{
    if (parent && child)
        xmpp_stanza_add_child(parent, child.get());
}

// Parse a raw XML string into a stanza tree. Intended for the /xml debug command
// (arbitrary user-supplied stanzas) and similar. Uses libstrophe's parser.
// The raw call is encapsulated here (in the builder impl header) so that .inl/.cpp
// files remain free of direct xmpp_stanza_new* calls per AGENTS.md.
inline std::shared_ptr<xmpp_stanza_t> stanza_from_string(xmpp_ctx_t *ctx, const char *xml)
{
    if (!ctx || !xml || !*xml)
        return nullptr;
    // Uses libstrophe 0.10+ API, or libxml2 fallback (strophe_compat.hh).
    xmpp_stanza_t *s = xepher::strophe::new_from_string(ctx, xml);
    if (!s)
        return nullptr;
    return {s, xmpp_stanza_release};
}

// Low-level helpers that encapsulate xmpp_stanza_new (allowed only here).
// Used by the SXML parser (sexp/driver.cpp) for the /xml command's structured input.
inline xmpp_stanza_t *stanza_new_named(xmpp_ctx_t *ctx, const char *name)
{
    auto *s = xmpp_stanza_new(ctx);
    if (s && name) xmpp_stanza_set_name(s, name);
    return s;
}

inline xmpp_stanza_t *stanza_new_text(xmpp_ctx_t *ctx, const char *text)
{
    auto *s = xmpp_stanza_new(ctx);
    if (s && text) xmpp_stanza_set_text(s, text);
    return s;
}
