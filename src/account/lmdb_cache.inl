void weechat::account::mam_cache_init()
{
    try {
        {
            std::shared_ptr<char> eval_path(
                weechat_string_eval_expression(
                    fmt::format("${{weechat_data_dir}}/xmpp/mam_{}.db", name.data()).data(),
                    nullptr, nullptr, nullptr),
                &free);
            mam_db_path = eval_path.get();
        }
        
        std::filesystem::create_directories(
            std::filesystem::path(mam_db_path.data()).parent_path());

        mam_db_env = lmdb::env::create();
        mam_db_env.set_max_dbs(15);
        mam_db_env.set_mapsize((size_t)1048576 * 1000); // 1000MB
        mam_db_env.open(mam_db_path.data(), MDB_NOSUBDIR, 0600);
        mam_db_env.reader_check();

        lmdb::txn parentTransaction{nullptr};
        lmdb::txn transaction = lmdb::txn::begin(mam_db_env, parentTransaction);

        mam_dbi.messages = lmdb::dbi::open(transaction, "messages", MDB_CREATE);
        mam_dbi.timestamps = lmdb::dbi::open(transaction, "timestamps", MDB_CREATE);
        mam_dbi.capabilities = lmdb::dbi::open(transaction, "capabilities", MDB_CREATE);
        mam_dbi.retractions = lmdb::dbi::open(transaction, "retractions", MDB_CREATE);
        mam_dbi.cursors = lmdb::dbi::open(transaction, "cursors", MDB_CREATE);
        mam_dbi.feed_seen = lmdb::dbi::open(transaction, "feed_seen", MDB_CREATE);
        mam_dbi.feed_open = lmdb::dbi::open(transaction, "feed_open", MDB_CREATE);
        mam_dbi.pm_open = lmdb::dbi::open(transaction, "pm_open", MDB_CREATE);
        mam_dbi.omemo_plaintext = lmdb::dbi::open(transaction, "omemo_plaintext", MDB_CREATE);
        mam_dbi.esfs_downloads  = lmdb::dbi::open(transaction, "esfs_downloads",  MDB_CREATE);
        mam_dbi.image_previews  = lmdb::dbi::open(transaction, "image_previews",  MDB_CREATE);
        mam_dbi.og_previews     = lmdb::dbi::open(transaction, "og_previews",     MDB_CREATE);
        mam_dbi.muc_titles      = lmdb::dbi::open(transaction, "muc_titles",      MDB_CREATE);

        transaction.commit();

        migrate_feed_seen_from_cursors();
        migrate_open_buffers_from_cursors();

        // Load capability cache from database
        caps_cache_load();
        feed_open_sync_from_cache();
        feed_seen_sync_from_cache();
    } catch (const lmdb::error& ex) {
        weechat::UiPort::for_buffer(nullptr)->printf_error(
            fmt::format("xmpp: MAM cache init failed - {}", ex.what()));
    }
}

namespace {

constexpr std::size_t k_mam_cache_max_messages_per_channel = 500;
constexpr std::size_t k_mam_cache_load_limit = 100;

void mam_cache_put_in_txn(MDB_txn *txn, MDB_dbi dbi,
                           std::string_view key, std::string_view value)
{
    MDB_val k = {key.size(), const_cast<void *>(static_cast<const void *>(key.data()))};
    MDB_val v = {value.size(), const_cast<void *>(static_cast<const void *>(value.data()))};
    mdb_put(txn, dbi, &k, &v, 0);
}

[[nodiscard]] auto feed_seen_storage_key(std::string_view feed_key, std::string_view item_id)
    -> std::string
{
    return fmt::format("{}:{}", feed_key, item_id);
}

} // namespace

void weechat::account::migrate_feed_seen_from_cursors()
{
    if (!mam_db_env)
        return;

    static constexpr std::string_view marker = "__feed_seen_migrated_v1";
    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn rtxn = lmdb::txn::begin(mam_db_env, parent_transaction, MDB_RDONLY);
        MDB_val mk = {marker.size(), const_cast<void *>(static_cast<const void *>(marker.data()))};
        MDB_val mv;
        if (mdb_get(rtxn.handle(), mam_dbi.feed_seen.handle(), &mk, &mv) == 0)
        {
            rtxn.abort();
            return;
        }
        rtxn.abort();

        lmdb::txn wtxn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        static constexpr std::string_view legacy_prefix = "feed_seen:";
        MDB_cursor *cursor = nullptr;
        if (mdb_cursor_open(wtxn.handle(), mam_dbi.cursors.handle(), &cursor) != 0)
        {
            wtxn.abort();
            return;
        }

        MDB_val k = {legacy_prefix.size(),
                     const_cast<void *>(static_cast<const void *>(legacy_prefix.data()))};
        MDB_val v;
        int rc = mdb_cursor_get(cursor, &k, &v, MDB_SET_RANGE);
        while (rc == 0)
        {
            const std::string_view key_sv(static_cast<const char *>(k.mv_data), k.mv_size);
            if (!key_sv.starts_with(legacy_prefix))
                break;

            const auto new_key = key_sv.substr(legacy_prefix.size());
            MDB_val nk = {new_key.size(), const_cast<void *>(static_cast<const void *>(new_key.data()))};
            mdb_put(wtxn.handle(), mam_dbi.feed_seen.handle(), &nk, &v, 0);
            mdb_del(wtxn.handle(), mam_dbi.cursors.handle(), &k, nullptr);
            rc = mdb_cursor_get(cursor, &k, &v, MDB_NEXT);
        }
        mdb_cursor_close(cursor);

        static const char *done = "1";
        MDB_val done_k = {marker.size(), const_cast<void *>(static_cast<const void *>(marker.data()))};
        MDB_val done_v = {1, const_cast<void *>(static_cast<const void *>(done))};
        mdb_put(wtxn.handle(), mam_dbi.feed_seen.handle(), &done_k, &done_v, 0);
        wtxn.commit();
    } catch (const lmdb::error&) {
        // Best-effort migration; legacy cursors keys may remain until next connect.
    }
}

