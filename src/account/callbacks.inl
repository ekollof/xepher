void weechat::account::send_muc_self_ping(channel &ch, bool quiet)
{
    const std::string nick = std::string(ch.own_nick());
    if (nick.empty() || !connection || !xmpp_conn_is_connected(connection))
        return;

    const std::string muc_jid = fmt::format("{}/{}", ch.id, nick);
    const std::string id = stanza::uuid(context);
    user_ping_queries[id] = {
        .start = time(nullptr),
        .muc_room = ch.id,
        .quiet = quiet,
    };
    ch.last_self_ping = time(nullptr);

    auto iq = stanza::iq()
        .type("get")
        .id(id)
        .to(muc_jid)
        .ping();
    connection.send(iq.build(context).get());
}

int weechat::account::idle_timer_cb(const void *pointer, void *data, int remaining_calls)
{
    (void) data;
    (void) remaining_calls;

    if (weechat::g_plugin_unloading || !weechat::plugin::instance)
        return WEECHAT_RC_OK;

    account *account = (weechat::account *)pointer;
    if (!account || !account->connection || !xmpp_conn_is_connected(account->connection))
        return WEECHAT_RC_OK;

    time_t now = time(nullptr);
    time_t idle_time = now - account->last_activity;

    // If idle for more than 5 minutes and currently active, send inactive
    if (idle_time > k_csi_idle_seconds && account->csi_available && account->csi_active)
    {
        account->connection.send(stanza::xep0352::inactive()
                                .build(account->context)
                                .get());
        account->csi_active = false;
        XDEBUG("Client state: inactive (idle for {} seconds)", idle_time);
    }

    // XEP-0319: Last User Interaction in Presence
    // When going idle, broadcast presence with <idle since='...'/>.
    // Only do this once per idle transition (not on every timer tick).
    if (idle_time > k_csi_idle_seconds && !account->xep0319_idle_sent)
    {
        // Format idle-since as ISO 8601 UTC
        std::string since_str = format_utc_timestamp(account->last_activity);
        struct idle_pres_spec : stanza::spec {
            idle_pres_spec(std::string_view from_jid, std::string_view since) : spec("presence") {
                attr("from", from_jid);
                struct idle_el : stanza::spec {
                    idle_el(std::string_view s) : spec("idle") {
                        xmlns<urn::xmpp::idle::_1>();
                        attr("since", s);
                    }
                } idle_child(since);
                child(idle_child);
            }
        } idle_pres(account->jid(), since_str);
        account->connection.send(idle_pres.build(account->context).get());
        account->xep0319_idle_sent = true;
        XDEBUG("XEP-0319: sent idle presence (since={})", since_str);
    }

    // XEP-0410 / XEP-0199: Sweep stale ping queries — if a ping has not
    // received a result or error within 30 seconds, treat it as a timeout.
    // For MUC self-pings: a dropped ping is functionally equivalent to
    // <not-acceptable/> — we can no longer confirm we are still in the room.
    {
        static constexpr time_t PING_TIMEOUT_SECS = 30;
        std::vector<std::pair<std::string, account::ping_query>> stale;
        for (auto &[pid, query] : account->user_ping_queries)
        {
            if (now - query.start > PING_TIMEOUT_SECS)
                stale.emplace_back(pid, query);
        }
        for (auto &[pid, query] : stale)
        {
            account->user_ping_queries.erase(pid);
            if (!query.muc_room.empty())
            {
                weechat::UiPort::for_buffer(account->buffer)->printf_error(
                    fmt::format("MUC self-ping to {} timed out — rejoining",
                                query.muc_room));
                std::string nick{account->nickname()};
                if (auto it = account->channels.find(query.muc_room);
                    it != account->channels.end())
                {
                    const auto own = it->second.own_nick();
                    if (!own.empty())
                        nick = std::string(own);
                    it->second.joining = true;
                    it->second.join_conflict_retries = 0;
                    it->second.rejoin_suppress_catchup = true;
                }
                const std::string rejoin_jid = ::xmpp::muc_presence_jid(
                    query.muc_room, nick, account->nickname(), account->jid());
                ::xmpp::send_muc_join_presence(*account, rejoin_jid);
            }
            else
            {
                weechat::UiPort::for_buffer(account->buffer)->printf_error(
                    fmt::format("Ping {} timed out (no response within {} s)",
                                pid, PING_TIMEOUT_SECS));
            }
        }
    }

    // XEP-0410: after ~15 minutes, ping our occupant JID so a silently
    // dropped MUC membership is detected (and rejoined) without waiting
    // for the user to notice a hung room.
    static constexpr time_t k_muc_self_ping_interval = 15 * 60;
    for (auto &[_, ch] : account->channels)
    {
        if (ch.type != weechat::channel::chat_type::MUC || ch.joining)
            continue;
        if (::xmpp::is_biboumi_gateway_room(ch.id))
            continue;
        if (ch.last_self_ping != 0 && now - ch.last_self_ping < k_muc_self_ping_interval)
            continue;
        account->send_muc_self_ping(ch, true);
    }

    return WEECHAT_RC_OK;
}

