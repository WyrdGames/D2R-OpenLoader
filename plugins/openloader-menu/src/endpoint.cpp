/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "endpoint.hpp"

#include "menu_strings.hpp"

namespace openloader::menu {
namespace {

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsHex(char c) { return IsDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool IsAlnum(char c) { return IsDigit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool IsBlank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string_view Trim(std::string_view s) {
    while (!s.empty() && IsBlank(s.front())) s.remove_prefix(1);
    while (!s.empty() && IsBlank(s.back())) s.remove_suffix(1);
    return s;
}

bool ParsePort(std::string_view s, uint32_t& port) {
    if (s.empty() || s.size() > 5) return false;
    uint32_t value = 0;
    for (char c : s) {
        if (!IsDigit(c)) return false;
        value = value * 10u + static_cast<uint32_t>(c - '0');
    }
    if (value == 0 || value > 65535u) return false;
    port = value;
    return true;
}

bool LooksNumeric(std::string_view s) {
    bool digit = false;
    for (char c : s) {
        if (IsDigit(c)) digit = true;
        else if (c != '.') return false;
    }
    return digit;
}

bool IsIpv4(std::string_view s) {
    int parts = 0;
    while (true) {
        size_t dot = s.find('.');
        std::string_view part = s.substr(0, dot);
        if (part.empty() || part.size() > 3 || (part.size() > 1 && part.front() == '0')) return false;
        uint32_t value = 0;
        for (char c : part) {
            if (!IsDigit(c)) return false;
            value = value * 10u + static_cast<uint32_t>(c - '0');
        }
        if (value > 255u) return false;
        ++parts;
        if (dot == std::string_view::npos) break;
        s.remove_prefix(dot + 1);
    }
    return parts == 4;
}

bool IsHostName(std::string_view s) {
    if (s.empty() || s.size() > 253) return false;
    while (true) {
        size_t dot = s.find('.');
        std::string_view label = s.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for (char c : label) {
            if (!IsAlnum(c) && c != '-') return false;
        }
        if (dot == std::string_view::npos) return true;
        s.remove_prefix(dot + 1);
    }
}

// Groups of one side of an IPv6 literal; an IPv4 tail counts as two groups.
bool Ipv6Groups(std::string_view side, bool allowV4Tail, int& groups) {
    groups = 0;
    if (side.empty()) return true;
    while (true) {
        size_t colon = side.find(':');
        std::string_view piece = side.substr(0, colon);
        if (colon == std::string_view::npos && allowV4Tail && piece.find('.') != std::string_view::npos) {
            if (!IsIpv4(piece)) return false;
            groups += 2;
            return true;
        }
        if (piece.empty() || piece.size() > 4) return false;
        for (char c : piece) {
            if (!IsHex(c)) return false;
        }
        ++groups;
        if (colon == std::string_view::npos) return true;
        side.remove_prefix(colon + 1);
    }
}

bool IsIpv6(std::string_view s) {
    if (s.size() < 2 || s.size() > 45) return false;
    size_t gap = s.find("::");
    if (gap == std::string_view::npos) {
        int groups = 0;
        return Ipv6Groups(s, true, groups) && groups == 8;
    }
    if (s.find("::", gap + 1) != std::string_view::npos) return false;
    int left = 0;
    int right = 0;
    if (!Ipv6Groups(s.substr(0, gap), false, left)) return false;
    if (!Ipv6Groups(s.substr(gap + 2), true, right)) return false;
    return left + right <= 7;
}

} // namespace

EndpointError ParseEndpoint(std::string_view text, Endpoint& out) {
    std::string_view t = Trim(text);
    if (t.empty()) return EndpointError::Empty;
    if (t.size() > kMaxEndpointText) return EndpointError::TooLong;
    for (char c : t) {
        auto u = static_cast<unsigned char>(c);
        if (u < 0x20u || u == 0x7Fu || IsBlank(c)) return EndpointError::NotAnAddress;
        if (c == '/' || c == '\\' || c == '@' || c == '?' || c == '#') return EndpointError::NotAnAddress;
    }

    std::string_view host;
    std::string_view port;
    if (t.front() == '[') {
        size_t close = t.find(']');
        if (close == std::string_view::npos) return EndpointError::BadHost;
        host = t.substr(1, close - 1);
        std::string_view rest = t.substr(close + 1);
        if (rest.empty()) return EndpointError::MissingPort;
        if (rest.front() != ':') return EndpointError::BadHost;
        if (!IsIpv6(host)) return EndpointError::BadHost;
        port = rest.substr(1);
    } else {
        size_t colon = t.rfind(':');
        if (colon == std::string_view::npos) return EndpointError::MissingPort;
        host = t.substr(0, colon);
        if (host.find(':') != std::string_view::npos) return EndpointError::Ipv6NeedsBrackets;
        if (host.find('[') != std::string_view::npos || host.find(']') != std::string_view::npos)
            return EndpointError::BadHost;
        if (LooksNumeric(host) ? !IsIpv4(host) : !IsHostName(host)) return EndpointError::BadHost;
        port = t.substr(colon + 1);
    }
    if (port.empty()) return EndpointError::MissingPort;
    uint32_t value = 0;
    if (!ParsePort(port, value)) return EndpointError::BadPort;
    out.host.assign(host);
    out.port = value;
    return EndpointError::None;
}

std::string FormatEndpoint(const Endpoint& endpoint) {
    std::string text;
    if (endpoint.host.find(':') != std::string::npos) text = "[" + endpoint.host + "]";
    else text = endpoint.host;
    text += ":";
    text += std::to_string(endpoint.port);
    return text;
}

const char* EndpointErrorKey(EndpointError error) noexcept {
    switch (error) {
    case EndpointError::None: return kStrStatusIdle;
    case EndpointError::Empty: return kStrErrEmpty;
    case EndpointError::TooLong: return kStrErrTooLong;
    case EndpointError::NotAnAddress: return kStrErrNotAddress;
    case EndpointError::BadHost: return kStrErrBadHost;
    case EndpointError::MissingPort: return kStrErrMissingPort;
    case EndpointError::BadPort: return kStrErrBadPort;
    case EndpointError::Ipv6NeedsBrackets: return kStrErrIpv6Brackets;
    }
    return kStrErrNotAddress;
}

} // namespace openloader::menu
