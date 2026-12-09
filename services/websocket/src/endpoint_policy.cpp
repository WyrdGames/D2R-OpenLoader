/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/websocket/endpoint_policy.h>

#include <array>
#include <cctype>
#include <vector>

namespace openloader::websocket {

namespace {

char Lower(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool IEquals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (Lower(a[i]) != Lower(b[i])) return false;
    return true;
}

bool IStartsWith(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && IEquals(s.substr(0, prefix.size()), prefix);
}

bool IsDigit(char c) noexcept { return c >= '0' && c <= '9'; }
bool IsHex(char c) noexcept { return IsDigit(c) || (Lower(c) >= 'a' && Lower(c) <= 'f'); }
int HexValue(char c) noexcept { return IsDigit(c) ? c - '0' : Lower(c) - 'a' + 10; }

/* Strict dotted quad: four decimal parts 0..255, no leading zeros (no octal
 * ambiguity), nothing else. */
bool ParseIpv4(std::string_view s, std::array<uint8_t, 4>* out) noexcept {
    size_t part = 0;
    size_t i = 0;
    while (part < 4) {
        if (i >= s.size() || !IsDigit(s[i])) return false;
        size_t start = i;
        uint32_t v = 0;
        while (i < s.size() && IsDigit(s[i])) {
            v = v * 10 + static_cast<uint32_t>(s[i] - '0');
            if (v > 255 || i - start >= 3) return false;
            ++i;
        }
        if (i - start > 1 && s[start] == '0') return false;
        (*out)[part++] = static_cast<uint8_t>(v);
        if (part < 4) {
            if (i >= s.size() || s[i] != '.') return false;
            ++i;
        }
    }
    return i == s.size();
}

/* IPv6 literal without zone id or embedded IPv4. */
bool ParseIpv6(std::string_view s, std::array<uint16_t, 8>* out) noexcept {
    std::vector<uint16_t> head, tail;
    bool gap = false;
    size_t i = 0;
    if (s.size() >= 2 && s[0] == ':' && s[1] == ':') {
        gap = true;
        i = 2;
        if (i == s.size()) {
            out->fill(0);
            return true;
        }
    } else if (!s.empty() && s[0] == ':') {
        return false;
    }
    while (i < s.size()) {
        size_t start = i;
        uint32_t v = 0;
        while (i < s.size() && IsHex(s[i])) {
            v = (v << 4) | static_cast<uint32_t>(HexValue(s[i]));
            if (i - start >= 4) return false;
            ++i;
        }
        if (i == start) return false;
        (gap ? tail : head).push_back(static_cast<uint16_t>(v));
        if (i == s.size()) break;
        if (s[i] != ':') return false;
        ++i;
        if (i < s.size() && s[i] == ':') {
            if (gap) return false;
            gap = true;
            ++i;
            if (i == s.size()) break;
        } else if (i == s.size()) {
            return false;
        }
    }
    const size_t groups = head.size() + tail.size();
    if (gap ? groups > 7 : groups != 8) return false;
    out->fill(0);
    for (size_t k = 0; k < head.size(); ++k) (*out)[k] = head[k];
    for (size_t k = 0; k < tail.size(); ++k) (*out)[8 - tail.size() + k] = tail[k];
    return true;
}

bool IsHostNameChar(char c) noexcept {
    return IsDigit(c) || (Lower(c) >= 'a' && Lower(c) <= 'z') || c == '-' || c == '.';
}

const char* SourceName(uint32_t source) noexcept {
    switch (source) {
    case OL_WS_ENDPOINT_USER_CONFIG: return "USER_CONFIG";
    case OL_WS_ENDPOINT_SERVER: return "SERVER";
    case OL_WS_ENDPOINT_LOOPBACK: return "LOOPBACK";
    default: return "unknown";
    }
}

ol_result Deny(std::string* detail, uint32_t source, const std::string& why) {
    if (detail) *detail = std::string("websocket: DC-1 denied (") + SourceName(source) + "): " + why;
    return OL_ERR_DENIED;
}

ol_result Invalid(std::string* detail, const std::string& why) {
    if (detail) *detail = "websocket: " + why;
    return OL_ERR_INVALID_ARG;
}

bool Empty(const char* s) noexcept { return s == nullptr || s[0] == '\0'; }

} // namespace

bool ParseWsUrl(std::string_view url, ParsedUrl* out, std::string* why) {
    auto fail = [&](const char* reason) {
        if (why) *why = reason;
        return false;
    };
    if (out == nullptr) return fail("no output");
    *out = ParsedUrl{};
    if (url.size() > 2048) return fail("url too long");
    for (char c : url) {
        const auto u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u == 0x7F) return fail("whitespace or control byte in url");
    }
    std::string_view rest;
    if (IStartsWith(url, "wss://")) {
        out->secure = true;
        rest = url.substr(6);
    } else if (IStartsWith(url, "ws://")) {
        rest = url.substr(5);
    } else {
        return fail("scheme is not ws:// or wss://");
    }
    if (rest.find('#') != std::string_view::npos) return fail("fragment in url");
    const size_t slash = rest.find_first_of("/?");
    std::string_view authority = rest.substr(0, slash);
    std::string_view resource = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash);
    if (authority.find('@') != std::string_view::npos) return fail("userinfo in url");
    if (authority.empty()) return fail("no host");
    std::string_view host;
    std::string_view port;
    if (authority[0] == '[') {
        const size_t close = authority.find(']');
        if (close == std::string_view::npos) return fail("unclosed ipv6 literal");
        host = authority.substr(1, close - 1);
        std::string_view after = authority.substr(close + 1);
        if (!after.empty()) {
            if (after[0] != ':') return fail("junk after ipv6 literal");
            port = after.substr(1);
            if (port.empty()) return fail("empty port");
        }
        std::array<uint16_t, 8> groups{};
        if (!ParseIpv6(host, &groups)) return fail("bad ipv6 literal");
        out->ipv6 = true;
    } else {
        const size_t colon = authority.rfind(':');
        host = authority.substr(0, colon);
        if (colon != std::string_view::npos) {
            port = authority.substr(colon + 1);
            if (port.empty()) return fail("empty port");
        }
        if (host.empty() || host.size() > 253) return fail("bad host");
        for (char c : host)
            if (!IsHostNameChar(c)) return fail("bad character in host");
        if (host.front() == '.' || host.front() == '-' || host.back() == '-' || host.back() == '.' ||
            host.find("..") != std::string_view::npos)
            return fail("bad host");
    }
    if (!port.empty()) {
        uint32_t v = 0;
        if (port.size() > 5) return fail("bad port");
        for (char c : port) {
            if (!IsDigit(c)) return fail("bad port");
            v = v * 10 + static_cast<uint32_t>(c - '0');
        }
        if (v == 0 || v > 65535) return fail("bad port");
        out->port = static_cast<uint16_t>(v);
    } else {
        out->port = out->secure ? 443 : 80;
    }
    out->host.reserve(host.size());
    for (char c : host) out->host.push_back(Lower(c));
    if (resource.find('%') != std::string_view::npos) {
        for (size_t i = 0; i < resource.size(); ++i)
            if (resource[i] == '%' && (i + 2 >= resource.size() || !IsHex(resource[i + 1]) || !IsHex(resource[i + 2])))
                return fail("bad percent escape in resource");
    }
    out->resource = resource.empty() ? std::string("/") : std::string(resource);
    if (out->resource[0] == '?') out->resource.insert(out->resource.begin(), '/');
    return true;
}