// Client State Indication (XEP-0352) - Activity callback
int weechat::account::activity_cb(const void *pointer, void *data,
                                  const char *signal, const char *type_data,
                                  void *signal_data)
{
    (void) data;
    (void) signal;
    (void) type_data;
    (void) signal_data;

    if (weechat::g_plugin_unloading || !weechat::plugin::instance)
        return WEECHAT_RC_OK;

    account *account = (weechat::account *)pointer;
    if (!account || !account->connection || !xmpp_conn_is_connected(account->connection))
        return WEECHAT_RC_OK;

    account->last_activity = time(nullptr);

    // Steady-state fast path: already active and not idle — skip stanza work.
    if (account->csi_active && !account->xep0319_idle_sent)
        return WEECHAT_RC_OK;

    // If currently inactive, send active
    if (account->csi_available && !account->csi_active)
    {
        account->connection.send(stanza::xep0352::active()
                                .build(account->context)
                                .get());
        account->csi_active = true;
        XDEBUG("Client state: active");
    }

    // XEP-0319: if we previously sent idle presence, send a fresh plain
    // presence (without <idle>) to signal that the user is no longer idle.
    if (account->xep0319_idle_sent)
    {
        struct active_pres_spec : stanza::spec {
            active_pres_spec(std::string_view from_jid) : spec("presence") {
                attr("from", from_jid);
            }
        } active_pres(account->jid());
        account->connection.send(active_pres.build(account->context).get());
        account->xep0319_idle_sent = false;
        XDEBUG("XEP-0319: cleared idle presence (user active)");
    }

    return WEECHAT_RC_OK;
}

int weechat::account::connect_disco_summary_timer_cb(const void *pointer, void *data,
                                                      int remaining_calls)
{
    (void)data;
    (void)remaining_calls;

    if (weechat::g_plugin_unloading || !weechat::plugin::instance)
        return WEECHAT_RC_OK;

    account *acct = static_cast<account *>(const_cast<void *>(pointer));
    if (!acct || !acct->connection || !xmpp_conn_is_connected(acct->connection))
        return WEECHAT_RC_OK;

    acct->connect_disco_summary_timer_hook_ = nullptr;
    XDEBUG("Printing auto connect disco summary (buffer={})",
           acct->buffer ? "set" : "null");
    acct->print_disco_summary_to_buffer(
        "Server discovery summary (auto after connect):", acct->buffer);
    return WEECHAT_RC_OK;
}