void weechat::account::migrate_open_buffers_from_cursors()
{
    if (!mam_db_env)
        return;

    static constexpr std::string_view feed_marker = "__feed_open_migrated_v1";
    static constexpr std::string_view pm_marker = "__pm_open_migrated_v1";
    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn rtxn = lmdb::txn::begin(mam_db_env, parent_transaction, MDB_RDONLY);
        MDB_val feed_mk = {feed_marker.size(),
                           const_cast<void *>(static_cast<const void *>(feed_marker.data()))};
        MDB_val pm_mk = {pm_marker.size(),
                         const_cast<void *>(static_cast<const void *>(pm_marker.data()))};
        MDB_val mv;
        const bool feed_done = (mdb_get(rtxn.handle(), mam_dbi.feed_open.handle(), &feed_mk, &mv) == 0);
        const bool pm_done = (mdb_get(rtxn.handle(), mam_dbi.pm_open.handle(), &pm_mk, &mv) == 0);
        rtxn.abort();
        if (feed_done && pm_done)
            return;

        lmdb::txn wtxn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        MDB_cursor *cursor = nullptr;
        if (mdb_cursor_open(wtxn.handle(), mam_dbi.cursors.handle(), &cursor) != 0)
        {
            wtxn.abort();
            return;
        }

        MDB_val v {};
        auto migrate_prefix = [&](std::string_view legacy_prefix, MDB_dbi target_dbi,
                                  std::string_view marker) {
            MDB_val mk = {marker.size(), const_cast<void *>(static_cast<const void *>(marker.data()))};
            MDB_val marker_v;
            if (mdb_get(wtxn.handle(), target_dbi, &mk, &marker_v) == 0)
                return;

            MDB_val k = {legacy_prefix.size(),
                         const_cast<void *>(static_cast<const void *>(legacy_prefix.data()))};
            int rc = mdb_cursor_get(cursor, &k, &v, MDB_SET_RANGE);
            while (rc == 0)
            {
                const std::string_view key_sv(static_cast<const char *>(k.mv_data), k.mv_size);
                if (!key_sv.starts_with(legacy_prefix))
                    break;

                const auto new_key = key_sv.substr(legacy_prefix.size());
                MDB_val nk = {new_key.size(),
                              const_cast<void *>(static_cast<const void *>(new_key.data()))};
                mdb_put(wtxn.handle(), target_dbi, &nk, &v, 0);
                mdb_del(wtxn.handle(), mam_dbi.cursors.handle(), &k, nullptr);
                rc = mdb_cursor_get(cursor, &k, &v, MDB_NEXT);
            }

            static const char *done = "1";
            MDB_val done_k = {marker.size(),
                              const_cast<void *>(static_cast<const void *>(marker.data()))};
            MDB_val done_v = {1, const_cast<void *>(static_cast<const void *>(done))};
            mdb_put(wtxn.handle(), target_dbi, &done_k, &done_v, 0);
        };

        static constexpr std::string_view feed_prefix = "feed_open:";
        static constexpr std::string_view pm_prefix = "pm_open:";
        if (!feed_done)
            migrate_prefix(feed_prefix, mam_dbi.feed_open.handle(), feed_marker);
        if (!pm_done)
            migrate_prefix(pm_prefix, mam_dbi.pm_open.handle(), pm_marker);

        mdb_cursor_close(cursor);
        wtxn.commit();
    } catch (const lmdb::error&) {
        // Best-effort migration; legacy cursors keys may remain until next connect.
    }
}

namespace {

[[nodiscard]] auto mam_cache_channel_from_message_key(std::string_view key) -> std::string_view
{
    const auto colon1 = key.find(':');
    if (colon1 == std::string_view::npos)
        return {};
    const auto colon2 = key.find(':', colon1 + 1);
    if (colon2 == std::string_view::npos)
        return {};
    return key.substr(0, colon1);
}

void mam_cache_prune_channel_messages(MDB_txn *txn, MDB_dbi messages_dbi,
                                    std::string_view channel_jid)
{
    if (channel_jid.empty())
        return;

    const std::string prefix = fmt::format("{}:", channel_jid);
    MDB_cursor *cursor_raw = nullptr;
    if (mdb_cursor_open(txn, messages_dbi, &cursor_raw) != 0)
        return;
    std::unique_ptr<MDB_cursor, decltype(&mdb_cursor_close)> cursor(cursor_raw, &mdb_cursor_close);

    auto valid_channel_key = [&](std::string_view key_sv) {
        if (!key_sv.starts_with(prefix))
            return false;
        const auto rest = key_sv.substr(prefix.size());
        const auto colon = rest.find(':');
        return colon != std::string_view::npos
            && parse_int64(rest.substr(0, colon)).has_value();
    };

    MDB_val mkey = {prefix.size(), const_cast<void *>(static_cast<const void *>(prefix.data()))};
    MDB_val mval;

    // Pass 1: count only — no per-key allocations, no sort. Keys are
    // channel:<zero-padded ts>:<id>, so cursor order is chronological.
    std::size_t count = 0;
    int rc = mdb_cursor_get(cursor.get(), &mkey, &mval, MDB_SET_RANGE);
    while (rc == 0)
    {
        const std::string_view key_sv(static_cast<const char *>(mkey.mv_data), mkey.mv_size);
        if (!key_sv.starts_with(prefix))
            break;
        if (valid_channel_key(key_sv))
            ++count;
        rc = mdb_cursor_get(cursor.get(), &mkey, &mval, MDB_NEXT);
    }
    if (count <= k_mam_cache_max_messages_per_channel)
        return;

    // Pass 2: collect just the excess oldest keys (already chronological)
    // and delete them.
    const std::size_t excess = count - k_mam_cache_max_messages_per_channel;
    std::vector<std::string> dead;
    dead.reserve(excess);
    rc = mdb_cursor_get(cursor.get(), &mkey, &mval, MDB_SET_RANGE);
    while (rc == 0 && dead.size() < excess)
    {
        const std::string_view key_sv(static_cast<const char *>(mkey.mv_data), mkey.mv_size);
        if (!key_sv.starts_with(prefix))
            break;
        if (valid_channel_key(key_sv))
            dead.emplace_back(key_sv);
        rc = mdb_cursor_get(cursor.get(), &mkey, &mval, MDB_NEXT);
    }
    for (const auto &k : dead)
    {
        MDB_val del_key = {k.size(),
                           const_cast<void *>(static_cast<const void *>(k.data()))};
        mdb_del(txn, messages_dbi, &del_key, nullptr);
    }
}

} // namespace

void weechat::account::mam_cache_write_batch_commit()
{
    if (mam_cache_write_queue_.empty() || !mam_db_env)
    {
        mam_cache_write_queue_.clear();
        return;
    }

    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        std::unordered_set<std::string> pruned_channels;
        for (const auto &pending : mam_cache_write_queue_)
        {
            mam_cache_put_in_txn(txn.handle(), pending.dbi, pending.key, pending.value);
            if (pending.dbi == mam_dbi.messages.handle())
            {
                if (const auto channel = mam_cache_channel_from_message_key(pending.key);
                    !channel.empty())
                {
                    pruned_channels.emplace(channel);
                }
            }
        }
        for (const auto &channel : pruned_channels)
            mam_cache_prune_channel_messages(txn.handle(), mam_dbi.messages.handle(), channel);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore batch commit errors
    }
    mam_cache_write_queue_.clear();
}

