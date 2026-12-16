// PRIVATE. The [d2rcore.*] mod settings of the compat core: the public SettingsHost over the active mod's d2rloader.toml.

#include "host_internal.hpp"

#include "openloader/compat/settings_host.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace olp::host {
namespace {

using openloader::compat::HostBinding;
using openloader::compat::ModSettingsFile;
using openloader::compat::SettingsHost;
using openloader::compat::SettingsHostSources;

class SettingsLog final : public openloader::compat::LogSink {
public:
    void info(const char* text) override { session().log.write(OL_LOG_INFO, "settings", text); }
    void warn(const char* text) override { session().log.write(OL_LOG_WARN, "settings", text); }
    void error(const char* text) override { session().log.write(OL_LOG_ERROR, "settings", text); }
};

std::wstring envW(const wchar_t* name) {
    std::wstring v(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    if (!v.empty()) v.resize(GetEnvironmentVariableW(name, v.data(), static_cast<DWORD>(v.size())));
    return v;
}

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

std::wstring activeModNameW() {
    std::wstring mod = envW(L"OPENLOADER_ACTIVE_MOD");
    if (mod.empty()) mod = envW(L"D2RCORE_ACTIVE_MOD");
    return mod;
}

// <game>\mods\<mod>, or empty without an active mod.
std::filesystem::path activeModDir(const std::wstring& mod) {
    if (mod.empty()) return {};
    const std::wstring game = envW(L"OPENLOADER_GAME_DIR");
    if (game.empty()) {
        logf(OL_LOG_ERROR, "OLP-MOD-SETTINGS a mod is active but no game dir was given; its settings are not read");
        return {};
    }
    return std::filesystem::path(game) / L"mods" / mod;
}

struct Mod {
    std::wstring nameW = activeModNameW();
    std::string name = utf8(std::filesystem::path(nameW));
    std::filesystem::path dir = activeModDir(nameW);
    std::filesystem::path file = dir.empty() ? dir : dir / L"d2rloader" / L"config" / L"d2rloader.toml";
    SettingsLog log;
    ModSettingsFile source{file};
};

Mod& activeMod() {
    static Mod m;
    return m;
}

std::unique_ptr<SettingsHost>& settingsHost() {
    static std::unique_ptr<SettingsHost> h;
    return h;
}

std::atomic<SyncDisplayItemLevelsFn> g_syncDisplayItemLevels{nullptr};
std::atomic<bool> g_debugModeConfig{true};

}  // namespace

void setCoreDebugModeConfig(bool enabled) noexcept {
    g_debugModeConfig.store(enabled, std::memory_order_release);
}

bool coreDebugModeConfig() noexcept {
    return g_debugModeConfig.load(std::memory_order_acquire);
}

openloader::compat::ModSettingsSource* modSettingsSource() { return &activeMod().source; }

const olp_binding* settingsBindings(size_t* count) {
    Mod& m = activeMod();
    std::unique_ptr<SettingsHost>& host = settingsHost();
    if (!host) {
        std::string dataDir;
        std::error_code ec;
        const std::filesystem::path data = m.dir.empty() ? m.dir : m.dir / (m.dir.filename().native() + L".mpq");
        if (!data.empty() && std::filesystem::is_directory(data, ec)) dataDir = utf8(data);
        host = std::make_unique<SettingsHost>(
            SettingsHostSources{&m.source, &m.log, utf8(m.file), dataDir, m.name, coreDebugModeConfig()});
        host->Refresh();  // before compat registration: the first read fixes the save format
        if (!host->Install()) logf(OL_LOG_ERROR, "OLP-MOD-SETTINGS another settings host is installed");
        const auto now = host->Current();
        logf(OL_LOG_INFO, "OLP-MOD-SETTINGS file=%s save_format=%s add_shared_tabs=%d",
             m.file.empty() ? "(no mod)" : utf8(m.file).c_str(), now.extendedSaves ? "extended" : "retail",
             now.addSharedTabs);
    }
    static const std::vector<olp_binding> bindings = [] {
        std::vector<olp_binding> out;
        for (const HostBinding& b : SettingsHost::Table()) {
            const intptr_t value = b.kind == OL_CR_BIND_FN ? reinterpret_cast<intptr_t>(b.value.fn)
                                                           : reinterpret_cast<intptr_t>(b.value.var);
            out.push_back({b.name, static_cast<uint32_t>(b.kind), 0, value});
        }
        return out;
    }();
    *count = bindings.size();
    return bindings.data();
}

void setSyncDisplayItemLevels(SyncDisplayItemLevelsFn fn) noexcept {
    g_syncDisplayItemLevels.store(fn, std::memory_order_release);
}

void refreshModSettings() noexcept {
    try {
        if (auto& host = settingsHost()) {
            host->Refresh();
            if (const auto sync = g_syncDisplayItemLevels.load(std::memory_order_acquire)) sync();
        }
        combatRefresh();
    } catch (...) {
    }
}

void settingsUninstall() noexcept {
    g_syncDisplayItemLevels.store(nullptr, std::memory_order_release);
    settingsHost().reset();
}

}  // namespace olp::host
