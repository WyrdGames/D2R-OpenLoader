// PRIVATE. The core.combat table of the compat core: the public CombatHost over this host's log and the active mod's settings. There is
// no mod file probe, no Encounter service, no MonPet evaluator and no key lookup for strings, so those entries answer the vanilla values.

#include "host_internal.hpp"

#include "openloader/compat/combat_host.hpp"
#include "openloader/compat/fault_core.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>

#include <atomic>
#include <filesystem>
#include <memory>

namespace olp::host {
namespace {

using openloader::compat::CombatHost;
using openloader::compat::CombatHostSources;
using openloader::compat::FaultCore;
using openloader::compat::FaultHandler;
using openloader::compat::LogSink;

constexpr UINT kCrashExitCode = 0xD2F0;

class HostLog final : public LogSink {
public:
    void info(const char* text) override { session().log.write(OL_LOG_INFO, "combat", text); }
    void warn(const char* text) override { session().log.write(OL_LOG_WARN, "combat", text); }
    void error(const char* text) override { session().log.write(OL_LOG_ERROR, "combat", text); }
};

std::filesystem::path crashDir() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&crashDir), &self))
        return {};
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = 0;
    while ((n = GetModuleFileNameW(self, buf.data(), static_cast<DWORD>(buf.size()))) == buf.size()) buf.resize(buf.size() * 2);
    if (!n) return {};
    buf.resize(n);
    return std::filesystem::path(buf).parent_path() / L"crash";
}

bool writeCrashDump(const void* exceptionPointers) {
    std::error_code ec;
    const std::filesystem::path dir = crashDir();
    if (dir.empty()) return false;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path file = dir / (L"combat-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                              std::to_wstring(GetTickCount64()) + L".dmp");
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = const_cast<EXCEPTION_POINTERS*>(static_cast<const EXCEPTION_POINTERS*>(exceptionPointers));
    info.ClientPointers = FALSE;
    const BOOL written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h, MiniDumpWithDataSegs,
                                           info.ExceptionPointers ? &info : nullptr, nullptr, nullptr);
    CloseHandle(h);
    return written != FALSE;
}

// A plugin fault during gameplay: a local minidump unless [core] crash_dumps is off, nothing sent, then the process ends.
class HostFaults final : public FaultHandler {
public:
    bool in_gameplay() noexcept override { return gameplay.load(std::memory_order_acquire); }

    void end_process(const char* where, const void* exceptionPointers) noexcept override {
        try {
            const char* dump = !session().crashDumps             ? "crash dumps are disabled"
                               : writeCrashDump(exceptionPointers) ? "local dump written"
                                                                   : "local dump failed";
            logf(OL_LOG_ERROR, "OLP-COMBAT-FAULT %s; %s, nothing sent", where ? where : "?", dump);
        } catch (...) {
        }
        TerminateProcess(GetCurrentProcess(), kCrashExitCode);
    }

    std::atomic<bool> gameplay{false};
};

struct Combat {
    HostLog log;
    HostFaults faults;
    CombatHost host{CombatHostSources{modSettingsSource(), nullptr, nullptr, &log, nullptr, nullptr, &faults}};
    FaultCore faultCore{&faults};
};

std::atomic<bool> g_combatInstalled{false};

Combat& combat() {
    static Combat c;
    return c;
}

}  // namespace

bool faultInGameplay() noexcept { return FaultCore::InGameplay(); }

void faultEndProcess(const char* where) noexcept { FaultCore::EndProcess(where); }

void* combatTable() noexcept {
    try {
        Combat& c = combat();
        if (c.host.Install()) c.host.Refresh();
        (void)c.faultCore.Install();
        g_combatInstalled.store(true, std::memory_order_release);
    } catch (...) {
    }
    return CombatHost::Table();
}

bool combatModDisabledDebug() noexcept { return combat().host.ModDisabledDebug(); }

void combatGameplay(bool active) noexcept { combat().faults.gameplay.store(active, std::memory_order_release); }

void combatRefresh() noexcept {
    if (!g_combatInstalled.load(std::memory_order_acquire)) return;
    combat().host.Refresh();
}

void combatUninstall() noexcept {
    g_combatInstalled.store(false, std::memory_order_release);
    combat().host.Uninstall();
    combat().faultCore.Uninstall();
}

}  // namespace olp::host
