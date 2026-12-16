// PRIVATE. Wine check of mod_settings.cpp: settingsBindings, refreshModSettings sync callback, and settingsUninstall.

#include "host_internal.hpp"
#include "noname_types.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

int g_failures = 0;
int g_syncCalls = 0;
int g_combatRefreshCalls = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

void fakeSyncDisplayItemLevels(void) { ++g_syncCalls; }

const olp_binding* findBinding(const olp_binding* bindings, size_t count, const char* name) {
    for (size_t i = 0; i < count; ++i) {
        if (bindings[i].name && std::strcmp(bindings[i].name, name) == 0) return &bindings[i];
    }
    return nullptr;
}

bool writeSettingsFile(const std::filesystem::path& file, const char* text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << text;
    return out.good();
}

std::filesystem::path makeTempGameDir(std::filesystem::path& outSettingsFile) {
    wchar_t tmp[MAX_PATH] = {};
    const DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (!n || n >= MAX_PATH) return {};
    const std::filesystem::path dir =
        std::filesystem::path(tmp) /
        (L"olp_mod_settings_test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()));
    const std::filesystem::path cfgDir = dir / L"mods" / L"testmod" / L"d2rloader" / L"config";
    std::error_code ec;
    std::filesystem::create_directories(cfgDir, ec);
    if (ec) return {};
    outSettingsFile = cfgDir / L"d2rloader.toml";
    if (!writeSettingsFile(outSettingsFile,
                           "[d2rcore.locale]\n"
                           "text_locale = \"koKR\"\n"
                           "audio_locale = \"enUS\"\n")) {
        return {};
    }
    return dir;
}

}  // namespace

namespace olp::host {

void LogSink::write(int32_t, const char*, const char*) noexcept {}
void logf(int32_t, const char*, ...) noexcept {}
Session& session() {
    static Session s;
    return s;
}
void combatRefresh() noexcept { ++g_combatRefreshCalls; }

}  // namespace olp::host

int main() {
    using namespace olp::host;
    std::filesystem::path settingsFile;
    const std::filesystem::path gameDir = makeTempGameDir(settingsFile);
    if (gameDir.empty()) {
        std::printf("FAIL could not create temporary mod settings directory\n");
        return 2;
    }

    SetEnvironmentVariableW(L"OPENLOADER_GAME_DIR", gameDir.c_str());
    SetEnvironmentVariableW(L"OPENLOADER_ACTIVE_MOD", L"testmod");
    SetEnvironmentVariableW(L"D2RCORE_ACTIVE_MOD", nullptr);

    size_t count = 0;
    const olp_binding* bindings = settingsBindings(&count);
    check(bindings != nullptr && count > 0, "settingsBindings returns a non-empty table");

    const olp_binding* modNameBinding = findBinding(bindings, count, "core.mod.name");
    check(modNameBinding && modNameBinding->kind == OLP_BIND_FN && modNameBinding->value != 0,
          "settingsBindings exposes core.mod.name as a non-null function");
    if (modNameBinding && modNameBinding->value != 0) {
        const auto getModName = reinterpret_cast<const char* (*)(void)>(modNameBinding->value);
        const char* name = getModName();
        check(name && std::strcmp(name, "testmod") == 0, "core.mod.name returns the active mod name");
    }

    using LocaleFn = ol::cr::noname::LocaleCode (*)(void);
    const olp_binding* textLocaleBinding = findBinding(bindings, count, "core.settings.text_locale");
    check(textLocaleBinding && textLocaleBinding->kind == OLP_BIND_FN && textLocaleBinding->value != 0,
          "settingsBindings exposes core.settings.text_locale as a non-null function");
    if (textLocaleBinding && textLocaleBinding->value != 0) {
        const auto code = reinterpret_cast<LocaleFn>(textLocaleBinding->value)();
        check(std::strcmp(code.value, "koKR") == 0, "core.settings.text_locale returns the configured text locale");
    }

    const olp_binding* audioLocaleBinding = findBinding(bindings, count, "core.settings.audio_locale");
    check(audioLocaleBinding && audioLocaleBinding->kind == OLP_BIND_FN && audioLocaleBinding->value != 0,
          "settingsBindings exposes core.settings.audio_locale as a non-null function");
    if (audioLocaleBinding && audioLocaleBinding->value != 0) {
        const auto code = reinterpret_cast<LocaleFn>(audioLocaleBinding->value)();
        check(std::strcmp(code.value, "enUS") == 0, "core.settings.audio_locale returns the configured audio locale");
    }

    refreshModSettings();
    check(g_syncCalls == 0 && g_combatRefreshCalls == 1,
          "refreshModSettings does not invoke a sync callback before one is registered");

    check(writeSettingsFile(settingsFile,
                            "[d2rcore.locale]\n"
                            "text_locale = \"jaJP\"\n"
                            "audio_locale = \"deDE\"\n"),
          "updated temporary d2rloader.toml");
    setSyncDisplayItemLevels(&fakeSyncDisplayItemLevels);
    refreshModSettings();
    check(g_syncCalls == 1 && g_combatRefreshCalls == 2,
          "refreshModSettings invokes the registered syncDisplayItemLevels callback");
    if (textLocaleBinding && textLocaleBinding->value != 0) {
        const auto code = reinterpret_cast<LocaleFn>(textLocaleBinding->value)();
        check(std::strcmp(code.value, "jaJP") == 0, "refreshModSettings reloads core.settings.text_locale");
    }
    if (audioLocaleBinding && audioLocaleBinding->value != 0) {
        const auto code = reinterpret_cast<LocaleFn>(audioLocaleBinding->value)();
        check(std::strcmp(code.value, "deDE") == 0, "refreshModSettings reloads core.settings.audio_locale");
    }

    refreshModSettings();
    check(g_syncCalls == 2 && g_combatRefreshCalls == 3,
          "subsequent refreshModSettings calls keep invoking the registered callback");

    settingsUninstall();
    refreshModSettings();
    check(g_syncCalls == 2 && g_combatRefreshCalls == 4,
          "refreshModSettings after settingsUninstall does not invoke the cleared callback");

    // Reinstalling SettingsHost proves settingsUninstall cleared the cached callback pointer itself.
    settingsBindings(&count);
    refreshModSettings();
    check(g_syncCalls == 2 && g_combatRefreshCalls == 5,
          "reinstalled settings host still sees a cleared sync callback after settingsUninstall");

    settingsUninstall();
    std::error_code ec;
    (void)std::filesystem::remove_all(gameDir, ec);

    std::printf("%s mod settings (%d failure(s))\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