// Stream Management (XEP-0198) - Ack timer callback
int weechat::account::sm_ack_timer_cb(const void *pointer, void *data, int remaining_calls)
{
    (void) data;
    (void) remaining_calls;

    if (weechat::g_plugin_unloading || !weechat::plugin::instance)
        return WEECHAT_RC_OK;

    account *account = (weechat::account *)pointer;
    if (!account || !account->connection || !xmpp_conn_is_connected(account->connection))
        return WEECHAT_RC_OK;

    if (!account->sm_enabled)
        return WEECHAT_RC_OK;

    // Request acknowledgement from server
    account->connection.send(stanza::xep0198::request()
                            .build(account->context)
                            .get());

    return WEECHAT_RC_OK;
}

// XEP-0454 §4: build a small JPEG thumbnail (Base64) for an ESFS upload via
// the system ffmpeg (optional runtime tool; empty result = no thumbnail).
// Output is capped well under stanza-size limits (~5 KiB per spec SHOULD).
static std::string make_esfs_thumbnail_b64(std::string_view local_path)
{
    if (local_path.empty())
        return {};
    std::string quoted = "'";
    for (const char c : local_path)
    {
        if (c == '\'')
            quoted += "'\\''";
        else
            quoted += c;
    }
    quoted += '\'';
    const std::string cmd = fmt::format(
        "ffmpeg -v error -i {} -vf \"scale='min(160,iw)':-1\" "
        "-frames:v 1 -f image2pipe -vcodec mjpeg - 2>/dev/null",
        quoted);
    FILE *pipe = popen(cmd.c_str(), "r");
    if (!pipe)
        return {};
    std::vector<unsigned char> jpeg;
    std::array<char, 4096> buf{};
    while (size_t n = fread(buf.data(), 1, buf.size(), pipe))
    {
        jpeg.insert(jpeg.end(), buf.data(), buf.data() + n);
        if (jpeg.size() > 16 * 1024)
            break;
    }
    pclose(pipe);
    if (jpeg.empty() || jpeg.size() > 16 * 1024)
        return {};
    std::string encoded(4 * ((jpeg.size() + 2) / 3) + 4, '\0');
    const int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char *>(encoded.data()), jpeg.data(),
        static_cast<int>(jpeg.size()));
    if (written <= 0)
        return {};
    encoded.resize(static_cast<size_t>(written));
    return encoded;
}