void weechat::account::mam_cache_cleanup()
{
    mam_cache_write_batch_commit();

    try {
        if (mam_db_env)
        {
            // Don't call mdb_dbi_close() - it's not thread-safe and handles
            // are automatically cleaned up when the environment is closed
            mam_db_env.close();
            mam_db_env = nullptr;
        }
    } catch (const lmdb::error& ex) {
        weechat::UiPort::for_buffer(nullptr)->printf_error(
            fmt::format("xmpp: MAM cache cleanup failed - {}", ex.what()));
    }
}

void weechat::account::mam_cache_message(std::string_view channel_jid,
                                         std::string_view message_id,
                                         std::string_view from,
                                         time_t timestamp,
                                         std::string_view body,
                                         bool batched)
{
    if (!mam_db_env) return;

    // Key: channel_jid:timestamp:message_id
    const std::string key = fmt::format("{}:{:020d}:{}", channel_jid, timestamp, message_id);
    // Value: from|timestamp|body
    const std::string value = fmt::format("{}|{}|{}", from, timestamp, body);

    try {
        if (batched) {
            mam_cache_write_queue_.push_back(
                {mam_dbi.messages.handle(), key, value});
            return;
        }

        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        mam_cache_put_in_txn(txn.handle(), mam_dbi.messages.handle(), key, value);
        mam_cache_prune_channel_messages(txn.handle(), mam_dbi.messages.handle(), channel_jid);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore cache write errors
    }
}

void weechat::account::mam_cache_retract_message(std::string_view channel_jid, std::string_view message_id)
{
    if (!mam_db_env || message_id.empty()) return;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        
        // Key: channel_jid:message_id
        std::string key = fmt::format("{}:{}", channel_jid, message_id);
        
        // Value: just a marker (timestamp when retracted)
        time_t now = time(nullptr);
        
        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v = {sizeof(now), &now};
        
        mdb_put(txn.handle(), mam_dbi.retractions.handle(), &k, &v, 0);
        
        txn.commit();
    } catch (const lmdb::error& ex) {
        // Silently ignore cache write errors
    }
}

bool weechat::account::mam_cache_is_retracted(std::string_view channel_jid, std::string_view message_id)
{
    if (!mam_db_env || message_id.empty()) return false;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);
        
        // Key: channel_jid:message_id
        std::string key = fmt::format("{}:{}", channel_jid, message_id);
        
        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v;
        
        int rc = mdb_get(txn.handle(), mam_dbi.retractions.handle(), &k, &v);
        txn.abort();
        
        return (rc == 0);  // Message is retracted if key exists
    } catch (const lmdb::error& ex) {
        return false;
    }
}

void weechat::account::mam_cache_load_messages(std::string_view channel_jid, struct t_gui_buffer *buffer)
{
    if (!mam_db_env || !buffer) return;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);
        
        MDB_cursor *cursor_raw = nullptr;
        mdb_cursor_open(txn.handle(), mam_dbi.messages.handle(), &cursor_raw);
        std::unique_ptr<MDB_cursor, decltype(&mdb_cursor_close)> cursor(cursor_raw, &mdb_cursor_close);

        // Preload retractions for this channel (single cursor scan instead of
        // per-message LMDB transactions — avoids hundreds of txn open/close cycles).
        const std::string retract_prefix = fmt::format("{}:", channel_jid);
        MDB_val rk = {retract_prefix.size(), (void*)retract_prefix.data()};
        MDB_val rv;
        MDB_cursor *rcursor_raw = nullptr;
        mdb_cursor_open(txn.handle(), mam_dbi.retractions.handle(), &rcursor_raw);
        std::unique_ptr<MDB_cursor, decltype(&mdb_cursor_close)> rcursor(rcursor_raw, &mdb_cursor_close);
        std::unordered_set<std::string> retracted_ids;
        int rrc = mdb_cursor_get(rcursor.get(), &rk, &rv, MDB_SET_RANGE);
        while (rrc == 0)
        {
            std::string_view rkv(static_cast<const char*>(rk.mv_data), rk.mv_size);
            if (!rkv.starts_with(retract_prefix))
                break;
            size_t colon = rkv.find(':');
            if (colon != std::string_view::npos)
                retracted_ids.emplace(rkv.substr(colon + 1));
            rrc = mdb_cursor_get(rcursor.get(), &rk, &rv, MDB_NEXT);
        }
        rcursor.reset();

        struct cached_message_row {
            time_t timestamp = 0;
            std::string message_id;
            std::string from;
            std::string body;
            bool is_retracted = false;
        };

        // Keys sort ascending by timestamp (zero-padded). Walk backwards
        // from the channel's last key collecting just the newest
        // k_mam_cache_load_limit valid rows, instead of reading every row
        // into memory and partial-sorting. A bound key with the prefix's
        // trailing ':' bumped to ';' sorts after every channel key.
        const std::string prefix = fmt::format("{}:", channel_jid);
        std::string bound = prefix;
        bound.back() = ';';
        MDB_val key = {bound.size(), const_cast<void *>(static_cast<const void *>(bound.data()))};
        MDB_val value;

        std::vector<cached_message_row> rows;
        rows.reserve(k_mam_cache_load_limit);

        int rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_SET_RANGE);
        if (rc == 0)
            rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_PREV);
        else
            rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_LAST);
        while (rc == 0 && rows.size() < k_mam_cache_load_limit)
        {
            const std::string_view key_sv(static_cast<const char *>(key.mv_data), key.mv_size);
            if (!key_sv.starts_with(prefix))
            {
                // Keys of later channels sort below the bound: skip them;
                // stop once the walk drops below this channel's prefix.
                if (key_sv < std::string_view(prefix))
                    break;
                rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_PREV);
                continue;
            }

            const auto colon1 = key_sv.find(':', prefix.size());
            const auto colon2 = colon1 == std::string_view::npos
                ? std::string_view::npos
                : key_sv.find(':', colon1 + 1);
            if (colon1 == std::string_view::npos || colon2 == std::string_view::npos)
            {
                rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_PREV);
                continue;
            }

            const std::string message_id(key_sv.substr(colon2 + 1));
            const std::string value_str(static_cast<const char *>(value.mv_data), value.mv_size);
            const auto pos1 = value_str.find('|');
            const auto pos2 = pos1 == std::string::npos
                ? std::string::npos
                : value_str.find('|', pos1 + 1);
            if (pos1 == std::string::npos || pos2 == std::string::npos)
            {
                rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_PREV);
                continue;
            }

            const auto ts = parse_int64(value_str.substr(pos1 + 1, pos2 - pos1 - 1));
            if (!ts)
            {
                rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_PREV);
                continue;
            }

            rows.push_back({
                static_cast<time_t>(*ts),
                message_id,
                value_str.substr(0, pos1),
                value_str.substr(pos2 + 1),
                !message_id.empty() && retracted_ids.contains(message_id),
            });

            rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_PREV);
        }

        std::ranges::sort(rows, {}, &cached_message_row::timestamp);

        int count = 0;
        for (const auto &row : rows)
        {
            std::string tags = row.is_retracted
                ? "xmpp_cached,xmpp_retracted,no_highlight"
                : "xmpp_cached,no_highlight";
            if (!row.message_id.empty())
                tags += fmt::format(",id_{}", row.message_id);

            if (row.is_retracted)
            {
                weechat::UiPort::for_buffer(buffer)->printf_date_tags(row.timestamp, tags.c_str(),
                    fmt::format("{}{}\t{}[Message deleted]{}",
                                weechat::RuntimePort::default_runtime().color("darkgray"), row.from,
                                weechat::RuntimePort::default_runtime().color("darkgray"),
                                weechat::RuntimePort::default_runtime().color("resetcolor")));
            }
            else
            {
                weechat::UiPort::for_buffer(buffer)->printf_date_tags(row.timestamp, tags.c_str(),
                    fmt::format("{}{}\t{}",
                                weechat::RuntimePort::default_runtime().color("darkgray"), row.from, row.body));
            }
            ++count;
        }
        
        cursor.reset();
        txn.abort();
        
        // Only print the summary count — skip individual message replay.
        // The subsequent MAM fetch will populate the buffer with fresh messages;
        // replaying up to 100 cached messages via weechat_printf_date_tags per
        // channel during the join flood triggers expensive GUI redraws.
        if (count > 0)
        {
            weechat::UiPort::for_buffer(buffer)->printf_network(
                fmt::format("--- {} cached messages available (MAM fetch will refresh)", count));
        }
    } catch (const lmdb::error& ex) {
        // Silently ignore read errors
    } catch (const std::exception& ex) {
        // Silently ignore parsing errors
    }
}

