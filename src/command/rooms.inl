static void xep0433_send_search(weechat::account *account,
                                struct t_gui_buffer *buffer,
                                const char *service_jid,
                                const char *keywords,
                                weechat::ui::picker<std::string> *picker_ptr = nullptr)
{
    std::string search_id = stanza::uuid(account->context);

    weechat::account::channel_search_query_info info;
    info.service_jid = service_jid;
    info.keywords    = keywords ? keywords : "";
    info.buffer      = buffer;
    info.form_requested = true;
    info.picker      = picker_ptr;
    account->channel_search_queries[search_id] = info;

    // Build: <iq type='get' to='service' id='...'><search xmlns='urn:xmpp:channel-search:0:search'/></iq>
    // and let iq_handler submit the actual form query based on this response.
    struct channel_search_iq : stanza::spec {
        channel_search_iq(std::string_view to_, std::string_view id_) : spec("iq") {
            attr("type", "get");
            attr("to", to_);
            attr("id", id_);
            struct search_child : stanza::spec {
                search_child() : spec("search") {
                    xmlns<urn::xmpp::channel_search::_0>();
                }
            } s;
            child(s);
        }
    };

    channel_search_iq iq_s(service_jid, search_id);
    account->connection.send(iq_s.build(account->context).get());
}

int command__list(const void *pointer, void *data,
                  struct t_gui_buffer *buffer, int argc,
                  char **argv, char **argv_eol)
{
    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;

    (void) pointer;
    (void) data;
    (void) argv_eol;

    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(fmt::runtime(_("{}: you are not connected to server")), WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    // Determine service JID and keywords.
    // If argv[1] contains a dot (looks like a domain/JID), treat it as the service.
    // Otherwise treat all args as keywords and use the default public directory.
    const char *service_jid = "api@search.jabber.network";
    const char *keywords = "";

    if (argc >= 2)
    {
        // Heuristic: if the first arg contains a dot but no spaces, it's a JID/domain
        bool first_arg_is_jid = std::string_view(argv[1]).contains('.')
                                 && !std::string_view(argv[1]).contains(' ');
        if (first_arg_is_jid)
        {
            service_jid = argv[1];
            keywords = (argc >= 3) ? argv_eol[2] : "";
        }
        else
        {
            keywords = argv_eol[1];
        }
    }

    // search.jabber.network exposes the XMPP API on api@search.jabber.network.
    if (weechat_strcasecmp(service_jid, "search.jabber.network") == 0)
        service_jid = "api@search.jabber.network";

    ui->printf("");
    if (keywords[0])
        ui->printf_network(fmt::format("Searching for MUC rooms matching \"{}\" via {} (XEP-0433)…", keywords, service_jid));
    else
        ui->printf_network(fmt::format("Searching for popular MUC rooms via {} (XEP-0433)…", service_jid));

    // Create an interactive picker that will be populated as results stream in.
    // On select: join the chosen room.
    using picker_t = weechat::ui::picker<std::string>;
    weechat::account *acct = ptr_account;

    std::string title_str = keywords[0]
        ? fmt::format("MUC room search: \"{}\"  (XEP-0433)  — select to join", keywords)
        : fmt::format("Popular MUC rooms via {}  (XEP-0433)  — select to join", service_jid);

    // Two-step init: create picker, then patch on_close_ after we have the pointer.
    // We use a shared_ptr<picker_t*> so the lambda can see the final pointer value
    // without capturing a stack reference that would dangle after command__list returns.
    auto p_holder = std::make_shared<picker_t *>(nullptr);
    auto p = std::make_unique<picker_t>(
        "xmpp.picker.list",
        title_str,
        std::vector<picker_t::entry>{},   // populated async as IQ results arrive
        [acct](std::string_view jid) {
            // on_select: switch focus to origin buffer and join the room
            std::string cmd = fmt::format("/join {}", jid);
            weechat_command(acct->buffer, cmd.c_str());
        },
        [acct, p_holder]() {
            // on_close: null out any pending channel_search_queries entries that
            // hold a dangling pointer to this picker (closed before IQ finished).
            picker_t *raw = *p_holder;
            for (auto &[id, info] : acct->channel_search_queries)
                if (info.picker == raw) info.picker = nullptr;
        },
        buffer);
    if (!*p) return WEECHAT_RC_ERROR;
    *p_holder = p.get();
    picker_t *raw_p = p.release();

    xep0433_send_search(ptr_account, buffer, service_jid,
                        keywords[0] ? keywords : nullptr, raw_p);

    return WEECHAT_RC_OK;
}

// Smart file picker: tries GUI dialogs, then fzf, then gives usage
std::optional<std::string> pick_file_interactive()
{
    // Check for GUI environment
    const char *wayland_display = getenv("WAYLAND_DISPLAY");
    const char *x11_display = getenv("DISPLAY");
    bool has_gui = (wayland_display && wayland_display[0]) || (x11_display && x11_display[0]);
    
    if (has_gui)
    {
        // Try zenity (works on both X11 and Wayland)
        FILE *fp = popen("zenity --file-selection --title='Select file to upload' 2>/dev/null", "r");
        if (fp)
        {
            std::array<char, 4096> path = {};
            std::span<char> path_span = path;
            if (fgets(path_span.data(), path_span.size(), fp))
            {
                pclose(fp);
                // Remove trailing newline
                size_t len = std::string_view(path_span.data()).size();
                if (len > 0 && path_span[len-1] == '\n')
                    path_span[len-1] = '\0';
                if (path_span[0])
                    return std::string(path_span.data());
            }
            pclose(fp);
        }
        
        // Try kdialog (KDE)
        fp = popen("kdialog --getopenfilename ~ 2>/dev/null", "r");
        if (fp)
        {
            std::array<char, 4096> path = {};
            std::span<char> path_span = path;
            if (fgets(path_span.data(), path_span.size(), fp))
            {
                pclose(fp);
                size_t len = std::string_view(path_span.data()).size();
                if (len > 0 && path_span[len-1] == '\n')
                    path_span[len-1] = '\0';
                if (path_span[0])
                    return std::string(path_span.data());
            }
            pclose(fp);
        }
    }
    
    // Try fzf in terminal (works everywhere)
    FILE *fp = popen("fzf --prompt='Select file to upload: ' --preview='file {}' 2>/dev/null", "r");
    if (fp)
    {
        std::array<char, 4096> path = {};
        if (fgets(path.data(), path.size(), fp))
        {
            pclose(fp);
            size_t len = std::string_view(path.data()).size();
            if (len > 0 && path[len-1] == '\n')
                path[len-1] = '\0';
            if (path[0])
                return std::string(path.data());
        }
        pclose(fp);
    }
    
    return std::nullopt;
}

static int upload_command_impl(const void *pointer, void *data,
                    t_gui_buffer *buffer, int argc,
                    char **argv, char **argv_eol, bool sticker_mode)
{
    (void) pointer;
    (void) data;
    (void) argv;

    weechat::account *ptr_account = nullptr;
    weechat::channel *ptr_channel = nullptr;
    
    buffer__get_account_and_channel(buffer, &ptr_account, &ptr_channel);

    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_channel)
    {
        ui->printf_error(fmt::format("{}: command \"upload\" must be executed in an xmpp buffer", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format("{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    std::string filename;
    std::string sticker_alt = "🖼️";
    
    if (argc < 2)
    {
        // Try interactive file picker
        auto picked = pick_file_interactive();
        if (picked)
        {
            filename = *picked;
        ui->printf_network(fmt::format("Selected file: {}", filename.c_str()));
        }
        else
        {
        ui->printf_error(fmt::format("{}: no file selected. Usage: /upload <filename>", WEECHAT_XMPP_PLUGIN_NAME));
        ui->printf_error("Note: Install zenity, kdialog, or fzf for interactive file picker");
            return WEECHAT_RC_OK;
        }
    }
    else
    {
        // argv_eol[1] keeps spaces in the path (/upload ~/my photo.png).
        // Sticker mode takes a single-token path so the rest can be alt text.
        // Optional surrounding quotes from tab-completion or shell habit.
        filename = sticker_mode && argv[1] ? argv[1] : (argv_eol[1] ? argv_eol[1] : "");
        if (sticker_mode && argc >= 3 && argv_eol[2] && argv_eol[2][0])
            sticker_alt = argv_eol[2];
        if (filename.size() >= 2
            && ((filename.front() == '"' && filename.back() == '"')
                || (filename.front() == '\'' && filename.back() == '\'')))
        {
            filename = filename.substr(1, filename.size() - 2);
        }
        filename = expand_tilde_path(filename);
    }
    
    // Check if file exists and is readable
    FILE *file = fopen(filename.c_str(), "rb");
    if (!file)
    {
        ui->printf_error(fmt::format("{}: cannot open file: {}", WEECHAT_XMPP_PLUGIN_NAME, filename.c_str()));
        return WEECHAT_RC_OK;
    }
    
    // Get file size
    fseek(file, 0, SEEK_END);
    long filesize = ftell(file);
    fclose(file);
    
    if (filesize <= 0)
    {
        ui->printf_error(fmt::format("{}: file is empty: {}", WEECHAT_XMPP_PLUGIN_NAME, filename.c_str()));
        return WEECHAT_RC_OK;
    }
    
    // Check against server max size if known
    if (ptr_account->upload_max_size > 0 && (size_t)filesize > ptr_account->upload_max_size)
    {
        ui->printf_error(fmt::format("{}: file too large (max: {} bytes, file: {} bytes)", WEECHAT_XMPP_PLUGIN_NAME, ptr_account->upload_max_size, filesize));
        return WEECHAT_RC_OK;
    }

    // Extract just the filename (no path) for metadata and BoB alt text.
    size_t last_slash = filename.find_last_of("/\\");
    std::string basename = (last_slash != std::string::npos)
        ? filename.substr(last_slash + 1)
        : filename;

    // Sanitize filename: allow alphanumeric, dots, dashes, and underscores.
    std::string sanitized_basename = sanitize_upload_filename(basename);

    std::string content_type = ::xmpp::content_type_from_upload_filename(sanitized_basename);
    if (sticker_mode && !content_type.starts_with("image/"))
    {
        ui->printf_error(fmt::format("{}: /sticker requires an image file (got {})", WEECHAT_XMPP_PLUGIN_NAME, content_type));
        return WEECHAT_RC_OK;
    }
    const bool channel_omemo = ptr_account->omemo && ptr_channel->omemo.enabled;

    // XEP-0231: small plaintext images use BoB instead of HTTP upload (Movim interop).
    if (content_type.starts_with("image/")
        && ::xmpp::bob_payload_size_ok(static_cast<std::size_t>(filesize))
        && !channel_omemo && !sticker_mode)
    {
        std::vector<std::uint8_t> image_bytes(static_cast<std::size_t>(filesize));
        FILE *bob_file = fopen(filename.c_str(), "rb");
        if (!bob_file)
        {
        ui->printf_error(fmt::format("{}: cannot read image for BoB send: {}", WEECHAT_XMPP_PLUGIN_NAME, filename.c_str()));
            return WEECHAT_RC_OK;
        }
        const std::size_t read_n = fread(
            image_bytes.data(), 1, image_bytes.size(), bob_file);
        fclose(bob_file);
        if (read_n != image_bytes.size())
        {
        ui->printf_error(fmt::format("{}: failed to read image for BoB send", WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }

        ui->printf_date_tags_network(0, "no_trigger,notify_none",
            fmt::format("Sending image via XEP-0231 BoB ({} bytes)...", filesize));
        ptr_channel->send_bob_image(
            ptr_channel->id, image_bytes, content_type, sanitized_basename);
        return WEECHAT_RC_OK;
    }
    
    if (!::xmpp::capability_enabled(ptr_account->gather_server_capabilities(),
                                    ::xmpp::capability_id::http_upload))
    {
        ui->printf_error(fmt::format("{}: upload service not discovered yet (try '/disco summary refresh')",
                                     WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }
    
    ui->printf_date_tags(0, "no_trigger,notify_none",
                         fmt::format("Requesting upload slot for {} ({} bytes)...",
                                     filename, filesize));
    
    // Generate request ID
    std::string upload_id = stanza::uuid(ptr_account->context);
    const char *id = upload_id.c_str();

        ui->printf_network(fmt::format("Using sanitized filename: {}", sanitized_basename.c_str()));
    
    // Use the size from the early probe (printed in "Requesting..." and used for max check).
    // Snapshot happens immediately after this, so the snapshotted bytes (and thus uploaded
    // content + advertised meta) match the size the user saw, with minimal window for
    // external writers to mutate the source between probe and snapshot.
    size_t file_size = static_cast<size_t>(filesize);

    // XEP-0448: when the channel has OMEMO active, the actual upload will be
    // AES-256-GCM ciphertext = plaintext + 16-byte auth tag.  Request the slot
    // for the larger size so the server does not reject the PUT with HTTP 413.
    size_t slot_size = channel_omemo ? file_size + 16 : file_size;

    // Snapshot the exact bytes of the selected file to a private temp right now.
    // The async worker (launched after the IQ roundtrip) will open *this* temp
    // for size/hash/dims/upload. This guarantees the content uploaded (and the
    // SHA/size/dims we advertise in metadata) matches the file the user chose
    // at /upload time, even if the original path is overwritten, deleted, or
    // is itself a temp that changes between the command and the worker.
    // The temp is cleaned up in the worker after the PUT (plain or ESFS case).
    std::string src_path = filename;
    char src_tmpl[] = "/tmp/xepher-upload-XXXXXX";
    int src_fd = ::mkstemp(src_tmpl);
    if (src_fd < 0)
    {
        ui->printf_error(fmt::format("{}: failed to create temp snapshot for upload", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }
    std::string src_tmp_path = src_tmpl;
    {
        FILE *src_f = fopen(src_path.c_str(), "rb");
        if (!src_f)
        {
            ::close(src_fd);
            ::unlink(src_tmp_path.c_str());
        ui->printf_error(fmt::format("{}: cannot reopen selected file for snapshot: {}", WEECHAT_XMPP_PLUGIN_NAME, src_path.c_str()));
            return WEECHAT_RC_OK;
        }
        FILE *dst_f = fdopen(src_fd, "wb");
        if (!dst_f)
        {
            fclose(src_f);
            ::close(src_fd);
            ::unlink(src_tmp_path.c_str());
        ui->printf_error(fmt::format("{}: failed to fdopen upload temp", WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        char cbuf[8192];
        size_t cn;
        while ((cn = fread(cbuf, 1, sizeof(cbuf), src_f)) > 0)
        {
            if (fwrite(cbuf, 1, cn, dst_f) != cn)
            {
                fclose(src_f);
                fclose(dst_f);
                ::unlink(src_tmp_path.c_str());
        ui->printf_error(fmt::format("{}: failed to write upload snapshot", WEECHAT_XMPP_PLUGIN_NAME));
                return WEECHAT_RC_OK;
            }
        }
        fclose(src_f);
        if (fflush(dst_f) != 0 || fclose(dst_f) != 0)
        {
            ::unlink(src_tmp_path.c_str());
        ui->printf_error(fmt::format("{}: failed to finalize upload snapshot", WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
    }

    // Store upload request with metadata for SIMS. Use the *snapshot* temp as
    // the filepath the worker will open (stable content). The sanitized name
    // is still used for the upload service filename attr.
    ptr_account->upload_requests[id] = {
        id, 
        src_tmp_path, 
        sanitized_basename, 
        ptr_channel->id,
        content_type,
        file_size,
        {},  // hashes will be calculated during upload
        (ptr_channel->type == weechat::channel::chat_type::MUC),
        sticker_mode,
        sticker_alt
    };
    
    // Build upload slot request (XEP-0363 v1.2.0+)
    struct upload_request_iq : stanza::spec {
        upload_request_iq(std::string_view to_, std::string_view id_,
                          std::string_view filename_, std::string_view size_,
                          std::string_view content_type_) : spec("iq") {
            attr("type", "get");
            attr("to", to_);
            attr("id", id_);
            struct req : stanza::spec {
                req(std::string_view fn, std::string_view sz, std::string_view ct) : spec("request") {
                    xmlns<urn::xmpp::http::upload::_0>();
                    attr("filename", fn);
                    attr("size", sz);
                    if (!ct.empty())
                        attr("content-type", ct);
                }
                // XEP-0363 §5: purpose child (message/profile/ephemeral/permanent)
                req& purpose_message() {
                    struct p : stanza::spec {
                        p() : spec("message") { xmlns<urn::xmpp::http::upload_purpose::_0>(); }
                    };
                    child(p());
                    return *this;
                }
            } r(filename_, size_, content_type_);
            r.purpose_message();  // all current uploads are message attachments
            child(r);
        }
    };

    auto size_str = fmt::format("{}", slot_size);
    upload_request_iq upload_iq(ptr_account->upload_service, upload_id,
                                sanitized_basename, size_str, content_type);
    ptr_account->connection.send(upload_iq.build(ptr_account->context).get());
    // freed by upload_id (std::string)

    return WEECHAT_RC_OK;
}

int command__upload(const void *pointer, void *data,
                    t_gui_buffer *buffer, int argc,
                    char **argv, char **argv_eol)
{
    return upload_command_impl(pointer, data, buffer, argc, argv, argv_eol, false);
}

int command__sticker(const void *pointer, void *data,
                     t_gui_buffer *buffer, int argc,
                     char **argv, char **argv_eol)
{
    return upload_command_impl(pointer, data, buffer, argc, argv, argv_eol, true);
}

// XEP-0449 sticker packs (PEP node urn:xmpp:stickers:0):
//   /stickerpack list [jid]          list packs at jid (default: own JID)
//   /stickerpack show <jid> <id>     show one pack's stickers
//   /stickerpack import <jid> <id>   copy pack to own PEP node (id preserved)
int command__stickerpack(const void *pointer, void *data,
                         t_gui_buffer *buffer, int argc,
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

    auto ui = weechat::UiPort::for_buffer(buffer);

    if (!ptr_account->connected())
    {
        ui->printf_error(fmt::format(
            "{}: you are not connected to server", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    const std::string sub = argc >= 2 ? argv[1] : "";
    const bool is_list   = sub == "list" || sub.empty();
    const bool is_show   = sub == "show";
    const bool is_import = sub == "import";
    const bool is_create = sub == "create";
    const bool is_send   = sub == "send";
    const bool is_delete = sub == "delete";
    if (!is_list && !is_show && !is_import && !is_create && !is_send
        && !is_delete)
    {
        ui->printf_error(fmt::format(
            "{}: usage: /stickerpack list [jid] | show <jid> <item-id>|<xmpp: pack URI> | "
            "import <jid> <item-id>|<xmpp: pack URI> | create <dir> <name> [summary] | "
            "send <jid> <item-id> <n> | delete <item-id>",
            WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    if (is_delete)
    {
        if (argc < 3)
        {
            ui->printf_error(fmt::format(
                "{}: usage: /stickerpack delete <item-id> (own pack)",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        const std::string pack_id = argv[2];
        const std::string bare_jid = ::jid(nullptr, ptr_account->jid()).bare;
        auto iq = stanza::iq()
            .type("set")
            .id(stanza::uuid(ptr_account->context))
            .from(ptr_account->jid())
            .to(bare_jid)
            .pubsub(stanza::xep0060::pubsub().retract(
                stanza::xep0060::retract("urn:xmpp:stickers:0")
                    .item(stanza::xep0060::item().id(pack_id))));
        ptr_account->connection.send(iq.build(ptr_account->context).get());
        ui->printf_network(fmt::format(
            "Retracting sticker pack {} from your PEP node…", pack_id));
        return WEECHAT_RC_OK;
    }

    int send_index = 0;
    if (is_send)
    {
        if (!ptr_channel
            || (ptr_channel->type != weechat::channel::chat_type::PM
                && ptr_channel->type != weechat::channel::chat_type::MUC))
        {
            ui->printf_error(fmt::format(
                "{}: /stickerpack send must be executed in a PM or MUC buffer "
                "(find the sticker number with /stickerpack show)",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        if (argc < 5)
        {
            ui->printf_error(fmt::format(
                "{}: usage: /stickerpack send <jid> <item-id> <n>",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        auto idx = parse_int64(argv[4]);
        if (!idx || *idx < 1)
        {
            ui->printf_error(fmt::format(
                "{}: /stickerpack send: invalid sticker number '{}'",
                WEECHAT_XMPP_PLUGIN_NAME, argv[4]));
            return WEECHAT_RC_OK;
        }
        send_index = static_cast<int>(*idx);
    }

    if (is_create)
    {
        if (argc < 4)
        {
            ui->printf_error(fmt::format(
                "{}: usage: /stickerpack create <dir> <name> [summary]",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        if (ptr_account->upload_service.empty())
        {
            ui->printf_error(fmt::format(
                "{}: sticker pack creation requires an upload service — "
                "none discovered yet (try reconnecting)",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }

        const std::string dir = expand_tilde_path(argv[2]);
        std::error_code ec;
        if (!std::filesystem::is_directory(dir, ec))
        {
            ui->printf_error(fmt::format(
                "{}: /stickerpack create: '{}' is not a directory",
                WEECHAT_XMPP_PLUGIN_NAME, dir));
            return WEECHAT_RC_OK;
        }

        std::vector<std::filesystem::path> files;
        for (const auto &de : std::filesystem::directory_iterator(dir, ec))
        {
            if (!de.is_regular_file(ec))
                continue;
            const std::string fname = de.path().filename().string();
            std::string lower = fname;
            std::ranges::transform(lower, lower.begin(),
                                   [](unsigned char c) { return std::tolower(c); });
            if (lower == "icon.png")
                continue; // pack icon, not a sticker (Movim convention)
            const std::string ct = ::xmpp::content_type_from_upload_filename(
                sanitize_upload_filename(fname));
            if (!ct.starts_with("image/"))
                continue;
            files.push_back(de.path());
        }
        std::ranges::sort(files);
        if (files.empty())
        {
            ui->printf_error(fmt::format(
                "{}: /stickerpack create: no image files found in {}",
                WEECHAT_XMPP_PLUGIN_NAME, dir));
            return WEECHAT_RC_OK;
        }

        const auto desc_overrides = xmpp::read_pack_descs(dir);

        xmpp::pending_sticker_pack_create create;
        create.name    = argv[3];
        create.summary = argc >= 5 ? argv_eol[4] : "";
        create.buffer  = buffer;
        for (const auto &path : files)
        {
            xmpp::sticker_pack_create_entry entry;
            entry.filepath   = path.string();
            entry.filename   = path.filename().string();
            entry.item.desc  = desc_overrides.contains(entry.filename)
                ? desc_overrides.at(entry.filename)
                : path.stem().string();
            entry.item.name  = entry.filename;
            entry.item.media_type = ::xmpp::content_type_from_upload_filename(
                sanitize_upload_filename(entry.filename));
            create.entries.push_back(std::move(entry));
        }

        const size_t count = create.entries.size();
        if (begin_sticker_pack_create(*ptr_account, std::move(create)).empty())
        {
            ui->printf_error(fmt::format(
                "{}: /stickerpack create: no stickers to upload",
                WEECHAT_XMPP_PLUGIN_NAME));
            return WEECHAT_RC_OK;
        }
        ui->printf_network(fmt::format(
            "Creating sticker pack '{}' ({} stickers) — uploading…",
            argv[3], count));
        return WEECHAT_RC_OK;
    }

    std::string target_jid;
    std::string item_id;
    if (is_list)
    {
        target_jid = argc >= 3 ? ::jid(nullptr, std::string(argv[2])).bare
                                : ::jid(nullptr, ptr_account->jid()).bare;
    }
    else
    {
        // XEP-0449 §4.6: show/import also accept a shared pack URI
        // (xmpp:jid?pubsub;action=retrieve;node=urn:xmpp:stickers:0;item=<id>).
        const std::string_view arg2(argv[2]);
        if (!is_send && arg2.starts_with("xmpp:"))
        {
            if (auto pack_uri = ::xmpp::parse_sticker_pack_uri(arg2))
            {
                target_jid = std::move(pack_uri->jid);
                item_id = std::move(pack_uri->item_id);
            }
            else
            {
                ui->printf_error(fmt::format(
                    "{}: usage: /stickerpack {} <jid> <item-id> | <xmpp: pack URI>",
                    WEECHAT_XMPP_PLUGIN_NAME, sub));
                return WEECHAT_RC_OK;
            }
        }
        else if (argc < 4)
        {
            ui->printf_error(fmt::format(
                "{}: usage: /stickerpack {} <jid> <item-id>",
                WEECHAT_XMPP_PLUGIN_NAME, sub));
            return WEECHAT_RC_OK;
        }
        else
        {
            target_jid = ::jid(nullptr, std::string(argv[2])).bare;
            item_id = argv[3];
        }
    }
    if (target_jid.empty())
    {
        ui->printf_error(fmt::format(
            "{}: /stickerpack: empty target JID", WEECHAT_XMPP_PLUGIN_NAME));
        return WEECHAT_RC_OK;
    }

    const std::string uid = stanza::uuid(ptr_account->context);
    auto fetch_item = stanza::xep0060::item().id(item_id);
    auto items = stanza::xep0060::items("urn:xmpp:stickers:0");
    if (!item_id.empty())
        items.item(fetch_item);
    auto pubsub = stanza::xep0060::pubsub().items(items);

    ptr_account->sticker_pack_fetches[uid] = {
        target_jid, item_id, is_import, send_index, buffer};
    auto iq = stanza::iq()
        .type("get")
        .id(uid)
        .from(ptr_account->jid())
        .to(target_jid)
        .pubsub(pubsub);
    ptr_account->connection.send(iq.build(ptr_account->context).get());
    return WEECHAT_RC_OK;
}

