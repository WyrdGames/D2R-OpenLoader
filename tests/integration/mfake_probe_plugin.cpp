// M-FAKE probe: logs every ServiceId answer and, with MFAKE_PATCH, an ABI 4 inline hook on the fakegame's site_ui.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <D2RLPlugin/api.h>
#include <D2RLPlugin/hooks.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifndef MFAKE_ID
#error "MFAKE_ID must name the plugin id"
#endif

namespace {

constexpr D2RL::PluginInfo Info{
    .infoSize = D2RL::PluginInfoSize,
    .abiVersion = MFAKE_ABI,
    .id = MFAKE_ID,
    .name = "M-FAKE probe",
    .version = "1.0.0",
    .author = "OpenLoader tests",
    .description = "Checks the composed core from inside a plugin",
#ifdef MFAKE_PATCH
    .flags = D2RL::PluginFlags::Shared | D2RL::PluginFlags::NativeHooks,
#else
    .flags = D2RL::PluginFlags::Shared,
#endif
    .reserved = {},
};

const D2RL::PluginContext* g_context = nullptr;

void Log(const char* format, ...) {
    char line[256];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    g_context->GetApi()->logInfo(g_context, line);
}

void Sweep(uint32_t pass) {
    const uint32_t last = MFAKE_ABI >= 5 ? 25 : 22;
    for (uint32_t id = 0; id <= last; ++id) {
        const void* table = reinterpret_cast<const void*>(uintptr_t{1});
        const D2RL::ServiceQueryResult result = D2RL::ApiQueryService(g_context->GetApi())(
            g_context, static_cast<D2RL::ServiceId>(id), 1, &table);
        Log("MFAKE-QUERY pass=%u id=%u result=%u table=%d", pass, id, static_cast<uint32_t>(result),
            table == nullptr ? 0 : table == reinterpret_cast<const void*>(uintptr_t{1}) ? 2 : 1);
    }
}

#ifdef MFAKE_PATCH
using SiteFn = uint64_t(__cdecl*)(uint64_t, uint64_t, uint64_t, uint64_t);
SiteFn g_original = nullptr;
std::atomic<uint32_t> g_hits{0};

uint64_t __cdecl SiteUiDetour(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    g_hits.fetch_add(1);
    return g_original(a, b, c, d);
}

// The RVA of a fakegame export, read from the mapped image's export directory.
uint32_t ExportRva(uintptr_t base, const char* name) {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const auto* exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    const auto* names = reinterpret_cast<const uint32_t*>(base + exports->AddressOfNames);
    const auto* ordinals = reinterpret_cast<const uint16_t*>(base + exports->AddressOfNameOrdinals);
    const auto* functions = reinterpret_cast<const uint32_t*>(base + exports->AddressOfFunctions);
    for (uint32_t i = 0; i < exports->NumberOfNames; ++i) {
        if (std::strcmp(reinterpret_cast<const char*>(base + names[i]), name) == 0) return functions[ordinals[i]];
    }
    return 0;
}

void HookSiteUi() {
    const uintptr_t base = g_context->exeBase;
    const uint32_t rva = base != 0 ? ExportRva(base, "site_ui") : 0;
    uint8_t expected[16]{};
    if (rva != 0) std::memcpy(expected, reinterpret_cast<const void*>(base + rva), sizeof(expected));
    const D2RL::PluginApi* api = g_context->GetApi();
    const bool checked = rva != 0 && api->checkExpectedBytes(g_context, rva, expected, sizeof(expected));
    const D2RL::InlineHookRegistration hook = D2RL::MakeInlineHook(
        rva, expected, sizeof(expected), reinterpret_cast<void*>(&SiteUiDetour), reinterpret_cast<void**>(&g_original));
    const bool installed = rva != 0 && api->installInlineHook(g_context, &hook);
    Log("MFAKE-HOOK rva=0x%x checked=%d installed=%d", rva, checked ? 1 : 0, installed && g_original != nullptr ? 1 : 0);
}
#endif

} // namespace

D2RL_PLUGIN_EXPORT const D2RL::PluginInfo* __cdecl D2RLoaderGetPluginInfo() noexcept {
    return &Info;
}

D2RL_PLUGIN_EXPORT bool __cdecl D2RLoaderLoadPlugin(const D2RL::PluginContext* context) noexcept {
    g_context = context;
    Log("MFAKE-LOAD abi=%u", static_cast<uint32_t>(MFAKE_ABI));
    Sweep(1);
    Sweep(2);
#ifdef MFAKE_PATCH
    HookSiteUi();
#endif
    return true;
}

D2RL_PLUGIN_EXPORT void __cdecl D2RLoaderUnloadPlugin() noexcept {
#ifdef MFAKE_PATCH
    Log("MFAKE-UNLOAD hits=%u", g_hits.load());
#else
    Log("MFAKE-UNLOAD hits=0");
#endif
    g_context = nullptr;
}