void weechat::account::mam_cache_clear_messages(std::string_view channel_jid)
{
    if (!mam_db_env) return;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        
        MDB_cursor *cursor_raw = nullptr;
        mdb_cursor_open(txn.handle(), mam_dbi.messages.handle(), &cursor_raw);
        std::unique_ptr<MDB_cursor, decltype(&mdb_cursor_close)> cursor(cursor_raw, &mdb_cursor_close);

        // Start with channel prefix
        const std::string prefix = fmt::format("{}:", channel_jid);
        MDB_val key = {prefix.size(), (void*)prefix.data()};
        MDB_val value;
        
        int rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_SET_RANGE);
        
        while (rc == 0)
        {
            std::string key_str((char*)key.mv_data, key.mv_size);
            
            // Check if key still belongs to our channel
            if (key_str.substr(0, prefix.size()) != prefix)
                break;
            
            // Delete this entry
            mdb_cursor_del(cursor.get(), 0);
            
            // Move to next
            rc = mdb_cursor_get(cursor.get(), &key, &value, MDB_NEXT);
        }
        
        cursor.reset();
        txn.commit();
    } catch (const lmdb::error& ex) {
        // Silently ignore errors
    }
}

void weechat::account::pm_open_register(std::string_view pm_jid)
{
    if (!mam_db_env || pm_jid.empty()) return;

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);

        static const char *value = "1";
        MDB_val k = {pm_jid.size(), const_cast<void *>(static_cast<const void *>(pm_jid.data()))};
        MDB_val v = {1, const_cast<void *>(static_cast<const void *>(value))};
        mdb_put(txn.handle(), mam_dbi.pm_open.handle(), &k, &v, 0);

        txn.commit();
    } catch (const lmdb::error&) {}
}

void weechat::account::pm_open_unregister(std::string_view pm_jid)
{
    if (!mam_db_env || pm_jid.empty()) return;

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);

        MDB_val k = {pm_jid.size(), const_cast<void *>(static_cast<const void *>(pm_jid.data()))};
        mdb_del(txn.handle(), mam_dbi.pm_open.handle(), &k, nullptr);

        txn.commit();
    } catch (const lmdb::error&) {}
}

std::vector<std::string> weechat::account::pm_open_list()
{
    std::vector<std::string> result;
    if (!mam_db_env) return result;

    static constexpr std::string_view marker = "__pm_open_migrated_v1";
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);

        MDB_cursor *cursor = nullptr;
        if (mdb_cursor_open(txn.handle(), mam_dbi.pm_open.handle(), &cursor) != 0)
        {
            txn.abort();
            return result;
        }

        MDB_val k {};
        MDB_val v;
        int rc = mdb_cursor_get(cursor, &k, &v, MDB_FIRST);
        while (rc == 0)
        {
            std::string_view kv(static_cast<const char*>(k.mv_data), k.mv_size);
            if (kv != marker)
                result.emplace_back(kv);
            rc = mdb_cursor_get(cursor, &k, &v, MDB_NEXT);
        }

        mdb_cursor_close(cursor);
        txn.abort();
    } catch (const lmdb::error&) {}

    return result;
}

time_t weechat::account::mam_cache_get_last_timestamp(std::string_view channel_jid)
{
    if (!mam_db_env) return 0;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);
        
        MDB_val key = {channel_jid.size(), (void*)channel_jid.data()};
        MDB_val value;
        
        if (mdb_get(txn.handle(), mam_dbi.timestamps.handle(), &key, &value) == 0)
        {
            time_t ts = 0;
            if (value.mv_size == sizeof(time_t))
            {
                memcpy(&ts, value.mv_data, sizeof(time_t));
            }
            txn.abort();
            return ts;
        }
        
        txn.abort();
    } catch (const lmdb::error& ex) {
        // Silently ignore read errors
    }
    
    return 0;
}

void weechat::account::mam_cache_set_last_timestamp(std::string_view channel_jid, time_t timestamp)
{
    if (!mam_db_env) return;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        
        MDB_val key = {channel_jid.size(), (void*)channel_jid.data()};
        MDB_val value = {sizeof(timestamp), &timestamp};
        
        mdb_put(txn.handle(), mam_dbi.timestamps.handle(), &key, &value, 0);
        
        txn.commit();
    } catch (const lmdb::error& ex) {
        // Silently ignore write errors
    }
}

std::string weechat::account::mam_cursor_get(std::string_view key)
{
    if (!mam_db_env) return {};

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);

        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v;

        if (mdb_get(txn.handle(), mam_dbi.cursors.handle(), &k, &v) == 0)
        {
            std::string result(static_cast<const char*>(v.mv_data), v.mv_size);
            txn.abort();
            return result;
        }

        txn.abort();
    } catch (const lmdb::error& ex) {
        // Silently ignore read errors
    }

    return {};
}

void weechat::account::mam_cursor_set(std::string_view key, std::string_view cursor_id)
{
    if (!mam_db_env || cursor_id.empty()) return;

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);

        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v = {cursor_id.size(), (void*)cursor_id.data()};

        mdb_put(txn.handle(), mam_dbi.cursors.handle(), &k, &v, 0);

        txn.commit();
    } catch (const lmdb::error& ex) {
        // Silently ignore write errors
    }
}

