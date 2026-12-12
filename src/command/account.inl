// ---------------------------------------------------------------------------
// Password prompt infrastructure
// ---------------------------------------------------------------------------
// Supports two actions: adding a new account or connecting an existing one.
// Only one prompt can be active at a time (global singleton pointer).

// Forward declarations needed by prompt callbacks
void command__add_account(const char *name, const char *jid, const char *password);
int  command__connect_account(weechat::account *account);

enum class prompt_action { add, connect };

struct password_prompt_ctx {
    prompt_action        action;
    std::string          account_name;
    std::string          jid;            // only used for action::add
    struct t_gui_buffer *buffer;
    struct t_hook       *modifier_hook;  // masks displayed input with *
    struct t_hook       *input_run_hook; // captures Enter
};

static password_prompt_ctx *g_prompt = nullptr;

// Modifier callback: replaces every visible character in the input bar with '*'
static char *prompt_input_mask_cb(const void * /*pointer*/, void * /*data*/,
                                  const char *modifier, const char *modifier_data,
                                  const char *string)
{
    (void) modifier;
    (void) modifier_data;

    if (!g_prompt || !string) return nullptr;

    // Count UTF-8 characters (each char in the WeeChat string view may be
    // multi-byte). We mask character by character preserving cursor position
    // marker (which WeeChat appends as a special invisible char at the end).
    // The simplest correct approach: count display chars, return that many '*'.
    int display_len = weechat_strlen_screen(string);
    if (display_len < 0) display_len = static_cast<int>(strlen(string));

    std::string masked(static_cast<size_t>(display_len), '*');
    return strdup(masked.c_str());
}

// command_run callback: fires when the user presses Enter in the input bar
static int prompt_input_return_cb(const void * /*pointer*/, void * /*data*/,
                                  struct t_gui_buffer *buffer,
                                  const char * /*command*/)
{
    if (!g_prompt) return WEECHAT_RC_OK;
    if (buffer != g_prompt->buffer) return WEECHAT_RC_OK;

    // Capture the raw input text before WeeChat clears it
    auto &bp = weechat::BufferPort::default_port_ref();
    std::string password = bp.get_string(buffer, "input");

    // Unhook both hooks first so we don't re-enter
    if (g_prompt->modifier_hook)  { weechat_unhook(g_prompt->modifier_hook);  g_prompt->modifier_hook  = nullptr; }
    if (g_prompt->input_run_hook) { weechat_unhook(g_prompt->input_run_hook); g_prompt->input_run_hook = nullptr; }

    // Clear the input bar (don't let the password be echoed on Enter)
    bp.set(buffer, "input", "");

    // Take ownership of the prompt context
    auto ctx = std::unique_ptr<password_prompt_ctx>(g_prompt);
    g_prompt = nullptr;

    if (password.empty()) {
        weechat::UiPort::for_buffer(ctx->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: password prompt cancelled (empty input)")), WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK_EAT; // eat the Enter so nothing is sent
    }

    if (ctx->action == prompt_action::add) {
        // Delegate to the same function used when password is given on cmdline
        command__add_account(ctx->account_name.c_str(),
                             ctx->jid.c_str(),
                             password.c_str());
    } else {
        // prompt_action::connect — find account and connect
        weechat::account *account = nullptr;
        if (weechat::account::search(account, ctx->account_name.c_str())) {
            // Store the password in secure storage, set the reference, then connect
            std::string sec_key = fmt::format("xmpp_{}", ctx->account_name);
            std::string sec_cmd = fmt::format("/secure set {} {}", sec_key, password);
            weechat_command(nullptr, sec_cmd.c_str());
            std::string sec_ref = fmt::format("${{sec.data.{}}}", sec_key);
            account->password(sec_ref);
            command__connect_account(account);
        } else {
        weechat::UiPort::for_buffer(ctx->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: account \"{}\" not found")), WEECHAT_XMPP_PLUGIN_NAME, ctx->account_name.c_str()));
        }
    }

    return WEECHAT_RC_OK_EAT; // eat the Enter keypress
}

// Start an interactive password prompt on the given buffer.
// The prompt context is heap-allocated and owned by the hooks until Enter is pressed.
static void prompt_password(struct t_gui_buffer *buffer,
                            prompt_action action,
                            std::string account_name,
                            std::string jid = {})
{
    auto ui = weechat::UiPort::for_buffer(buffer);
    if (g_prompt) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: a password prompt is already active")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    auto ctx = std::make_unique<password_prompt_ctx>();
    ctx->action       = action;
    ctx->account_name = std::move(account_name);
    ctx->jid          = std::move(jid);
    ctx->buffer       = buffer;

    ctx->modifier_hook = weechat_hook_modifier(
        "input_text_display_with_cursor",
        prompt_input_mask_cb, nullptr, nullptr);

    ctx->input_run_hook = weechat_hook_command_run(
        "/input return",
        prompt_input_return_cb, nullptr, nullptr);

    g_prompt = ctx.release();

        ui->printf_network(fmt::format(fmt::runtime(_("{}: enter password (hidden): ")), WEECHAT_XMPP_PLUGIN_NAME));
    auto &bp = weechat::BufferPort::default_port_ref();
    // Switch focus to the buffer so the user types there
    bp.set(buffer, "display", "1");
    // Clear any leftover input
    bp.set(buffer, "input", "");
}

