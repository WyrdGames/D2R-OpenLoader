// PRIVATE. Wine check of resolveGameSymbol over a parsed PV-BIND table.

#include "game_symbols.hpp"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

int g_failures = 0;
int g_refreshCalls = 0;
int g_activeSaveDirCalls = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr uint64_t kBase = 0x140000000;

const char kTable[] = R"(schema = "olp-bindings/1"

[image]
key = "symbols-test"
time_date_stamp = 0x1
size_of_image = 0x100000
image_base = 0x140000000

[[binding]]
name = "game.fn.alpha"
kind = "fn"
rva = 0x1230
groups = ["items"]
evidence = "test"

[[binding]]
name = "game.var.beta"
kind = "var"
rva = 0x4560
groups = ["items"]
evidence = "test"

[[binding]]
name = "game.field.gamma"
kind = "field"
value = 0x18
groups = ["items"]
evidence = "test"

[[binding]]
name = "game.field.neg_gamma"
kind = "field"
value = -24
groups = ["items"]
evidence = "test"

[[binding]]
name = "game.const.delta"
kind = "const"
value = 0xba
groups = ["items"]
evidence = "test"

[[binding]]
name = "game.fn.run_binders"
kind = "fn"
host = "olp.run_binders"
groups = ["handoff"]
evidence = "test"
)";

}  // namespace

namespace olp::host {
void refreshModSettings() noexcept { ++g_refreshCalls; }
const char* activeSaveDirectory() noexcept {
    ++g_activeSaveDirCalls;
    return "C:\\fake\\saves";
}
}  // namespace olp::host

