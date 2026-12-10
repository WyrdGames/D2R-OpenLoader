/* SPDX-License-Identifier: LGPL-3.0-or-later */
// Direct TCP/IP target parsing: "host:port", "a.b.c.d:port" or "[v6]:port", nothing else.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace openloader::menu {

enum class EndpointError : uint32_t {
    None = 0,
    Empty,
    TooLong,
    NotAnAddress,
    BadHost,
    MissingPort,
    BadPort,
    Ipv6NeedsBrackets
};

struct Endpoint {
    std::string host;
    uint32_t port = 0;
};

inline constexpr size_t kMaxEndpointText = 255;

// Leading and trailing blanks are ignored; schemes, paths, user info and inner blanks are refused.
[[nodiscard]] EndpointError ParseEndpoint(std::string_view text, Endpoint& out);

// The canonical "host:port" text ("[v6]:port" for an IPv6 literal).
[[nodiscard]] std::string FormatEndpoint(const Endpoint& endpoint);

// The localization key of the message shown for an error.
[[nodiscard]] const char* EndpointErrorKey(EndpointError error) noexcept;

} // namespace openloader::menu
