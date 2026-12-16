/*
 * pluginsdk.cpp — Group 02 PluginSDK compat layer: 22 exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "pluginsdk.hpp"
#include "../common/debug_mode_ctl.hpp"
#include "session_config.hpp"
#include "combat_core.hpp"
#include "openloader/compat/d2rcore_charstats.hpp"
#include "openloader/compat/d2rcore_unit_inline.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace ol::cr::pluginsdk {

/* ================================================================== */
/*  Global state                                                      */
/* ================================================================== */

static State g_state;
static const ol_cr_export_table_t* g_exports = nullptr;
static std::atomic<bool> g_dev_policy_allow_debug_mode{true};
static std::atomic<bool> g_dev_policy_allow_console_exec{true};

State& get_state() { return g_state; }

static bool debug_marker_present_probe(void) {
    return g_state.config.debug_marker_present;
}

void reset_state() {
    auto bindings = g_state.bindings;
    g_state.config = SessionConfig{};
    ol_cr_debug_mode_set_mod_disabled(g_state.config.debug_marker_present);
    g_state.commands.clear();
    g_state.cmd_index.clear();
    g_state.cvars.clear();
    g_state.cvar_index.clear();
    g_state.core_cvar_names.clear();
    g_state.entries.clear();
    g_state.manifest_frozen = false;
    g_state.bin_compiling.store(false);
    g_state.ui_thread = std::thread::id{};
    g_state.ui_thread_set = false;
    g_state.bin_engine = nullptr;
    g_state.bindings = bindings;
    g_dev_policy_allow_debug_mode.store(true, std::memory_order_release);
    g_dev_policy_allow_console_exec.store(true, std::memory_order_release);
}

/* ================================================================== */
/*  Session configuration                                             */
/* ================================================================== */

static std::wstring widen_utf8(std::string_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const size_t extra = lead < 0x80 ? 0 : lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
        uint32_t cp = extra == 0 ? lead : lead & (0x3Fu >> extra);
        size_t used = 1;
        for (; used <= extra && i + used < text.size(); ++used) {
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + used]) & 0x3Fu);
        }
        i += used;
        if (sizeof(wchar_t) == 2 && cp > 0xFFFF) {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<wchar_t>(cp));
        }
    }
    return out;
}

void set_active_mod(std::string_view utf8_name) {
    g_state.config.has_active_mod = !utf8_name.empty();
    g_state.config.active_mod_name = widen_utf8(utf8_name);
}

/* ================================================================== */
/*  Helpers                                                           */
/* ================================================================== */

void write_error(char* buf, size_t size, const char* msg) {
    if (!buf || size == 0) return;
    if (!msg || !*msg) { buf[0] = '\0'; return; }
    std::size_t len = std::strlen(msg);
    if (len >= size) len = size - 1;
    std::memcpy(buf, msg, len);
    buf[len] = '\0';
}

bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n'
        || c == '\v' || c == '\f' || c == '\r';
}

std::string trim(std::string_view s) {
    while (!s.empty() && is_ws(s.front())) s.remove_prefix(1);
    while (!s.empty() && is_ws(s.back()))  s.remove_suffix(1);
    return std::string(s);
}

std::string ascii_lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return out;
}

std::string narrow(const std::wstring& ws) {
    std::string s;
    s.reserve(ws.size());
    for (wchar_t c : ws)
        s.push_back(c <= 0x7F ? static_cast<char>(c) : '?');
    return s;
}

bool has_binding(const ol_cr_bindings_t* b, const char* name) {
    ol_cr_binding_kind_t k;
    ol_cr_binding_value_t v;
    return ol_cr_bindings_get(b, name, &k, &v);
}

static constexpr int kDebugToggleCount = 20;

template <typename T>
static T* try_get_var(const ol_cr_bindings_t* b, const char* name) {
    ol_cr_binding_kind_t k{};
    ol_cr_binding_value_t v{};
    if (!ol_cr_bindings_get(b, name, &k, &v) || k != OL_CR_BIND_VAR) return nullptr;
    return static_cast<T*>(v.var);
}

template <typename Fn>
static Fn try_get_fn(const ol_cr_bindings_t* b, const char* name) {
    ol_cr_binding_kind_t k{};
    ol_cr_binding_value_t v{};
    if (!ol_cr_bindings_get(b, name, &k, &v) || k != OL_CR_BIND_FN) return nullptr;
    return reinterpret_cast<Fn>(v.fn);
}

static ol::cr::debug_mode::Bindings make_debug_mode_bindings(
    const State& state, uint8_t* (&toggles)[kDebugToggleCount]) {
    ol::cr::debug_mode::Bindings db{};
    for (int i = 0; i < kDebugToggleCount; ++i) toggles[i] = nullptr;
    const auto* b = state.bindings;
    if (b) {
        db.debug_disabled = try_get_var<uint8_t>(b, "game.var.debug_disabled");
        for (int i = 0; i < kDebugToggleCount; ++i) {
            char name[48];
            std::snprintf(name, sizeof(name), "game.var.debug_toggle.%d", i);
            toggles[i] = try_get_var<uint8_t>(b, name);
        }
        db.set_cheats_enabled = try_get_fn<void(*)(int32_t)>(b, "game.fn.set_cheats_enabled");
        auto mod_disabled_fn = try_get_fn<bool(*)(void)>(b, "core.debug.mod_disabled_debug");
        db.mod_disabled = state.config.debug_marker_present
            || ol_cr_debug_mode_is_mod_disabled()
            || (mod_disabled_fn && mod_disabled_fn());
        auto policy_disabled_fn = try_get_fn<bool(*)(void)>(b, "core.debug.policy_disabled_debug");
        db.policy_disabled = !ol_cr_debug_mode_is_feature_allowed()
            || (policy_disabled_fn && policy_disabled_fn());
        db.log = try_get_fn<void(*)(const char*, const char*)>(b, "core.fn.log");
    } else {
        db.mod_disabled = state.config.debug_marker_present || ol_cr_debug_mode_is_mod_disabled();
        db.policy_disabled = !ol_cr_debug_mode_is_feature_allowed();
    }
    db.debug_toggles = toggles;
    db.debug_toggle_count = kDebugToggleCount;
    return db;
}

/* ── Rule M: mod name validation ──────────────────────────────────── */

bool validate_mod_name(const wchar_t* name, std::string& error) {
    if (!name || !*name) {
        error = "A mod name is required.";
        return false;
    }
    std::wstring ws(name);
    if (ws == L"." || ws == L"..") {
        error = "The mod name cannot be . or ...";
        return false;
    }
    if (ws.front() == L' ' || ws.back() == L' ' || ws.back() == L'.') {
        error = "The mod name cannot start with a space or end with a space or dot.";
        return false;
    }
    for (wchar_t c : ws) {
        if (c < 0x0020) { error = "The mod name contains a character that is not valid in a Windows folder name."; return false; }
        switch (c) {
        case L'"': case L'*': case L'/': case L':':
        case L'<': case L'>': case L'?': case L'\\': case L'|':
            error = "The mod name contains a character that is not valid in a Windows folder name.";
            return false;
        default: break;
        }
    }
    error.clear();
    return true;
}

/* ── Archive resolution ───────────────────────────────────────────── */

ArchiveKind resolve_archive(const fs::path& mods_root,
                            const std::wstring& mod_name) {
    if (mods_root.empty()) return ArchiveKind::Unresolvable;
    std::string nm = narrow(mod_name);
    fs::path archive = mods_root / nm / (nm + ".mpq");
    std::error_code ec;
    auto st = fs::status(archive, ec);
    if (ec || !fs::exists(st)) return ArchiveKind::Missing;
    if (fs::is_directory(st)) {
        fs::path mi = archive / "modinfo.json";
        if (fs::exists(mi, ec)) return ArchiveKind::FolderStyle;
        return ArchiveKind::FolderMissingModinfo;
    }
    if (fs::is_regular_file(st)) return ArchiveKind::Packed;
    return ArchiveKind::Unresolvable;
}

/* ── State helpers ────────────────────────────────────────────────── */

bool State::name_conflict(const std::string& lower) const {
    if (cmd_index.count(lower)) return true;
    if (cvar_index.count(lower)) return true;
    return false;
}

RegisteredCommand* State::find_command(const std::string& lower) {
    auto it = cmd_index.find(lower);
    if (it == cmd_index.end()) return nullptr;
    return &commands[it->second];
}

RegisteredCVar* State::find_cvar(const std::string& lower) {
    auto it = cvar_index.find(lower);
    if (it == cvar_index.end()) return nullptr;
    return &cvars[it->second];
}