int main() {
    using namespace olp::host;
    char err[256] = {};
    olp_bindings_t* table = olp_bindings_parse(kTable, sizeof kTable - 1, err, sizeof err);
    if (!table) {
        std::printf("FAIL table: %s\n", err);
        return 2;
    }
    uint64_t v = 7;
    check(resolveGameSymbol("game.fn.alpha", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND && v == 7,
          "before bind every name is not found and the output is untouched");

    bindGameSymbols(table, kBase);
    check(resolveGameSymbol("game.fn.alpha", OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v == kBase + 0x1230,
          "fn resolves to base + rva");
    check(resolveGameSymbol("game.var.beta", OL_SYM_VAR, &v, nullptr) == OL_SYM_OK && v == kBase + 0x4560,
          "var resolves to base + rva");
    check(resolveGameSymbol("game.field.gamma", OL_SYM_FIELD, &v, nullptr) == OL_SYM_OK && v == 0x18,
          "field resolves to its offset");
    check(resolveGameSymbol("game.field.neg_gamma", OL_SYM_FIELD, &v, nullptr) == OL_SYM_OK &&
              v == static_cast<uint64_t>(int64_t{-24}) && static_cast<intptr_t>(v) == -24,
          "negative field round-trips through two's-complement uint64_t to intptr_t");
    check(resolveGameSymbol("game.const.delta", OL_SYM_CONST, &v, nullptr) == OL_SYM_OK && v == 0xba,
          "const resolves to its value");

    v = 9;
    check(resolveGameSymbol("game.fn.alpha", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
          "a name asked as the wrong kind is not found");
    check(resolveGameSymbol("game.fn.missing", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
          "an unknown name is not found and leaves the output untouched");
    check(resolveGameSymbol("game.fn.run_binders", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND,
          "a host-provided function is not a game symbol");
    check(resolveGameSymbol(nullptr, OL_SYM_FN, &v, nullptr) == OL_SYM_BAD_ARGS &&
              resolveGameSymbol("game.fn.alpha", OL_SYM_FN, nullptr, nullptr) == OL_SYM_BAD_ARGS &&
              resolveGameSymbol("game.fn.alpha", 99, &v, nullptr) == OL_SYM_BAD_ARGS && v == 9,
          "a null name, a null output or an unknown kind is a bad argument");

    // The public kinds are not the table's kinds (FN=0 VAR=1 FIELD=2 CONST=3 there), so a cast would cross FN/VAR and shift the rest.
    check(resolveGameSymbol("game.var.beta", 1, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("game.field.gamma", 3, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("game.const.delta", 2, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("game.fn.alpha", 0, &v, nullptr) == OL_SYM_BAD_ARGS,
          "public kind values map explicitly, not by the table's enum order");

    v = 9;
    check(resolveGameSymbol("core.fn.get_async_key_state", OL_SYM_FN, &v, nullptr) == OL_SYM_OK &&
              v == reinterpret_cast<uintptr_t>(&asyncKeyState),
          "core.fn.get_async_key_state resolves to host asyncKeyState");
    const auto keyState = reinterpret_cast<uint32_t (*)(uint32_t)>(v);
    check(keyState(256) == 0 && (keyState(0x41) & ~0x8000u) == 0,
          "asyncKeyState returns only the 0x8000 held bit and 0 for out-of-range vk");
    v = 9;
    check(resolveGameSymbol("core.fn.get_async_key_state", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
          "core.fn.get_async_key_state asked as non-fn is not found");

    v = 9;
    check(resolveGameSymbol("core.fn.refresh_mod_settings", OL_SYM_FN, &v, nullptr) == OL_SYM_OK &&
              v == reinterpret_cast<uintptr_t>(&refreshModSettings),
          "core.fn.refresh_mod_settings resolves to host refreshModSettings");
    reinterpret_cast<void (*)()>(static_cast<uintptr_t>(v))();
    check(g_refreshCalls == 1, "resolved core.fn.refresh_mod_settings invokes refreshModSettings");
    v = 9;
    check(resolveGameSymbol("core.fn.refresh_mod_settings", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
          "core.fn.refresh_mod_settings asked as non-fn is not found");

    v = 9;
    check(resolveGameSymbol("core.fn.active_save_directory", OL_SYM_FN, &v, nullptr) == OL_SYM_OK &&
              v == reinterpret_cast<uintptr_t>(&activeSaveDirectory),
          "core.fn.active_save_directory resolves to host activeSaveDirectory");
    const char* saveDir = v == reinterpret_cast<uintptr_t>(&activeSaveDirectory)
                              ? reinterpret_cast<const char* (*)()>(static_cast<uintptr_t>(v))()
                              : nullptr;
    check(saveDir && std::strcmp(saveDir, "C:\\fake\\saves") == 0 && g_activeSaveDirCalls == 1,
          "resolved core.fn.active_save_directory invokes activeSaveDirectory");
    v = 9;
    check(resolveGameSymbol("core.fn.active_save_directory", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
          "core.fn.active_save_directory asked as non-fn is not found");

    v = 9;
    const char* byId = "compat.fn.get_namespaced_string_by_id";
    const char* byKey = "compat.fn.resolve_namespaced_string_key";
    check(resolveGameSymbol(byId, OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.execute_console_command", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.set_dev_session_policy", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("core.fn.tcpip_listener_state", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
          "a compat name is not found before the compat module is bound");
    const HMODULE compat = LoadLibraryW(L"OpenLoaderCompatCore.dll");
    check(compat && !bindCompatSymbols(compat), "the built compat DLL has every export the compat names need");
    const auto ordinal = [&](WORD n) { return reinterpret_cast<uintptr_t>(GetProcAddress(compat, MAKEINTRESOURCEA(n))); };
    struct CompatCheck {
        const char* name;
        WORD ord;
    };
    const CompatCheck kChecks[] = {
        {byId, 1202},
        {byKey, 1201},
        {"compat.fn.read_wide_unit_stat", 1243},
        {"compat.fn.read_wide_max_durability", 1267},
        {"compat.fn.read_wide_unit_base_stat", 1242},
        {"compat.fn.set_wide_unit_stat", 1249},
        {"compat.fn.add_wide_unit_stat", 1250},
        {"compat.fn.read_wide_item_defense", 1271},
        {"compat.fn.read_wide_max_weapon_damage", 1278},
        {"compat.fn.read_wide_min_weapon_damage", 1279},
        {"compat.fn.read_wide_skill_level", 1285},
        {"compat.fn.assign_and_send_wide_item_stat_update", 1331},
    };
    for (const CompatCheck& c : kChecks) {
        v = 0;
        check(resolveGameSymbol(c.name, OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v && v == ordinal(c.ord), c.name);
    }
    v = 0;
    const auto setPluginStrings = reinterpret_cast<uintptr_t>(GetProcAddress(compat, "olp_set_plugin_string_sources"));
    check(resolveGameSymbol("compat.fn.set_plugin_string_sources", OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v &&
              v == setPluginStrings,
          "compat.fn.set_plugin_string_sources");
    v = 0;
    const auto areSavesIdle = reinterpret_cast<uintptr_t>(GetProcAddress(compat, "olp_are_saves_idle"));
    check(resolveGameSymbol("compat.fn.are_saves_idle", OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v &&
              v == areSavesIdle,
          "compat.fn.are_saves_idle");
    v = 0;
    const auto execConsole = reinterpret_cast<uintptr_t>(GetProcAddress(compat, "ol_compat_execute_console_command"));
    check(resolveGameSymbol("compat.fn.execute_console_command", OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v &&
              v == execConsole,
          "compat.fn.execute_console_command");
    v = 0;
    const auto setDevPolicy = reinterpret_cast<uintptr_t>(GetProcAddress(compat, "ol_compat_set_dev_session_policy"));
    check(resolveGameSymbol("compat.fn.set_dev_session_policy", OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v &&
              v == setDevPolicy,
          "compat.fn.set_dev_session_policy");
    const struct {
        const char* name;
        const char* exportName;
    } kCoreCompat[] = {
        {"core.fn.set_tcpip_host_port", "ol_compat_set_tcpip_host_port"},
        {"core.fn.tcpip_listener_state", "ol_compat_tcpip_listener_state"},
        {"core.fn.tcpip_join_attempts", "ol_compat_tcpip_join_attempts"},
    };
    for (const auto& c : kCoreCompat) {
        v = 0;
        const auto address = reinterpret_cast<uintptr_t>(GetProcAddress(compat, c.exportName));
        check(resolveGameSymbol(c.name, OL_SYM_FN, &v, nullptr) == OL_SYM_OK && v && v == address, c.name);
        v = 9;
        check(resolveGameSymbol(c.name, OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND && v == 9,
              "a core.fn compat export asked as non-fn is not found");
    }
    v = 9;
    check(resolveGameSymbol("compat.fn.GetNamespacedStringById", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.var.get_namespaced_string_by_id", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol(byId, OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.are_saves_idle", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.execute_console_command", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.set_dev_session_policy", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND &&
              v == 9,
          "unknown compat names and non-fn kinds are not found");
    const char* missing = bindCompatSymbols(GetModuleHandleW(L"kernel32.dll"));
    check(missing && std::strcmp(missing, "GetNamespacedStringById") == 0, "a module without the export is named");

    v = 9;
    check(resolveGameSymbol("host.fn.current_server_game", OL_SYM_FN, &v, nullptr) == OL_SYM_OK &&
              v == reinterpret_cast<uintptr_t>(&currentServerGame),
          "host.fn.current_server_game resolves to currentServerGame");
    check(resolveGameSymbol("host.fn.current_server_game", OL_SYM_VAR, &v, nullptr) == OL_SYM_NOT_FOUND,
          "host.fn.current_server_game rejects non-fn kind");
    using CurrentServerGameFn = void* (OL_CALL*)();
    auto getter = reinterpret_cast<CurrentServerGameFn>(static_cast<uintptr_t>(v));
    int fakeGameA = 1;
    int fakeGameB = 2;
    check(getter() == nullptr, "currentServerGame starts null");
    setCurrentServerGame(&fakeGameA);
    check(getter() == &fakeGameA, "currentServerGame returns set pointer");
    clearCurrentServerGame(&fakeGameB);
    check(getter() == &fakeGameA, "clearCurrentServerGame ignores non-matching pointer");
    clearCurrentServerGame(&fakeGameA);
    check(getter() == nullptr, "clearCurrentServerGame clears matching pointer");

    unbindGameSymbols();
    check(resolveGameSymbol("game.fn.alpha", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol(byId, OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.are_saves_idle", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.execute_console_command", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND &&
              resolveGameSymbol("compat.fn.set_dev_session_policy", OL_SYM_FN, &v, nullptr) == OL_SYM_NOT_FOUND,
          "after unbind nothing resolves");
    olp_bindings_free(table);

    std::printf("%s game symbols (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