void command__display_account(weechat::account *account)
{
    int num_channels, num_pv;

    if (account->connected())
    {
        num_channels = 0;
        num_pv = 0;
        weechat::UiPort::for_buffer(nullptr)->printf(fmt::format(" {} {}{}{} {}({}{}{}) [{}{}{}]{}, {} {}, {} pv", (account->connected()) ? "*" : " ", weechat::RuntimePort::default_runtime().color("chat_server"), account->name.data(), weechat::RuntimePort::default_runtime().color("reset"), weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("chat_server"), account->jid().data(), weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("reset"), (account->connected()) ? _("connected") : _("not connected"), weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("reset"), num_channels, NG_("channel", "channels", num_channels), num_pv));
    }
    else
    {
        weechat::UiPort::for_buffer(nullptr)->printf(fmt::format("   {}{}{} {}({}{}{}){}", weechat::RuntimePort::default_runtime().color("chat_server"), account->name.data(), weechat::RuntimePort::default_runtime().color("reset"), weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("chat_server"), account->jid().data(), weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("reset")));
    }
}

void command__account_list(int argc, char **argv)
{
    int i, one_account_found;
    char *account_name = nullptr;

    for (i = 2; i < argc; i++)
    {
        if (!account_name)
            account_name = argv[i];
    }
    if (!account_name)
    {
        if (!weechat::accounts.empty())
        {
        weechat::UiPort::for_buffer(nullptr)->printf("");
        weechat::UiPort::for_buffer(nullptr)->printf(_("All accounts:"));
            for (auto& [_, acc2] : weechat::accounts)
            {
                command__display_account(&acc2);
            }
        }
        else
        weechat::UiPort::for_buffer(nullptr)->printf(_("No account"));
    }
    else
    {
        one_account_found = 0;
        for (auto& [_, acc2] : weechat::accounts)
        {
            if (weechat_strcasestr(acc2.name.data(), account_name))
            {
                if (!one_account_found)
                {
        weechat::UiPort::for_buffer(nullptr)->printf("");
        weechat::UiPort::for_buffer(nullptr)->printf(fmt::format(fmt::runtime(_("Servers with \"{}\":")), account_name));
                }
                one_account_found = 1;
                command__display_account(&acc2);
            }
        }
        if (!one_account_found)
        weechat::UiPort::for_buffer(nullptr)->printf(fmt::format(fmt::runtime(_("No account found with \"{}\"")), account_name));
    }
}

// ---------------------------------------------------------------------------
// XEP-0077: In-Band Registration
// ---------------------------------------------------------------------------
// Forward declaration — defined later in this file.
void command__add_account(const char *name, const char *jid, const char *password);

// The registry owns attempts until completion; callbacks look them up by name.
struct ibr_state {
    std::string account_name;
    std::string jid;
    std::string password;
    std::string server;           // domain extracted from JID
    struct t_gui_buffer *buffer;  // WeeChat buffer to print messages into
    struct t_hook   *timer_hook;  // the periodic xmpp_run_once hook

    // Stored inline so its lifetime is tied to this struct.
    // xmpp_ctx_new holds a pointer to this — it must outlive ctx.
    xmpp_log_t  logger;
    xmpp_ctx_t  *ctx;
    xmpp_conn_t *conn;
    bool         done;            // set to true once we are finished
    std::string editor_id;
    bool editing = false;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);

    ibr_state(std::string n, std::string j, std::string p,
              std::string srv, struct t_gui_buffer *buf)
        : account_name(std::move(n)), jid(std::move(j)), password(std::move(p)),
          server(std::move(srv)), buffer(buf),
          timer_hook(nullptr),
          logger{
              [](void * /*userdata*/, xmpp_log_level_t level,
                 const char *area, const char *msg) {
                  if (level >= XMPP_LEVEL_WARN)
        weechat::UiPort::for_buffer(nullptr)->printf_network(fmt::format(fmt::runtime(_(" (IBR/{}): {}")), WEECHAT_XMPP_PLUGIN_NAME, area, msg));
              },
              nullptr
          },
          ctx(nullptr), conn(nullptr), done(false)
    {}

    ~ibr_state() {
        weechat::ui::form_editor::close(editor_id);
        if (timer_hook) { weechat_unhook(timer_hook); timer_hook = nullptr; }
        if (conn)       { xmpp_conn_release(conn);    conn = nullptr; }
        if (ctx)        { xmpp_ctx_free(ctx);         ctx = nullptr; }
        // logger is a value member — destroyed automatically after the body.
    }
};

static std::map<std::string, std::unique_ptr<ibr_state>> registration_attempts;

void command__shutdown_registration()
{
    std::ranges::for_each(registration_attempts, [](auto &entry) {
        weechat::ui::form_editor::close(entry.second->editor_id);
    });
    registration_attempts.clear();
}

// WeeChat timer callback: drives the libstrophe event loop for the IBR
// connection. Completed attempts are removed after xmpp_run_once returns.
static int ibr_timer_cb(const void *pointer, void *data, int /*remaining*/)
{
    (void) data;
    auto *st = const_cast<ibr_state *>(reinterpret_cast<const ibr_state *>(pointer));
    if (!st) return WEECHAT_RC_OK;

    xmpp_run_once(st->ctx, 10);

    if (std::chrono::steady_clock::now() >= st->deadline) {
        weechat::UiPort::for_buffer(nullptr)->printf_error("Registration timed out; run /account register again");
        st->done = true;
    }

    if (st->done) {
        // Unhook before deleting so weechat doesn't call us again
        struct t_hook *h = st->timer_hook;
        st->timer_hook = nullptr;
        xmpp_disconnect(st->conn);
        weechat::ui::form_editor::close(st->editor_id);
        registration_attempts.erase(st->account_name);
        weechat_unhook(h);
    }
    return WEECHAT_RC_OK;
}