std::string CanonicalUrl(const ParsedUrl& url) {
    std::string out = url.secure ? "wss://" : "ws://";
    if (url.ipv6) {
        std::array<uint16_t, 8> g{};
        ParseIpv6(url.host, &g);
        /* RFC 5952: the longest run (>= 2) of zero groups becomes "::". */
        int bestStart = -1, bestLen = 0;
        for (int i = 0; i < 8;) {
            if (g[static_cast<size_t>(i)] != 0) {
                ++i;
                continue;
            }
            int j = i;
            while (j < 8 && g[static_cast<size_t>(j)] == 0) ++j;
            if (j - i > bestLen && j - i >= 2) {
                bestStart = i;
                bestLen = j - i;
            }
            i = j;
        }
        static const char kHex[] = "0123456789abcdef";
        out += '[';
        for (int i = 0; i < 8; ++i) {
            if (i == bestStart) {
                out += "::";
                i += bestLen - 1;
                continue;
            }
            if (i > 0 && i != bestStart + bestLen) out += ':';
            const uint16_t v = g[static_cast<size_t>(i)];
            bool started = false;
            for (int shift = 12; shift >= 0; shift -= 4) {
                const int nib = (v >> shift) & 0xF;
                if (nib != 0 || started || shift == 0) {
                    out += kHex[nib];
                    started = true;
                }
            }
        }
        out += ']';
    } else {
        out += url.host;
    }
    if (url.port != (url.secure ? 443 : 80)) out += ":" + std::to_string(url.port);
    out += url.resource;
    return out;
}

bool IsLoopbackHost(const ParsedUrl& url) {
    if (url.ipv6) {
        std::array<uint16_t, 8> g{};
        if (!ParseIpv6(url.host, &g)) return false;
        for (size_t i = 0; i < 7; ++i)
            if (g[i] != 0) return false;
        return g[7] == 1;
    }
    std::array<uint8_t, 4> q{};
    return ParseIpv4(url.host, &q) && q[0] == 127;
}