void weechat::account::mam_cursor_clear(std::string_view key)
{
    if (!mam_db_env) return;

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);

        MDB_val k = {key.size(), (void*)key.data()};
        mdb_del(txn.handle(), mam_dbi.cursors.handle(), &k, nullptr);

        txn.commit();
    } catch (const lmdb::error& ex) {
        // Silently ignore delete errors (key may not exist)
    }
}

bool weechat::account::feed_item_seen(std::string_view feed_key, std::string_view item_id)
{
    if (item_id.empty())
        return false;

    const std::string key = feed_seen_storage_key(feed_key, item_id);
    if (feed_seen_keys_.contains(key))
        return true;

    if (!mam_db_env)
        return false;

    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, MDB_RDONLY);
        MDB_val k = {key.size(), const_cast<void *>(static_cast<const void *>(key.data()))};
        MDB_val v;
        const bool found = (mdb_get(txn.handle(), mam_dbi.feed_seen.handle(), &k, &v) == 0);
        txn.abort();
        if (found)
            feed_seen_keys_.insert(key);
        return found;
    } catch (const lmdb::error&) {
        return false;
    }
}

void weechat::account::feed_item_mark_seen(std::string_view feed_key, std::string_view item_id)
{
    if (item_id.empty())
        return;

    const std::string key = feed_seen_storage_key(feed_key, item_id);
    feed_seen_keys_.insert(key);

    if (!mam_db_env)
        return;

    static const char *val_str = "1";
    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        MDB_val k = {key.size(), const_cast<void *>(static_cast<const void *>(key.data()))};
        MDB_val v = {1, const_cast<void *>(static_cast<const void *>(val_str))};
        mdb_put(txn.handle(), mam_dbi.feed_seen.handle(), &k, &v, 0);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore write errors
    }
}

void weechat::account::feed_seen_sync_from_cache()
{
    feed_seen_keys_.clear();
    if (!mam_db_env)
        return;

    static constexpr std::string_view marker = "__feed_seen_migrated_v1";
    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, MDB_RDONLY);

        MDB_cursor *cursor = nullptr;
        if (mdb_cursor_open(txn.handle(), mam_dbi.feed_seen.handle(), &cursor) != 0)
        {
            txn.abort();
            return;
        }

        MDB_val k {};
        MDB_val v;
        int rc = mdb_cursor_get(cursor, &k, &v, MDB_FIRST);
        while (rc == 0)
        {
            std::string_view kv(static_cast<const char*>(k.mv_data), k.mv_size);
            if (kv != marker)
                feed_seen_keys_.emplace(kv);
            rc = mdb_cursor_get(cursor, &k, &v, MDB_NEXT);
        }

        mdb_cursor_close(cursor);
        txn.abort();
    } catch (const lmdb::error&) {
        // Return whatever we loaded
    }
}

void weechat::account::feed_open_register(std::string_view feed_key)
{
    if (feed_key.empty()) return;

    feed_open_keys_.insert(std::string(feed_key));

    if (!mam_db_env) return;

    static const char *val_str = "1";
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        MDB_val k = {feed_key.size(), const_cast<void *>(static_cast<const void *>(feed_key.data()))};
        MDB_val v = {1, const_cast<void *>(static_cast<const void *>(val_str))};
        mdb_put(txn.handle(), mam_dbi.feed_open.handle(), &k, &v, 0);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore write errors
    }
}

void weechat::account::feed_open_unregister(std::string_view feed_key)
{
    if (feed_key.empty()) return;

    feed_open_keys_.erase(std::string(feed_key));

    if (!mam_db_env) return;

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        MDB_val k = {feed_key.size(), const_cast<void *>(static_cast<const void *>(feed_key.data()))};
        mdb_del(txn.handle(), mam_dbi.feed_open.handle(), &k, nullptr);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore delete errors
    }
}

bool weechat::account::feed_is_open(const std::string_view feed_key) const
{
    return !feed_key.empty() && feed_open_keys_.contains(std::string(feed_key));
}

void weechat::account::feed_open_sync_from_cache()
{
    feed_open_keys_.clear();
    for (const auto &feed_key : feed_open_list())
        feed_open_keys_.insert(feed_key);
}

void weechat::account::feed_dismiss(std::string_view feed_key)
{
    if (feed_key.empty()) return;

    feed_open_unregister(feed_key);

    const auto slash = feed_key.find('/');
    if (slash == std::string_view::npos) return;

    const std::string service{feed_key.substr(0, slash)};
    const std::string node{feed_key.substr(slash + 1)};

    if (auto def_it = pubsub_mam_deferred_feeds.find(service);
        def_it != pubsub_mam_deferred_feeds.end())
    {
        auto &deferred = def_it->second;
        std::erase(deferred, std::string(feed_key));
        if (deferred.empty())
            pubsub_mam_deferred_feeds.erase(def_it);
    }

    for (auto it = pubsub_mam_queries.begin(); it != pubsub_mam_queries.end();)
    {
        const auto &[_, pq] = *it;
        if (pq.service == service && pq.node == node)
            it = pubsub_mam_queries.erase(it);
        else
            ++it;
    }

    for (auto it = pubsub_fetch_ids.begin(); it != pubsub_fetch_ids.end();)
    {
        const auto &[_, fi] = *it;
        if (fi.service == service && fi.node == node)
            it = pubsub_fetch_ids.erase(it);
        else
            ++it;
    }
}

std::vector<std::string> weechat::account::feed_open_list()
{
    std::vector<std::string> result;
    if (!mam_db_env) return result;

    static constexpr std::string_view marker = "__feed_open_migrated_v1";
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);

        MDB_cursor *cursor = nullptr;
        if (mdb_cursor_open(txn.handle(), mam_dbi.feed_open.handle(), &cursor) != 0)
        {
            txn.abort();
            return result;
        }

        MDB_val k {};
        MDB_val v;
        int rc = mdb_cursor_get(cursor, &k, &v, MDB_FIRST);
        while (rc == 0)
        {
            std::string_view kv(static_cast<const char*>(k.mv_data), k.mv_size);
            if (kv != marker)
                result.emplace_back(kv);
            rc = mdb_cursor_get(cursor, &k, &v, MDB_NEXT);
        }

        mdb_cursor_close(cursor);
        txn.abort();
    } catch (const lmdb::error&) {
        // Return whatever we got
    }

    return result;
}

