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
#include <span>
#include <expected>
#include <fmt/core.h>
#include <fmt/chrono.h>
#include <weechat/weechat-plugin.h>

#include "plugin.hh"
#include "xmpp/stanza.hh"
#include "xmpp/node.hh"
#include "xmpp/xep-0054.inl"
#include "xmpp/xep-0292.inl"
#include "account.hh"
#include "user.hh"
#include "avatar.hh"
#include "channel.hh"
#include "buffer.hh"
#include "message.hh"
#include "command.hh"
#include "sexp/driver.hh"
#include "ui/picker.hh"
#include "weechat/ui_port.hh"

#define MAM_DEFAULT_DAYS 2
#define STR(X) #X

// (command/*.inl files are compiled as separate translation units;
//  see src/command/account.cpp ... src/command/muc_admin.cpp)

// ---------------------------------------------------------------------------
// command__init — register all WeeChat command hooks.
// ---------------------------------------------------------------------------
void command__init()
{
    auto *hook = weechat_hook_command(
        "account",
        N_("handle xmpp accounts"),
        N_("list"
           " || add <name> <jid> <password>"
           " || add --anon [<name>] [<server>]"
           " || register <name> <jid> <password>"
           " || unregister <account>"
           " || password <account> <new-password>"
           " || connect <account>"
           " || disconnect <account>"
           " || reconnect <account>"
           " || delete <account>"),
        N_("         list: list accounts\n"
           "          add: add a xmpp account\n"
           "               --anon: SASL ANONYMOUS (XEP-0175), no password;\n"
           "               default name anon, default server anon.jeproteste.info\n"
           "     register: register a new account via in-band registration (XEP-0077)\n"
           "   unregister: cancel account registration on the server (XEP-0077)\n"
           "     password: change account password on the server (XEP-0077)\n"
           "      connect: connect to a xmpp account\n"
           "   disconnect: disconnect from a xmpp account\n"
           "    reconnect: reconnect an xmpp account\n"
           "       delete: delete a xmpp account\n"),
        "list"
        " || add %(xmpp_account)"
        " || register %(xmpp_account)"
        " || unregister %(xmpp_account)"
        " || password %(xmpp_account)"
        " || connect %(xmpp_account)"
        " || disconnect %(xmpp_account)"
        " || reconnect %(xmpp_account)"
        " || delete %(xmpp_account)",
        &command__account, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /account");

    hook = weechat_hook_command(
        "enter",
        N_("enter an xmpp multi-user-chat (muc)"),
        N_("<jid>|<xmpp: action URI> [--history <maxstanzas>] [--history-maxchars <n>] [--history-seconds <n>] [--history-since <ISO8601>]"),
        N_("jid: muc to enter (or an XEP-0045 §16.7 xmpp: join/invite action URI)\n"
           "--no-switch: join without switching to the room buffer (bookmark autojoin)\n"
           "--history*: join history preferences (§7.2.14); without them, MAM-aware\n"
           "            auto fallback applies (50 when the service lacks MAM, else 0)"),
        nullptr, &command__enter, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /enter");

    // IRC-style alias for /enter
    hook = weechat_hook_command(
        "join",
        N_("join an xmpp multi-user-chat (muc) - IRC alias for /enter"),
        N_("<jid>|<xmpp: action URI> [--history <maxstanzas>] [--history-maxchars <n>] [--history-seconds <n>] [--history-since <ISO8601>]"),
        N_("jid: muc to join (or an XEP-0045 §16.7 xmpp: join/invite action URI)\n"
           "--history*: join history preferences (§7.2.14)"),
        nullptr, &command__enter, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /join");

    hook = weechat_hook_command(
        "create",
        N_("create a new MUC room (XEP-0045 §10.1)"),
        N_("<room@server> [<nick>] [--reserved]"),
        N_("room@server: bare JID of the room to create (the service host is the MUC component)\n"
           "nick: optional nickname to join with (default: account nickname)\n"
           "--reserved: create as a 'reserved' room (locked) so the owner can configure\n"
           "            it via /setmodes / /affiliation / /destroy before anyone joins.\n"
           "            Without --reserved the room is unlocked with server defaults\n"
           "            (instant room) as soon as the server signals status 201.\n\n"
           "Examples:\n"
           "  /create newroom@conference.example.org\n"
           "  /create newroom@conference.example.org mynick\n"
           "  /create newroom@conference.example.org --reserved"),
        nullptr, &command__create, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /create");

    hook = weechat_hook_command(
        "open",
        N_("open a direct xmpp chat"),
        N_("<jid>"),
        N_("jid: jid to target, or nick from the current muc"),
        nullptr, &command__open, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /open");

    hook = weechat_hook_command(
        "fetch-history",
        N_("fetch older MAM history for this chat (XEP-0313)"),
        N_("[days]"),
        N_("days: fetch back this many days from now (default: xmpp.look.mam_fetch_days)\n\n"
           "Fetches the range before the last-fetch checkpoint without moving\n"
           "it backwards. Automatic catch-up only ever moves forward from the\n"
           "first-connect window, so use this to extend further back."),
        nullptr, &command__history, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /fetch-history");

    // IRC-style alias for /open
    hook = weechat_hook_command(
        "query",
        N_("open a direct xmpp chat - IRC alias for /open"),
        N_("<jid> [<message>]"),
        N_("   jid: jid to target\nmessage: optional initial message"),
        nullptr, &command__open, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /query");

    hook = weechat_hook_command(
        "msg",
        N_("send a xmpp message to the current buffer"),
        N_("<message>"),
        N_("message: message to send"),
        nullptr, &command__msg, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /msg");

    hook = weechat_hook_command(
        "me",
        N_("send a xmpp action to the current buffer"),
        N_("<message>"),
        N_("message: message to send"),
        nullptr, &command__me, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /me");

    hook = weechat_hook_command(
        "ephemeral",
        N_("send an ephemeral message that disappears after N seconds (XEP-0466)"),
        N_("<seconds> <message>"),
        N_("seconds: time in seconds before the message must be deleted\n"
           "message: message text to send"),
        nullptr, &command__ephemeral, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /ephemeral");

    hook = weechat_hook_command(
        "notify",
        N_("get or set per-chat notification preference (XEP-0492)"),
        N_("[<jid>] [always|on-mention|never]"),
        N_("    jid: JID of the chat (defaults to current buffer)\n"
           "  level: 'always' (default), 'on-mention', or 'never'\n"
           "\n"
           "Without arguments, shows the current setting for this buffer.\n"
           "Saves the preference into the XEP-0402 bookmark <extensions>."),
        nullptr, &command__notify, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /notify");

    hook = weechat_hook_command(
        "invite",
        N_("invite a user to the current MUC room (XEP-0249 or XEP-0045 mediated)"),
        N_("[--mediated] <jid> [<reason>] | <xmpp: invite URI>"),
        N_("    --mediated: room-mediated invite (XEP-0045 §7.8.2)\n"
           "    jid: user to invite\n"
           " reason: optional invitation message\n\n"
           "Default is a direct invite (XEP-0249). An XEP-0045 §16.7.2 "
           "xmpp: invite URI joins the room first when needed and sends "
           "mediated invites to every jid parameter."),
        nullptr, &command__invite, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /invite");

    hook = weechat_hook_command(
        "convert",
        N_("convert a 1-1 chat into a multi-user conference (XEP-0045 §7.9)"),
        N_("<room@service> [extra-jid...]"),
        N_("Creates/joins the room and sends mediated invitations with <continue/>\n"
           "to the PM peer (and any extra JIDs). History is not copied.\n\n"
           "Example:\n"
           "  /convert coven@chat.shakespeare.lit\n"
           "  /convert coven@chat.shakespeare.lit third@shakespeare.lit"),
        nullptr, &command__convert, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /convert");

    hook = weechat_hook_command(
        "decline",
        N_("decline a mediated MUC invitation (XEP-0045 §7.8.2)"),
        N_("[<room> <inviter> [<reason>]]"),
        N_("Decline the most recent pending mediated invite, or a specific one.\n"
           "  room: room JID (e.g. room@conference.example)\n"
           "inviter: bare JID of the person who invited you\n"
           " reason: optional decline message"),
        nullptr, &command__decline, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /decline");

    hook = weechat_hook_command(
        "selfping",
        N_("send a self-ping to verify MUC membership (XEP-0410)"),
        N_(""),
        N_("Send a ping to your own MUC nickname to verify you are still in the room"),
        nullptr, &command__selfping, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /selfping");

    hook = weechat_hook_command(
        "mam",
        N_("retrieve MAM messages or manage archiving preferences (XEP-0313/0441)"),
        N_("[days | prefs [get | default <always|never|roster> | always <jid> | never <jid>]]"),
        N_("         days: number of days to fetch for current channel (default: " STR(MAM_DEFAULT_DAYS) ")\n"
           "        prefs: display current MAM archiving preferences\n"
           "  prefs get  : same as prefs\n"
           "  prefs default <always|never|roster>: set the default archiving policy\n"
           "  prefs always <jid>: add <jid> to the always-archive list\n"
           "  prefs never <jid> : add <jid> to the never-archive list"),
        "prefs"
        " || prefs get"
        " || prefs default always"
        " || prefs default never"
        " || prefs default roster"
        " || prefs always %(jabber_jids)"
        " || prefs never %(jabber_jids)",
        &command__mam, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /mam");

    hook = weechat_hook_command(
        "omemo",
        N_("manage omemo encryption for current buffer or account"),
          N_("[check|republish|status|reset-keys|fingerprint [<jid>]|trust <jid>|distrust <jid> [<fp>]|devices [<jid>]|fetch [<jid>] [<device-id>]|kex [<jid>] [<device-id>]]"),
        N_("       check: query server for published OMEMO devicelist and bundle\n"
           "   republish: republish OMEMO devicelist and bundle to server\n"
           "      status: show OMEMO status and device ID\n"
           "  reset-keys: reset OMEMO key database to force renegotiation\n"
           " fingerprint: show hex fingerprint of own identity key, or of a peer JID with trust status\n"
           "       trust: remove stored identity key for <jid> to re-accept on next contact\n"
           "    distrust: mark a peer's key(s) as UNTRUSTED (blocks encryption to those devices)\n"
              "     devices: show known device IDs for <jid>\n"
              "       fetch: force devicelist refresh and optional bundle fetch\n"
              "         kex: force key transport now (or queue after bundle fetch)\n"
           "\n"
           "Without arguments on a channel buffer: enable OMEMO encryption\n"
           "\n"
           "Examples:\n"
           "  /omemo                   : enable OMEMO for current channel\n"
           "  /omemo check             : verify bundle is published on server\n"
           "  /omemo republish         : republish bundle (fixes missing device keys)\n"
           "  /omemo status            : show OMEMO status and device ID\n"
           "  /omemo reset-keys        : wipe entire OMEMO key database (own keys too)\n"
           "  /omemo prune             : remove peer sessions/bundles/device lists; keep own keys\n"
           "  /omemo fingerprint       : show own identity key fingerprint\n"
           "  /omemo fingerprint alice@example.com : show alice's fingerprints with trust status\n"
           "  /omemo distrust alice@example.com    : distrust all keys from alice\n"
           "  /omemo distrust alice@example.com AA:BB:CC... : distrust one specific key\n"
           "  /omemo trust alice@example.com       : re-accept changed keys from alice (full reset)\n"
              "  /omemo devices alice@example.com     : show alice's known devices\n"
              "  /omemo fetch alice@example.com       : force refresh OMEMO metadata\n"
              "  /omemo kex alice@example.com         : force key transport to all known devices\n"
              "  /omemo kex alice@example.com 1234    : force key transport to one device"),
        "check"
        " || republish"
        " || status"
        " || reset-keys"
        " || prune"
        " || fingerprint %(jabber_jids)"
        " || trust %(jabber_jids)"
        " || distrust %(jabber_jids)"
          " || devices %(jabber_jids)"
          " || fetch %(jabber_jids)"
          " || kex %(jabber_jids)", &command__omemo, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /omemo");

    hook = weechat_hook_command(
        "pgp",
        N_("manage PGP encryption for current channel"),
        N_("[<keyid> | status | reset]"),
        N_("keyid: recipient keyid (add key)\n"
           "status: show configured PGP keys\n"
           "reset: remove all configured PGP keys"),
        "status || reset", &command__pgp, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /pgp");

    hook = weechat_hook_command(
        "plain",
        N_("set the current buffer to use no encryption"),
        N_(""),
        N_(""),
        nullptr, &command__plain, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /plain");

    hook = weechat_hook_command(
        "block",
        N_("block one or more JIDs"),
        N_("<jid> [<jid>...]"),
        N_("jid: JID to block"),
        nullptr, &command__block, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /block");

    hook = weechat_hook_command(
        "unblock",
        N_("unblock one or more JIDs (or all if no JID specified)"),
        N_("[<jid> [<jid>...]]"),
        N_("jid: JID to unblock (omit to unblock all)"),
        nullptr, &command__unblock, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /unblock");

    hook = weechat_hook_command(
        "blocklist",
        N_("list all blocked JIDs"),
        N_(""),
        N_(""),
        nullptr, &command__blocklist, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /blocklist");

    hook = weechat_hook_command(
        "xml",
        N_("send a raw xml stanza"),
        N_("<stanza>"),
        N_("stanza: xml to send"),
        nullptr, &command__xml, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /xml");

    hook = weechat_hook_command(
        "xmpp",
        N_("get xmpp plugin version (see /help for general help)"),
        N_(""),
        N_(""),
        nullptr, &command__xmpp, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /xmpp");

    hook = weechat_hook_command(
        "trap",
        N_("debug trap (int3)"),
        N_(""),
        N_(""),
        nullptr, &command__trap, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /trap");

    hook = weechat_hook_command(
        "ping",
        N_("send an xmpp ping"),
        N_("[jid]"),
        N_("jid: optional target jid (defaults to current channel or server)"),
        nullptr, &command__ping, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /ping");

    hook = weechat_hook_command(
        "presence",
        N_("set your broadcast presence show/status (RFC 6121)"),
        N_("[available|chat|away|xa|dnd] [status text...]"),
        N_("  show: availability (omit for available; a non-show first word\n"
           "        is taken as the status text)\n"
           "  status text: optional <status> (persisted in the account option)\n\n"
           "Broadcasts updated presence (caps hash preserved). Per-room\n"
           "availability is /room-presence.\n"
           "Examples:\n"
           "  /presence away At lunch\n"
           "  /presence dnd\n"
           "  /presence"),
        nullptr, &command__presence, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /presence");

    hook = weechat_hook_command(
        "mood",
        N_("set or clear your mood (XEP-0107)"),
        N_("[<mood> [text]]"),
        N_("  mood: mood value (happy, sad, angry, excited, tired, etc.)\n"
           "  text: optional descriptive text\n\n"
           "Sets your mood which is published via PEP and visible to contacts.\n"
           "Examples:\n"
           "  /mood happy\n"
           "  /mood excited Working on a cool project!\n"
           "  /mood tired\n"
           "  /mood (clears mood)"),
        nullptr, &command__mood, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /mood");

    hook = weechat_hook_command(
        "geoloc",
        N_("publish your location via PEP (XEP-0080)"),
        N_("<lat,lon> [--locality X] [--region Y] [--country Z] [--countrycode CC] [--postalcode PC] [--venue V] [--building B] [--floor F] [--room R] [--street S] [--name N] [--accuracy M] [--area A] [--regioncode RC] [--description D] [--alt AL] [--altaccuracy AA] [--bearing B] [--speed S] [--datum DA] [--tzo TZ] [--uri U] [description...] | off"),
        N_("  lat,lon: coordinates in decimal degrees (lat in [-90,90], lon in [-180,180])\n"
           "  --locality/--region/--country/--countrycode/--postalcode: civil-location fields\n"
           "  --venue/--building/--floor/--room/--street/--name/--area: venue fields\n"
           "  --accuracy/--altaccuracy: metres (>=0); --alt: metres (any sign); --bearing: degrees 0..360\n"
           "  --speed: m/s (>=0); --regioncode: ISO 3166-2; --description: natural-language name\n"
           "  --datum: GPS datum (default WGS84); --tzo: +HH:MM offset; --uri: info URL\n"
           "  description: optional human-readable <text> (rest of the line)\n"
           "  off: stop publishing (empty <geoloc/>)\n\n"
           "Publishes to your own PEP geoloc node with a <timestamp>; contacts\n"
           "subscribed to your geoloc node receive the update.\n"
           "Examples:\n"
           "  /geoloc 48.171761,-3.3667986\n"
           "  /geoloc 48.171761,-3.3667986 --locality Rennes --region Brittany --country France --countrycode FR Away for the weekend\n"
           "  /geoloc off"),
        nullptr, &command__geoloc, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /geoloc");

    hook = weechat_hook_command(
        "activity",
        N_("set or clear your activity (XEP-0108)"),
        N_("[<category>[/<specific>] [text]]"),
        N_("category: activity category (working, relaxing, eating, drinking, etc.)\n"
           "specific: optional specific activity (e.g., working/coding)\n"
           "    text: optional descriptive text\n\n"
           "Sets your current activity which is published via PEP.\n"
           "Examples:\n"
           "  /activity working\n"
           "  /activity working/coding\n"
           "  /activity working/coding Implementing XEP-0108\n"
           "  /activity relaxing/reading\n"
           "  /activity eating\n"
           "  /activity (clears activity)\n\n"
           "Categories: doing_chores, drinking, eating, exercising, grooming,\n"
           "            having_appointment, inactive, relaxing, talking, traveling, working"),
        nullptr, &command__activity, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /activity");

    hook = weechat_hook_command(
        "edit",
        N_("edit one of your recent messages (XEP-0308)"),
        N_("[text]"),
        N_("text: new message body — corrects the last message you sent immediately.\n\n"
           "Without arguments, opens an interactive picker of the last 20 messages\n"
           "you sent. Select a message with arrows and press Enter.\n"
           "The input bar is pre-filled with /edit-to <id> <original text>.\n"
           "Edit the text and press Enter to send the correction.\n\n"
           "Examples:\n"
           "  /edit                    open picker to choose which message to edit\n"
           "  /edit corrected text     immediately replace your last message"),
        nullptr, &command__edit, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /edit");

    hook = weechat_hook_command(
        "edit-to",
        N_("send a message correction by ID (XEP-0308)"),
        N_("<id> <message>"),
        N_("id     : message id to correct (the original, not any prior correction)\n"
           "message: new message text\n\n"
           "This command is used internally by the /edit picker.\n"
           "You can also use it directly if you know the message ID."),
        nullptr, &command__edit_to, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /edit-to");

    hook = weechat_hook_command(
        "retract",
        N_("retract (delete) the last message sent (XEP-0424)"),
        N_(""),
        N_("Retracts the last message you sent in the current buffer.\n"
           "This sends a retraction request to all recipients.\n"
           "Note: Recipients may have already seen the message."),
        nullptr, &command__retract, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /retract");

    hook = weechat_hook_command(
        "react",
        N_("react to the last message with an emoji (XEP-0444)"),
        N_("<emoji>"),
        N_("emoji: Unicode emoji or :shortcode: (e.g., 👍 :thumbsup: :heart:)\n\n"
           "Reacts to the last message (not yours) in the buffer.\n"
           "Examples:\n"
           "  /react 👍\n"
           "  /react :thumbsup:\n"
           "  /react :heart:"),
        "%(xmpp_emoji_shortcode)", &command__react, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /react");

    hook = weechat_hook_command(
        "reply",
        N_("pick a message to reply to (XEP-0461)"),
        N_("[message]"),
        N_("message: your reply text (optional)\n\n"
           "Without arguments: opens an interactive picker of the last 20 messages.\n"
           "Select a message with arrows, press Enter, then type your reply.\n"
           "With arguments: replies immediately to the last non-own message.\n"
           "Examples:\n"
           "  /reply                : open picker\n"
           "  /reply Thanks!\n"
           "  /reply I agree with that"),
        nullptr, &command__reply, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /reply");

    hook = weechat_hook_command(
        "reply-to",
        N_("reply to a specific message by ID (XEP-0461)"),
        N_("<id> <message>"),
        N_("id     : message id to reply to\n"
           "message: your reply text\n\n"
           "This command is used internally by the /reply picker.\n"
           "You can also use it directly if you know the message ID."),
        nullptr, &command__reply_to, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /reply-to");

    hook = weechat_hook_command(
        "forward",
        N_("forward a recent message (XEP-0297)"),
        N_("[<jid>] [<n>]"),
        N_("Without arguments: picker of the last 20 messages in this buffer,\n"
           "forwarded into this chat.\n"
           "With a JID: forward to that JID instead (existing channel, new PM\n"
           "channel, or room/nick occupant JID — room must be joined).\n"
           "With n: forward the n-th newest message (1 = newest) immediately.\n"
           "The wrapped stanza is reconstructed from the buffer line\n"
           "(sender, body, timestamp, ids); rich payloads are not copied."),
        nullptr, &command__forward, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /forward");

    hook = weechat_hook_command(
        "moderate",
        N_("pick a message to moderate in MUC (XEP-0425)"),
        N_("[reason]"),
        N_("reason: optional reason for moderation\n\n"
           "Opens an interactive picker of the last 20 messages in the MUC.\n"
           "Select the message to retract, press Enter to send the moderation request.\n"
           "This command is for MUC moderators to remove messages from other users.\n"
           "Use /retract to delete your own messages.\n"
           "Examples:\n"
           "  /moderate\n"
           "  /moderate Spam message\n"
           "  /moderate Violates community guidelines"),
        nullptr, &command__moderate, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /moderate");

    hook = weechat_hook_command(
        "disco",
        N_("discover services and features (XEP-0030)"),
        N_("[summary|items] [jid] [node]"),
        N_("summary: show cached server discovery and derived capabilities\n"
           "summary refresh: re-query domain disco#info and disco#items\n"
           "items: list child items (nodes/services) instead of features\n"
           "  jid: optional target JID (defaults to server domain)\n"
           "  node: optional disco node to query on the target\n"
           "\n"
           "Examples:\n"
           "  /disco summary                - cached server/features/components view\n"
           "  /disco summary refresh        - refresh discovery then print summary\n"
           "  /disco                        - query server for identities and features\n"
           "  /disco conference.example.org - query a specific service\n"
           "  /disco items                  - list items/nodes on server\n"
           "  /disco items pubsub.example.org - list PubSub nodes on a service\n"
           "  /disco room@conference.example.org/nick - query a room occupant (XEP-0045 §6.6)\n"
           "  /disco items contact@example.org/phone http://jabber.org/protocol/muc#rooms - rooms a contact is in (§6.7)"),
        "summary|items", &command__disco, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /disco");

    hook = weechat_hook_command(
        "roster",
        N_("manage XMPP roster (contact list)"),
        N_("|| add <jid> [name] || del <jid>"),
        N_("      : display roster\n"
           "  add : add contact to roster\n"
           "  del : remove contact from roster (also: delete, remove)\n"
           "  jid : Jabber ID of the contact\n"
           " name : optional display name for the contact"),
        "add|del|delete|remove", &command__roster, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /roster");
    
    hook = weechat_hook_command(
        "bookmark",
        N_("manage XMPP bookmarks (XEP-0048)"),
        N_("|| add [jid] [name] || del <jid> || nick <jid> <nick> || autojoin <jid> <on|off>"),
        N_("         : display bookmarks\n"
           "     add : bookmark current MUC or specified JID\n"
           "     del : remove bookmark (also: delete, remove)\n"
           "    nick : set the preferred join nick for a bookmark\n"
           "autojoin : enable/disable autojoin for a bookmark\n"
           "     jid : Jabber ID of the MUC room\n"
           "    name : optional display name for the bookmark\n"
           "    nick : preferred MUC nickname when joining this bookmark\n"
           "\n"
           "Examples:\n"
           "  /bookmark                              : list all bookmarks\n"
           "  /bookmark add                          : bookmark current MUC\n"
           "  /bookmark add room@conference.example.com My Room\n"
           "  /bookmark nick room@conference.example.com FeatherBrain\n"
           "  /bookmark del room@conference.example.com\n"
           "  /bookmark autojoin room@conference.example.com on"),
        "add|del|delete|remove|nick|autojoin", &command__bookmark, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /bookmark");
    
    hook = weechat_hook_command(
        "list",
        N_("search for public MUC rooms (XEP-0433)"),
        N_("[[<service>] [keywords]]"),
        N_("service  : search service JID (default: api@search.jabber.network)\n"
           "keywords : search keywords (optional)\n"
           "\n"
           "Search for public MUC rooms using XEP-0433 Extended Channel Search.\n"
           "Without keywords, shows popular rooms sorted by number of users.\n"
           "\n"
           "Examples:\n"
           "  /list                            : list popular rooms\n"
           "  /list xmpp                       : search for rooms about XMPP\n"
           "  /list linux gaming               : search for linux gaming rooms\n"
           "  /list api@search.jabber.network xmpp : use specific search service"),
        nullptr, &command__list, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /list");

    hook = weechat_hook_command(
        "upload",
        N_("upload a file via HTTP File Upload (XEP-0363)"),
        N_("[<filename>]"),
        N_("filename: path to file to upload (optional; spaces allowed)\n\n"
           "If no filename is provided, an interactive file picker will be used.\n"
           "The picker tries GUI dialogs (zenity/kdialog) when X11/Wayland is detected,\n"
           "falls back to fzf in terminal, or prompts for manual entry.\n\n"
           "The file will be uploaded to the server and a URL will be sent in the chat."),
        "%(filename)", &command__upload, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /upload");

    hook = weechat_hook_command(
        "sticker",
        N_("send a local image file as a sticker (XEP-0449)"),
        N_("<filepath> [alt text]"),
        N_("filepath: path to an image file (PNG, JPEG, GIF, or WEBP)\n"
           "alt text: optional body fallback text (default: 🖼️)\n\n"
           "Uploads the image via HTTP File Upload and sends it as a sticker\n"
           "message (<sticker/> + file-sharing, ESFS-encrypted in OMEMO channels).\n\n"
           "Example:\n"
           "  /sticker ~/stickers/cat.webp\n"
           "  /sticker ~/stickers/cat.webp 😻"),
        "%(filename)", &command__sticker, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /sticker");

    hook = weechat_hook_command(
        "stickerpack",
        N_("browse or import sticker packs (XEP-0449)"),
        N_("list [jid] | show <jid> <item-id>|<xmpp: pack URI> | import <jid> <item-id>|<xmpp: pack URI> | create <dir> <name> [summary] | send <jid> <item-id> <n> | delete <item-id>"),
        N_("Sticker packs live on PEP node urn:xmpp:stickers:0.\n\n"
           "create uploads every image in <dir> (icon.png skipped, desc = filename stem\n"
           "or <dir>/descs.tsv override: 'filename<TAB>desc' per line),\n"
           "computes the §4.3.2 pack hash id, and publishes the pack.\n\n"
           "delete retracts one of your own packs by item id.\n\n"
           "Examples:\n"
           "  /stickerpack list\n"
           "  /stickerpack list romeo@montague.lit\n"
           "  /stickerpack show romeo@montague.lit EpRv28DHHzFrE4zd+xaNpVb4\n"
           "  /stickerpack import romeo@montague.lit EpRv28DHHzFrE4zd+xaNpVb4\n"
           "  /stickerpack import xmpp:romeo@montague.lit?pubsub;action=retrieve;node=urn:xmpp:stickers:0;item=EpRv28DHHzFrE4zd%2BxaNpVb4\n"
           "  /stickerpack create ~/stickers/mochi Mochi Mochi the cat\n"
           "  /stickerpack send romeo@montague.lit EpRv28DHHzFrE4zd+xaNpVb4 1  (in a chat buffer)"),
        nullptr, &command__stickerpack, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /stickerpack");

    hook = weechat_hook_command(
        "whois",
        N_("get vCard information about an XMPP user (XEP-0054)"),
        N_("[<jid>]"),
        N_("jid: user JID to query (uses current PM channel if not specified)"),
        nullptr, &command__whois, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /whois");

    hook = weechat_hook_command(
        "setvcard",
        N_("publish a field of your own vCard (XEP-0054)"),
        N_("<field> <value>"),
        N_("field: vCard field to set (fn, nickname, email, url, desc, org, title, tel, bday, note)\n"
           "value: the value to set for the field\n\n"
           "Publishes a single field of your own vCard via IQ set (XEP-0054).\n"
           "Example: /setvcard fn Alice Smith\n"
           "         /setvcard email alice@example.com\n"
           "Note: only the specified field is sent; other fields are unaffected on\n"
           "      the server only if the server merges — most servers replace the\n"
           "      entire vCard, so run /whois on yourself first to see current values."),
        "fn|nickname|email|url|desc|org|title|tel|bday|note", &command__setvcard, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /setvcard");

    hook = weechat_hook_command(
        "setavatar",
        N_("publish a local image file as your own avatar (XEP-0084)"),
        N_("<filepath>"),
        N_("filepath: path to a PNG, JPEG, GIF, or WEBP image file\n\n"
           "Reads the file, base64-encodes it, and publishes it to your\n"
           "urn:xmpp:avatar:data and urn:xmpp:avatar:metadata PEP nodes.\n"
           "Also updates the <photo> element in subsequent presences (XEP-0153).\n\n"
           "Example:\n"
           "  /setavatar /home/alice/photo.png\n"
           "  /setavatar ~/pictures/avatar.jpg"),
        nullptr, &command__setavatar, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /setavatar");

    hook = weechat_hook_command(
        "moved",
        N_("publish a moved statement or notify contacts of an account move (XEP-0283)"),
        N_("<publish|notify> <jid>"),
        N_("publish <new-jid>: on the OLD account, publish a moved statement\n"
           "  (PEP urn:xmpp:moved:1) that contacts use to verify the move\n"
           "notify <old-jid>: on the NEW account, send subscription requests with\n"
           "  <moved><old-jid> to the old account's subscribed roster contacts\n"
           "  (both accounts must be configured in this session)\n\n"
           "Examples:\n"
           "  /moved publish juliet@capulet.example\n"
           "  /moved notify juliet@im.example.net"),
        "publish|notify", &command__moved, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /moved");

    hook = weechat_hook_command(
        "buzz",
        N_("request a contact's attention (XEP-0224)"),
        N_(""),
        N_("Sends an attention request to the contact in the current PM channel.\n"
           "This is the XMPP equivalent of a 'buzz' or 'nudge'.\n"
           "Note: can only be used in PM channels, not MUC rooms."),
        nullptr, &command__buzz, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /buzz");

    hook = weechat_hook_command(
        "spoiler",
        N_("send a spoiler message (XEP-0382)"),
        N_("[<hint:>] <message>"),
        N_("hint   : optional spoiler warning hint (end with ':')\n"
           "message: the spoiler message text\n\n"
           "Sends a message marked as a spoiler. Supporting clients will hide\n"
           "the message body behind a warning.\n\n"
           "Examples:\n"
           "  /spoiler The butler did it.\n"
           "  /spoiler Movie ending: The hero sacrifices himself.\n"
           "  /spoiler TW: violence: The scene is quite graphic."),
        nullptr, &command__spoiler, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /spoiler");

    hook = weechat_hook_command(
        "adhoc",
        N_("list and execute XMPP ad-hoc commands (XEP-0050)"),
        N_("<jid>"
           " || <jid> <node>"
           " || <jid> <node> <sessionid> [--action=<action>] [<field>=<value> ...]"),
        N_("      jid: target JID (server, component, or user)\n"
           "     node: command node URI to execute\n"
           "sessionid: session ID returned by a previous command step\n"
           "   action: execute (default), next, prev, complete, or cancel\n"
           "field=val: form values; repeat a name for multiple values\n\n"
           "Without a node, lists available commands on the target JID.\n"
           "With a node, executes that command (first step).\n"
           "With a sessionid, uses the server's default action unless specified.\n"
           "Hidden fields are preserved automatically. Values may contain '='.\n\n"
           "Examples:\n"
           "  /adhoc conference.example.com\n"
           "  /adhoc example.com http://jabber.org/protocol/admin#get-active-users\n"
           "  /adhoc example.com http://jabber.org/protocol/admin#change-user-password"
           " abc123 username=bob password=newpass"),
        nullptr, &command__adhoc, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /adhoc");

    hook = weechat_hook_command(
        "kick",
        N_("kick a user from a MUC room (XEP-0045)"),
        N_("<nick> [<reason>]"),
        N_("  nick: nickname of the user to kick\n"
           "reason: optional reason for the kick\n\n"
           "Requires moderator role in the room.\n\n"
           "Examples:\n"
           "  /kick annoyinguser\n"
           "  /kick spammer Repeatedly posting spam"),
        nullptr, &command__kick, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /kick");

    hook = weechat_hook_command(
        "ban",
        N_("ban a user from a MUC room (XEP-0045)"),
        N_("<jid> [<reason>]"),
        N_("   jid: bare JID of the user to ban\n"
           "reason: optional reason for the ban\n\n"
           "Sets the user's affiliation to 'outcast'. Requires admin or owner role.\n\n"
           "Examples:\n"
           "  /ban bad@example.com\n"
           "  /ban troll@example.com Persistent harassment"),
        nullptr, &command__ban, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /ban");

    hook = weechat_hook_command(
        "voice",
        N_("grant voice to a MUC occupant (XEP-0045 §9.6)"),
        N_("<nick> [<reason>]"),
        N_("Sets role to participant in a moderated room. Requires moderator.\n\n"
           "Examples:\n"
           "  /voice guestnick\n"
           "  /voice guestnick Welcome to speak"),
        nullptr, &command__voice, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /voice");

    hook = weechat_hook_command(
        "voice-request",
        N_("request voice in a moderated MUC room (XEP-0045 §7.13)"),
        N_(""),
        N_("Sends a muc#request form asking a moderator to grant you participant role."),
        nullptr, &command__voice_request, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /voice-request");

    hook = weechat_hook_command(
        "register-approve",
        N_("approve a pending MUC registration request (XEP-0045 §9.9)"),
        N_("<roomnick>"),
        N_("Submits the service-relayed muc#register approval form with\n"
           "muc#register_allow=true. Run in the room buffer."),
        nullptr, &command__register_approve, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /register-approve");

    hook = weechat_hook_command(
        "register-deny",
        N_("deny a pending MUC registration request (XEP-0045 §9.9)"),
        N_("<roomnick>"),
        N_("Submits the service-relayed muc#register form with\n"
           "muc#register_allow=false. Run in the room buffer."),
        nullptr, &command__register_deny, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /register-deny");

    hook = weechat_hook_command(
        "room-presence",
        N_("change your availability in this room only (XEP-0045 §7.7)"),
        N_("[available|chat|away|xa|dnd] [status text...]"),
        N_("Sends directed presence to room@service/nick (show/status only;\n"
           "your global presence is unchanged). With no show argument the\n"
           "rest of the line is the status text. No arguments resets to\n"
           "plain available."),
        nullptr, &command__room_presence, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /room-presence");

    hook = weechat_hook_command(
        "devoice",
        N_("revoke voice from a MUC occupant (XEP-0045 §9.6)"),
        N_("<nick> [<reason>]"),
        N_("Sets role to visitor in a moderated room. Requires moderator."),
        nullptr, &command__devoice, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /devoice");

    hook = weechat_hook_command(
        "op",
        N_("grant moderator role to a MUC occupant (XEP-0045 §9.5)"),
        N_("<nick> [<reason>]"),
        N_("Sets role to moderator. Requires admin or owner.\n\n"
           "Examples:\n"
           "  /op trustednick"),
        nullptr, &command__op, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /op");

    hook = weechat_hook_command(
        "deop",
        N_("revoke moderator role from a MUC occupant (XEP-0045 §9.5)"),
        N_("<nick> [<reason>]"),
        N_("Sets role to participant (not a kick). Requires admin or owner."),
        nullptr, &command__deop, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /deop");

    hook = weechat_hook_command(
        "topic",
        N_("set or clear the MUC room topic (XEP-0045)"),
        N_("[<text>]"),
        N_("text: new topic text (omit to clear the topic)\n\n"
           "Examples:\n"
           "  /topic Welcome to #general!\n"
           "  /topic"),
        nullptr, &command__topic, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /topic");

    hook = weechat_hook_command(
        "nick",
        N_("change your nickname in the current MUC room (XEP-0045)"),
        N_("[<newnick>]"),
        N_("newnick: new nickname to use (shows current nick if omitted)\n\n"
           "Examples:\n"
           "  /nick mynewnick"),
        nullptr, &command__muc_nick, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /nick");

    hook = weechat_hook_command(
        "names",
        N_("list all occupants in the current MUC room (IRC-style /names)"),
        N_(""),
        N_("Prints every known occupant with IRC-style role/affiliation prefixes "
           "(~ owner, & admin, @ moderator, % member, + participant, ? visitor, "
           "! outcast). Occupants are sorted by prefix rank, then nick.\n\n"
           "Examples:\n"
           "  /names"),
        nullptr, &command__names, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /names");

    hook = weechat_hook_command(
        "modes",
        N_("display the current MUC room modes and metadata (XEP-0045)"),
        N_(""),
        N_("Prints all room mode flags (moderated, members-only, password, "
           "hidden, persistent, anonymity) and muc#roominfo x-data fields "
           "(description, language, occupants, etc.) to the current buffer.\n\n"
           "The mode flags alone are also shown in the status bar in the "
           "buffer's \"modes\" property (IRC-style: e.g. +miP for a moderated, "
           "members-only, persistent room).\n\n"
           "Examples:\n"
           "  /modes"),
        nullptr, &command__modes, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /modes");

    hook = weechat_hook_command(
        "roomconfig", N_("edit the complete MUC room configuration (owner-only)"), "",
        N_("Fetches the server's configuration form in the current MUC buffer. "
           "Requires WeeChat 4.3+. Use :submit to apply or :cancel to cancel. "
           "Cancelling initial configuration destroys a newly created locked room. "
           "Closing the editor locally sends nothing."),
        nullptr, &command__roomconfig, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error("Failed to setup command /roomconfig");

    hook = weechat_hook_command(
        "setmodes",
        N_("set MUC room mode flags (XEP-0045 §10.2, owner-only)"),
        N_("[+|-][m][i][k][p][P][N][S] [<secret>] [--confirm]"),
        N_("flags: m=moderated i=members-only k=password p=hidden "
           "P=persistent N=non-anonymous S=semi-anonymous\n"
           "Add '+' before letters to set, '-' to clear (e.g. '+m -i +k'). "
           "Pass --confirm to actually apply the changes; without it the "
           "command prints the planned diff and exits.\n\n"
           "If +k is set, a password must be supplied as the next argument. "
           "Note: the password is passed as a CLI argument and may be visible "
           "in shell history.\n\n"
           "Apply is done as a single submit on --confirm: the plugin sends "
           "a muc#owner IQ with the changed fields plus FORM_TYPE. If a "
           "previously-cached form exists (from a join, /create --reserved, "
           "or a background GET) the submit includes all original fields so "
           "server-side values are preserved. Otherwise a partial submit is "
           "sent — most servers accept this; if yours does not, you can "
           "trigger a full GET by running /setmodes with --confirm once on "
           "an empty flag spec to populate the cache, then re-run.\n\n"
           "Examples:\n"
           "  /setmodes +m\n"
           "  /setmodes +m -i +k hunter2\n"
           "  /setmodes -k\n"
           "  /setmodes +m -i +k hunter2 --confirm"),
        nullptr, &command__setmodes, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /setmodes");

    hook = weechat_hook_command(
        "destroy",
        N_("destroy the current MUC room (XEP-0045 §10.7, owner-only)"),
        N_("[<reason> [<alt-jid> [<alt-password>]]] [--confirm]"),
        N_("Destroys the current room, optionally providing a reason and an "
           "alternate venue for occupants to migrate to. Without --confirm the "
           "command prints the planned action and exits. "
           "This action is IRREVERSIBLE — all occupants are kicked and the room "
           "configuration is lost.\n\n"
           "Examples:\n"
           "  /destroy \"moving to alt room\"\n"
           "  /destroy \"\" altroom@conference.example secret --confirm"),
        nullptr, &command__destroy, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /destroy");

    hook = weechat_hook_command(
        "affiliation",
        N_("list or change MUC affiliations (XEP-0045 §9.3–10.5)"),
        N_("list [owner|admin|member|outcast]\n"
           " || set <jid> <owner|admin|member|none|outcast> [--nick <nick>] [<reason>] [--confirm]"),
        N_("list: query affiliation list (default: member)\n"
           " set: change a user's affiliation (owner-only). --nick sets or "
           "unsets (empty) a reserved member nickname.\n\n"
           "Examples:\n"
           "  /affiliation list admin\n"
           "  /affiliation set alice@example.com admin --confirm\n"
           "  /affiliation set bob@example.com member --nick BobNick --confirm\n"
           "  /affiliation set troll@example.com outcast \"spam\" --confirm"),
        nullptr, &command__affiliation, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /affiliation");

    hook = weechat_hook_command(
        "mucregister",
        N_("register with a MUC room (XEP-0045 §7.10)"),
        N_("query || [<nick>]"),
        N_("query: show current registration / reserved nick info\n"
           " nick: prefill the nickname in the registration editor\n"
           "Without arguments, opens the server's registration form. Requires WeeChat 4.3+. "
           "Use :submit to register or :cancel to cancel; /close sends nothing.\n\n"
           "Examples:\n"
           "  /mucregister query\n"
           "  /mucregister MyNick"),
        nullptr, &command__mucregister, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /mucregister");

    hook = weechat_hook_command(
        "feed",
        N_("fetch and interact with PubSub feeds (XEP-0060 / XEP-0472 microblogging)"),
         N_("[<service-jid> [--all | <node>] [--limit N] [--before <id>] [--latest]]\n"
           "  discover [--all]\n"
           "  close\n"
           "  post <service-jid> <node> [--open] [--title <title>] <text>\n"
           "  post [--open] [--title <title>] <text>  (from a feed buffer)\n"
           "  post [--edit]                           (compose in $EDITOR)\n"
           "  post -- <text>        (force short form when body starts with a JID-like word)\n"
           "  reply <service-jid> <node> <item-id|#N> [--open] <text>\n"
           "  reply #N [--open] <text>  (from a feed buffer)\n"
           "  reply #N --edit           (compose reply in $EDITOR)\n"
           "  comments <service-jid> <node> <item-id|#N>\n"
           "  comments #N           (from a feed buffer)\n"
           "  repeat <service-jid> <node> <item-id> [comment]\n"
           "  repeat #N [comment]   (from a feed buffer)\n"
           "  retract <service-jid> <node> <item-id>\n"
           "  retract #N  (from a feed buffer)\n"
           "  subscribe <service-jid> <node>\n"
           "  unsubscribe <service-jid> <node>\n"
           "  approve <service-jid> <node>\n"
           "  deny <service-jid> <node>\n"
           "  create <service-jid> <node> [--open]\n"
           "  delete <service-jid> <node>\n"
           "  affiliations <service-jid> <node> [jid owner|admin|outcast|member|none]\n"
           "  configure <service-jid> <node>\n"
           "  subscriptions <service-jid>"),
         N_("service-jid: JID of the PubSub service (e.g. news.movim.eu)\n"
            "      --all: discover all nodes on the service via disco#items\n"
            "       node: node name on the service (e.g. Phoronix)\n"
            "  --limit N: max items to fetch per node (default: 20)\n"
            "--before <id>: fetch the page of items older than item <id> (XEP-0059 RSM)\n"
            "   --latest: clear the saved RSM cursor and fetch the newest page\n"
            "     --open: publish node with access_model=open (public)\n"
            "    --title: set the Atom <title> for a post (omitted if not given; replies have no title)\n"
            "     --edit: open $EDITOR via feed_compose.py instead of typing inline\n"
            "         #N: short alias shown next to each displayed item (e.g. #3)\n"
            "         --: separator to force short form when body starts with a JID-like word\n\n"
           "Without arguments: auto-discovers PubSub services on your server and fetches\n"
           "your subscribed nodes from each one.\n\n"
           "/feed discover: list PubSub services found on your server at connect time.\n"
           "  /feed discover --all  fetches every node from every discovered service.\n\n"
           "/feed close: close all open feed buffers (does not unsubscribe).\n\n"
           "Disable feeds entirely: /set xmpp.look.feeds off (re-enable with on).\n\n"
           "After a fetch the feed buffer shows a '/feed ... --before <id>' hint for\n"
           "paging to older entries. Use --latest to go back to the newest page.\n\n"
           "Examples:\n"
           "  /feed                                          (auto-discover and fetch subscriptions)\n"
           "  /feed discover                                 (list known pubsub services)\n"
           "  /feed discover --all                           (fetch all nodes from all services)\n"
           "  /feed close                                    (close all feed buffers)\n"
           "  /feed news.movim.eu                            (fetch subscribed nodes)\n"
           "  /feed news.movim.eu --all                      (fetch all discovered nodes)\n"
           "  /feed news.movim.eu --all --limit 50           (up to 50 items per node)\n"
           "  /feed news.movim.eu Phoronix                   (fetch one specific node)\n"
           "  /feed news.movim.eu Phoronix --limit 5         (5 items only)\n"
           "  /feed news.movim.eu Phoronix --before abc123   (page back, older items)\n"
           "  /feed news.movim.eu Phoronix --latest          (return to latest page)\n"
            "  /feed post news.movim.eu myblog Hello world    (publish a post, long form)\n"
             "  /feed post Hello world                         (publish from a feed buffer)\n"
             "  /feed post -- hello@world.example great post   (force short form)\n"
             "  /feed post news.movim.eu myblog --open Hello   (publish to a public node)\n"
             "  /feed post --gallery {{ embed \"pic.png\" }}   (gallery item, §5.3; needs an embed)\n"
             "  /feed post --title My Headline -- Body text    (post with Atom <title>)\n"
             "  /feed post --edit                              (open $EDITOR, requires feed-compose.py)\n"
             "  /feed reply news.movim.eu myblog abc123 Nice!  (reply to item abc123)\n"
             "  /feed reply #3 Nice post!                      (reply using alias, from feed buffer)\n"
             "  /feed reply #3 --edit                          (reply in $EDITOR, requires feed-compose.py)\n"
           "  /feed comments news.movim.eu myblog abc123     (fetch comments for item abc123)\n"
           "  /feed comments #3                              (fetch comments using alias)\n"
           "  /feed repeat news.movim.eu myblog abc123       (boost item abc123)\n"
           "  /feed repeat #3 Great post                     (boost using alias, with comment)\n"
           "  /feed retract news.movim.eu myblog abc123      (delete item abc123)\n"
           "  /feed subscribe news.movim.eu Phoronix         (subscribe to node)\n"
           "  /feed unsubscribe news.movim.eu Phoronix       (unsubscribe from node)\n"
           "  /feed subscriptions news.movim.eu              (list subscriptions)"),
        "discover||close||post||reply||comments||repeat||retract||subscribe||unsubscribe||subscriptions",
        &command__feed, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /feed");

    hook = weechat_hook_command(
        "links",
        N_("show URL link previews for this buffer"),
        N_("[fetch]"),
        N_("List all unique URLs posted in this buffer with their OG titles from\n"
           "the LMDB cache, then queue silent background fetches for any URL not\n"
           "yet cached. Re-run /links once fetches complete to see updated titles.\n"
           "    fetch: alias for /links (kept for discoverability)"),
        "fetch",
        &command__links, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /links");

    // Internal hidden command used by picker key bindings.
    // Not listed in /help — the leading space makes WeeChat treat it as internal.
    hook = weechat_hook_command(
        "xmpp-picker-nav",
        N_("navigate the XMPP interactive picker (internal)"),
        N_("up|down|enter|quit"),
        N_("Internal command dispatched by per-buffer key bindings in the picker UI.\n"
           "Not intended for direct user invocation."),
        "up|down|enter|quit",
        &weechat::ui::picker_nav_cb, nullptr, nullptr);
    if (!hook)
        weechat::UiPort::for_buffer(nullptr)->printf_error( "Failed to setup command /xmpp-picker-nav");
}