bool IsAllowedHeaderName(std::string_view name) noexcept {
    if (IStartsWith(name, "x-forwarded-")) return false;
    if (IStartsWith(name, "x-") && name.size() > 2) return true;
    return IEquals(name, "authorization") || IEquals(name, "accept-language");
}

bool IsValidHeaderName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64) return false;
    for (char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7F) return false;
        if (std::string_view("()<>@,;:\\\"/[]?={}").find(c) != std::string_view::npos) return false;
    }
    return true;
}

bool IsValidHeaderValue(std::string_view value) noexcept {
    if (value.size() > 4096) return false;
    for (char c : value) {
        const auto u = static_cast<unsigned char>(c);
        if (u == '\r' || u == '\n' || u == 0 || (u < 0x20 && u != '\t') || u == 0x7F) return false;
    }
    return true;
}

ol_result ResolveEndpoint(ol_plugin self, const ol_ws_connect_desc& desc, const EndpointSources& sources,
                          ResolvedEndpoint* out, std::string* detail) {
    if (out == nullptr) return Invalid(detail, "no output");
    *out = ResolvedEndpoint{};
    const uint32_t source = desc.endpointSource;
    out->source = source;
    const bool plaintextFlag = (desc.flags & OL_WS_FLAG_ALLOW_PLAINTEXT) != 0;

    std::string url;
    switch (source) {
    case OL_WS_ENDPOINT_USER_CONFIG: {
        if (!Empty(desc.url) || !Empty(desc.endpointName))
            return Deny(detail, source, "USER_CONFIG takes only configKey; a free url is never accepted");
        if (Empty(desc.configKey)) return Invalid(detail, "USER_CONFIG needs configKey");
        if (plaintextFlag) return Deny(detail, source, "ALLOW_PLAINTEXT is for LOOPBACK only");
        if (!sources.userConfig) return Deny(detail, source, "no config table available");
        const ol_result r = sources.userConfig(self, desc.configKey, &url);
        if (r == OL_ERR_NOT_FOUND) {
            if (detail) *detail = std::string("websocket: no endpoint configured at '") + desc.configKey + "'";
            return OL_ERR_NOT_FOUND;
        }
        if (OL_FAILED(r)) {
            if (detail) *detail = std::string("websocket: config key '") + desc.configKey + "' unreadable";
            return r;
        }
        break;
    }
    case OL_WS_ENDPOINT_SERVER: {
        if (!Empty(desc.url) || !Empty(desc.configKey))
            return Deny(detail, source, "SERVER takes only endpointName; a free url is never accepted");
        if (Empty(desc.endpointName)) return Invalid(detail, "SERVER needs endpointName");
        if (plaintextFlag) return Deny(detail, source, "ALLOW_PLAINTEXT is for LOOPBACK only");
        if (!sources.serverEndpoint) return Deny(detail, source, "no joined server announces endpoints");
        const ol_result r = sources.serverEndpoint(self, desc.endpointName, &url);
        if (r == OL_ERR_NOT_FOUND) {
            if (detail)
                *detail = std::string("websocket: the joined server announced no endpoint '") + desc.endpointName + "'";
            return OL_ERR_NOT_FOUND;
        }
        if (OL_FAILED(r)) return r;
        break;
    }
    case OL_WS_ENDPOINT_LOOPBACK:
        if (!Empty(desc.configKey) || !Empty(desc.endpointName))
            return Deny(detail, source, "LOOPBACK takes only url");
        if (Empty(desc.url)) return Invalid(detail, "LOOPBACK needs url");
        url = desc.url;
        break;
    default:
        return Deny(detail, source, "endpointSource must be USER_CONFIG, SERVER or LOOPBACK");
    }

    std::string why;
    if (!ParseWsUrl(url, &out->parsed, &why)) {
        /* A configured or announced URL that does not parse is still a URL we
         * will not use: refuse it the same way as any other. */
        return Deny(detail, source, "url refused: " + why);
    }
    if (source == OL_WS_ENDPOINT_LOOPBACK) {
        if (!IsLoopbackHost(out->parsed))
            return Deny(detail, source, "host '" + out->parsed.host + "' is not 127.0.0.0/8 or ::1");
        if (!out->parsed.secure && !plaintextFlag)
            return Deny(detail, source, "ws:// needs OL_WS_FLAG_ALLOW_PLAINTEXT");
    } else if (!out->parsed.secure) {
        return Deny(detail, source, "remote endpoints must use wss://");
    }
    out->url = CanonicalUrl(out->parsed);
    return OL_OK;
}

} // namespace openloader::websocket