/* ── Console write (records entries, handles repeat collapsing) ──── */

void State::console_write(const std::string& text, int32_t kind) {
    if (text.empty()) return;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        static const std::string assertion_prefix =
            "An assertion was caught and ignored.";
        if (kind == static_cast<int32_t>(CE::MessageKind::Warning)
            && line.rfind(assertion_prefix, 0) == 0
            && !entries.empty()
            && entries.back().text == line
            && entries.back().kind == kind) {
            ++entries.back().repeat_count;
            continue;
        }
        entries.push_back({line, kind, 1});
    }
}

/* ── Console dispatch (2.4 / 2.5 contract) ────────────────────────── */

void State::dispatch(const std::string& raw_line, void* client,
                     void* game) {
    std::string trimmed = trim(raw_line);
    if (trimmed.empty()) return;

    std::string_view sv(trimmed);
    size_t tok_end = 0;
    while (tok_end < sv.size() && !is_ws(sv[tok_end])) ++tok_end;
    std::string token(sv.substr(0, tok_end));
    std::string lower_token = ascii_lower(token);

    std::string args_str;
    if (tok_end < sv.size()) {
        size_t args_start = tok_end;
        while (args_start < sv.size() && is_ws(sv[args_start]))
            ++args_start;
        std::string_view args_raw = sv.substr(args_start);
        while (!args_raw.empty() && is_ws(args_raw.back()))
            args_raw.remove_suffix(1);
        args_str = std::string(args_raw);
    }

    auto* cvar = find_cvar(lower_token);
    if (cvar && !find_command(lower_token)) {
        if (args_str.empty()) {
            std::string msg = cvar->name + " = " + cvar->currentValue;
            console_write(msg, static_cast<int32_t>(CE::MessageKind::Output));
            return;
        }
        bool valid = false;
        switch (cvar->type) {
        case CE::CVarType::String: valid = true; break;
        case CE::CVarType::Bool:
            valid = (args_str == "0" || args_str == "1"
                  || args_str == "on" || args_str == "off"
                  || args_str == "true" || args_str == "false");
            break;
        case CE::CVarType::Int: {
            std::string s = trim(args_str);
            if (s.empty()) { valid = false; break; }
            const char* p = s.c_str();
            char* end = nullptr;
            errno = 0;
            long long val = std::strtoll(p, &end, 10);
            if (errno == ERANGE || *end != '\0'
                || val < INT32_MIN || val > INT32_MAX) {
                valid = false;
            } else {
                valid = true;
            }
            break;
        }
        case CE::CVarType::Float: {
            std::string s = trim(args_str);
            if (s.empty()) { valid = false; break; }
            const char* p = s.c_str();
            char* end = nullptr;
            errno = 0;
            std::strtof(p, &end);
            valid = (*end == '\0' && errno != ERANGE);
            break;
        }
        }
        if (!valid) {
            std::string msg = "Invalid value for " + cvar->name;
            console_write(msg, static_cast<int32_t>(CE::MessageKind::Error));
            return;
        }
        if (!cvar->changedCallback) {
            cvar->currentValue = args_str;
            std::string msg = cvar->name + " = " + args_str;
            console_write(msg, static_cast<int32_t>(CE::MessageKind::Output));
            return;
        }
        std::string input_trunc = trimmed;
        if (input_trunc.size() > 512) input_trunc.resize(512);
        std::string cv_trunc = cvar->currentValue;
        if (cv_trunc.size() > 512) cv_trunc.resize(512);

        CE::CVarContext ctx{};
        ctx.structSize   = 48;
        ctx.input        = input_trunc.c_str();
        ctx.inputLength  = static_cast<uint32_t>(input_trunc.size());
        ctx.name         = cvar->name.c_str();
        ctx.nameLength   = static_cast<uint32_t>(cvar->name.size());
        ctx.args         = args_str.c_str();
        ctx.argsLength   = static_cast<uint32_t>(args_str.size());
        ctx.currentValue = cv_trunc.c_str();

        CE::CommandResult cr;
        try {
            cr = cvar->changedCallback(&ctx, args_str.c_str(),
                                       cvar->userData);
        } catch (...) {
            return;
        }
        if (cr == CE::CommandResult::Handled) {
            cvar->currentValue = args_str;
            std::string msg = cvar->name + " = " + args_str;
            console_write(msg, static_cast<int32_t>(CE::MessageKind::Output));
        }
        return;
    }

    auto* cmd = find_command(lower_token);
    if (!cmd) {
        if (lower_token == "debug_mode") {
            console_write(trimmed, static_cast<int32_t>(CE::MessageKind::Input));
            uint8_t* toggles[kDebugToggleCount];
            char msg[256] = {};
            int32_t rc = ol::cr::debug_mode::handle_command(
                make_debug_mode_bindings(*this, toggles), args_str.c_str(), msg, sizeof(msg));
            console_write(
                msg,
                static_cast<int32_t>(rc == OL_CR_DEBUG_MODE_OK
                                         ? CE::MessageKind::Output
                                         : CE::MessageKind::Error));
            return;
        }
        std::string msg = "Invalid command: " + token;
        console_write(msg, static_cast<int32_t>(CE::MessageKind::Error));
        return;
    }

    if (!(cmd->flags & CE::SuppressCommandEcho)) {
        console_write(trimmed, static_cast<int32_t>(CE::MessageKind::Input));
    }

    CE::CommandContext ctx{};
    ctx.structSize  = 48;
    ctx.input       = trimmed.c_str();
    ctx.inputLength = static_cast<uint32_t>(trimmed.size());
    ctx.name        = token.c_str();
    ctx.nameLength  = static_cast<uint32_t>(token.size());
    ctx.args        = args_str.c_str();
    ctx.argsLength  = static_cast<uint32_t>(args_str.size());
    ctx.runtimeGame = game;

    CE::CommandResult cr;
    try {
        cr = cmd->callback(client, &ctx, cmd->userData);
    } catch (...) {
        std::string msg = "Command " + cmd->name
            + " misbehaved; recovered from an unhandled exception.";
        console_write(msg, static_cast<int32_t>(CE::MessageKind::Error));
        return;
    }
    switch (cr) {
    case CE::CommandResult::InvalidArguments: {
        std::string msg = "Invalid arguments for " + cmd->name;
        console_write(msg, static_cast<int32_t>(CE::MessageKind::Error));
        break;
    }
    case CE::CommandResult::Failed: {
        std::string msg = cmd->name + " failed";
        console_write(msg, static_cast<int32_t>(CE::MessageKind::Error));
        break;
    }
    default:
        break;
    }
}

/* ================================================================== */
/*  Export implementations                                            */
/* ================================================================== */

const char* __cdecl sdk_Version() noexcept {
    static const char version[] = "1.3.1-beta";
    return version;
}

bool __cdecl sdk_HasActiveMod() noexcept {
    return g_state.config.has_active_mod;
}

bool __cdecl sdk_IsDebugModeEnabled() noexcept {
    if (!g_dev_policy_allow_debug_mode.load(std::memory_order_acquire)) return false;
    try {
        uint8_t* toggles[kDebugToggleCount];
        return ol::cr::debug_mode::is_enabled(make_debug_mode_bindings(g_state, toggles));
    } catch (...) { return false; }
}

bool validate_command_name(std::string_view name,
                                  std::string& lower) {
    if (name.empty() || name.size() > 64) return false;
    lower = ascii_lower(name);
    for (char c : lower) {
        if (is_ws(c)) return false;
    }
    return true;
}