// IQ result handler for the IBR <iq type='set'> response.
static int ibr_set_result_handler(xmpp_conn_t *conn, xmpp_stanza_t *stanza, void *userdata)
{
    auto *st = reinterpret_cast<ibr_state *>(userdata);
    if (!st || st->done) return 0;

    const ::xmpp::StanzaView view(stanza);
    if (view.attr_string("from") != st->server && !view.attr_string("from").empty()) return 1;
    if (view.type() != "result" && view.type() != "error") return 1;
    if (view.type() == "result") {
        weechat::UiPort::for_buffer(st->buffer)->printf_network(fmt::format(fmt::runtime(_("{}: registration successful for {} — adding account")), WEECHAT_XMPP_PLUGIN_NAME, st->jid.c_str()));
        command__add_account(st->account_name.c_str(), st->jid.c_str(), st->password.c_str());
    } else {
        static constexpr std::array<std::string_view, 5> k_set_error_conditions = {
            "conflict", "not-acceptable", "service-unavailable", "forbidden", "bad-request"
        };
        const std::string condition = ::xmpp::iq_error_condition(view, k_set_error_conditions);
        weechat::UiPort::for_buffer(st->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: registration failed: {}")), WEECHAT_XMPP_PLUGIN_NAME, condition));
        if (st->editing) {
            weechat::ui::form_editor::failed(st->editor_id, condition);
            return 0;
        }
    }

    xmpp_disconnect(conn);
    st->done = true;
    return 0; // remove the completed ID handler
}

// IQ result handler for the IBR <iq type='get'> field-list response.
static int ibr_get_result_handler(xmpp_conn_t *conn, xmpp_stanza_t *stanza, void *userdata)
{
    auto *st = reinterpret_cast<ibr_state *>(userdata);
    if (!st || st->done) return 0;

    const ::xmpp::StanzaView view(stanza);
    if (!view.attr_string("from").empty() && view.attr_string("from") != st->server) return 1;
    if (view.type() != "result" && view.type() != "error") return 1;
    if (view.type() != "result") {
        // Server returned an error to our field-list query
        static constexpr std::array<std::string_view, 2> k_get_error_conditions = {
            "service-unavailable", "forbidden"
        };
        const std::string condition = ::xmpp::iq_error_condition(view, k_get_error_conditions);
        weechat::UiPort::for_buffer(st->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: server rejected IBR query: {}")), WEECHAT_XMPP_PLUGIN_NAME, condition));
        xmpp_disconnect(conn);
        st->done = true;
        return 1;
    }

    const ::xmpp::StanzaView query = view.child("query", "jabber:iq:register");
    if (view.child("captcha", "urn:xmpp:captcha").valid()) {
        weechat::UiPort::for_buffer(st->buffer)->printf_error("CAPTCHA registration is unsupported; use the server's web registration");
        xmpp_disconnect(conn);
        st->done = true;
        return 0;
    }
    if (!query.valid()) {
        weechat::UiPort::for_buffer(st->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: IBR: server response missing <query xmlns='jabber:iq:register'>")), WEECHAT_XMPP_PLUGIN_NAME));
        xmpp_disconnect(conn);
        st->done = true;
        return 1;
    }

    // Already registered?
    if (query.child("registered").valid()) {
        weechat::UiPort::for_buffer(st->buffer)->printf_network(fmt::format(fmt::runtime(_("{}: IBR: already registered on {}")), WEECHAT_XMPP_PLUGIN_NAME, st->server.c_str()));
        xmpp_disconnect(conn);
        st->done = true;
        return 1;
    }

    // XEP-0077 §6: submit only the data form when one is supplied.
    const ::xmpp::StanzaView xdata = query.child("x", "jabber:x:data");
    if (xdata.valid()) {
        auto form = ::xmpp::registration_form(query, ::jid(nullptr, st->jid).local, st->password);
        if (form) {
            st->deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
            st->editor_id = weechat::ui::adhoc_form_id("registration", st->account_name, st->server, "");
            auto opened = weechat::ui::form_editor::open("registration", st->editor_id,
                fmt::format("Register {}", st->jid), std::move(*form), {"submit", "cancel"}, "submit",
                [name = st->account_name](std::string_view action, const ::xmpp::data_form &answers)
                    -> std::expected<void, std::string> {
                    const auto found = registration_attempts.find(name);
                    if (found == registration_attempts.end() || found->second->done)
                        return std::unexpected("Registration connection ended; restart /account register");
                    auto &attempt = *found->second;
                    if (action == "cancel") { attempt.done = true; return {}; }
                    if (action != "submit") return std::unexpected("Unsupported registration action");
                    auto payload = ::xmpp::registration_submission(answers);
                    if (!payload) return std::unexpected(payload.error());
                    for (const auto &field : answers.fields) {
                        if (field.var == "username" && (!field.included || field.values.size() != 1
                            || field.values.front() != ::jid(nullptr, attempt.jid).local))
                            return std::unexpected("Username must match the JID passed to /account register");
                        if (field.var == "password") {
                            if (!field.included || field.values.size() != 1 || field.values.front().empty())
                                return std::unexpected("A non-empty registration password is required");
                            attempt.password = field.values.front();
                        }
                    }
                    const auto id = stanza::uuid(attempt.ctx);
                    auto request = stanza::iq().type("set").to(attempt.server).id(id);
                    request.child(*payload);
                    xmpp_id_handler_add(attempt.conn, ibr_set_result_handler, id.c_str(), &attempt);
                    xmpp_send(attempt.conn, request.build(attempt.ctx).get());
                    return {};
                }, [name = st->account_name] {
                    if (const auto found = registration_attempts.find(name); found != registration_attempts.end())
                        found->second->done = true;
                });
            if (opened) { st->editing = true; return 0; }
            weechat::UiPort::for_buffer(st->buffer)->printf_error(opened.error());
        }
        else weechat::UiPort::for_buffer(st->buffer)->printf_error(form.error());
        auto redirect = query.child("x", "jabber:x:oob");
        if (!redirect.valid()) redirect = view.child("x", "jabber:x:oob");
        const auto url = redirect.child("url").text();
        if (!url.empty())
            weechat::UiPort::for_buffer(st->buffer)->printf_network(fmt::format("Web registration: {}", url));
        xmpp_disconnect(conn);
        st->done = true;
        return 0;
    }

    // Warn about required fields beyond username+password that we cannot fill
    {
        static constexpr std::array<std::string_view, 2> known_fields = { "username", "password" };
        for (const ::xmpp::StanzaView child : query) {
            const std::string_view cname = child.name();
            if (cname.empty()) continue;
            bool is_known = false;
            for (const std::string_view known : known_fields) {
                if (cname == known) { is_known = true; break; }
            }
            // Surface server instructions (flat path; the form path renders
            // them via the data-form editor), skip other housekeeping.
            if (cname == "instructions")
            {
                const std::string instr = child.text();
                if (!instr.empty())
                    weechat::UiPort::for_buffer(st->buffer)->printf_network(
                        fmt::format("{}: IBR: {}", WEECHAT_XMPP_PLUGIN_NAME, instr));
                continue;
            }
            if (cname == "registered" || cname == "x") continue;
            if (!is_known) {
        weechat::UiPort::for_buffer(st->buffer)->printf_network(fmt::format(fmt::runtime(_("{}: IBR: server requires unknown field <{}/>"
                                 " — registration may fail")), WEECHAT_XMPP_PLUGIN_NAME, cname));
            }
        }
    }

    // OOB redirect?
    ::xmpp::StanzaView oob = view.child("x", "jabber:x:oob");
    if (!oob.valid())
        oob = query.child("x", "jabber:x:oob");
    if (oob.valid()) {
        const std::string oob_url = oob.child("url").text();
        weechat::UiPort::for_buffer(st->buffer)->printf_network(fmt::format(fmt::runtime(_("{}: IBR: server requires out-of-band registration: {}")), WEECHAT_XMPP_PLUGIN_NAME, oob_url.empty() ? "(no URL provided)" : oob_url.c_str()));
        xmpp_disconnect(conn);
        st->done = true;
        return 1;
    }

    // Build the <iq type='set'> registration request
    xmpp_ctx_t *ctx = st->ctx;
    std::string username = jid(nullptr, st->jid).local;
    if (username.empty()) username = st->jid;

    struct ibr_set_spec : stanza::spec {
        ibr_set_spec(std::string_view uname, std::string_view pass, std::string_view to_jid)
            : spec("iq")
        {
            attr("type", "set");
            attr("id", "ibr-set");
            attr("to", to_jid);
            struct query_spec : stanza::spec {
                query_spec(std::string_view u, std::string_view p) : spec("query") {
                    attr("xmlns", "jabber:iq:register");
                    struct text_el : stanza::spec {
                        text_el(std::string_view tag, std::string_view val) : spec(tag) {
                            text(val);
                        }
                    };
                    text_el un("username", u);
                    text_el pw("password", p);
                    child(un);
                    child(pw);
                }
            } q(uname, pass);
            child(q);
        }
    } ibr_iq(username, st->password, st->server);
    auto built = ibr_iq.build(ctx);

    // Register result handler for the set IQ before sending
    xmpp_id_handler_add(conn, ibr_set_result_handler, "ibr-set", st);

    xmpp_send(conn, built.get());

    return 1; // consume
}

static int ibr_tls_handler(xmpp_conn_t *conn, xmpp_stanza_t *stanza, void *userdata)
{
    auto &attempt = *static_cast<ibr_state *>(userdata);
    const ::xmpp::StanzaView response(stanza);
    if (response.name() != "proceed" || xmpp_conn_tls_start(conn) != XMPP_EOK) {
        weechat::UiPort::for_buffer(attempt.buffer)->printf_error("Registration TLS negotiation failed");
        attempt.done = true;
        xmpp_disconnect(conn);
    }
    else xmpp_conn_open_stream_default(conn);
    return 0;
}

static int ibr_features_handler(xmpp_conn_t *conn, xmpp_stanza_t *stanza, void *userdata)
{
    auto *st = static_cast<ibr_state *>(userdata);
    const ::xmpp::StanzaView features(stanza);
    if (!xmpp_conn_is_secured(conn)) {
        if (!features.child("starttls", XMPP_NS_TLS).valid()) {
            weechat::UiPort::for_buffer(st->buffer)->printf_error("Registration requires verified TLS; server did not offer STARTTLS");
            st->done = true;
            xmpp_disconnect(conn);
            return 0;
        }
        struct starttls_spec : stanza::spec {
            starttls_spec() : spec("starttls") { attr("xmlns", XMPP_NS_TLS); }
        } request;
        xmpp_handler_add(conn, ibr_tls_handler, XMPP_NS_TLS, nullptr, nullptr, st);
        xmpp_send(conn, request.build(st->ctx).get());
        return 0;
    }
    struct query_spec : stanza::spec {
        query_spec() : spec("query") { attr("xmlns", "jabber:iq:register"); }
    } query;
    auto request = stanza::iq().type("get").to(st->server).id("ibr-get");
    request.child(query);
    xmpp_id_handler_add(conn, ibr_get_result_handler, "ibr-get", st);
    xmpp_send(conn, request.build(st->ctx).get());
    return 0;
}

// Connection event callback for the IBR raw connection.
static void ibr_conn_handler(xmpp_conn_t *conn, xmpp_conn_event_t status,
                              int error, xmpp_stream_error_t *stream_error, void *userdata)
{
    (void) stream_error;
    auto *st = reinterpret_cast<ibr_state *>(userdata);
    if (!st) return;

    if (status == XMPP_CONN_RAW_CONNECT) {
        // Open the XML stream to the server (required after raw connect)
        xmpp_conn_open_stream_default(conn);
        return;
    }

    if (status == XMPP_CONN_CONNECT) {
        xmpp_handler_add(conn, ibr_features_handler, XMPP_NS_STREAMS, "features", nullptr, st);
        return;
    }

    // Disconnect or failure
    if (!st->done) {
        if (error != 0) {
        weechat::UiPort::for_buffer(st->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: IBR: connection failed (error {}: {})")), WEECHAT_XMPP_PLUGIN_NAME, error, strerror(error)));
        }
        st->done = true;
    }
}

// Entry point: start an IBR attempt for the given account/JID/password.
// buffer is where messages should be printed (may be nullptr for core buffer).
static void ibr_register(const char *account_name, const char *jid, const char *password,
                          struct t_gui_buffer *buffer)
{
    auto ui = weechat::UiPort::for_buffer(buffer);
    // Validate basic args
    if (!account_name || !*account_name || !jid || !*jid || !password || !*password) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: /account register requires <name> <jid> <password>")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }
    if (registration_attempts.contains(account_name) || weechat::accounts.contains(account_name)) {
        ui->printf_error("An account or registration attempt with this name already exists");
        return;
    }

    // Extract server domain from JID using a temporary context
    xmpp_log_t nolog = { nullptr, nullptr };
    xmpp_ctx_t *tmp_ctx = xmpp_ctx_new(nullptr, &nolog);
    if (!tmp_ctx) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: IBR: failed to create xmpp context")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }
    std::string server = ::jid(nullptr, jid).domain;
    xmpp_ctx_free(tmp_ctx);

    if (server.empty()) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: IBR: could not extract server domain from JID '{}'")), WEECHAT_XMPP_PLUGIN_NAME, jid));
        return;
    }

    // Allocate IBR state (owned by timer callback, deleted on completion).
    // The logger is a value member of ibr_state, so no separate heap allocation needed.
    // Registration outlives the initiating buffer; report to the core buffer.
    auto st = std::make_unique<ibr_state>(account_name, jid, password, server, nullptr);

    st->ctx = xmpp_ctx_new(nullptr, &st->logger);
    if (!st->ctx) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: IBR: failed to create xmpp context")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    st->conn = xmpp_conn_new(st->ctx);
    if (!st->conn) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: IBR: failed to create xmpp connection")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

#if !XEPHER_HAVE_XMPP_CONNECT_RAW
    ui->printf_error(fmt::format(
        fmt::runtime(_("{}: IBR: needs libstrophe with xmpp_connect_raw (0.9+); "
                       "system libstrophe is too old")),
        WEECHAT_XMPP_PLUGIN_NAME));
    return;
#else
    // Keep libstrophe's default certificate verification enabled.

    // Set a dummy JID (server domain) so libstrophe knows what stream to open
    xmpp_conn_set_jid(st->conn, server.c_str());

    ui->printf_network(fmt::format(
        fmt::runtime(_("{}: IBR: connecting to {} for registration of {}...")),
        WEECHAT_XMPP_PLUGIN_NAME, server.c_str(), jid));

    int rc = xmpp_connect_raw(st->conn, nullptr, 0, ibr_conn_handler, st.get());
    if (rc != XMPP_EOK) {
        ui->printf_error(fmt::format(
            fmt::runtime(_("{}: IBR: xmpp_connect_raw failed (rc={})")),
            WEECHAT_XMPP_PLUGIN_NAME, rc));
        return;
    }
#endif

    // Drive the event loop from a periodic WeeChat timer (10 ms ticks).
    st->timer_hook = weechat_hook_timer(10, 0, 0, ibr_timer_cb, st.get(), nullptr);
    if (!st->timer_hook) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: IBR: failed to register timer hook")), WEECHAT_XMPP_PLUGIN_NAME));
        return; // st destroyed by unique_ptr on scope exit
    }
    const auto name = st->account_name;
    registration_attempts.emplace(name, std::move(st));
}

void command__account_register(struct t_gui_buffer *buffer, int argc, char **argv)
{
    auto ui = weechat::UiPort::for_buffer(buffer);
    if (argc < 5) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: usage: /account register <name> <jid> <password>")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }
    ibr_register(argv[2], argv[3], argv[4], buffer);
}

// Poezio's anonymous server. The host must offer SASL ANONYMOUS (XEP-0175).
constexpr std::string_view k_default_anon_server{"anon.jeproteste.info"};

void command__add_anonymous_account(std::string_view name, std::string_view domain)
{
    auto ui = weechat::UiPort::for_buffer(nullptr);
    if (name.empty() || domain.empty() || domain.contains('@') || domain.contains('/'))
    {
        ui->printf_error(fmt::format(
            fmt::runtime(_("{}: usage: /account add --anon [<name>] [<server>]")),
            WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    weechat::account *existing = nullptr;
    const std::string name_str{name};
    if (weechat::account::search(existing, name_str.c_str(), true))
    {
        ui->printf_error(fmt::format(
            fmt::runtime(_("{}: account \"{}\" already exists, can't add it!")),
            WEECHAT_XMPP_PLUGIN_NAME, name));
        return;
    }

    auto [it, _ins] = weechat::accounts.emplace(
        std::piecewise_construct, std::forward_as_tuple(name_str),
        std::forward_as_tuple(weechat::config::instance->file, name_str.c_str()));
    auto& [_, acc] = *it;
    acc.name = name_str;
    acc.jid(std::string(domain));
    acc.nickname(name_str);

    ui->printf(fmt::format(
        fmt::runtime(_("{}: anonymous account {}{}{} {}({}{}{}){} added (SASL ANONYMOUS)")),
        WEECHAT_XMPP_PLUGIN_NAME,
        weechat::RuntimePort::default_runtime().color("chat_server"), acc.name.data(),
        weechat::RuntimePort::default_runtime().color("reset"),
        weechat::RuntimePort::default_runtime().color("chat_delimiters"),
        weechat::RuntimePort::default_runtime().color("chat_server"), domain,
        weechat::RuntimePort::default_runtime().color("chat_delimiters"),
        weechat::RuntimePort::default_runtime().color("reset")));
    ui->printf_info(fmt::format(
        fmt::runtime(_("{}: /account connect {}  then  /enter room@conference.example.org")),
        WEECHAT_XMPP_PLUGIN_NAME, name));
}

void command__add_account(const char *name, const char *jid, const char *password)
{
    weechat::account *account = nullptr;
    if (weechat::account::search(account, name, true))
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: account \"{}\" already exists, can't add it!")), WEECHAT_XMPP_PLUGIN_NAME, name));
        return;
    }

    if (!jid || !password) {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: jid and password required")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    ;
    auto [it, _ins] = weechat::accounts.emplace(
        std::piecewise_construct, std::forward_as_tuple(name),
        std::forward_as_tuple(weechat::config::instance->file, name));
    auto& [_, acc] = *it;
    account = &acc;
    if (!account)
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: unable to add account")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    account->name = name;
    if (jid)
        account->jid(jid);
    if (password) {
        // Store the password in WeeChat secure storage and save a reference.
        std::string sec_key = fmt::format("xmpp_{}", name);
        std::string sec_cmd = fmt::format("/secure set {} {}", sec_key, password);
        weechat_command(nullptr, sec_cmd.c_str());
        std::string sec_ref = fmt::format("${{sec.data.{}}}", sec_key);
        account->password(sec_ref);
    }
    if (jid)
        account->nickname(::jid(nullptr, jid).local);

            weechat::UiPort::for_buffer(nullptr)->printf(fmt::format(fmt::runtime(_("{}: account {}{}{} {}({}{}{}){} added")), WEECHAT_XMPP_PLUGIN_NAME, weechat::RuntimePort::default_runtime().color("chat_server"), account->name.data(), weechat::RuntimePort::default_runtime().color("reset"), weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("chat_server"), jid ? jid : "???", weechat::RuntimePort::default_runtime().color("chat_delimiters"), weechat::RuntimePort::default_runtime().color("reset")));
}

void command__account_add(struct t_gui_buffer *buffer, int argc, char **argv)
{
    bool anon = false;
    const char *positional[3] = {};
    int npos = 0;
    for (int i = 2; i < argc; ++i)
    {
        if (std::string_view(argv[i]) == "--anon")
            anon = true;
        else if (npos < 3)
            positional[npos++] = argv[i];
        else
        {
            weechat::UiPort::for_buffer(nullptr)->printf(_("account add: wrong number of arguments"));
            return;
        }
    }

    if (anon)
    {
        std::string_view name = "anon";
        std::string_view domain = k_default_anon_server;
        if (npos == 1)
        {
            const std::string_view arg{positional[0]};
            if (arg.contains('.'))
                domain = arg;
            else
                name = arg;
        }
        else if (npos == 2)
        {
            name = positional[0];
            domain = positional[1];
        }
        else if (npos != 0)
        {
            weechat::UiPort::for_buffer(nullptr)->printf(
                _("account add: usage: /account add --anon [<name>] [<server>]"));
            return;
        }
        command__add_anonymous_account(name, domain);
        return;
    }

    switch (npos)
    {
        case 3:
            // name jid password — all provided, store directly
            command__add_account(positional[0], positional[1], positional[2]);
            break;
        case 2:
            // name jid — no password, prompt for it
            prompt_password(buffer, prompt_action::add,
                            std::string(positional[0]), std::string(positional[1]));
            break;
        case 1:
            // name only — still need jid+password
            command__add_account(positional[0], nullptr, nullptr);
            break;
        default:
            weechat::UiPort::for_buffer(nullptr)->printf(_("account add: wrong number of arguments"));
            break;
    }
}

int command__connect_account(weechat::account *account)
{
    if (!account)
        return 0;

    if (account->connected())
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: already connected to account \"{}\"!")), WEECHAT_XMPP_PLUGIN_NAME, account->name.data()));
    }

    account->connect(true);  // Manual connect from user command

    return 1;
}

