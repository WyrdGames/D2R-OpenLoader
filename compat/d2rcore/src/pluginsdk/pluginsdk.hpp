/*
 * pluginsdk.hpp — Internal state and declarations for the Group 02 PluginSDK
 * compat layer.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_PLUGINSDK_HPP
#define OPENLOADER_COMPAT_D2RCORE_PLUGINSDK_HPP

#ifndef _MSC_VER
#ifndef __cdecl
#define __cdecl
#endif
#ifndef __fastcall
#define __fastcall
#endif
#endif

#include <D2RLPlugin/core_exports.h>
#include <D2RLPlugin/reimplementation_exports.h>

#include "openloader/compat/d2rcore_seam.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ol::cr::pluginsdk {

namespace CE = D2RL::CoreExports;
namespace RE = D2RL::Reimplementations;
namespace fs = std::filesystem;

/* ── Console entry recorded by WriteConsoleMessage / dispatch ─────── */

struct ConsoleEntry {
    std::string text;
    int32_t     kind = 1;
    uint32_t    repeat_count = 1;
};

/* ── Stored command ──────────────────────────────────────────────── */

struct RegisteredCommand {
    std::string              name;
    std::string              description;
    std::string              usage;
    std::vector<std::string> aliases;
    std::string              source;
    uint32_t                 flags = 0;
    CE::CommandScope         scope = CE::CommandScope::LocalOnly;
    CE::CommandAccess        access = CE::CommandAccess::Any;
    CE::CommandCallback      callback = nullptr;
    void*                    userData = nullptr;
};

/* ── Stored cvar ─────────────────────────────────────────────────── */

struct RegisteredCVar {
    std::string               name;
    std::string               description;
    std::string               source;
    CE::CVarType              type = CE::CVarType::String;
    std::string               defaultValue;
    std::string               currentValue;
    CE::CVarChangedCallback   changedCallback = nullptr;
    void*                     userData = nullptr;
    bool                      core_owned = false;
};

/* ── Session configuration ───────────────────────────────────────── */

struct SessionConfig {
    bool          has_active_mod = false;
    std::wstring  active_mod_name;
    uint32_t      mod_build_version = 0;
    fs::path      mods_root;
    bool          launch_params_available = true;
    bool          game_session_started = false;
    bool          debug_marker_present = false;
};

/* ── BIN compile result from the engine ──────────────────────────── */

struct BinEngineResult {
    uint32_t written = 0;
    uint32_t skipped = 0;
    uint32_t failed  = 0;
    bool     ran     = true;
};

/* ── Archive resolution kinds ────────────────────────────────────── */

enum class ArchiveKind {
    FolderStyle,
    Packed,
    Missing,
    FolderMissingModinfo,
    Unresolvable,
};

/* ── Global state ────────────────────────────────────────────────── */

struct State {
    const ol_cr_bindings_t* bindings = nullptr;
    SessionConfig config;

    std::vector<RegisteredCommand> commands;
    std::unordered_map<std::string, size_t> cmd_index;

    std::vector<RegisteredCVar> cvars;
    std::unordered_map<std::string, size_t> cvar_index;
    std::unordered_set<std::string> core_cvar_names;

    std::vector<ConsoleEntry> entries;

    bool manifest_frozen = false;
    std::mutex manifest_mtx;

    std::atomic<bool> bin_compiling{false};

    std::thread::id ui_thread;
    bool ui_thread_set = false;

    std::function<BinEngineResult(const fs::path&)> bin_engine;

    bool name_conflict(const std::string& lower) const;
    RegisteredCommand* find_command(const std::string& lower);
    RegisteredCVar* find_cvar(const std::string& lower);
    void dispatch(const std::string& line, void* client, void* game);
    void console_write(const std::string& text, int32_t kind);
};

State& get_state();
void   reset_state();

/* ── Helpers ─────────────────────────────────────────────────────── */

void        write_error(char* buf, size_t size, const char* msg);
bool        validate_mod_name(const wchar_t* name, std::string& error);
std::string ascii_lower(std::string_view s);
std::string narrow(const std::wstring& ws);
bool        is_ws(char c);
std::string trim(std::string_view s);

ArchiveKind resolve_archive(const fs::path& mods_root,
                            const std::wstring& mod_name);

/* ── Binding access helpers ──────────────────────────────────────── */

bool     has_binding(const ol_cr_bindings_t* b, const char* name);

template <typename T>
T read_field(const ol_cr_bindings_t* b, const void* obj,
             const char* field_name) {
    if (!obj) return T{};
    auto off = ol_cr_bindings_get_field(b, field_name);
    T val{};
    std::memcpy(&val, reinterpret_cast<const char*>(obj) + off, sizeof(T));
    return val;
}

template <typename T>
void write_field(const ol_cr_bindings_t* b, void* obj,
                 const char* field_name, T val) {
    if (!obj) return;
    auto off = ol_cr_bindings_get_field(b, field_name);
    std::memcpy(reinterpret_cast<char*>(obj) + off, &val, sizeof(T));
}

template <typename T>
T* read_field_ptr(const ol_cr_bindings_t* b, const void* obj,
                  const char* field_name) {
    if (!obj) return nullptr;
    auto off = ol_cr_bindings_get_field(b, field_name);
    T* val = nullptr;
    std::memcpy(&val, reinterpret_cast<const char*>(obj) + off, sizeof(T*));
    return val;
}

} // namespace ol::cr::pluginsdk

extern "C" {
void ol_cr_register_pluginsdk(ol_cr_export_table_t* exports,
                              const ol_cr_bindings_t* bindings);
}

#endif /* OPENLOADER_COMPAT_D2RCORE_PLUGINSDK_HPP */
