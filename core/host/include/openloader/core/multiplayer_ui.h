#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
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
constexpr std::chrono::seconds kJoinStartTimeout {15};
constexpr std::chrono::seconds kJoinPreflightTimeout {10};

struct KeyEdit {
	enum class Kind : uint8_t { Char, Backspace, Paste };
	Kind kind = Kind::Char;
	char ch   = '\0';
};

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

[[nodiscard]] inline uint16_t StepHostPort(std::string_view currentText, int32_t delta) noexcept {
	uint16_t current = kDefaultTcpIpPort;
	if (!ParsePort(currentText, current)) {
		current = kDefaultTcpIpPort;
	}
	const int64_t next = std::clamp<int64_t>(static_cast<int64_t>(current) + static_cast<int64_t>(delta),
	                                         static_cast<int64_t>(kMinHostPort), static_cast<int64_t>(kMaxHostPort));
	return static_cast<uint16_t>(next);
}

template <size_t N>
inline bool ApplyPortStepperCommand(std::array<char, N>& portBuf, std::string_view command) noexcept {
	static_assert(N >= 6u, "portBuf must hold 5 digits plus NUL");
	int32_t delta = 0;
	if (command == "PortDec") {
		delta = -1;
	} else if (command == "PortInc") {
		delta = 1;
	} else {
		return false;
	}
	const uint16_t next = StepHostPort(portBuf.data(), delta);
	portBuf.fill('\0');
	std::snprintf(portBuf.data(), N, "%u", static_cast<unsigned>(next));
	return true;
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

[[nodiscard]] inline bool AcceptInputChar(char c, bool digitsOnly) noexcept {
	if (c >= '0' && c <= '9') {
		return true;
	}
	if (digitsOnly) {
		return false;
	}
	return c == '.' || c == ':' || c == '-' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

[[nodiscard]] inline bool TranslateVirtualKeyToEdit(uint32_t virtualKey, bool shiftDown, bool ctrlDown,
                                                    KeyEdit& out) noexcept {
	constexpr uint32_t kVkBack      = 0x08u;
	constexpr uint32_t kVkDelete    = 0x2Eu;
	constexpr uint32_t kVkNumpad0   = 0x60u;
	constexpr uint32_t kVkNumpad9   = 0x69u;
	constexpr uint32_t kVkSubtract  = 0x6Du;
	constexpr uint32_t kVkDecimal   = 0x6Eu;
	constexpr uint32_t kVkOem1      = 0xBAu;
	constexpr uint32_t kVkOemMinus  = 0xBDu;
	constexpr uint32_t kVkOemPeriod = 0xBEu;

	out = {};
	if (virtualKey == kVkBack || virtualKey == kVkDelete) {
		out.kind = KeyEdit::Kind::Backspace;
		return true;
	}
	if (ctrlDown && virtualKey == 'V') {
		out.kind = KeyEdit::Kind::Paste;
		return true;
	}
	if (ctrlDown) {
		return false;
	}
	if (!shiftDown && virtualKey >= '0' && virtualKey <= '9') {
		out.kind = KeyEdit::Kind::Char;
		out.ch   = static_cast<char>(virtualKey);
		return true;
	}
	if (virtualKey >= kVkNumpad0 && virtualKey <= kVkNumpad9) {
		out.kind = KeyEdit::Kind::Char;
		out.ch   = static_cast<char>('0' + (virtualKey - kVkNumpad0));
		return true;
	}
	if (!shiftDown && (virtualKey == kVkOemPeriod || virtualKey == kVkDecimal)) {
		out.kind = KeyEdit::Kind::Char;
		out.ch   = '.';
		return true;
	}
	if (shiftDown && virtualKey == kVkOem1) {
		out.kind = KeyEdit::Kind::Char;
		out.ch   = ':';
		return true;
	}
	if (!shiftDown && (virtualKey == kVkOemMinus || virtualKey == kVkSubtract)) {
		out.kind = KeyEdit::Kind::Char;
		out.ch   = '-';
		return true;
	}
	if (virtualKey >= 'A' && virtualKey <= 'Z') {
		out.kind = KeyEdit::Kind::Char;
		out.ch   = shiftDown ? static_cast<char>(virtualKey) : static_cast<char>(virtualKey - 'A' + 'a');
		return true;
	}
	return false;
}

[[nodiscard]] inline bool TranslateCharToEdit(uint32_t codePoint, KeyEdit& out) noexcept {
	out = {};
	if (codePoint >= 0x20u && codePoint <= 0x7Eu) {
		const char ch = static_cast<char>(codePoint);
		if (AcceptInputChar(ch, false)) {
			out.kind = KeyEdit::Kind::Char;
			out.ch   = ch;
			return true;
		}
	}
	return false;
}

template <size_t N, class ClipboardReader>
bool ApplyKeyEditsToBuffer(std::array<char, N>& buf, std::span<const KeyEdit> edits, bool digitsOnly, size_t maxLen,
                           ClipboardReader&& readClipboard) noexcept {
	size_t       len     = std::strlen(buf.data());
	const size_t cap     = std::min(maxLen, N - 1u);
	bool         changed = false;
	for (const KeyEdit& edit : edits) {
		if (edit.kind == KeyEdit::Kind::Backspace) {
			if (len > 0) {
				buf[--len] = '\0';
				changed    = true;
			}
		} else if (edit.kind == KeyEdit::Kind::Char) {
			if (len < cap && AcceptInputChar(edit.ch, digitsOnly)) {
				buf[len++] = edit.ch;
				buf[len]   = '\0';
				changed    = true;
			}
		} else if (edit.kind == KeyEdit::Kind::Paste) {
			try {
				const std::string clip = readClipboard();
				for (const char c : clip) {
					if (len >= cap) {
						break;
					}
					if (AcceptInputChar(c, digitsOnly)) {
						buf[len++] = c;
						changed    = true;
					}
				}
				buf[len] = '\0';
			} catch (...) {
			}
		}
	}
	return changed;
}

enum class ModalCloseReason : uint8_t {
	UserDismiss,
	LeftCharacterSelect,
	Connected,
	Shutdown,
};

struct ModalCloseDecision {
	bool cancelJoin = false;
	bool closeModal = false;
};

[[nodiscard]] inline constexpr bool ShouldCancelJoinOnModalClose(ModalCloseReason reason) noexcept {
	return reason == ModalCloseReason::UserDismiss;
}

[[nodiscard]] inline constexpr ModalCloseDecision ResolveModalClose(bool modalOpen, bool connecting,
                                                                    ModalCloseReason reason) noexcept {
	return {
		connecting && ShouldCancelJoinOnModalClose(reason),
		modalOpen,
	};
}

// A session that has not started connecting reads as failed too, so a failure needs evidence of a start.
[[nodiscard]] inline constexpr bool IsJoinFailureFinal(bool sawPending, std::optional<uint32_t> attemptsAtStart,
                                                       std::optional<uint32_t> attemptsNow,
                                                       std::chrono::steady_clock::duration elapsed) noexcept {
	return sawPending || (attemptsAtStart && attemptsNow && *attemptsNow != *attemptsAtStart)
	       || elapsed >= kJoinStartTimeout;
}

[[nodiscard]] bool IsMultiplayerUiOpen() noexcept;

} // namespace openloader::core::multiplayer_ui