int command__account_connect(struct t_gui_buffer *buffer, int argc, char **argv)
{
    int i, connect_ok;
    weechat::account *ptr_account = nullptr;

    connect_ok = 1;

    for (i = 2; i < argc; i++)
    {
        if (weechat::account::search(ptr_account, argv[i]))
        {
            // Check whether a password is configured (raw value may be a
            // ${sec.data.*} reference — treat it as present if non-empty).
            ::jid configured(nullptr, std::string(ptr_account->option_jid.string()));
            const bool anonymous = configured.local.empty() && !configured.domain.empty();
            std::string_view pw = ptr_account->password();
            if (!anonymous && pw.empty()) {
                // No password stored — prompt interactively
                prompt_password(buffer, prompt_action::connect,
                                std::string(ptr_account->name));
                // connect will happen inside the prompt callback; skip here
            } else {
                if (!command__connect_account(ptr_account))
                    connect_ok = 0;
            }
        }
        else
        {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: account not found \"{}\" "
                  "(add one first with: /account add)")), WEECHAT_XMPP_PLUGIN_NAME, argv[i]));
        }
    }

    return (connect_ok) ? WEECHAT_RC_OK : WEECHAT_RC_ERROR;
}

int command__disconnect_account(weechat::account *account)
{
    if (!account)
        return 0;

    if (!account->connected())
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: not connected to account \"{}\"!")), WEECHAT_XMPP_PLUGIN_NAME, account->name.data()));
    }

    account->disconnect(0);

    return 1;
}

