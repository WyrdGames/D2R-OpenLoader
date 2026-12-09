/* SPDX-License-Identifier: LGPL-3.0-or-later
 *
 * DC-1 endpoint rule for managed WebSockets [NW-04].
 *
 * A connection may only go to:
 *   USER_CONFIG  the string at configKey in the plugin's OWN config table,
 *   SERVER       the joined server's ENDPOINTS entry named endpointName,
 *   LOOPBACK     a url naming 127.0.0.0/8 or ::1 (as literals: no names).
 * Remote endpoints (USER_CONFIG, SERVER) must be wss://. ws:// is accepted
 * only for LOOPBACK with OL_WS_FLAG_ALLOW_PLAINTEXT; that flag on any other
 * source is a denial. A source that does not match the fields it uses (a
 * url on USER_CONFIG, a configKey on LOOPBACK, ...) is a denial too: there
 * is no way to hand the core a free remote URL. There is no default
 * endpoint and nothing here looks anything up on the network.
 *
 * The rule runs in the core before any transport is asked to connect.
 */
#pragma once

#include <openloader/client/chat.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace openloader::websocket {

struct ParsedUrl {
    bool secure = false;     /* wss:// */
    bool ipv6 = false;       /* host was a [bracketed] literal */
    std::string host;        /* lower case, without brackets */
    uint16_t port = 0;       /* explicit or the scheme's default */
    std::string resource;    /* path and query, "/" when empty */
};

/* Parse ws:// or wss:// (scheme case-insensitive). Refused: other schemes,
 * userinfo, fragments, percent escapes or odd characters in the host, a
 * trailing dot on the host (no "127.0.0.1." that a resolver would treat as a
 * name), a bad port, whitespace or control bytes anywhere. why gets a short
 * reason. */
bool ParseWsUrl(std::string_view url, ParsedUrl* out, std::string* why);

/* The one URL the transport is given: lower-case scheme and host, IPv6 in
 * RFC 5952 form inside brackets, the port only when it is not the scheme's
 * default (as a plain number), then the resource. Built from the parsed
 * parts, never copied from the caller's string. */
std::string CanonicalUrl(const ParsedUrl& url);

/* 127.0.0.0/8 as a strict dotted quad, or ::1 (any spelling of it). Host
 * names, "localhost" included, are never loopback: a name can resolve
 * anywhere. */
bool IsLoopbackHost(const ParsedUrl& url);

/* Header names a plugin may set. An allowlist: X-* (but not X-Forwarded-*),
 * Authorization and Accept-Language. Everything else, the handshake and
 * every session-state header included, is set by the core or not at all. */
bool IsAllowedHeaderName(std::string_view name) noexcept;
/* RFC 7230 token for names; values without CR, LF or NUL. */
bool IsValidHeaderName(std::string_view name) noexcept;
bool IsValidHeaderValue(std::string_view value) noexcept;

/* Where the core reads endpoints from (both ANY-thread safe). OL_OK and the
 * URL; OL_ERR_NOT_FOUND when absent; other codes pass through. */
struct EndpointSources {
    std::function<ol_result(ol_plugin, const char* configKey, std::string* url)> userConfig;
    std::function<ol_result(ol_plugin, const char* endpointName, std::string* url)> serverEndpoint;
};

struct ResolvedEndpoint {
    uint32_t source = 0;     /* OL_WS_ENDPOINT_* */
    std::string url;         /* CanonicalUrl(parsed): what the transport gets */
    ParsedUrl parsed;
};

/* Apply the DC-1 rule to the v1 fields of desc (structSize already checked).
 * OL_OK, or OL_ERR_DENIED / OL_ERR_INVALID_ARG / OL_ERR_NOT_FOUND /
 * OL_ERR_UNSUPPORTED with detail set to the one log line. */
ol_result ResolveEndpoint(ol_plugin self, const ol_ws_connect_desc& desc, const EndpointSources& sources,
                          ResolvedEndpoint* out, std::string* detail);

} // namespace openloader::websocket
