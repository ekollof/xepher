// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#pragma once

#include <cstdint>
#include <ctime>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <strophe.h>
#include "test_export.hh"
#include "xmpp/stanza_view.hh"

// Transparent hash/equality for unordered_(map|set) lookup by std::string_view.
struct transparent_string_hash {
    using is_transparent = void;
    [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept
    {
        return std::hash<std::string_view>{}(sv);
    }
    [[nodiscard]] std::size_t operator()(const std::string &s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }
    [[nodiscard]] std::size_t operator()(const char *s) const noexcept
    {
        return std::hash<std::string_view>{}(s);
    }
};

XMPP_TEST_EXPORT int char_cmp(const void *p1, const void *p2);

XMPP_TEST_EXPORT std::string unescape(std::string_view str);

[[nodiscard]] XMPP_TEST_EXPORT std::expected<std::uint32_t, std::string>
parse_uint32(std::string_view value);

// XEP-0198 §5: parse <enabled/> location (RFC 6120 §4.9.3.19 host:port or [ipv6]:port).
struct sm_reconnect_endpoint {
    std::string host;
    std::uint16_t port = 0;
};

[[nodiscard]] XMPP_TEST_EXPORT std::optional<sm_reconnect_endpoint>
parse_sm_location(std::string_view location);

[[nodiscard]] XMPP_TEST_EXPORT std::expected<std::int64_t, std::string>
parse_int64(std::string_view value);

// Parse a decimal floating-point value (full-string); a leading '+' is
// accepted even though std::from_chars rejects it.
[[nodiscard]] XMPP_TEST_EXPORT std::expected<double, std::string>
parse_double(std::string_view value);

// Format a local-time timestamp for MAM banners (YYYY-MM-DD HH:MM).
[[nodiscard]] XMPP_TEST_EXPORT std::string format_local_timestamp(std::time_t t);

// Unix-style tilde expansion for local paths.
//   ~ or ~/…   → $HOME (or getpwuid home if HOME unset)
//   ~user or ~user/… → getpwnam home; unknown user left unchanged
// Paths that do not start with '~' are returned unchanged.
[[nodiscard]] XMPP_TEST_EXPORT std::string expand_tilde_path(std::string_view path);

// Sanitize an upload filename: map anything outside [A-Za-z0-9._-] to '-',
// collapse dash runs, and strip leading/trailing dashes. Empty result is
// the caller's problem (upload paths fall back to "file").
[[nodiscard]] XMPP_TEST_EXPORT std::string sanitize_upload_filename(std::string_view name);

// Format a UTC timestamp for MAM filters and XEP-0319 idle (YYYY-MM-DDTHH:MMZ).
[[nodiscard]] XMPP_TEST_EXPORT std::string format_utc_timestamp(std::time_t t);

// XEP-0203: add <delay stamp='…'/> when retransmitting stanzas after SM resume.
[[nodiscard]] XMPP_TEST_EXPORT std::shared_ptr<xmpp_stanza_t>
sm_stanza_for_replay(xmpp_ctx_t *ctx,
                     std::time_t sent_at,
                     const std::shared_ptr<xmpp_stanza_t> &stanza);

// XEP-0393: Message Styling
XMPP_TEST_EXPORT std::string apply_xep393_styling(std::string_view text);

namespace stanza {
class spec;
}  // namespace stanza

// One styled run from the XEP-0393 scanner shared by the renderer above
// and XEP-0394 markup generation on send. For blockquote segments `text`
// is the raw line including the '>' marker; `terminated` means the line
// ended with a newline (blockquote) or a closing fence (preformatted).
struct xep393_segment {
    enum class Kind { plain, strong, emphasis, code, deleted, blockquote, preformatted };
    Kind kind = Kind::plain;
    std::string text;
    bool terminated = true;
};

[[nodiscard]] XMPP_TEST_EXPORT std::vector<xep393_segment>
scan_xep393_styling(std::string_view text);

struct generated_markup_span {
    enum class Kind { emphasis, strong, code, deleted, bcode, bquote };
    Kind kind;
    std::size_t start = 0;  // unicode code points into generated body
    std::size_t end = 0;
};

struct generated_markup {
    std::string body;
    std::vector<generated_markup_span> spans;
};

// XEP-0394 send side: derive markup from XEP-0393 ad-hoc syntax in `body`.
// Returns nullopt when the body contains no styling.
[[nodiscard]] XMPP_TEST_EXPORT std::optional<generated_markup>
generate_xep394_markup(std::string_view body);

[[nodiscard]] XMPP_TEST_EXPORT stanza::spec
build_xep394_markup(const generated_markup &generated);

// XEP-0394: Message Markup (receive-only)
// Returns a WeeChat-colour-coded string derived from `plain_text` using the
// <markup xmlns='urn:xmpp:markup:0'> child of `stanza`, or an empty string
// if no <markup> element is found.
[[nodiscard]] XMPP_TEST_EXPORT std::string apply_xep394_markup(
    xmpp::StanzaView stanza,
    std::string_view plain_text);

// Markdown renderer for Atom feed plain-text content.
// Converts a barebones subset of Markdown to WeeChat colour/attribute codes.
// Applied to <content type='text'> (or no type) Atom entries.
std::string apply_markdown_to_weechat(std::string_view text);

// Returns true if `mime` is an image type (starts with "image/").
XMPP_TEST_EXPORT bool is_image_mime_type(std::string_view mime);
// Inline media previews: images directly, videos via a static FFmpeg frame.
XMPP_TEST_EXPORT bool is_previewable_media_mime(std::string_view mime);
XMPP_TEST_EXPORT bool is_previewable_media_path(std::string_view path);

// Read image pixel dimensions from PNG/JPEG/GIF/WebP file headers.
// Returns {width, height} or {0, 0} if unsupported or unreadable.
XMPP_TEST_EXPORT std::pair<size_t, size_t> read_image_dimensions(std::string_view path);

// Terminal cell grid used for an inline media preview.
struct icat_grid {
    size_t columns = 0;
    size_t rows = 0;
};

// Fit an image into the preview box (40 columns, 20 rows) while preserving its
// aspect ratio. `cell_aspect` is cell height / cell width (terminal cells are
// taller than wide), so a portrait image shrinks its column count instead of
// being squashed. Unknown dimensions fall back to a neutral 40x10 grid.
[[nodiscard]] XMPP_TEST_EXPORT icat_grid fit_icat_grid(size_t pixel_width,
                                                       size_t pixel_height,
                                                       double cell_aspect);

// Compute icat -columns/-rows from pixel dimensions, using the terminal's
// reported cell shape (falls back to ~1:2 when the terminal does not report
// pixel metrics, e.g. tmux).
// Returns " -columns C -rows R" string (with leading space).
std::string icat_dimension_args(size_t pixel_width, size_t pixel_height);