int command__account_disconnect(struct t_gui_buffer *buffer, int argc, char **argv)
{
    int i, disconnect_ok;
    weechat::account *ptr_account;

    (void) argc;
    (void) argv;

    disconnect_ok = 1;

    if (argc < 2)
    {
        weechat::channel *ptr_channel;

        buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

        if (ptr_account)
        {
            if (!command__disconnect_account(ptr_account))
            {
                disconnect_ok = 0;
            }
        }
    }
    for (i = 2; i < argc; i++)
    {
        if (weechat::account::search(ptr_account, argv[i]))
        {
            if (!command__disconnect_account(ptr_account))
            {
                disconnect_ok = 0;
            }
        }
        else
        {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: account not found \"{}\" ")), WEECHAT_XMPP_PLUGIN_NAME, argv[i]));
        }
    }

    return (disconnect_ok) ? WEECHAT_RC_OK : WEECHAT_RC_ERROR;
}

int command__account_reconnect(struct t_gui_buffer *buffer, int argc, char **argv)
{
    command__account_disconnect(buffer, argc, argv);
    return command__account_connect(buffer, argc, argv);
}

// ---------------------------------------------------------------------------
// XEP-0077 §3.2: Account cancellation (/account unregister <account>)
// ---------------------------------------------------------------------------

