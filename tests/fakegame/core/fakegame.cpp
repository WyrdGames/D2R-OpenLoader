#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <cstdio>

namespace {

volatile LONG g_tlsCalls = 0;
volatile uint64_t g_frameCalls = 0;
volatile uint64_t g_uiCalls = 0;
volatile uint64_t g_createCalls = 0;
volatile uint64_t g_destroyCalls = 0;

void NTAPI fakegameTlsCallback(PVOID, DWORD reason, PVOID) {
    if (reason == DLL_PROCESS_ATTACH || reason == DLL_THREAD_ATTACH) {
        InterlockedIncrement(&g_tlsCalls);
    }
}

}

#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:p_fakegame_tls_callback")

// Fakegame marker. ol_fakehost.exe reads the section table of the file it is
// given and refuses to map it unless a section named ".olfake" starts with
// this exact text, so the test host only ever maps the open fakegame.
// Keep the text and section name in sync with tests/fakegame/host/fakehost.cpp.
#pragma section(".olfake", read)
extern "C" __declspec(allocate(".olfake")) const char ol_fakegame_marker[32] = "OpenLoader fakegame marker v1";
#pragma comment(linker, "/INCLUDE:ol_fakegame_marker")

#pragma const_seg(".CRT$XLB")
extern "C" const PIMAGE_TLS_CALLBACK p_fakegame_tls_callback = fakegameTlsCallback;
#pragma const_seg()

extern "C" {

#pragma optimize("", off)

__declspec(dllexport) __declspec(noinline)
uint64_t __cdecl site_frame(uint64_t frameIndex, uint64_t deltaUs, uint64_t flags, uint64_t salt) {
    const uint64_t tick = GetTickCount64();
    g_frameCalls += 1u;
    return (frameIndex * 31u) ^ (deltaUs + flags + salt) ^ (tick & 0xFFu);
}

__declspec(dllexport) __declspec(noinline)
uint64_t __cdecl site_ui(uint64_t frameIndex, uint64_t layerMask, uint64_t width, uint64_t height) {
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    g_uiCalls += 1u;
    return (frameIndex + layerMask + width + height) ^ (static_cast<uint64_t>(qpc.QuadPart) & 0xFu);
}

__declspec(dllexport) __declspec(noinline)
uint64_t __cdecl site_create(uint32_t sessionId, uint64_t seed, uint64_t flags, uint64_t tag) {
    const DWORD pid = GetCurrentProcessId();
    g_createCalls += 1u;
    return (static_cast<uint64_t>(sessionId) << 16) ^ seed ^ flags ^ tag ^ static_cast<uint64_t>(pid & 0xFFu);
}

__declspec(dllexport) __declspec(noinline)
uint64_t __cdecl site_destroy(uint32_t sessionId, uint64_t code, uint64_t flags, uint64_t tag) {
    g_destroyCalls += 1u;
    return static_cast<uint64_t>(sessionId) + code + flags + tag;
}

#pragma optimize("", on)

// Static pointer table guarantees base relocations in .reloc for PE64 inspection.
using SiteFn = void*;
__declspec(dllexport) SiteFn g_fakegame_site_table[4] = {
    reinterpret_cast<SiteFn>(&site_frame),
    reinterpret_cast<SiteFn>(&site_ui),
    reinterpret_cast<SiteFn>(&site_create),
    reinterpret_cast<SiteFn>(&site_destroy)
};

__declspec(dllexport) uint64_t __cdecl fakegame_entry(uint32_t iterations) {
    uint64_t acc = site_create(1u, 0x100u, 1u, 0xA1u);
    for (uint32_t i = 0; i < iterations; ++i) {
        acc ^= site_frame(i, 16667u, 0u, 0x55u);
        acc ^= site_ui(i, 0x3u, 1280u, 720u);
    }
    acc ^= site_destroy(1u, 0u, 0u, 0xA2u);
    return acc;
}

__declspec(dllexport) void __cdecl fakegame_get_counters(
    uint64_t* outFrame,
    uint64_t* outUi,
    uint64_t* outCreate,
    uint64_t* outDestroy,
    uint32_t* outTls) {
    if (outFrame) *outFrame = g_frameCalls;
    if (outUi) *outUi = g_uiCalls;
    if (outCreate) *outCreate = g_createCalls;
    if (outDestroy) *outDestroy = g_destroyCalls;
    if (outTls) *outTls = static_cast<uint32_t>(g_tlsCalls);
}

}

int main() {
    const uint64_t result = fakegame_entry(2u);
    const char msg[] = "fakegame standalone run ok\n";
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), msg, static_cast<DWORD>(sizeof(msg) - 1), &written, nullptr);
    std::printf("fakegame_result=0x%016llx tls=%ld table=%p\n",
        static_cast<unsigned long long>(result),
        static_cast<long>(g_tlsCalls),
        static_cast<void*>(g_fakegame_site_table));
    return 0;
}
