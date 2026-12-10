#include <openloader/core/plugin_id.h>

namespace openloader::core {

namespace {

constexpr bool IsIdWordChar(char c) noexcept {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z');
}

constexpr bool IsIdSeparator(char c) noexcept {
	return c == '-' || c == '.' || c == '_';
}

}

bool IsValidPluginId(std::string_view id) noexcept {
	if (id.empty() || id.size() > MaxPluginIdLength) {
		return false;
	}
	bool previousSeparator = true; // a leading separator is rejected
	for (const char c : id) {
		if (IsIdWordChar(c)) {
			previousSeparator = false;
		} else if (IsIdSeparator(c) && !previousSeparator) {
			previousSeparator = true;
		} else {
			return false;
		}
	}
	return !previousSeparator;
}

bool IsValidOpenPluginId(std::string_view id) noexcept {
	constexpr size_t MaxOpenPluginIdLength = 63;
	if (id.empty() || id.size() > MaxOpenPluginIdLength) {
		return false;
	}
	for (const char c : id) {
		const bool word = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		if (!word && !IsIdSeparator(c)) {
			return false;
		}
	}
	return true;
}

bool IsReservedPluginId(std::string_view id) noexcept {
	constexpr std::string_view reserved = "d2rloader";
	if (id == reserved) {
		return true;
	}
	return id.size() > reserved.size() && id.substr(0, reserved.size()) == reserved && id[reserved.size()] == '.';
}

}