struct ibr_unregister_context {
    weechat::account *account;
    struct t_gui_buffer *buffer;
};

static int ibr_unregister_result_handler(xmpp_conn_t * /*conn*/, xmpp_stanza_t *stanza, void *userdata)
{
    auto ctx = std::unique_ptr<ibr_unregister_context>(
        reinterpret_cast<ibr_unregister_context *>(userdata));
    if (!ctx) return 0;

    const ::xmpp::StanzaView view(stanza);
    if (view.type() == "result") {
        weechat::UiPort::for_buffer(ctx->buffer)->printf_network(fmt::format(fmt::runtime(_("{}: account cancelled on server — deleting local account")), WEECHAT_XMPP_PLUGIN_NAME));
        std::string name = ctx->account->name;
        ctx->account->disconnect(0);
        weechat::accounts.erase(name);
        weechat::config::write();
    } else {
        static constexpr std::array<std::string_view, 5> k_unregister_error_conditions = {
            "forbidden", "not-allowed", "service-unavailable",
            "feature-not-implemented", "bad-request"
        };
        const std::string condition = ::xmpp::iq_error_condition(view, k_unregister_error_conditions);
        weechat::UiPort::for_buffer(ctx->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: IBR unregister failed: {}")), WEECHAT_XMPP_PLUGIN_NAME, condition));
    }

    return 1; // consume
}

void command__account_unregister(struct t_gui_buffer *buffer, int argc, char **argv)
{
    auto ui = weechat::UiPort::for_buffer(buffer);
    if (argc < 3) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: usage: /account unregister <account>")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    weechat::account *account = nullptr;
    if (!weechat::account::search(account, argv[2])) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: account \"{}\" not found")), WEECHAT_XMPP_PLUGIN_NAME, argv[2]));
        return;
    }

    if (!account->connected()) {
        ui->printf_error(fmt::format(fmt::runtime(
            _("{}: account \"{}\" is not connected"
              " — connect first with /account connect {}")),
            WEECHAT_XMPP_PLUGIN_NAME, argv[2], argv[2]));
        return;
    }

    xmpp_ctx_t *ctx = account->context;
    std::string domain = ::jid(nullptr, account->jid()).domain;

    struct ibr_unregister_spec : stanza::spec {
        explicit ibr_unregister_spec(std::string_view to_jid) : spec("iq") {
            attr("type", "set");
            attr("id", "ibr-unregister");
            if (!to_jid.empty())
                attr("to", to_jid);
            struct query_spec : stanza::spec {
                query_spec() : spec("query") {
                    attr("xmlns", "jabber:iq:register");
                    struct remove_spec : stanza::spec {
                        remove_spec() : spec("remove") {}
                    } rm;
                    child(rm);
                }
            } q;
            child(q);
        }
    } unreg_iq(domain);
    auto built = unreg_iq.build(ctx);

    auto uctx = std::make_unique<ibr_unregister_context>(ibr_unregister_context{ account, buffer });
    xmpp_id_handler_add(account->connection, ibr_unregister_result_handler,
                        "ibr-unregister", uctx.release());
    account->connection.send(built.get());

        ui->printf_network(fmt::format(fmt::runtime(_("{}: IBR: sending account cancellation request...")), WEECHAT_XMPP_PLUGIN_NAME));
}

