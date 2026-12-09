#pragma once

// Stands in for the plugin host (M-L3): probes a plugin DLL, builds its SDK
// context around the compat query entry, binds it, runs load/unload, unbinds.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/api.h>

#include <openloader_compat/abi4/plugin_probe.h>
#include <openloader_compat/abi4/query_entry.h>
#include <openloader_compat/abi4/query_target.h>
#include <openloader_compat/abi4/routed_adapter.h>

#include "example_report.h"

#include <mutex>
#include <string>
#include <vector>

namespace ol_compat_test {

namespace ic = openloader::internal::compat;

// The unsupported-line sink of the adapter.
struct LineLog {
    std::mutex mutex;
    std::vector<std::string> lines;

    static void sink(void* user, const char* line) noexcept {
        auto* self = static_cast<LineLog*>(user);
        std::lock_guard lock(self->mutex);
        self->lines.emplace_back(line);
    }

    [[nodiscard]] std::vector<std::string> snapshot() {
        std::lock_guard lock(mutex);
        return lines;
    }
};

inline void __cdecl noopLog(const D2RL::PluginContext*, const char*) noexcept {}

struct LoadedPlugin {
    ic::PluginProbe probe;
    D2RL::PluginApi api{};
    D2RL::PluginContext context{};
    std::string id;
    bool bound = false;
    bool loaded = false;
    ExampleReport report{};
    bool haveReport = false;

    LoadedPlugin() = default;
    LoadedPlugin(const LoadedPlugin&) = delete;
    LoadedPlugin& operator=(const LoadedPlugin&) = delete;
    ~LoadedPlugin() { ic::releaseProbe(probe); }
};

// Probes `path` with `range`. On Ok builds the context and binds it to
// `adapter`; load() runs the plugin; finish() unloads and unbinds.
class TestHost {
public:
    TestHost(ic::RoutedAdapter& adapter, ic::AbiRange range) : adapter_(adapter), range_(range) {}

    // Probe result; `bound` says whether the adapter took the plugin.
    void open(LoadedPlugin& p, const std::wstring& path, openloader::internal::OwnerToken owner = 1) {
        p.probe = ic::probePlugin(path.c_str(), range_);
        if (p.probe.status != ic::ProbeStatus::Ok) return;
        const auto* info = static_cast<const D2RL::PluginInfo*>(p.probe.info);
        p.id = info->id;
        p.api.apiSize = D2RL::PluginApiSize;
        p.api.logInfo = p.api.logWarn = p.api.logError = &noopLog;
        p.api.queryService = &ic::queryServiceEntry;
        p.context.contextSize = D2RL::PluginContextSize;
        p.context.abiVersion = info->abiVersion;
        p.context.api = &p.api;
        p.context.loadScope = D2RL::LoadScope::Global;
        p.context.pluginId = p.id.c_str();
        ic::PluginBinding binding;
        binding.pluginContext = &p.context;
        binding.pluginId = p.id;
        binding.abi = info->abiVersion;
        binding.owner = owner;
        p.bound = adapter_.bindPlugin(binding);
    }

    // Runs the load export of a bound plugin.
    bool load(LoadedPlugin& p) {
        if (!p.bound) return false;
        p.loaded = p.probe.entry.load(&p.context);
        return p.loaded;
    }

    void readReport(LoadedPlugin& p) {
        using ReportFn = const ExampleReport*(__cdecl*)() noexcept;
        const auto fn = reinterpret_cast<ReportFn>(
            reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(p.probe.module), kReportExport)));
        if (fn == nullptr) return;
        p.report = *fn();
        p.haveReport = true;
    }

    // Unload export, then unbind (the order the plugin host uses).
    void finish(LoadedPlugin& p) {
        if (p.probe.entry.unload != nullptr && p.bound) p.probe.entry.unload();
        readReport(p);
        if (p.bound) adapter_.unbindPlugin(&p.context);
        p.bound = false;
    }

private:
    ic::RoutedAdapter& adapter_;
    ic::AbiRange range_;
};

} // namespace ol_compat_test