void weechat::account::mam_cache_store_omemo_plaintext_ids(std::string_view channel_jid,
                                                           const std::vector<std::string> &msg_ids,
                                                           std::string_view body,
                                                           bool batched)
{
    if (!mam_db_env || channel_jid.empty() || body.empty() || msg_ids.empty())
        return;

    try {
        if (batched) {
            const std::string body_str(body);
            for (const std::string &msg_id : msg_ids) {
                if (msg_id.empty())
                    continue;
                mam_cache_write_queue_.push_back({
                    mam_dbi.omemo_plaintext.handle(),
                    fmt::format("{}:{}", channel_jid, msg_id),
                    body_str});
            }
            return;
        }

        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        for (const std::string &msg_id : msg_ids) {
            if (msg_id.empty())
                continue;
            const std::string key = fmt::format("{}:{}", channel_jid, msg_id);
            mam_cache_put_in_txn(txn.handle(), mam_dbi.omemo_plaintext.handle(), key, body);
        }
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore write errors
    }
}

void weechat::account::mam_cache_store_omemo_plaintext(std::string_view channel_jid,
                                                       std::string_view msg_id,
                                                       std::string_view body)
{
    const std::vector<std::string> ids{std::string(msg_id)};
    mam_cache_store_omemo_plaintext_ids(channel_jid, ids, body, false);
}

std::expected<std::string, std::string> weechat::account::mam_cache_lookup_omemo_plaintext(
    std::string_view channel_jid, std::string_view msg_id)
{
    if (!mam_db_env || channel_jid.empty() || msg_id.empty()) return std::unexpected("invalid args");

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);

        std::string key = fmt::format("{}:{}", channel_jid, msg_id);
        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v;

        if (mdb_get(txn.handle(), mam_dbi.omemo_plaintext.handle(), &k, &v) == 0)
        {
            std::string body(static_cast<const char*>(v.mv_data), v.mv_size);
            txn.abort();
            return body;
        }

        txn.abort();
    } catch (const lmdb::error&) {
        // Silently ignore read errors
    }

    return std::unexpected("not found or db error");
}

void weechat::account::mam_cache_store_download_paths(std::string_view channel_jid,
                                                      std::string_view stable_id,
                                                      std::string_view saved_path)
{
    if (!mam_db_env || channel_jid.empty() || stable_id.empty() || saved_path.empty())
        return;

    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);

        const std::string key = fmt::format("{}:{}", channel_jid, stable_id);
        mam_cache_put_in_txn(txn.handle(), mam_dbi.esfs_downloads.handle(), key, saved_path);
        mam_cache_put_in_txn(txn.handle(), mam_dbi.image_previews.handle(), key, saved_path);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore write errors
    }
}

void weechat::account::mam_cache_store_esfs_download(std::string_view channel_jid,
                                                      std::string_view stable_id,
                                                      std::string_view saved_path)
{
    if (!mam_db_env || channel_jid.empty() || stable_id.empty() || saved_path.empty()) return;

    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);

        const std::string key = fmt::format("{}:{}", channel_jid, stable_id);
        mam_cache_put_in_txn(txn.handle(), mam_dbi.esfs_downloads.handle(), key, saved_path);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore write errors
    }
}

std::expected<std::string, std::string> weechat::account::mam_cache_lookup_esfs_download(
    std::string_view channel_jid, std::string_view stable_id)
{
    if (!mam_db_env || channel_jid.empty() || stable_id.empty()) return std::unexpected("invalid args");

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);

        std::string key = fmt::format("{}:{}", channel_jid, stable_id);
        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v;

        if (mdb_get(txn.handle(), mam_dbi.esfs_downloads.handle(), &k, &v) == 0)
        {
            std::string path(static_cast<const char*>(v.mv_data), v.mv_size);
            txn.abort();
            return path;
        }

        txn.abort();
    } catch (const lmdb::error&) {
        // Silently ignore read errors
    }

    return std::unexpected("not found or db error");
}

void weechat::account::mam_cache_store_image_preview(std::string_view channel_jid,
                                                     std::string_view stable_id,
                                                     std::string_view local_path)
{
    if (!mam_db_env || channel_jid.empty() || stable_id.empty() || local_path.empty()) return;

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);

        std::string key = fmt::format("{}:{}", channel_jid, stable_id);
        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v = {local_path.size(), (void*)local_path.data()};

        mdb_put(txn.handle(), mam_dbi.image_previews.handle(), &k, &v, 0);
        txn.commit();
    } catch (const lmdb::error&) {
        // Silently ignore write errors
    }
}

std::expected<std::string, std::string> weechat::account::mam_cache_lookup_image_preview(
    std::string_view channel_jid, std::string_view stable_id)
{
    if (!mam_db_env || channel_jid.empty() || stable_id.empty()) return std::unexpected("invalid args");

    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);

        std::string key = fmt::format("{}:{}", channel_jid, stable_id);
        MDB_val k = {key.size(), (void*)key.data()};
        MDB_val v;

        if (mdb_get(txn.handle(), mam_dbi.image_previews.handle(), &k, &v) == 0)
        {
            std::string path(static_cast<const char*>(v.mv_data), v.mv_size);
            txn.abort();
            if (std::filesystem::is_regular_file(path))
                return path;
            return std::unexpected("cached path missing");
        }

        txn.abort();
    } catch (const lmdb::error&) {
        // Silently ignore read errors
    }

    return std::unexpected("not found or db error");
}

void weechat::account::send_bookmarks()
{
    // XEP-0402: PEP Native Bookmarks.
    // Build a PEP publish IQ for the urn:xmpp:bookmarks:1 node.
    //
    // NOTE: We intentionally omit <publish-options> even though XEP-0402 §5
    // recommends it.  Sending publish-options with pubsub#access_model=whitelist
    // causes some servers (e.g. older Ejabberd) to close the stream with
    // undefined-condition when the node already exists with a different
    // access model.  PEP nodes are inherently owner-only, so the access model
    // precondition adds no security and only risks breaking compatibility.
    //
    // If there are no bookmarks, skip the PEP publish entirely — XEP-0060
    // §7.1 requires at least one <item> in a publish request; an empty
    // <publish> is invalid. The legacy private-XML copy is still cleared.
    if (bookmarks.empty())
    {
        send_legacy_bookmarks();
        return;
    }

    // <iq type='set' id='...'>
    //   <pubsub xmlns='http://jabber.org/protocol/pubsub'>
    //     <publish node='urn:xmpp:bookmarks:1'>
    //       <item id='roomjid@conference.example.org'>
    //         <conference xmlns='urn:xmpp:bookmarks:1' name='...' autojoin='true'>
    //           <nick>...</nick>
    //         </conference>
    //       </item>
    //     </publish>
    //   </pubsub>
    // </iq>

    // conference spec — <conference xmlns='urn:xmpp:bookmarks:1' ...>
    struct conference_spec : stanza::spec {
        conference_spec(const weechat::account::bookmark_item &bm, xmpp_ctx_t *ctx) : spec("conference") {
            attr("xmlns", "urn:xmpp:bookmarks:1");
            if (!bm.name.empty())  attr("name", bm.name);
            if (bm.autojoin)       attr("autojoin", "true");
            if (!bm.nick.empty()) {
                struct nick_spec : stanza::spec {
                    nick_spec(std::string_view s) : spec("nick") { text(s); }
                } nick_ch(bm.nick);
                child(nick_ch);
            }
            // XEP-0492: persist per-chat notification preference in <extensions>,
            // preserving identity-scoped elements and <advanced/> subtrees.
            if (!bm.notify_elements.empty() || !bm.notify_setting.empty()) {
                struct extensions_spec : stanza::spec {
                    extensions_spec(stanza::spec notify) : spec("extensions") {
                        child(std::move(notify));
                    }
                } ext_ch(::xmpp::make_notify_spec(ctx, bm.notify_elements,
                                                  bm.notify_setting));
                child(ext_ch);
            }
        }
    };

    auto publish_el = stanza::xep0060::publish("urn:xmpp:bookmarks:1");
    for (const auto& [_, bookmark] : bookmarks)
    {
        conference_spec conf_ch(bookmark, context);
        publish_el.item(stanza::xep0060::item().id(bookmark.jid).payload(conf_ch));
    }

    auto iq_s = stanza::iq().type("set").id(stanza::uuid(context));
    static_cast<stanza::xep0060::iq&>(iq_s)
        .pubsub(stanza::xep0060::pubsub().publish(publish_el));
    connection.send(iq_s.build(context).get());

    // XEP-0049: dual-write the same list to legacy private XML storage.
    send_legacy_bookmarks();
}

