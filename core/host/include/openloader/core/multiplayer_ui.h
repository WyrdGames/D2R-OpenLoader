#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::core::multiplayer_ui {

constexpr size_t   kMaxRecentIps         = 8u;
constexpr uint16_t kDefaultTcpIpPort     = 4000u;
constexpr uint16_t kMinHostPort          = 1024u;
constexpr uint16_t kMaxHostPort          = 65535u;
constexpr uint16_t kMinConnectPort       = 1u;
constexpr uint16_t kMaxConnectPort       = 65535u;
constexpr size_t   kMaxEndpointInputLen  = 31u;

struct ParsedEndpoint {
	std::string ipv4;
	uint16_t    port = kDefaultTcpIpPort;
};

namespace detail {

[[nodiscard]] inline constexpr bool IsAsciiDigit(char c) noexcept {
	return c >= '0' && c <= '9';
}

[[nodiscard]] inline constexpr bool IsAsciiBlank(char c) noexcept {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

[[nodiscard]] inline std::string_view TrimAscii(std::string_view text) noexcept {
	while (!text.empty() && IsAsciiBlank(text.front())) {
		text.remove_prefix(1);
	}
	while (!text.empty() && IsAsciiBlank(text.back())) {
		text.remove_suffix(1);
	}
	return text;
}

[[nodiscard]] inline bool ParseIpv4Octets(std::string_view text, std::array<uint8_t, 4>& outOctets) noexcept {
	if (text.empty() || text.size() > 15u) {
		return false;
	}
	size_t partIndex = 0;
	while (true) {
		if (partIndex >= 4u) {
			return false;
		}
		const size_t           dot  = text.find('.');
		const std::string_view part = text.substr(0, dot);
		if (part.empty() || part.size() > 3u || (part.size() > 1u && part.front() == '0')) {
			return false;
		}
		uint32_t value = 0;
		for (const char c : part) {
			if (!IsAsciiDigit(c)) {
				return false;
			}
			value = value * 10u + static_cast<uint32_t>(c - '0');
		}
		if (value > 255u) {
			return false;
		}
		outOctets[partIndex++] = static_cast<uint8_t>(value);
		if (dot == std::string_view::npos) {
			break;
		}
		text.remove_prefix(dot + 1u);
	}
	return partIndex == 4u;
}

[[nodiscard]] inline bool ParsePortInRange(std::string_view text, uint16_t minPort, uint16_t maxPort,
                                           uint16_t& outPort) noexcept {
	const std::string_view trimmed = TrimAscii(text);
	if (trimmed.empty() || trimmed.size() > 5u || (trimmed.size() > 1u && trimmed.front() == '0')) {
		return false;
	}
	uint32_t value = 0;
	for (const char c : trimmed) {
		if (!IsAsciiDigit(c)) {
			return false;
		}
		value = value * 10u + static_cast<uint32_t>(c - '0');
	}
	if (value < minPort || value > maxPort) {
		return false;
	}
	outPort = static_cast<uint16_t>(value);
	return true;
}

} // namespace detail

[[nodiscard]] inline bool ParsePort(std::string_view input, uint16_t& outPort) noexcept {
	return detail::ParsePortInRange(input, kMinHostPort, kMaxHostPort, outPort);
}

[[nodiscard]] inline bool ParseTcpIpEndpoint(std::string_view input, ParsedEndpoint& out) {
	out = {};
	const std::string_view trimmed = detail::TrimAscii(input);
	if (trimmed.empty() || trimmed.size() > kMaxEndpointInputLen) {
		return false;
	}
	for (const char c : trimmed) {
		const unsigned char u = static_cast<unsigned char>(c);
		if (u < 0x20u || u == 0x7Fu || detail::IsAsciiBlank(c)) {
			return false;
		}
		if (c == '/' || c == '\\' || c == '@' || c == '?' || c == '#' || c == '[' || c == ']') {
			return false;
		}
	}

	std::string_view host = trimmed;
	uint16_t         port = kDefaultTcpIpPort;
	const size_t     colon = trimmed.find(':');
	if (colon != std::string_view::npos) {
		if (trimmed.find(':', colon + 1u) != std::string_view::npos) {
			return false;
		}
		host = trimmed.substr(0, colon);
		const std::string_view portText = trimmed.substr(colon + 1u);
		if (!detail::ParsePortInRange(portText, kMinConnectPort, kMaxConnectPort, port)) {
			return false;
		}
	}

	std::array<uint8_t, 4> octets {};
	if (!detail::ParseIpv4Octets(host, octets)) {
		return false;
	}
	// Reject unspecified 0.0.0.0 and limited broadcast 255.255.255.255 as connect targets.
	if ((octets[0] == 0u && octets[1] == 0u && octets[2] == 0u && octets[3] == 0u)
	    || (octets[0] == 255u && octets[1] == 255u && octets[2] == 255u && octets[3] == 255u)) {
		return false;
	}

	out.ipv4.assign(host);
	out.port = port;
	return true;
}

[[nodiscard]] inline std::string FormatEndpoint(const ParsedEndpoint& endpoint) {
	return endpoint.ipv4 + ":" + std::to_string(endpoint.port);
}

[[nodiscard]] inline bool IsLoopbackOrPrivateIpv4(std::string_view ipv4) noexcept {
	std::array<uint8_t, 4> octets {};
	if (!detail::ParseIpv4Octets(detail::TrimAscii(ipv4), octets)) {
		return false;
	}
	const uint8_t a = octets[0];
	const uint8_t b = octets[1];
	if (a == 127u) {
		return true;
	}
	if (a == 10u) {
		return true;
	}
	if (a == 172u && b >= 16u && b <= 31u) {
		return true;
	}
	if (a == 192u && b == 168u) {
		return true;
	}
	if (a == 169u && b == 254u) {
		return true;
	}
	return false;
}

[[nodiscard]] inline std::vector<std::string> ParseRecentIps(std::string_view csv) {
	std::vector<std::string> result;
	while (!csv.empty() && result.size() < kMaxRecentIps) {
		const size_t           comma = csv.find(',');
		const std::string_view token = csv.substr(0, comma);
		ParsedEndpoint         ep;
		if (ParseTcpIpEndpoint(token, ep)) {
			const std::string formatted = FormatEndpoint(ep);
			if (std::find(result.begin(), result.end(), formatted) == result.end()) {
				result.push_back(formatted);
			}
		}
		if (comma == std::string_view::npos) {
			break;
		}
		csv.remove_prefix(comma + 1u);
	}
	return result;
}

[[nodiscard]] inline std::string SerializeRecentIps(std::span<const std::string> entries) {
	std::string out;
	size_t      count = 0;
	for (const std::string& entry : entries) {
		if (entry.empty()) {
			continue;
		}
		if (count >= kMaxRecentIps) {
			break;
		}
		if (!out.empty()) {
			out.push_back(',');
		}
		out += entry;
		++count;
	}
	return out;
}

inline bool AddRecentIp(std::vector<std::string>& entries, std::string_view entry) {
	ParsedEndpoint ep;
	if (!ParseTcpIpEndpoint(entry, ep)) {
		return false;
	}
	const std::string normalized = FormatEndpoint(ep);
	entries.erase(std::remove(entries.begin(), entries.end(), normalized), entries.end());
	entries.insert(entries.begin(), normalized);
	if (entries.size() > kMaxRecentIps) {
		entries.resize(kMaxRecentIps);
	}
	return true;
}

inline bool RemoveRecentIp(std::vector<std::string>& entries, std::string_view entry) {
	std::string target(entry);
	ParsedEndpoint ep;
	if (ParseTcpIpEndpoint(entry, ep)) {
		target = FormatEndpoint(ep);
	}
	const size_t before = entries.size();
	entries.erase(std::remove_if(entries.begin(), entries.end(),
	                             [&](const std::string& item) { return item == entry || item == target; }),
	              entries.end());
	return entries.size() != before;
}

[[nodiscard]] inline const char* CharacterClassName(uint8_t classId) noexcept {
	switch (classId) {
	case 0: return "Amazon";
	case 1: return "Sorceress";
	case 2: return "Necromancer";
	case 3: return "Paladin";
	case 4: return "Barbarian";
	case 5: return "Druid";
	case 6: return "Assassin";
	default: return "Hero";
	}
}

[[nodiscard]] bool IsMultiplayerUiOpen() noexcept;

} // namespace openloader::core::multiplayer_ui
