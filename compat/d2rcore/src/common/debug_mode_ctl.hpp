// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OL_CR_DEBUG_MODE_CTL_HPP
#define OL_CR_DEBUG_MODE_CTL_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef OL_CR_DEBUG_MODE_RESULT_DEFINED
#define OL_CR_DEBUG_MODE_RESULT_DEFINED
#ifdef __cplusplus
extern "C" {
#endif
enum ol_cr_debug_mode_result {
    OL_CR_DEBUG_MODE_OK = 0,
    OL_CR_DEBUG_MODE_REFUSED_BY_MOD = 1,
    OL_CR_DEBUG_MODE_INVALID_ARGS = 2,
    OL_CR_DEBUG_MODE_UNBOUND = 3,
    OL_CR_DEBUG_MODE_REFUSED_BY_POLICY = 4
};
#ifdef __cplusplus
}
#endif
#endif

namespace ol::cr::debug_mode {

struct Bindings {
    uint8_t* debug_disabled = nullptr;
    uint8_t* const* debug_toggles = nullptr;
    size_t debug_toggle_count = 0;
    void (*set_cheats_enabled)(int32_t) = nullptr;
    bool mod_disabled = false;
    bool policy_disabled = false;
    void (*log)(const char*, const char*) = nullptr;
};

inline void write_message(char* out_message, size_t out_size, const char* msg) {
    if (!out_message || out_size == 0) return;
    if (!msg || !*msg) {
        out_message[0] = '\0';
        return;
    }
    size_t len = std::strlen(msg);
    if (len >= out_size) len = out_size - 1;
    std::memcpy(out_message, msg, len);
    out_message[len] = '\0';
}

inline void zero_toggles(const Bindings& b) {
    if (!b.debug_toggles) return;
    for (size_t i = 0; i < b.debug_toggle_count; ++i) {
        if (b.debug_toggles[i]) *b.debug_toggles[i] = 0;
    }
}

inline bool is_ascii_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool iequals_token(const char* token, size_t len, const char* literal) {
    size_t i = 0;
    for (; i < len && literal[i] != '\0'; ++i) {
        char c = token[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c != literal[i]) return false;
    }
    return i == len && literal[i] == '\0';
}

inline bool is_allowed(const Bindings& b) {
    return !b.mod_disabled && !b.policy_disabled;
}

inline bool is_enabled(const Bindings& b) {
    return b.debug_disabled != nullptr && *b.debug_disabled == 0 && is_allowed(b);
}

inline int32_t set_enabled(const Bindings& b, bool enabled, char* out_message, size_t out_size) {
    if (!b.debug_disabled) {
        write_message(out_message, out_size, "Debug mode unavailable: game debug state is unbound.");
        return OL_CR_DEBUG_MODE_UNBOUND;
    }
    if (enabled && b.mod_disabled) {
        *b.debug_disabled = 1;
        zero_toggles(b);
        if (b.set_cheats_enabled) b.set_cheats_enabled(0);
        constexpr char kRefused[] = "Debug mode cannot be enabled: disabled by the active mod.";
        write_message(out_message, out_size, kRefused);
        if (b.log) b.log("WARN", kRefused);
        return OL_CR_DEBUG_MODE_REFUSED_BY_MOD;
    }
    if (enabled && b.policy_disabled) {
        *b.debug_disabled = 1;
        zero_toggles(b);
        if (b.set_cheats_enabled) b.set_cheats_enabled(0);
        constexpr char kRefused[] = "Debug mode cannot be enabled: disabled by launch configuration or policy.";
        write_message(out_message, out_size, kRefused);
        if (b.log) b.log("WARN", kRefused);
        return OL_CR_DEBUG_MODE_REFUSED_BY_POLICY;
    }
    *b.debug_disabled = enabled ? 0u : 1u;
    if (!enabled) zero_toggles(b);
    if (b.set_cheats_enabled) b.set_cheats_enabled(enabled ? 1 : 0);
    const char* msg = enabled ? "Debug mode enabled." : "Debug mode disabled.";
    write_message(out_message, out_size, msg);
    if (b.log) b.log("INFO", msg);
    return OL_CR_DEBUG_MODE_OK;
}

inline int32_t toggle(const Bindings& b, char* out_message, size_t out_size) {
    return set_enabled(b, !is_enabled(b), out_message, out_size);
}

inline int32_t handle_command(const Bindings& b, const char* args, char* out_message, size_t out_size) {
    const char* p = args ? args : "";
    while (*p && is_ascii_ws(*p)) ++p;
    const char* start = p;
    const char* end = start + std::strlen(start);
    while (end > start && is_ascii_ws(*(end - 1))) --end;
    const size_t len = static_cast<size_t>(end - start);

    if (len == 0) return toggle(b, out_message, out_size);

    if (iequals_token(start, len, "on") || iequals_token(start, len, "true") || iequals_token(start, len, "1")) {
        return set_enabled(b, true, out_message, out_size);
    }
    if (iequals_token(start, len, "off") || iequals_token(start, len, "false") || iequals_token(start, len, "0")) {
        return set_enabled(b, false, out_message, out_size);
    }
    if (iequals_token(start, len, "status")) {
        if (!b.debug_disabled) {
            write_message(out_message, out_size, "Debug mode unavailable: game debug state is unbound.");
            return OL_CR_DEBUG_MODE_UNBOUND;
        }
        if (b.mod_disabled) {
            write_message(out_message, out_size, "Debug mode is disabled (locked off by active mod).");
            return OL_CR_DEBUG_MODE_OK;
        }
        if (b.policy_disabled) {
            write_message(out_message, out_size,
                          "Debug mode is disabled (feature disabled by launch configuration or policy).");
            return OL_CR_DEBUG_MODE_OK;
        }
        write_message(out_message, out_size,
                      is_enabled(b) ? "Debug mode is enabled."
                                    : "Debug mode is disabled (run 'debug_mode on' to enable).");
        return OL_CR_DEBUG_MODE_OK;
    }

    write_message(out_message, out_size, "Usage: debug_mode [on|off|true|false|1|0|status]");
    return OL_CR_DEBUG_MODE_INVALID_ARGS;
}

} // namespace ol::cr::debug_mode

#endif