bool __fastcall sdk_RegisterCommand(
    const CE::CommandRegistration* command) noexcept {
    try {
        if (!command) return false;
        if (command->structSize < 40) return false;
        if (!command->callback) return false;
        if (!command->name) return false;

        std::string_view name_sv(command->name);
        size_t nul_pos = 0;
        while (nul_pos < 65 && nul_pos < name_sv.size()) ++nul_pos;
        if (nul_pos == 0) return false;
        if (nul_pos > 64) return false;
        name_sv = name_sv.substr(0, nul_pos);

        std::string lower_name;
        if (!validate_command_name(name_sv, lower_name)) return false;
        if (g_state.name_conflict(lower_name)) return false;

        RegisteredCommand rc;
        rc.name     = lower_name;
        rc.callback = command->callback;
        rc.userData = command->userData;
        rc.flags    = command->flags;

        rc.description = command->description ? command->description : "";
        if (rc.description.size() > 512) rc.description.resize(512);

        if (command->structSize >= 48) {
            rc.usage = command->usage ? command->usage : "";
            if (rc.usage.size() > 256) rc.usage.resize(256);
        }

        if (command->structSize >= 56 && command->aliases) {
            std::string raw(command->aliases);
            if (raw.size() > 512) raw.resize(512);
            raw = ascii_lower(raw);
            std::vector<std::string> tokens;
            std::string tok;
            for (char c : raw) {
                if (is_ws(c) || c == ',') {
                    if (!tok.empty()) { tokens.push_back(tok); tok.clear(); }
                } else {
                    tok += c;
                }
            }
            if (!tok.empty()) tokens.push_back(tok);

            for (auto& a : tokens) {
                if (a.empty() || a.size() > 64) return false;
                for (char c2 : a) { if (is_ws(c2)) return false; }
                if (a == lower_name) return false;
                if (g_state.name_conflict(a)) return false;
            }
            for (size_t i = 0; i < tokens.size(); ++i) {
                for (size_t j = i + 1; j < tokens.size(); ++j) {
                    if (tokens[i] == tokens[j]) return false;
                }
            }
            rc.aliases = tokens;
        }

        rc.source = "unknown";
        if (command->structSize >= 64 && command->source) {
            std::string src(command->source);
            if (src.size() > 128) src.resize(128);
            if (!src.empty()) rc.source = src;
        }

        rc.scope = CE::CommandScope::LocalOnly;
        if (command->structSize >= 68) {
            if (command->scope == CE::CommandScope::LocalOnly
                || command->scope == CE::CommandScope::RemoteAllowed)
                rc.scope = command->scope;
        }

        rc.access = CE::CommandAccess::Any;
        if (command->structSize >= 72) {
            if (command->access == CE::CommandAccess::Any
                || command->access == CE::CommandAccess::Host
                || command->access == CE::CommandAccess::Operator)
                rc.access = command->access;
        }

        size_t idx = g_state.commands.size();
        g_state.commands.push_back(std::move(rc));
        g_state.cmd_index[g_state.commands[idx].name] = idx;
        for (auto& a : g_state.commands[idx].aliases)
            g_state.cmd_index[a] = idx;

        return true;
    } catch (...) { return false; }
}

bool validate_cvar_value(CE::CVarType type,
                                const std::string& val) {
    switch (type) {
    case CE::CVarType::String: return true;
    case CE::CVarType::Bool:
        return val == "0" || val == "1"
            || val == "on" || val == "off"
            || val == "true" || val == "false";
    case CE::CVarType::Int: {
        if (val.empty()) return false;
        std::string s = trim(val);
        if (s.empty()) return false;
        const char* p = s.c_str();
        char* end = nullptr;
        errno = 0;
        long long v = std::strtoll(p, &end, 10);
        if (errno == ERANGE || *end != '\0') return false;
        if (v < INT32_MIN || v > INT32_MAX) return false;
        return true;
    }
    case CE::CVarType::Float: {
        if (val.empty()) return false;
        std::string s = trim(val);
        if (s.empty()) return false;
        const char* p = s.c_str();
        char* end = nullptr;
        errno = 0;
        std::strtof(p, &end);
        if (*end != '\0' || errno == ERANGE) return false;
        return true;
    }
    }
    return false;
}

bool __fastcall sdk_RegisterCVar(
    const CE::CVarRegistration* cvar) noexcept {
    try {
        if (!cvar) return false;
        if (cvar->structSize < 56) return false;
        if (!cvar->name) return false;

        std::string_view name_sv(cvar->name);
        std::string lower_name;
        if (!validate_command_name(name_sv, lower_name)) return false;

        if (g_state.cmd_index.count(lower_name)) return false;

        uint32_t type_val = static_cast<uint32_t>(cvar->type);
        if (type_val > 3) return false;

        std::string defval = cvar->defaultValue ? cvar->defaultValue : "";
        if (defval.size() > 512) defval.resize(512);

        if (!validate_cvar_value(cvar->type, defval)) return false;

        if (g_state.core_cvar_names.count(lower_name)) return false;

        RegisteredCVar rc;
        rc.name            = lower_name;
        rc.type            = cvar->type;
        rc.defaultValue    = defval;
        rc.currentValue    = defval;
        rc.changedCallback = cvar->changedCallback;
        rc.userData        = cvar->userData;

        rc.description = cvar->description ? cvar->description : "";
        if (rc.description.size() > 512) rc.description.resize(512);

        rc.source = "unknown";

        auto it = g_state.cvar_index.find(lower_name);
        if (it != g_state.cvar_index.end()) {
            g_state.cvars[it->second] = std::move(rc);
        } else {
            size_t idx = g_state.cvars.size();
            g_state.cvars.push_back(std::move(rc));
            g_state.cvar_index[lower_name] = idx;
        }
        return true;
    } catch (...) { return false; }
}

void __fastcall sdk_WriteConsoleMessage(
    const char* text, CE::MessageKind messageKind) noexcept {
    try {
        if (!text || !*text) return;

        int32_t kind = static_cast<int32_t>(messageKind);
        if (kind < 0 || kind > 4)
            kind = static_cast<int32_t>(CE::MessageKind::Output);

        g_state.console_write(text, kind);
    } catch (...) {}
}

uint32_t __cdecl sdk_GetModBuildVersion() noexcept {
    if (!g_state.config.has_active_mod) return 0;
    return g_state.config.mod_build_version;
}

/* ── Mod integration helpers ─────────────────────────────────────── */

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x",
                              static_cast<unsigned>(
                                  static_cast<unsigned char>(c)));
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out;
}

bool write_text_file(const fs::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    return f.good();
}

bool ensure_dir(const fs::path& p, std::error_code& ec) {
    if (fs::exists(p, ec)) return fs::is_directory(p, ec);
    return fs::create_directories(p, ec);
}

bool apply_integration_layout(const fs::path& mod_dir,
                                     const std::string& mod_name,
                                     std::string& error) {
    std::error_code ec;
    fs::path d2rl = mod_dir / "d2rloader";

    if (fs::exists(d2rl, ec) && !fs::is_directory(d2rl, ec)) {
        error = "The target mod already has a non-folder item named d2rloader.";
        return false;
    }

    struct DirEntry { const char* sub; const char* err; };
    DirEntry dirs[] = {
        {"", "Unable to create the mod d2rloader folder"},
        {"config", "Unable to create the mod d2rloader config folder"},
        {"logs", "Unable to create the mod d2rloader logs folder"},
        {"plugins", "Unable to create the mod d2rloader plugins folder"},
        {"patches", "Unable to create the mod d2rloader patches folder"},
    };
    for (auto& d : dirs) {
        /* d2rl / "" adds a trailing separator, and MSVC's
         * create_directories reports false for such a path. */
        fs::path dp = d.sub[0] ? d2rl / d.sub : d2rl;
        if (!ensure_dir(dp, ec)) { error = d.err; return false; }
    }

    fs::path meta = d2rl / "metadata.json";
    if (fs::exists(meta, ec)) {
        if (fs::is_directory(meta, ec)) {
            error = "A folder already exists at d2rloader/metadata.json.";
            return false;
        }
        std::ifstream mf(meta);
        if (!mf) {
            error = "Unable to read d2rloader/metadata.json.";
            return false;
        }
        std::string content((std::istreambuf_iterator<char>(mf)),
                             std::istreambuf_iterator<char>());
        size_t brace = content.find('{');
        if (brace == std::string::npos) {
            error = "Unable to read d2rloader/metadata.json.";
            return false;
        }
        size_t sv_key = content.find("\"schemaVersion\"");
        if (sv_key == std::string::npos) {
            error = "d2rloader/metadata.json is missing schemaVersion.";
            return false;
        }
        size_t colon = content.find(':', sv_key);
        if (colon == std::string::npos) {
            error = "d2rloader/metadata.json is missing schemaVersion.";
            return false;
        }
        size_t num_start = colon + 1;
        while (num_start < content.size()
               && (content[num_start] == ' ' || content[num_start] == '\t'))
            ++num_start;
        char* end = nullptr;
        long sv = std::strtol(content.c_str() + num_start, &end, 10);
        if (end == content.c_str() + num_start) {
            error = "d2rloader/metadata.json is missing schemaVersion.";
            return false;
        }
        if (sv != 1) {
            error = "Unsupported d2rloader/metadata.json schemaVersion "
                    + std::to_string(sv);
            return false;
        }
    } else {
        std::string esc = json_escape(mod_name);
        std::string content =
            "{\n"
            "  \"schemaVersion\": 1,\n"
            "  \"namespace\": \"" + esc + "\",\n"
            "  \"metadata\": {\n"
            "    \"name\": \"" + esc + "\",\n"
            "    \"modVersion\": \"\",\n"
            "    \"author\": \"\",\n"
            "    \"description\": \"\",\n"
            "    \"website\": \"\"\n"
            "  },\n"
            "  \"d2rloader\": {\n"
            "    \"version\": \"1.3.1-beta\"\n"
            "  }\n"
            "}\n";
        if (!write_text_file(meta, content)) {
            error = "Unable to write d2rloader/metadata.json.";
            return false;
        }
    }

    struct Tmpl { const char* path; const char* content; };
    Tmpl templates[] = {
        {"d2rloader/README.txt",
         "D2RLoader mod integration folder.\n"},
        {"d2rloader/plugins/README.txt",
         "Place plugin DLLs here.\n"},
        {"d2rloader/patches/README.txt",
         "Place JSON patch files here.\n"},
        {"d2rloader/patches/example.json.template",
         "{\n  \"description\": \"Example patch\",\n  \"patches\": []\n}\n"},
        {"d2rloader/config/d2rloader.toml",
         "# D2RLoader configuration\n"},
        {"d2rloader/config/mod.toml",
         "# Mod settings\n"},
    };
    for (auto& t : templates) {
        fs::path tp = mod_dir / t.path;
        if (fs::exists(tp, ec)) {
            if (fs::is_directory(tp, ec)) {
                error = std::string("A folder already exists at ") + t.path + ".";
                return false;
            }
        } else {
            if (!write_text_file(tp, t.content)) {
                error = std::string("Unable to write ") + t.path + ".";
                return false;
            }
        }
    }

    return true;
}