// ---------------------------------------------------------------------------
// XEP-0077 §3.3: In-band password change (/account password <account> <newpw>)
// ---------------------------------------------------------------------------

struct ibr_passwd_context {
    weechat::account *account;
    struct t_gui_buffer *buffer;
    std::string new_password;
};

static int ibr_passwd_result_handler(xmpp_conn_t * /*conn*/, xmpp_stanza_t *stanza, void *userdata)
{
    auto ctx = std::unique_ptr<ibr_passwd_context>(
        reinterpret_cast<ibr_passwd_context *>(userdata));
    if (!ctx) return 0;

    const ::xmpp::StanzaView view(stanza);
    if (view.type() == "result") {
        ctx->account->password(ctx->new_password);
        weechat::config::write();
        weechat::UiPort::for_buffer(ctx->buffer)->printf_network(fmt::format(fmt::runtime(_("{}: password changed successfully")), WEECHAT_XMPP_PLUGIN_NAME));
    } else {
        static constexpr std::array<std::string_view, 5> k_passwd_error_conditions = {
            "not-authorized", "forbidden", "not-allowed",
            "bad-request", "not-acceptable"
        };
        const std::string condition = ::xmpp::iq_error_condition(view, k_passwd_error_conditions);
        weechat::UiPort::for_buffer(ctx->buffer)->printf_error(fmt::format(fmt::runtime(_("{}: IBR password change failed: {}")), WEECHAT_XMPP_PLUGIN_NAME, condition));
    }

    return 1; // consume
}