void weechat::account::send_legacy_bookmarks()
{
    // XEP-0049/XEP-0048: write the full bookmark list to private XML
    // storage so servers without PEP bookmarks (older ejabberd) and
    // legacy clients see the same data as the PEP copy. Fire-and-forget
    // like the PEP publish; servers without private storage error the IQ.
    // An empty list writes an empty <storage/>, clearing the legacy copy
    // (the PEP side uses retract for that case).
    //   <iq type='set'><query xmlns='jabber:iq:private'>
    //     <storage xmlns='storage:bookmarks'>
    //       <conference jid='...' autojoin='true' name='...'><nick>..</nick></conference>
    //     </storage>
    //   </query></iq>
    struct conference_spec : stanza::spec {
        explicit conference_spec(const weechat::account::bookmark_item &bm) : spec("conference") {
            attr("jid", bm.jid);
            if (!bm.name.empty())  attr("name", bm.name);
            if (bm.autojoin)       attr("autojoin", "true");
            if (!bm.nick.empty()) {
                struct nick_spec : stanza::spec {
                    nick_spec(std::string_view s) : spec("nick") { text(s); }
                } nick_ch(bm.nick);
                child(nick_ch);
            }
        }
    };

    stanza::xep0049::storage storage_el;
    for (const auto& [_, bookmark] : bookmarks)
    {
        conference_spec conf_ch(bookmark);
        storage_el.child(conf_ch);
    }

    auto iq_s = stanza::iq().type("set").id(stanza::uuid(context));
    static_cast<stanza::xep0049::iq&>(iq_s)
        .query(stanza::xep0049::query().bookmarks(storage_el));
    connection.send(iq_s.build(context).get());
}

// XEP-0402 §3.5: Remove a bookmark via PubSub <retract> with notify='true'.
// This sends a targeted retract for the single item instead of re-publishing
// the remaining bookmarks, which is the correct spec-mandated behaviour.
void weechat::account::retract_bookmark(std::string_view jid_sv)
{
    auto retract_el = stanza::xep0060::retract("urn:xmpp:bookmarks:1")
        .notify(true)
        .item(stanza::xep0060::item().id(jid_sv));
    auto iq_s = stanza::iq().type("set").id(stanza::uuid(context));
    static_cast<stanza::xep0060::iq&>(iq_s)
        .pubsub(stanza::xep0060::pubsub().retract(retract_el));
    connection.send(iq_s.build(context).get());

    // XEP-0049: rewrite the legacy private-XML copy without the retracted
    // bookmark (caller has already erased it from the map).
    send_legacy_bookmarks();
}

// Capability cache implementation (XEP-0115)

void weechat::account::caps_cache_load()
{
    if (!mam_db_env) return;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);
        
        MDB_cursor *cursor_raw = nullptr;
        mdb_cursor_open(txn.handle(), mam_dbi.capabilities.handle(), &cursor_raw);
        std::unique_ptr<MDB_cursor, decltype(&mdb_cursor_close)> cursor(cursor_raw, &mdb_cursor_close);

        MDB_val key, value;
        int count = 0;
        
        while (mdb_cursor_get(cursor.get(), &key, &value, MDB_NEXT) == 0)
        {
            std::string ver_hash((char*)key.mv_data, key.mv_size);
            std::string features_str((char*)value.mv_data, value.mv_size);
            
            // Parse features (stored as comma-separated)
            std::vector<std::string> features;
            for (auto r : std::views::split(features_str, ','))
                features.emplace_back(r.begin(), r.end());
            
            caps_cache[ver_hash] = features;
            count++;
        }
        
        cursor.reset();
        txn.abort();
        
        if (count > 0)
        {
            weechat::UiPort::for_buffer(buffer)->printf_network(
                fmt::format("Loaded {} capability entries from cache", count));
        }
    } catch (const lmdb::error& ex) {
        // Silently ignore read errors
    }
}

void weechat::account::caps_cache_save(std::string_view verification_hash, 
                                        const std::vector<std::string>& features)
{
    if (!mam_db_env) return;
    
    // Store in memory cache
    caps_cache[std::string(verification_hash)] = features;
    
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        
        // Join features with commas
        std::string features_str = fmt::format("{}", fmt::join(features, ","));
        
        MDB_val key = {verification_hash.size(), (void*)verification_hash.data()};
        MDB_val value = {features_str.size(), (void*)features_str.data()};
        
        mdb_put(txn.handle(), mam_dbi.capabilities.handle(), &key, &value, 0);
        
        txn.commit();
    } catch (const lmdb::error& ex) {
        // Silently ignore write errors
    }
}

bool weechat::account::caps_cache_get(std::string_view verification_hash,
                                       std::vector<std::string>& features)
{
    if (auto it = caps_cache.find(std::string(verification_hash)); it != caps_cache.end())
    {
        auto& [_, fs] = *it;
        features = fs;
        return true;
    }
    return false;
}