bool resolve_target_mod(const wchar_t* modName, std::wstring& out,
                               std::string& error) {
    if (!modName || !*modName) {
        if (!g_state.config.has_active_mod) {
            error = "No active mod is loaded.";
            return false;
        }
        out = g_state.config.active_mod_name;
        return true;
    }
    if (!validate_mod_name(modName, error)) return false;
    out = modName;
    return true;
}

bool __fastcall sdk_InitModIntegration(
    const wchar_t* modName, char* errorBuffer,
    size_t errorBufferSize) noexcept {
    try {
        std::string err;
        std::wstring target;
        bool named = modName && *modName;

        if (!resolve_target_mod(modName, target, err)) {
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        std::string nm = narrow(target);
        fs::path mods = g_state.config.mods_root;
        if (mods.empty()) {
            err = "The root mods folder could not be resolved.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        std::error_code ec;
        fs::path mod_dir = mods / nm;
        auto st = fs::status(mod_dir, ec);

        if (fs::exists(st) && !fs::is_directory(st)) {
            err = "A non-folder item already exists with that mod name.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        if (!fs::exists(st)) {
            if (!fs::create_directories(mod_dir, ec) || ec) {
                err = "Unable to create the mod folder";
                write_error(errorBuffer, errorBufferSize, err.c_str());
                return false;
            }
            fs::path mpq_dir = mod_dir / (nm + ".mpq");
            if (!fs::create_directories(mpq_dir, ec) || ec) {
                err = "Unable to create the mod .mpq folder";
                write_error(errorBuffer, errorBufferSize, err.c_str());
                return false;
            }
            std::string esc_nm = json_escape(nm);
            std::string modinfo =
                "{\n"
                "  \"name\": \"" + esc_nm + "\",\n"
                "  \"savepath\": \"" + esc_nm + "/\"\n"
                "}\n";
            fs::path mi_path = mpq_dir / "modinfo.json";
            if (!write_text_file(mi_path, modinfo)) {
                err = "Unable to write modinfo.json.";
                write_error(errorBuffer, errorBufferSize, err.c_str());
                return false;
            }
        }

        auto ak = resolve_archive(mods, target);
        if (ak == ArchiveKind::Unresolvable) {
            err = "The mod archive path could not be resolved.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }
        if (ak == ArchiveKind::Missing) {
            err = "The target mod archive does not exist.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        if (!apply_integration_layout(mod_dir, nm, err)) {
            if (err.empty()) {
                err = named
                    ? "Unable to initialize the D2RLoader mod."
                    : "Unable to initialize the active D2RLoader mod.";
            }
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        write_error(errorBuffer, errorBufferSize, "");
        return true;
    } catch (...) {
        write_error(errorBuffer, errorBufferSize,
                    modName && *modName
                        ? "Unable to initialize the D2RLoader mod."
                        : "Unable to initialize the active D2RLoader mod.");
        return false;
    }
}

bool __fastcall sdk_UpdateModIntegration(
    const wchar_t* modName, char* errorBuffer,
    size_t errorBufferSize) noexcept {
    try {
        std::string err;
        std::wstring target;
        bool named = modName && *modName;

        if (!resolve_target_mod(modName, target, err)) {
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        std::string nm = narrow(target);
        fs::path mods = g_state.config.mods_root;
        if (mods.empty()) {
            err = "The mod folder could not be resolved.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        std::error_code ec;
        fs::path mod_dir = mods / nm;

        if (!fs::exists(mod_dir, ec)) {
            err = "The target mod folder does not exist.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }
        if (!fs::is_directory(mod_dir, ec)) {
            err = "The target mod path is a file, not a folder.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        fs::path d2rl = mod_dir / "d2rloader";
        if (!fs::exists(d2rl, ec)) {
            err = "The target mod does not have a d2rloader folder. Run d2rl init first.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }
        if (!fs::is_directory(d2rl, ec)) {
            err = "The target mod has a non-folder item named d2rloader.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        if (!apply_integration_layout(mod_dir, nm, err)) {
            if (err.empty()) {
                err = named
                    ? "Unable to update the D2RLoader integration."
                    : "Unable to update the active D2RLoader integration.";
            }
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        write_error(errorBuffer, errorBufferSize, "");
        return true;
    } catch (...) {
        write_error(errorBuffer, errorBufferSize,
                    modName && *modName
                        ? "Unable to update the D2RLoader integration."
                        : "Unable to update the active D2RLoader integration.");
        return false;
    }
}

bool __fastcall sdk_CompileModBins(
    const wchar_t* modName, CE::BinCompileResult* result,
    char* errorBuffer, size_t errorBufferSize) noexcept {
    try {
        CE::BinCompileResult zero{};
        if (result) *result = zero;

        std::string err;
        std::wstring target;
        bool use_active = !modName || !*modName;

        if (use_active) {
            if (!g_state.config.has_active_mod) {
                if (result) result->noTargetMod = 1;
                err = "Unable to compile BIN files: target mod folder is not available.";
                write_error(errorBuffer, errorBufferSize, err.c_str());
                return false;
            }
            target = g_state.config.active_mod_name;
        } else {
            if (!validate_mod_name(modName, err)) {
                write_error(errorBuffer, errorBufferSize, err.c_str());
                return false;
            }
            target = modName;
        }

        auto ak = resolve_archive(g_state.config.mods_root, target);
        switch (ak) {
        case ArchiveKind::Packed:
            err = "The target mod is a packed MPQ; compiling requires a "
                  "folder-style MPQ so BIN files can be written.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        case ArchiveKind::Missing:
            err = "The target mod archive does not exist.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        case ArchiveKind::FolderMissingModinfo:
            err = "The folder-style target mod is missing modinfo.json.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        case ArchiveKind::Unresolvable:
            err = "The target mod folder could not be resolved.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        case ArchiveKind::FolderStyle:
            break;
        }

        bool expected = false;
        if (!g_state.bin_compiling.compare_exchange_strong(expected, true)) {
            if (result) result->alreadyRunning = 1;
            err = "BIN compilation is already running.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        if (!g_state.config.launch_params_available) {
            g_state.bin_compiling.store(false);
            if (result) result->launchParamsMissing = 1;
            err = "Unable to compile BIN files: launch params are not available.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }

        BinEngineResult er;
        if (g_state.bin_engine) {
            std::string nm = narrow(target);
            fs::path archive = g_state.config.mods_root / nm / (nm + ".mpq");
            er = g_state.bin_engine(archive);
        }

        g_state.bin_compiling.store(false);

        if (result) {
            result->written = er.written;
            result->skipped = er.skipped;
            result->failed  = er.failed;
            result->ran     = er.ran ? 1 : 0;
        }

        if (er.failed > 0) {
            err = "BIN compilation completed with failed table writes.";
            write_error(errorBuffer, errorBufferSize, err.c_str());
            return false;
        }
        write_error(errorBuffer, errorBufferSize, "");
        return er.ran;
    } catch (...) {
        g_state.bin_compiling.store(false);
        write_error(errorBuffer, errorBufferSize,
                    "BIN compilation failed unexpectedly.");
        return false;
    }
}

bool __fastcall sdk_PackModMpq(
    const CE::PackMpqRequest* request,
    CE::PackMpqResult* packResult) noexcept {
    try {
        CE::PackMpqResult zero{};
        if (packResult) *packResult = zero;

        const wchar_t* mod_name = nullptr;
        uint32_t flags = 0;
        if (request) {
            mod_name = request->modName;
            flags = request->flags;
        }

        std::string err;
        std::wstring target;
        bool use_active = !mod_name || !*mod_name;

        if (use_active) {
            if (!g_state.config.has_active_mod) {
                err = "No active mod is loaded; launch with -mod <name> before packing MPQ files.";
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
            target = g_state.config.active_mod_name;
            auto ak = resolve_archive(g_state.config.mods_root, target);
            if (ak != ArchiveKind::FolderStyle) {
                if (ak == ArchiveKind::Packed)
                    err = "The active mod is not a folder-style MPQ; only folder-style MPQ mods can be packed.";
                else if (ak == ArchiveKind::Missing)
                    err = "The target mod archive does not exist.";
                else if (ak == ArchiveKind::FolderMissingModinfo)
                    err = "The folder-style target mod is missing modinfo.json.";
                else
                    err = "The target mod folder could not be resolved.";
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
        } else {
            if (!validate_mod_name(mod_name, err)) {
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
            target = mod_name;
            auto ak = resolve_archive(g_state.config.mods_root, target);
            if (ak != ArchiveKind::FolderStyle) {
                if (ak == ArchiveKind::Packed)
                    err = "The target mod is a packed MPQ; only folder-style MPQ mods can be packed.";
                else if (ak == ArchiveKind::Missing)
                    err = "The target mod archive does not exist.";
                else if (ak == ArchiveKind::FolderMissingModinfo)
                    err = "The folder-style target mod is missing modinfo.json.";
                else
                    err = "The target mod folder could not be resolved.";
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
        }

        std::string nm = narrow(target);
        fs::path mods = g_state.config.mods_root;
        fs::path archive_dir = mods / nm / (nm + ".mpq");
        fs::path output = mods / nm / (nm + ".packed.mpq");

        std::error_code ec;
        auto out_st = fs::status(output, ec);
        if (fs::exists(out_st)) {
            if (fs::is_directory(out_st)) {
                err = "The MPQ output path exists and is not a regular file.";
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
            if (!fs::is_regular_file(out_st)) {
                err = "The MPQ output path exists and is not a regular file.";
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
        }

        bool no_listfile    = (flags & CE::PackMpqNoListfile) != 0;
        bool include_txt    = (flags & CE::PackMpqIncludeExcelTxt) != 0;

        uint32_t file_count = 0;
        uint32_t skipped_txt = 0;
        uint64_t source_bytes = 0;
        std::vector<std::pair<std::string, fs::path>> file_list;

        for (auto& entry : fs::recursive_directory_iterator(archive_dir, ec)) {
            if (!entry.is_regular_file()) continue;
            fs::path rel = fs::relative(entry.path(), archive_dir, ec);
            std::string rel_str = rel.generic_string();

            if (!include_txt) {
                std::string lower_rel = ascii_lower(rel_str);
                if (lower_rel.rfind("data/global/excel/", 0) == 0) {
                    size_t dot = lower_rel.rfind(".txt");
                    if (dot != std::string::npos
                        && dot + 4 == lower_rel.size()) {
                        ++skipped_txt;
                        continue;
                    }
                }
            }

            auto fsize = entry.file_size(ec);
            source_bytes += fsize;
            file_list.push_back({rel_str, entry.path()});
            ++file_count;
        }

        fs::path tmp_output = output;
        tmp_output += ".tmp";
        {
            std::ofstream out_f(tmp_output, std::ios::binary);
            if (!out_f) {
                err = "File operation failed";
                if (request) write_error(request->error.data,
                                         request->error.size, err.c_str());
                return false;
            }
            for (auto& [rel, abs_path] : file_list) {
                std::ifstream in_f(abs_path, std::ios::binary);
                if (!in_f) {
                    err = "File operation failed";
                    if (request) write_error(request->error.data,
                                             request->error.size, err.c_str());
                    fs::remove(tmp_output, ec);
                    return false;
                }
                out_f << in_f.rdbuf();
            }
            if (!no_listfile) {
                for (auto& [rel, abs_path] : file_list) {
                    out_f << rel << "\n";
                }
            }
        }

        fs::rename(tmp_output, output, ec);
        if (ec) {
            err = "File operation failed";
            if (request) write_error(request->error.data,
                                     request->error.size, err.c_str());
            fs::remove(tmp_output, ec);
            return false;
        }

        uint64_t out_bytes = fs::file_size(output, ec);

        if (packResult) {
            packResult->fileCount      = file_count;
            packResult->skippedExcelTxt = skipped_txt;
            packResult->sourceBytes    = source_bytes;
            packResult->outputBytes    = out_bytes;
            packResult->listfile       = no_listfile ? 0 : 1;
        }

        if (request && request->outputPath.data
            && request->outputPath.size > 0) {
            std::wstring wout;
            std::string out_str = output.string();
            for (char c : out_str)
                wout.push_back(static_cast<wchar_t>(c));
            size_t max_chars = request->outputPath.size - 1;
            if (wout.size() > max_chars) wout.resize(max_chars);
            std::wmemcpy(request->outputPath.data, wout.c_str(),
                         wout.size());
            request->outputPath.data[wout.size()] = L'\0';
        }

        if (request) write_error(request->error.data,
                                 request->error.size, "");
        return true;
    } catch (...) {
        if (request) write_error(request->error.data,
                                 request->error.size,
                                 "MPQ packing failed with an unexpected exception.");
        return false;
    }
}

bool __cdecl sdk_IsInGame() noexcept {
    try {
        auto* b = g_state.bindings;
        if (!has_binding(b, "game.var.client_session")) return false;
        auto* session = reinterpret_cast<void*>(
            ol_cr_bindings_get_var(b, "game.var.client_session"));
        if (!session) return false;
        void* active = read_field_ptr<void>(b, session,
            "game.field.client_session_active_game");
        return active != nullptr;
    } catch (...) { return false; }
}

bool __fastcall sdk_ExecuteConsoleCommand(
    const char* command) noexcept {
    if (!g_dev_policy_allow_console_exec.load(std::memory_order_acquire)) return false;
    try {
        if (!g_state.ui_thread_set) return false;
        if (std::this_thread::get_id() != g_state.ui_thread) return false;
        if (!command || !*command) return false;

        size_t len = std::strlen(command);
        if (len > CE::MaxConsoleCommandLength) return false;

        std::string trimmed = trim(std::string_view(command, len));
        if (trimmed.empty()) return false;

        // Avoid restoring saved cheats over debug_mode's own cheats toggle.
        size_t tok_end = 0;
        while (tok_end < trimmed.size() && !is_ws(trimmed[tok_end])) ++tok_end;
        std::string lower_token = ascii_lower(std::string_view(trimmed).substr(0, tok_end));
        if (lower_token == "debug_mode"
            && !g_state.find_command(lower_token)
            && !g_state.find_cvar(lower_token)) {
            try {
                g_state.dispatch(command, nullptr, nullptr);
            } catch (...) {}
            return true;
        }

        auto* b = g_state.bindings;
        auto get_cheats = reinterpret_cast<int32_t(*)()>(
            ol_cr_bindings_get_fn(b, "game.fn.get_cheats_enabled"));
        auto set_cheats = reinterpret_cast<void(*)(int32_t)>(
            ol_cr_bindings_get_fn(b, "game.fn.set_cheats_enabled"));
        if (!get_cheats || !set_cheats) return false;

        int32_t saved = get_cheats();
        set_cheats(1);
        try {
            g_state.dispatch(command, nullptr, nullptr);
        } catch (...) {}
        set_cheats(saved);
        return true;
    } catch (...) { return false; }
}

bool __fastcall sdk_PrepareHostEnvironment(
    char* errorBuffer, size_t errorBufferSize) noexcept {
    try {
        std::lock_guard<std::mutex> lock(g_state.manifest_mtx);

        if (g_state.manifest_frozen) {
            write_error(errorBuffer, errorBufferSize, "");
            return true;
        }

        if (g_state.config.game_session_started) {
            write_error(errorBuffer, errorBufferSize,
                "The dedicated-server environment must be prepared before "
                "starting a game session.");
            return false;
        }

        g_state.manifest_frozen = true;
        write_error(errorBuffer, errorBufferSize, "");
        return true;
    } catch (...) {
        write_error(errorBuffer, errorBufferSize,
            "Preparing the host environment manifest failed unexpectedly.");
        return false;
    }
}

/* ================================================================== */
/*  Reimplementation exports (2000–2007)                              */
/* ================================================================== */

int32_t follow_room_to_level(const ol_cr_bindings_t* b,
                                    const void* room) {
    if (!room) return 0;
    auto* detail = read_field_ptr<void>(b, room, "game.field.room_detail");
    if (!detail) return 0;
    auto* level = read_field_ptr<void>(b, detail,
                                       "game.field.room_detail_level");
    if (!level) return 0;
    return read_field<int32_t>(b, level, "game.field.level_id");
}

int32_t __fastcall sdk_GetLevelIdFromUnit(
    const void* unit) noexcept {
    try {
        if (!unit) return 0;
        auto* b = g_state.bindings;
        auto kind = read_field<uint32_t>(b, unit, "game.field.unit_kind");
        auto static_kinds = ol_cr_bindings_get_const(b,
            "game.const.unit_kinds_static_path");

        auto* path = read_field_ptr<void>(b, unit, "game.field.unit_path");
        if (!path) return 0;

        const void* room = nullptr;
        if (kind < 32 && (static_kinds & (intptr_t(1) << kind)) != 0) {
            room = read_field_ptr<void>(b, path,
                "game.field.static_path_room");
        } else {
            room = read_field_ptr<void>(b, path,
                "game.field.dynamic_path_room");
        }
        return follow_room_to_level(b, room);
    } catch (...) { return 0; }
}

int32_t __fastcall sdk_GetLevelIdFromRoomContext(
    const void* roomContext) noexcept {
    try {
        if (!roomContext) return 0;
        return follow_room_to_level(g_state.bindings, roomContext);
    } catch (...) { return 0; }
}

/* ── Handedness (2002) and equip pairs (2003) ─────────────────────── */

constexpr ol_cr_required_binding_t kHandednessBindings[] = {
    {"game.fn.get_item_record", OL_CR_BIND_FN},
    {"game.fn.item_is_type", OL_CR_BIND_FN},
    {"game.field.unit_kind", OL_CR_BIND_FIELD},
    {"game.field.unit_game_version", OL_CR_BIND_FIELD},
    {"game.field.unit_class_id", OL_CR_BIND_FIELD},
    {"game.field.unit_player_class", OL_CR_BIND_FIELD},
    {"game.field.item_record_two_handed", OL_CR_BIND_FIELD},
    {"game.field.item_record_one_or_two_handed", OL_CR_BIND_FIELD},
    {"game.const.unit_kind_item", OL_CR_BIND_CONST},
    {"game.const.unit_kind_player", OL_CR_BIND_CONST},
    {"game.const.class_charstats_offhand", OL_CR_BIND_CONST},
    {"game.const.class_one_or_two_hand", OL_CR_BIND_CONST},
    {"game.const.itemtype_charstats_offhand", OL_CR_BIND_CONST},
};

constexpr ol_cr_required_binding_t kEquipPairBindings[] = {
    {"game.fn.item_get_type_id", OL_CR_BIND_FN},
    {"game.fn.get_data_tables", OL_CR_BIND_FN},
    {"game.fn.get_monstats_record", OL_CR_BIND_FN},
    {"game.field.tables.item_types.rows", OL_CR_BIND_FIELD},
    {"game.field.tables.item_types.count", OL_CR_BIND_FIELD},
    {"game.field.itemtype_record_ammo_type", OL_CR_BIND_FIELD},
    {"game.field.itemtype_record_launcher_type", OL_CR_BIND_FIELD},
    {"game.field.itemtype_record_code", OL_CR_BIND_FIELD},
    {"game.field.monster_record_hand_itemtype_primary", OL_CR_BIND_FIELD},
    {"game.field.monster_record_hand_itemtype_secondary", OL_CR_BIND_FIELD},
    {"game.const.item_type_row_stride", OL_CR_BIND_CONST},
    {"game.const.itemtype_weapon", OL_CR_BIND_CONST},
    {"game.const.itemtype_dual_wield_same", OL_CR_BIND_CONST},
    {"game.const.body_locations_hands", OL_CR_BIND_CONST},
    {"game.const.body_loc_right_hand", OL_CR_BIND_CONST},
    {"game.const.body_loc_right_hand_alt", OL_CR_BIND_CONST},
    {"game.const.class_dual_wield_any", OL_CR_BIND_CONST},
    {"game.const.class_dual_wield_same_type", OL_CR_BIND_CONST},
    {"game.const.unit_kind_monster", OL_CR_BIND_CONST},
};

constexpr ol_cr_required_binding_t kMonumodBindings[] = {
    {"game.fn.get_data_tables", OL_CR_BIND_FN},
    {"game.field.data_tables_monumod_row_count", OL_CR_BIND_FIELD},
    {"game.field.data_tables_monumod_rows", OL_CR_BIND_FIELD},
    {"game.const.monumod_row_stride", OL_CR_BIND_CONST},
    {"game.field.monumod_row_value", OL_CR_BIND_FIELD},
};

template <size_t N>
bool all_bound(const ol_cr_bindings_t* b, const ol_cr_required_binding_t (&list)[N]) {
    return std::all_of(std::begin(list), std::end(list), [b](const ol_cr_required_binding_t& r) {
        return ol_cr_bindings_is_bound(b, r.name, r.kind);
    });
}

constexpr uint16_t kNoItemType = 0xFFFF;
constexpr uint32_t kBlankCode = 0x20202020;

uint32_t unit_kind(const ol_cr_bindings_t* b, const void* unit) {
    return read_field<uint32_t>(b, unit, "game.field.unit_kind");
}

bool is_player(const ol_cr_bindings_t* b, const void* unit) {
    return unit && unit_kind(b, unit) == static_cast<uint32_t>(
        ol_cr_bindings_get_const(b, "game.const.unit_kind_player"));
}

bool is_item(const ol_cr_bindings_t* b, const void* unit) {
    return unit && unit_kind(b, unit) == static_cast<uint32_t>(
        ol_cr_bindings_get_const(b, "game.const.unit_kind_item"));
}

uint8_t unit_edition(const ol_cr_bindings_t* b, const void* unit) {
    return read_field<uint8_t>(b, unit, "game.field.unit_game_version");
}

uint32_t player_class(const ol_cr_bindings_t* b, const void* unit) {
    return read_field<uint32_t>(b, unit, "game.field.unit_player_class");
}

bool item_is_type(const ol_cr_bindings_t* b, void* item, intptr_t type) {
    auto fn = reinterpret_cast<int32_t(*)(void*, int32_t)>(
        ol_cr_bindings_get_fn(b, "game.fn.item_is_type"));
    return fn(item, static_cast<int32_t>(type)) != 0;
}

std::optional<ol::cr::charstats::TwoHanded> charstats_columns(const ol_cr_bindings_t* b,
                                                              const void* unit) {
    return ol::cr::charstats::find(unit_edition(b, unit), player_class(b, unit));
}

// The item type the CharStats code names, or kNoItemType when the column is empty or names none.
uint16_t item_type_by_code(const ol_cr_bindings_t* b, uint8_t edition, uint32_t code) {
    if (code == 0 || code == kBlankCode) return kNoItemType;
    auto data_tables = reinterpret_cast<void*(*)(uint8_t)>(
        ol_cr_bindings_get_fn(b, "game.fn.get_data_tables"));
    void* tables = data_tables(edition);
    auto* rows = read_field_ptr<const char>(b, tables, "game.field.tables.item_types.rows");
    if (!rows) return kNoItemType;
    auto count = read_field<uint64_t>(b, tables, "game.field.tables.item_types.count");
    auto stride = static_cast<size_t>(
        ol_cr_bindings_get_const(b, "game.const.item_type_row_stride"));
    for (uint64_t i = 0; i < count && i < kNoItemType; ++i)
        if (read_field<uint32_t>(b, rows + i * stride, "game.field.itemtype_record_code") == code)
            return static_cast<uint16_t>(i);
    return kNoItemType;
}

int32_t __fastcall sdk_GetItemHandednessForUnit(
    void* unit, void* item, uint8_t policy) noexcept {
    try {
        auto* b = g_state.bindings;
        if (!item || !all_bound(b, kHandednessBindings) || !is_item(b, item))
            return RE::ItemHandednessOneHanded;

        auto get_item_record = reinterpret_cast<void*(*)(uint8_t, int32_t)>(
            ol_cr_bindings_get_fn(b, "game.fn.get_item_record"));
        void* irec = get_item_record(unit_edition(b, item),
            read_field<int32_t>(b, item, "game.field.unit_class_id"));
        if (!irec) return RE::ItemHandednessOneHanded;

        bool two_handed = read_field<uint8_t>(b, irec,
            "game.field.item_record_two_handed") != 0;

        if (is_player(b, unit)) {
            uint32_t cls = player_class(b, unit);
            if (two_handed
                && cls == static_cast<uint32_t>(ol_cr_bindings_get_const(b,
                    "game.const.class_charstats_offhand"))
                && item_is_type(b, item, ol_cr_bindings_get_const(b,
                    "game.const.itemtype_charstats_offhand"))) {
                auto columns = charstats_columns(b, unit);
                return policy == RE::ItemHandednessUseCharStatsPolicy
                        && !(columns && columns->damage_as_one_handed)
                    ? RE::ItemHandednessTwoHanded
                    : RE::ItemHandednessOneHanded;
            }
            if (cls == static_cast<uint32_t>(ol_cr_bindings_get_const(b,
                    "game.const.class_one_or_two_hand"))
                && read_field<uint8_t>(b, irec,
                    "game.field.item_record_one_or_two_handed") != 0)
                return RE::ItemHandednessOneOrTwoHand;
        }

        return two_handed ? RE::ItemHandednessTwoHanded
                          : RE::ItemHandednessOneHanded;
    } catch (...) { return RE::ItemHandednessOneHanded; }
}

const void* item_type_row(const ol_cr_bindings_t* b, void* item) {
    if (!is_item(b, item)) return nullptr;
    auto type_id = reinterpret_cast<int32_t(*)(void*)>(
        ol_cr_bindings_get_fn(b, "game.fn.item_get_type_id"));
    int32_t id = type_id(item);
    if (id < 0) return nullptr;
    auto data_tables = reinterpret_cast<void*(*)(uint8_t)>(
        ol_cr_bindings_get_fn(b, "game.fn.get_data_tables"));
    void* tables = data_tables(unit_edition(b, item));
    if (!tables || static_cast<uint64_t>(id) >= read_field<uint64_t>(b, tables,
            "game.field.tables.item_types.count"))
        return nullptr;
    auto* rows = read_field_ptr<const char>(b, tables,
        "game.field.tables.item_types.rows");
    if (!rows) return nullptr;
    return rows + static_cast<size_t>(id) * static_cast<size_t>(
        ol_cr_bindings_get_const(b, "game.const.item_type_row_stride"));
}

bool is_weapon(const ol_cr_bindings_t* b, void* item) {
    return item_is_type(b, item,
        ol_cr_bindings_get_const(b, "game.const.itemtype_weapon"));
}

bool is_hand_slot(const ol_cr_bindings_t* b, int32_t loc) {
    auto hands = ol_cr_bindings_get_const(b,
        "game.const.body_locations_hands");
    if (loc < 0 || loc >= 32) return false;
    return (hands & (intptr_t(1) << loc)) != 0;
}

bool monster_may_dual_wield(const ol_cr_bindings_t* b, void* unit,
                            void* first, void* second, int32_t bodyLocation) {
    int32_t class_id = read_field<int32_t>(b, unit, "game.field.unit_class_id");
    if (class_id < 0) return false;
    auto get_record = reinterpret_cast<void*(*)(uint8_t, int32_t)>(
        ol_cr_bindings_get_fn(b, "game.fn.get_monstats_record"));
    void* record = get_record(unit_edition(b, unit), class_id);
    if (!record) return false;
    auto primary = read_field<uint16_t>(b, record,
        "game.field.monster_record_hand_itemtype_primary");
    auto secondary = read_field<uint16_t>(b, record,
        "game.field.monster_record_hand_itemtype_secondary");
    bool right_hand =
        bodyLocation == ol_cr_bindings_get_const(b, "game.const.body_loc_right_hand")
        || bodyLocation == ol_cr_bindings_get_const(b, "game.const.body_loc_right_hand_alt");
    uint16_t first_type = right_hand ? primary : secondary;
    if (first_type == kNoItemType || secondary == kNoItemType) return false;
    return item_is_type(b, first, first_type) && item_is_type(b, second, secondary);
}

bool __fastcall sdk_CanEquipItemPair(
    void* unit, void* first, void* second,
    int32_t bodyLocation, uint32_t flags) noexcept {
    try {
        if (!first || !second) return true;
        auto* b = g_state.bindings;
        if (!all_bound(b, kHandednessBindings) || !all_bound(b, kEquipPairBindings))
            return false;

        const void* first_row = item_type_row(b, first);
        const void* second_row = item_type_row(b, second);
        auto fires = [b](const void* launcher_row, void* ammo) {
            auto type = read_field<uint16_t>(b, launcher_row,
                "game.field.itemtype_record_ammo_type");
            return type != 0 && item_is_type(b, ammo, type);
        };
        if (fires(first_row, second) || fires(second_row, first)) return true;

        for (const void* row : {first_row, second_row})
            if (read_field<uint16_t>(b, row,
                    "game.field.itemtype_record_launcher_type") != 0)
                return false;

        if (sdk_GetItemHandednessForUnit(unit, first, 1) == RE::ItemHandednessTwoHanded
            || sdk_GetItemHandednessForUnit(unit, second, 1) == RE::ItemHandednessTwoHanded)
            return false;

        bool w1 = is_weapon(b, first);
        bool w2 = is_weapon(b, second);

        if ((flags & RE::CanEquipItemPairEnforceCharStatsOffHandRestriction)
            && is_player(b, unit)
            && player_class(b, unit) == static_cast<uint32_t>(ol_cr_bindings_get_const(b,
                "game.const.class_charstats_offhand"))) {
            if (w1 && w2) return false;
            if (w1 || w2) {
                void* weapon = w1 ? first : second;
                void* other = w1 ? second : first;
                if (sdk_GetItemHandednessForUnit(unit, weapon, 0) == RE::ItemHandednessTwoHanded) {
                    auto columns = charstats_columns(b, unit);
                    uint16_t required = columns ? item_type_by_code(b, unit_edition(b, unit),
                        columns->restrict_item_type_code) : kNoItemType;
                    if (required != 0 && required != kNoItemType
                        && !item_is_type(b, other, required))
                        return false;
                }
            }
        }

        if (!(w1 && w2) || !is_hand_slot(b, bodyLocation)) return w1 || w2;
        if (!unit) return false;

        if (is_player(b, unit)) {
            uint32_t cls = player_class(b, unit);
            if (cls == static_cast<uint32_t>(ol_cr_bindings_get_const(b,
                    "game.const.class_dual_wield_any")))
                return true;
            if (cls != static_cast<uint32_t>(ol_cr_bindings_get_const(b,
                    "game.const.class_dual_wield_same_type")))
                return false;
            auto same_type = ol_cr_bindings_get_const(b,
                "game.const.itemtype_dual_wield_same");
            return item_is_type(b, first, same_type) && item_is_type(b, second, same_type);
        }

        if (unit_kind(b, unit) != static_cast<uint32_t>(ol_cr_bindings_get_const(b,
                "game.const.unit_kind_monster")))
            return false;
        return monster_may_dual_wield(b, unit, first, second, bodyLocation);
    } catch (...) { return false; }
}

uint32_t __fastcall sdk_GenerateUnitCastId(void* game) noexcept {
    try {
        if (!game) return UINT32_MAX;
        auto* b = g_state.bindings;
        auto c = read_field<uint32_t>(b, game,
            "game.field.game_cast_group_counter");
        uint32_t next = (c == 2147483646u) ? 1u : c + 1u;
        write_field<uint32_t>(b, game,
            "game.field.game_cast_group_counter", next);
        return next;
    } catch (...) { return UINT32_MAX; }
}

void __fastcall sdk_SetUnitCastId(void* unit,
                                         uint32_t castId) noexcept {
    try {
        if (!unit) return;
        write_field<uint32_t>(g_state.bindings, unit,
            "game.field.unit_cast_id", castId);
    } catch (...) {}
}

bool __fastcall sdk_TryGetMonumodConstant(
    uint8_t gameVersion, uint32_t rowId,
    int32_t* outValue) noexcept {
    try {
        if (gameVersion < 1 || gameVersion > 3) return false;
        if (!outValue) return false;
        auto* b = g_state.bindings;
        if (!all_bound(b, kMonumodBindings)) return false;
        auto get_dt = reinterpret_cast<void*(*)(uint8_t)>(
            ol_cr_bindings_get_fn(b, "game.fn.get_data_tables"));
        void* dt = get_dt(gameVersion);
        if (!dt) return false;
        auto row_count = read_field<uint64_t>(b, dt,
            "game.field.data_tables_monumod_row_count");
        if (rowId >= row_count) return false;
        auto* rows = read_field_ptr<const char>(b, dt,
            "game.field.data_tables_monumod_rows");
        if (!rows) return false;
        auto stride = ol_cr_bindings_get_const(b,
            "game.const.monumod_row_stride");
        *outValue = read_field<int32_t>(b,
            rows + static_cast<intptr_t>(rowId) * stride,
            "game.field.monumod_row_value");
        return true;
    } catch (...) { return false; }
}

void __fastcall sdk_CastAmplifyDamage(void* game,
                                              void* unit) noexcept {
    try {
        if (!game || !unit) return;
        auto* b = g_state.bindings;

        auto game_ver = read_field<uint8_t>(b, game,
            "game.field.game_version");

        auto monster_const = ol_cr_bindings_get_const(b,
            "game.const.unit_kind_monster");
        auto u_kind = read_field<uint32_t>(b, unit, "game.field.unit_kind");

        intptr_t row = ol_cr_bindings_get_const(b,
            "game.const.monumod_row_amplify_chance");

        if (u_kind == monster_const) {
            void* md = read_field_ptr<void>(b, unit,
                "game.field.unit_monster_data");
            if (md) {
                auto mflags = read_field<uint16_t>(b, md,
                    "game.field.monster_data_flags");
                auto no_amp = ol_cr_bindings_get_const(b,
                    "game.const.monster_flags_no_amplify");
                if (mflags & no_amp) return;

                auto alt_flag = ol_cr_bindings_get_const(b,
                    "game.const.monster_flag_alt_chance");
                if (mflags & alt_flag) {
                    auto* core = static_cast<const CrCombatCore*>(
                        ol_cr_bindings_get_var(b, "core.combat"));
                    if (core && core->bind_rules_32 && core->bind_rules_32()) {
                        row = ol_cr_bindings_get_const(b,
                            "game.const.monumod_row_amplify_chance_alt");
                    }
                }
            }
        }

        int32_t chance = 0;
        sdk_TryGetMonumodConstant(game_ver, static_cast<uint32_t>(row),
                                  &chance);

        uint32_t r = 0;
        if (!ol::cr::unit_inline::rng_next(b, unit, &r)) return;
        r %= 100;
        if (static_cast<int32_t>(r) >= chance) return;

        void* raw_get_stat = ol_cr_bindings_get_fn(b, "game.fn.get_unit_stat");
        if (!raw_get_stat && g_exports)
            raw_get_stat = ol_cr_export_table_find_by_ordinal(g_exports, 1243);
        auto get_stat = reinterpret_cast<int32_t(*)(void*, uint32_t, uint32_t)>(raw_get_stat);
        if (!get_stat) return;
        auto stat_level = static_cast<uint32_t>(ol_cr_bindings_get_const(b,
            "game.const.stat_level"));
        int32_t unit_level = get_stat(unit, stat_level, 0u);
        int32_t L = std::max(1, unit_level / 5 + 1);

        auto get_skill_rec = reinterpret_cast<
            void*(*)(uint8_t, intptr_t)>(
            ol_cr_bindings_get_fn(b, "game.fn.get_skill_record"));
        if (!get_skill_rec) return;
        auto skill_id = ol_cr_bindings_get_const(b,
            "game.const.skill_amplify_damage");
        void* S = get_skill_rec(game_ver, skill_id);
        if (!S) return;

        auto radius_param = read_field<uint32_t>(b, S,
            "game.field.skill_record_radius_param");

        auto eval_param = reinterpret_cast<
            int32_t(*)(uint8_t, void*, intptr_t, intptr_t, int32_t)>(
            ol_cr_bindings_get_fn(b, "game.fn.eval_skill_param"));
        if (!eval_param) return;

        int32_t raw_R = eval_param(game_ver, unit, radius_param,
                                   skill_id, L);
        int32_t R = std::clamp(raw_R, 1, 40);

        auto apply_curse = reinterpret_cast<
            void(*)(void*, intptr_t, void*, int32_t, int32_t, void*)>(
            ol_cr_bindings_get_fn(b, "game.fn.apply_curse_in_radius"));
        if (!apply_curse) return;
        void* curse_cb = ol_cr_bindings_get_fn(b, "game.fn.curse_apply_callback");
        if (!curse_cb) return;
        auto curse_mode = ol_cr_bindings_get_const(b,
            "game.const.curse_apply_mode");
        apply_curse(game, curse_mode, unit, L, R, curse_cb);
    } catch (...) {}
}

} // namespace ol::cr::pluginsdk

/* ================================================================== */
/*  Registration (extern "C")                                         */
/* ================================================================== */

void ol_cr_register_pluginsdk(ol_cr_export_table_t* exports,
                              const ol_cr_bindings_t* bindings) {
    namespace ps = ol::cr::pluginsdk;
    if (!exports || !bindings) return;

    ps::reset_state();
    ol_cr_debug_mode_set_mod_disabled_probe(&ps::debug_marker_present_probe);
    ps::g_state.bindings = bindings;
    ps::g_exports = exports;

    auto reg = [&](uint32_t ord, const char* name, void(*fn)(void)) {
        ol_cr_export_table_register(exports, ord, name, fn);
    };

    reg(1,  "Version",
        reinterpret_cast<void(*)(void)>(ps::sdk_Version));
    reg(2,  "HasActiveMod",
        reinterpret_cast<void(*)(void)>(ps::sdk_HasActiveMod));
    reg(3,  "IsDebugModeEnabled",
        reinterpret_cast<void(*)(void)>(ps::sdk_IsDebugModeEnabled));
    reg(4,  "RegisterCommand",
        reinterpret_cast<void(*)(void)>(ps::sdk_RegisterCommand));
    reg(5,  "RegisterCVar",
        reinterpret_cast<void(*)(void)>(ps::sdk_RegisterCVar));
    reg(6,  "WriteConsoleMessage",
        reinterpret_cast<void(*)(void)>(ps::sdk_WriteConsoleMessage));
    reg(7,  "GetModBuildVersion",
        reinterpret_cast<void(*)(void)>(ps::sdk_GetModBuildVersion));
    reg(8,  "InitModIntegration",
        reinterpret_cast<void(*)(void)>(ps::sdk_InitModIntegration));
    reg(9,  "UpdateModIntegration",
        reinterpret_cast<void(*)(void)>(ps::sdk_UpdateModIntegration));
    reg(11, "CompileModBins",
        reinterpret_cast<void(*)(void)>(ps::sdk_CompileModBins));
    reg(12, "PackModMpq",
        reinterpret_cast<void(*)(void)>(ps::sdk_PackModMpq));
    reg(13, "IsInGame",
        reinterpret_cast<void(*)(void)>(ps::sdk_IsInGame));
    reg(14, "ExecuteConsoleCommand",
        reinterpret_cast<void(*)(void)>(ps::sdk_ExecuteConsoleCommand));
    reg(15, "PrepareHostEnvironment",
        reinterpret_cast<void(*)(void)>(ps::sdk_PrepareHostEnvironment));
    reg(2000, "GetLevelIdFromUnit",
        reinterpret_cast<void(*)(void)>(ps::sdk_GetLevelIdFromUnit));
    reg(2001, "GetLevelIdFromRoomContext",
        reinterpret_cast<void(*)(void)>(ps::sdk_GetLevelIdFromRoomContext));
    reg(2002, "GetItemHandednessForUnit",
        reinterpret_cast<void(*)(void)>(ps::sdk_GetItemHandednessForUnit));
    reg(2003, "CanEquipItemPair",
        reinterpret_cast<void(*)(void)>(ps::sdk_CanEquipItemPair));
    reg(2004, "GenerateUnitCastId",
        reinterpret_cast<void(*)(void)>(ps::sdk_GenerateUnitCastId));
    reg(2005, "SetUnitCastId",
        reinterpret_cast<void(*)(void)>(ps::sdk_SetUnitCastId));
    reg(2006, "TryGetMonumodConstant",
        reinterpret_cast<void(*)(void)>(ps::sdk_TryGetMonumodConstant));
    reg(2007, "CastAmplifyDamage",
        reinterpret_cast<void(*)(void)>(ps::sdk_CastAmplifyDamage));
}

extern "C" bool ol_compat_execute_console_command(const char* command) noexcept {
    return ol::cr::pluginsdk::sdk_ExecuteConsoleCommand(command);
}

extern "C" void ol_compat_set_dev_session_policy(uint8_t allow_debug_mode,
                                                 uint8_t allow_console_exec) noexcept {
    namespace ps = ol::cr::pluginsdk;
    ps::g_dev_policy_allow_debug_mode.store(allow_debug_mode != 0, std::memory_order_release);
    ps::g_dev_policy_allow_console_exec.store(allow_console_exec != 0, std::memory_order_release);
}