void command__account_passwd(struct t_gui_buffer *buffer, int argc, char **argv)
{
    auto ui = weechat::UiPort::for_buffer(buffer);
    if (argc < 4) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: usage: /account password <account> <new-password>")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    weechat::account *account = nullptr;
    if (!weechat::account::search(account, argv[2])) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: account \"{}\" not found")), WEECHAT_XMPP_PLUGIN_NAME, argv[2]));
        return;
    }

    if (!account->connected()) {
        ui->printf_error(fmt::format(fmt::runtime(
            _("{}: account \"{}\" is not connected"
              " — connect first with /account connect {}")),
            WEECHAT_XMPP_PLUGIN_NAME, argv[2], argv[2]));
        return;
    }

    if (!xmpp_conn_is_secured(account->connection)) {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: password change requires an encrypted (TLS) connection")), WEECHAT_XMPP_PLUGIN_NAME));
        return;
    }

    xmpp_ctx_t *ctx = account->context;
    ::jid acct_jid(nullptr, account->jid());
    std::string uname = acct_jid.local.empty() ? account->jid() : acct_jid.local;

    struct ibr_passwd_spec : stanza::spec {
        ibr_passwd_spec(std::string_view uname, const char *pass, std::string_view to_jid)
            : spec("iq")
        {
            attr("type", "set");
            attr("id", "ibr-passwd");
            if (!to_jid.empty())
                attr("to", to_jid);
            struct query_spec : stanza::spec {
                query_spec(std::string_view u, const char *p) : spec("query") {
                    attr("xmlns", "jabber:iq:register");
                    struct text_el : stanza::spec {
                        text_el(std::string_view tag, std::string_view val) : spec(tag) {
                            text(val);
                        }
                    };
                    text_el un("username", u);
                    text_el pw("password", p ? p : "");
                    child(un);
                    child(pw);
                }
            } q(uname, pass);
            child(q);
        }
    } passwd_iq(uname, argv[3], acct_jid.domain);
    auto built = passwd_iq.build(ctx);

    auto pctx = std::make_unique<ibr_passwd_context>(ibr_passwd_context{ account, buffer, std::string(argv[3]) });
    xmpp_id_handler_add(account->connection, ibr_passwd_result_handler,
                        "ibr-passwd", pctx.release());
    account->connection.send(built.get());

        ui->printf_network(fmt::format(fmt::runtime(_("{}: IBR: sending password change request...")), WEECHAT_XMPP_PLUGIN_NAME));
}

void command__account_delete(struct t_gui_buffer *buffer, int argc, char **argv)
{
    (void) buffer;

    if (argc < 3)
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("Too few arguments for command\"{} {}\" "
              "(help on command: /help {})")), argv[0], argv[1], argv[0] + 1));
        return;
    }

    weechat::account *account = nullptr;

    if (!weechat::account::search(account, argv[2]))
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: account \"{}\" not found for \"{}\" command")), WEECHAT_XMPP_PLUGIN_NAME, argv[2], "xmpp delete"));
        return;
    }
    if (account->connected())
    {
        weechat::UiPort::for_buffer(nullptr)->printf_error(fmt::format(fmt::runtime(_("{}: you cannot delete account \"{}\" because you"
              "are connected. Try \"/xmpp disconnect {}\" first.")),
              WEECHAT_XMPP_PLUGIN_NAME, argv[2], argv[2]));
        return;
    }

    std::string account_name = account->name;
    // Remove secure storage entry if present
    {
        std::string sec_key = fmt::format("xmpp_{}", account_name);
        std::string sec_cmd = fmt::format("/secure del {}", sec_key);
        weechat_command(nullptr, sec_cmd.c_str());
    }
    weechat::accounts.erase(account->name);
    weechat::UiPort::for_buffer(nullptr)->printf(fmt::format(fmt::runtime(_("{}: account {}{}{} has been deleted")),
        WEECHAT_XMPP_PLUGIN_NAME, weechat::RuntimePort::default_runtime().color("chat_server"), !account_name.empty() ? account_name.data() : "???", weechat::RuntimePort::default_runtime().color("reset")));
}

int command__account(const void *pointer, void *data,
                     struct t_gui_buffer *buffer, int argc,
                     char **argv, char **argv_eol)
{

    (void) pointer;
    (void) data;
    (void) buffer;

    if (argc <= 1 || weechat_strcasecmp(argv[1], "list") == 0)
    {
        command__account_list(argc, argv);
        return WEECHAT_RC_OK;
    }

    if (argc > 1)
    {
        if (weechat_strcasecmp(argv[1], "add") == 0)
        {
            command__account_add(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "register") == 0)
        {
            command__account_register(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "unregister") == 0)
        {
            command__account_unregister(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "password") == 0)
        {
            command__account_passwd(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "connect") == 0)
        {
            command__account_connect(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "disconnect") == 0)
        {
            command__account_disconnect(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "reconnect") == 0)
        {
            command__account_reconnect(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        if (weechat_strcasecmp(argv[1], "delete") == 0)
        {
            command__account_delete(buffer, argc, argv);
            return WEECHAT_RC_OK;
        }

        WEECHAT_COMMAND_ERROR;
    }

    return WEECHAT_RC_OK;
}

