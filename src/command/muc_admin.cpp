// This Source Code Form is subject to the terms of the Mozilla Public
// License, version 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at http://mozilla.org/MPL/2.0/.

#include <strophe.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <iostream>
#include <sstream>
#include <utility>
#include <optional>
#include <memory>
#include <array>
#include <algorithm>
#include <ranges>
#include <string_view>
#include <span>
#include <expected>
#include <fmt/core.h>
#include <fmt/chrono.h>
#include <weechat/weechat-plugin.h>

#include "plugin.hh"
#include "weechat/runtime_port.hh"
#include "xmpp/stanza.hh"
#include "xmpp/node.hh"
#include "xmpp/iq_pubsub_feed.hh"
#include "xmpp/iq_adhoc.hh"
#include "xmpp/message_pep_feed.hh"
#include "xmpp/muc_join.hh"
#include "xmpp/xep-0054.inl"
#include "xmpp/xep-0292.inl"
#include "account.hh"
#include "user.hh"
#include "avatar.hh"
#include "channel.hh"
#include "buffer.hh"
#include "message.hh"
#include "command.hh"
#include "config.hh"
#include "util.hh"
#include "sexp/driver.hh"
#include "ui/picker.hh"
#include "ui/form_editor.hh"
#include "weechat/buffer_port.hh"
#include "weechat/ui_port.hh"

#define MAM_DEFAULT_DAYS 2
#define STR(X) #X

#include "command/muc_admin.inl"