namespace {

[[nodiscard]] auto parse_stream_ext_cache_value(std::string_view value) -> stream_ext_cache_caps
{
    stream_ext_cache_caps caps;
    for (auto part : value | std::views::split(','))
    {
        const std::string token(part.begin(), part.end());
        if (token.starts_with("sm="))
        {
            if (token == "sm=1")
                caps.sm = true;
            else if (token == "sm=0")
                caps.sm = false;
        }
        else if (token.starts_with("csi="))
        {
            if (token == "csi=1")
                caps.csi = true;
            else if (token == "csi=0")
                caps.csi = false;
        }
    }
    return caps;
}

[[nodiscard]] auto format_stream_ext_cache_value(const stream_ext_cache_caps &caps) -> std::string
{
    std::string out;
    if (caps.sm)
        out += *caps.sm ? "sm=1" : "sm=0";
    if (caps.csi)
    {
        if (!out.empty())
            out += ',';
        out += *caps.csi ? "csi=1" : "csi=0";
    }
    return out;
}

}  // namespace

stream_ext_cache_caps
weechat::account::stream_ext_cache_get(std::string_view domain) const
{
    if (domain.empty() || !mam_db_env)
        return {};

    const std::string key = fmt::format("stream_ext:{}", domain);
    try
    {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, MDB_RDONLY);
        MDB_val mdb_key {
            .mv_size = key.size(),
            .mv_data = const_cast<void *>(static_cast<const void *>(key.data())),
        };
        MDB_val mdb_value {};
        if (mdb_get(txn.handle(), mam_dbi.capabilities.handle(), &mdb_key, &mdb_value) != 0)
            return {};

        const std::string_view value(static_cast<const char *>(mdb_value.mv_data),
                                     mdb_value.mv_size);
        return parse_stream_ext_cache_value(value);
    }
    catch (const lmdb::error &)
    {
        return {};
    }
}

void weechat::account::stream_ext_cache_set(std::string_view domain,
                                            stream_ext ext,
                                            bool available)
{
    if (domain.empty() || !mam_db_env)
        return;

    auto caps = stream_ext_cache_get(domain);
    switch (ext)
    {
    case stream_ext::sm:
        caps.sm = available;
        break;
    case stream_ext::csi:
        caps.csi = available;
        break;
    }

    const std::string value = format_stream_ext_cache_value(caps);
    if (value.empty())
        return;

    const std::string key = fmt::format("stream_ext:{}", domain);
    try
    {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        mam_cache_put_in_txn(txn.handle(), mam_dbi.capabilities.handle(), key, value);
        txn.commit();
    }
    catch (const lmdb::error &)
    {
    }
}

void weechat::account::muc_title_cache_put(
    const std::string_view room_jid,
    const std::string_view title)
{
    if (!mam_db_env || room_jid.empty() || title.empty())
        return;

    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, 0);
        mam_cache_put_in_txn(txn.handle(), mam_dbi.muc_titles.handle(), room_jid, title);
        txn.commit();
    } catch (const lmdb::error &) {
    }
}

std::optional<std::string> weechat::account::muc_title_cache_get(
    const std::string_view room_jid)
{
    if (!mam_db_env || room_jid.empty())
        return std::nullopt;

    try {
        lmdb::txn parent_transaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parent_transaction, MDB_RDONLY);
        MDB_val key{room_jid.size(), const_cast<void *>(static_cast<const void *>(room_jid.data()))};
        MDB_val value{};
        if (mdb_get(txn.handle(), mam_dbi.muc_titles.handle(), &key, &value) != 0)
            return std::nullopt;
        return std::string(static_cast<const char *>(value.mv_data), value.mv_size);
    } catch (const lmdb::error &) {
        return std::nullopt;
    }
}

void weechat::account::peer_features_update(std::string_view jid,
                                            const std::vector<std::string>& features)
{
    if (jid.empty() || features.empty())
        return;

    std::string bare(jid);
    if (const auto slash = bare.find('/'); slash != std::string::npos)
        bare.resize(slash);

    auto &merged = peer_features[bare];
    for (const auto &feature : features)
        merged.insert(feature);
}

bool weechat::account::peer_supports_feature(std::string_view jid,
                                             std::string_view feature) const
{
    if (jid.empty() || feature.empty())
        return false;

    std::string_view bare = jid;
    std::string bare_storage;
    if (const auto slash = jid.find('/'); slash != std::string_view::npos)
    {
        bare_storage = std::string(jid.substr(0, slash));
        bare = bare_storage;
    }

    auto it = peer_features.find(bare);
    if (it == peer_features.end())
        return false;

    const auto& [_, features] = *it;
    return features.contains(feature);
}

bool weechat::account::peer_has_legacy_axolotl_only(std::string_view jid) const
{
    static const std::string legacy_axolotl = "eu.siacs.conversations.axolotl";
    return peer_supports_feature(jid, legacy_axolotl);
}

// OG preview cache (XEP-0511) — keyed by URL, value is TAB-delimited title\tdesc\turl\timage
// TAB is used as delimiter because OG fields never legitimately contain raw TAB.

void weechat::account::og_cache_store(std::string_view url,
                                       const og_preview& preview)
{
    if (!mam_db_env || url.empty()) return;
    try {
        // Encode: replace any literal \t in field values with a space (safe lossy).
        auto sanitize = [](std::string_view s) {
            std::string out(s);
            std::ranges::for_each(out, [](char& c){ if (c == '\t') c = ' '; });
            return out;
        };
        std::string value = fmt::format("{}\t{}\t{}\t{}",
            sanitize(preview.title),
            sanitize(preview.description),
            sanitize(preview.url),
            sanitize(preview.image));

        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, 0);
        MDB_val k = {url.size(),   (void*)url.data()};
        MDB_val v = {value.size(), (void*)value.data()};
        mdb_put(txn.handle(), mam_dbi.og_previews.handle(), &k, &v, 0);
        txn.commit();
    } catch (const lmdb::error&) {}
}

std::expected<weechat::account::og_preview, std::string>
weechat::account::og_cache_lookup(std::string_view url)
{
    if (!mam_db_env || url.empty()) return std::unexpected("no db or empty url");
    try {
        lmdb::txn parentTransaction{nullptr};
        lmdb::txn txn = lmdb::txn::begin(mam_db_env, parentTransaction, MDB_RDONLY);
        MDB_val k = {url.size(), (void*)url.data()};
        MDB_val v{};
        if (mdb_get(txn.handle(), mam_dbi.og_previews.handle(), &k, &v) != 0)
            return std::unexpected("preview not found");
        std::string_view sv(static_cast<const char*>(v.mv_data), v.mv_size);
        // Split on \t into up to 4 fields: title, description, url, image
        og_preview p;
        std::array<std::string*, 4> fields = {&p.title, &p.description, &p.url, &p.image};
        size_t field_idx = 0;
        for (auto part : sv | std::views::split('\t')) {
            if (field_idx >= 4) break;
            *fields[field_idx++] = std::string(part.begin(), part.end());
        }
        return p;
    } catch (const lmdb::error&) {
        return std::unexpected("db error");
    }
}

// Client State Indication (XEP-0352) - Idle timer callback