int weechat::account::upload_fd_cb(const void *pointer, void *data, int fd)
{
    (void) data;

    if (weechat::g_plugin_unloading || !weechat::plugin::instance)
        return WEECHAT_RC_OK;

    account *ptr_account = (account *)pointer;
    if (!ptr_account)
        return WEECHAT_RC_ERROR;

    // Find the completion context for this fd
    auto it = ptr_account->pending_uploads.find(fd);
    if (it == ptr_account->pending_uploads.end())
    {
        XDEBUG("Upload: fd_cb fired but no pending upload for fd {}", fd);
        return WEECHAT_RC_ERROR;
    }

    auto ctx = it->second;  // copy shared_ptr before erasing
    XDEBUG("Upload: fd_cb processing upload, success={}", ctx->success);

    // Drain the pipe if worker_done is still set (not already
    // processed by the timer callback).
    if (ctx->worker_done.exchange(false))
    {
        char sig[1];
        (void)::read(fd, sig, sizeof(sig));
        if (ctx->worker.joinable())
            ctx->worker.join();
    }

    // Unhook and close fds (safe even if timer callback already ran)
    if (ctx->hook)
        weechat_unhook(ctx->hook);
    close(fd);
    if (ctx->pipe_write_fd >= 0)
        close(ctx->pipe_write_fd);

    // Remove from map
    ptr_account->pending_uploads.erase(it);

    // Process result
    if (!ctx->sticker_pack_upload_id.empty())
    {
        handle_sticker_pack_upload_done(
            *ptr_account, ctx->sticker_pack_upload_id, ctx->success,
            ctx->get_url, ctx->content_type,
            static_cast<std::uint64_t>(ctx->file_size), ctx->hashes,
            static_cast<int>(ctx->image_width),
            static_cast<int>(ctx->image_height), ctx->http_code,
            ctx->curl_error);
        return WEECHAT_RC_OK;
    }

    if (!ctx->feed_post_upload_id.empty())
    {
        // This upload belongs to a pending feed post (embed tag).
        auto post_it = ptr_account->pending_feed_posts.find(ctx->feed_post_upload_id);
        if (post_it == ptr_account->pending_feed_posts.end())
        {
            // Stale: post was already cleaned up
            return WEECHAT_RC_OK;
        }

        auto& [_, post] = *post_it;
        size_t idx = post.uploads_done;  // index of the just-completed embed

        if (!ctx->success)
        {
            // Upload failed — save draft, notify user, erase
            std::string draft_path = ptr_account->save_feed_draft(post);
            weechat::UiPort::for_buffer(post.buffer)->printf_error(
                fmt::format("{}: embed upload failed (HTTP {}): {}",
                            WEECHAT_XMPP_PLUGIN_NAME, ctx->http_code,
                            ctx->curl_error.empty() ? "unknown error" : ctx->curl_error));
            if (!draft_path.empty())
                weechat::UiPort::for_buffer(post.buffer)->printf_network(
                    fmt::format("Draft saved: {}", draft_path));
            ptr_account->pending_feed_posts.erase(post_it);
            return WEECHAT_RC_OK;
        }

        // Fill in the embed's result fields
        if (idx < post.embeds.size())
        {
            auto &emb       = post.embeds[idx];
            emb.get_url     = ctx->get_url;
            emb.mime        = ctx->content_type;
            emb.size        = ctx->file_size;
            emb.hashes      = ctx->hashes;
            emb.file_date   = ctx->file_date;
            emb.width       = static_cast<int>(ctx->image_width);
            emb.height      = static_cast<int>(ctx->image_height);
        }
        post.uploads_done++;

        if (post.uploads_done < post.embeds.size())
        {
            // More embeds to upload — kick off the next slot request
            auto &next_emb = post.embeds[post.uploads_done];

            // Content-type for next embed
            std::string ct = "application/octet-stream";
            {
                size_t dp = next_emb.filename.find_last_of('.');
                if (dp != std::string::npos)
                {
                    std::string ext = next_emb.filename.substr(dp + 1);
                    std::ranges::transform(ext, ext.begin(), ::tolower);
                    if (ext == "jpg" || ext == "jpeg") ct = "image/jpeg";
                    else if (ext == "png")  ct = "image/png";
                    else if (ext == "gif")  ct = "image/gif";
                    else if (ext == "webp") ct = "image/webp";
                    else if (ext == "mp4")  ct = "video/mp4";
                    else if (ext == "webm") ct = "video/webm";
                    else if (ext == "pdf")  ct = "application/pdf";
                    else if (ext == "txt")  ct = "text/plain";
                }
            }
            next_emb.mime = ct;

            // Get file size
            size_t fsz = 0;
            {
                FILE *f = fopen(next_emb.filepath.c_str(), "rb");
                if (f)
                {
                    fseek(f, 0, SEEK_END);
                    long r = ftell(f);
                    fclose(f);
                    if (r > 0) fsz = static_cast<size_t>(r);
                }
            }
            next_emb.size = fsz;

            // Sanitize filename
            std::string san_name = sanitize_upload_filename(next_emb.filename);
            if (san_name.empty()) san_name = "file";

            // Generate new slot request IQ id
            std::string new_id = stanza::uuid(ptr_account->context);

            // Register upload_request for iq_handler to pick up
            ptr_account->upload_requests[new_id] = {
                new_id,
                next_emb.filepath,
                san_name,
                "",   // channel_id unused for feed posts
                ct,
                fsz,
                {},     // hashes will be calculated during upload
                false  // not a MUC for feed posts
            };

            // Move the pending post under the new IQ id key
            xepher::pending_feed_post moved_post = std::move(post);
            ptr_account->pending_feed_posts.erase(post_it);
            ptr_account->pending_feed_posts[new_id] = std::move(moved_post);

            // Send slot request (XEP-0363 HTTP Upload)
            struct slot_iq_spec : stanza::spec {
                slot_iq_spec(std::string_view id, std::string_view to,
                             std::string_view fname, std::size_t sz,
                             std::string_view ct) : spec("iq") {
                    attr("type", "get");
                    attr("id", id);
                    attr("to", to);
                    struct request_spec : stanza::spec {
                        request_spec(std::string_view fname, std::size_t sz,
                                     std::string_view ct) : spec("request") {
                            attr("xmlns", "urn:xmpp:http:upload:0");
                            attr("filename", fname);
                            attr("size", fmt::format("{}", sz));
                            if (!ct.empty()) attr("content-type", ct);
                        }
                    } req(fname, sz, ct);
                    child(req);
                }
            } slot_iq(new_id, ptr_account->upload_service, san_name, fsz, ct);
            ptr_account->connection.send(slot_iq.build(ptr_account->context).get());

            return WEECHAT_RC_OK;
        }

        // All uploads done — build and publish the Atom entry
        xepher::pending_feed_post finished_post = std::move(post);
        ptr_account->pending_feed_posts.erase(post_it);
        weechat::UiPort::for_buffer(finished_post.buffer)->printf_date_tags_network(0, "no_trigger,notify_none",
            "All embeds uploaded, publishing post…");
        ptr_account->build_and_publish_post(finished_post);
        return WEECHAT_RC_OK;
    }

    // Normal (non-embed) upload result
    if (!ctx->success)
    {
        // Report the error in the channel buffer where the upload was initiated,
        // falling back to the account buffer if the channel is gone.
        struct t_gui_buffer *err_buf = ptr_account->buffer;
        if (auto ch_it = ptr_account->channels.find(ctx->channel_id); ch_it != ptr_account->channels.end())
        {
            auto& [_, ch] = *ch_it;
            err_buf = ch.buffer;
        }
        weechat::UiPort::for_buffer(err_buf)->printf_error(
            fmt::format("{}: file upload failed ({})",
                        WEECHAT_XMPP_PLUGIN_NAME,
                        ctx->curl_error.empty() ? "unknown error" : ctx->curl_error));
        if (!ctx->local_path.empty()
            && ctx->local_path.rfind("/tmp/xepher-upload-", 0) == 0)
            ::unlink(ctx->local_path.c_str());
        return WEECHAT_RC_OK;
    }

    // Compute the user-visible link (aesgcm://...#ivkey for ESFS/OMEMO uploads so
    // clients can fetch+decrypt the https ciphertext; plain https otherwise).
    // The data/source URI for metadata (SFS/SIMS url-data targets) must always be
    // the raw https (the actual bytes on the upload server, plain or cipher).
    // This ensures that "File uploaded" status and sent body use the correct
    // link (aesgcm for omemo uploads to self/MUC), while meta uses the https
    // for the actual data location. Prevents users seeing/pasting raw https
    // that serves cipher "garbage" for ESFS cases.
    std::string data_url = ctx->get_url;
    std::string visible_link = data_url;
    // XEP-0454 §3: only HTTPS URLs may be converted to aesgcm:// — an
    // http:// upload keeps its plain link (the ESFS <encrypted> metadata
    // still carries the key for SFS-aware receivers).
    if (ctx->encrypted && !ctx->esfs_aesgcm_fragment.empty()
        && visible_link.starts_with("https://"))
    {
        visible_link = "aesgcm://" + visible_link.substr(8);
        visible_link += '#';
        visible_link += ctx->esfs_aesgcm_fragment;
    }

    // XEP-0454 §4: embedded JPEG thumbnail line (image uploads only).
    if (ctx->encrypted && !ctx->is_sticker
        && visible_link.starts_with("aesgcm://")
        && ctx->content_type.starts_with("image/"))
    {
        if (auto thumb = make_esfs_thumbnail_b64(ctx->local_path); !thumb.empty())
            visible_link += "\ndata:image/jpeg," + thumb;
    }

    // Build meta once (used for ch.send or fallback rich stanza).
    weechat::channel::file_metadata meta;
    meta.filename     = ctx->filename;
    meta.content_type = ctx->content_type;
    meta.size         = ctx->file_size;
    meta.hashes       = ctx->hashes;       // plaintext hashes (XEP-0300 agility)
    meta.file_date    = ctx->file_date;
    meta.width        = ctx->image_width;
    meta.height       = ctx->image_height;
    meta.is_sticker   = ctx->is_sticker;

    // XEP-0448: attach encrypted file sharing info when available.
    if (ctx->encrypted)
    {
        meta.esfs = weechat::channel::file_metadata::esfs_info{
            ctx->esfs_key_b64,
            ctx->esfs_iv_b64,
            ctx->esfs_cipher_hash_b64,
        };
        // For encrypted uploads, use the original plaintext size in the <file> element.
        meta.size = ctx->original_file_size;
    }

    // Always surface a visible text link (in the originating channel buffer when
    // still present). The rich SFS/SIMS send below (when channel found) provides
    // preview metadata for clients; this printf is the fallback for MUC/closed
    // channels or when the send hits service-unavailable (as seen in logs for
    // some MUC uploads).
    struct t_gui_buffer *status_buf = ptr_account->buffer;
    const std::string body_text = ctx->is_sticker ? ctx->sticker_alt : visible_link;
    bool sent_rich = false;
    if (auto channel_it = ptr_account->channels.find(ctx->channel_id); channel_it != ptr_account->channels.end())
    {
        auto& [_, ch] = *channel_it;
        status_buf = ch.buffer;

        ch.send_message(
            ch.id,
            body_text,  // body: aesgcm (or https) for the visible link
            std::optional<std::string>(data_url),  // oob/meta sources: always the https bytes location
            std::optional<weechat::channel::file_metadata>(meta),
            ctx->local_path.empty()
                ? std::optional<std::string>{}
                : std::optional<std::string>(ctx->local_path));
        sent_rich = true;
    }

    if (!sent_rich)
    {
        // Fallback: always emit the rich SFS/SIMS (with esfs block if OMEMO/ESFS)
        // even if local channel entry is gone (self PM, /close race, MUC churn).
        // The stanza carries the preview metadata (size/hash/dims/media-type +
        // sources + encrypted for aesgcm clients). Echo will recreate display
        // via message_handler if the buffer is (re)opened. Use plaintext rich
        // (no OMEMO) when no ch state available — same fallback as ch path when
        // bundles not ready. Body uses visible (aesgcm#key for ESFS).
        std::string rich_id = stanza::uuid(ptr_account->context);
        const char *mtype = ctx->is_muc ? "groupchat" : "chat";
        {
            auto rich = weechat::channel::make_file_share_stanza(
                ptr_account->context, ctx->channel_id, mtype, rich_id,
                body_text, data_url, meta);
            rich.body(body_text);
            ptr_account->connection.send(rich.build(ptr_account->context).get());
        }
    }

    if (!sent_rich && !ctx->local_path.empty()
        && is_previewable_media_mime(ctx->content_type))
    {
        weechat::icat_preview_request req;
        req.buffer = status_buf;
        req.width = ctx->image_width;
        req.height = ctx->image_height;
        req.mime = ctx->content_type;
        req.channel_jid = ctx->channel_id;
        emit_upload_local_icat_preview(req, *ptr_account, ctx->local_path);
    }

    weechat::UiPort::for_buffer(status_buf)->printf_date_tags_network(0, "no_trigger,notify_none",
        fmt::format("File uploaded! Sharing link… {}", visible_link));

    return WEECHAT_RC_OK;
}
