/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/exit_hook.h"

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#include <atomic>
#include <mutex>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ol::mapper {

namespace {

unsigned char asciiLower(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

bool iequals(const char* a, const char* b) noexcept {
    while (*a && *b) {
        if (asciiLower(static_cast<unsigned char>(*a)) !=
            asciiLower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool istartsWith(const char* s, const char* prefix) noexcept {
    while (*prefix) {
        if (*s == '\0')
            return false;
        if (asciiLower(static_cast<unsigned char>(*s)) !=
            asciiLower(static_cast<unsigned char>(*prefix))) {
            return false;
        }
        ++s;
        ++prefix;
    }
    return true;
}

bool inRange(uint64_t rva, uint64_t len, uint32_t sizeOfImage) noexcept {
    return rva <= sizeOfImage && len <= static_cast<uint64_t>(sizeOfImage) - rva;
}

const char* readBoundedCString(const uint8_t* base,
                               uint32_t sizeOfImage,
                               uint32_t rva) noexcept {
    if (rva >= sizeOfImage)
        return nullptr;
    const uint8_t* start = base + rva;
    const size_t maxLen = static_cast<size_t>(sizeOfImage - rva);
    if (std::memchr(start, '\0', maxLen) == nullptr)
        return nullptr;
    return reinterpret_cast<const char*>(start);
}

} // namespace

bool isExitProcessImport(const char* dllName, const char* funcName) noexcept {
    if (!dllName || !funcName)
        return false;

    if (std::strcmp(funcName, "ExitProcess") != 0)
        return false;

    return iequals(dllName, "kernel32.dll") ||
           iequals(dllName, "kernelbase.dll") ||
           iequals(dllName, "d2rcore.dll") ||
           iequals(dllName, "openloadercompatcore.dll") ||
           istartsWith(dllName, "api-ms-win-core-processthreads-");
}

std::vector<uint32_t> findExitProcessIatSlotRvas(const uint8_t* imageBase,
                                                 uint32_t sizeOfImage,
                                                 const ParsedImage& img) {
    std::vector<uint32_t> slots;

    if (!imageBase || sizeOfImage == 0)
        return slots;

    if (img.opt.NumberOfRvaAndSizes <= kDirEntryImport)
        return slots;

    const uint32_t impRva  = img.opt.DataDirectories[kDirEntryImport].VirtualAddress;
    const uint32_t impSize = img.opt.DataDirectories[kDirEntryImport].Size;
    if (impRva == 0 || impSize == 0)
        return slots;

    uint64_t descRva = impRva;
    while (inRange(descRva, sizeof(ImportDescriptor), sizeOfImage)) {
        ImportDescriptor desc{};
        std::memcpy(&desc, imageBase + descRva, sizeof(desc));

        if (desc.Name == 0)
            break;

        descRva += sizeof(ImportDescriptor);

        if (desc.FirstThunk == 0)
            continue;

        const char* dllName = readBoundedCString(imageBase, sizeOfImage, desc.Name);
        if (!dllName)
            continue;

        const uint32_t iltRva = (desc.OriginalFirstThunk != 0)
                                    ? desc.OriginalFirstThunk
                                    : desc.FirstThunk;
        const uint32_t iatRva = desc.FirstThunk;

        for (uint32_t slotIndex = 0; ; ++slotIndex) {
            const uint64_t curIltRva =
                static_cast<uint64_t>(iltRva) + static_cast<uint64_t>(slotIndex) * sizeof(uint64_t);
            const uint64_t curIatRva =
                static_cast<uint64_t>(iatRva) + static_cast<uint64_t>(slotIndex) * sizeof(uint64_t);

            if (!inRange(curIltRva, sizeof(uint64_t), sizeOfImage) ||
                !inRange(curIatRva, sizeof(uint64_t), sizeOfImage)) {
                break;
            }

            uint64_t thunk = 0;
            std::memcpy(&thunk, imageBase + curIltRva, sizeof(thunk));
            if (thunk == 0)
                break;

            if ((thunk & kImportOrdinalFlag64) != 0)
                continue;

            if (thunk >= sizeOfImage)
                continue;

            const uint32_t hintNameRva = static_cast<uint32_t>(thunk);
            if (!inRange(hintNameRva, 2, sizeOfImage))
                continue;

            const char* funcName = readBoundedCString(imageBase, sizeOfImage, hintNameRva + 2);
            if (!funcName)
                continue;

            if (isExitProcessImport(dllName, funcName)) {
                const auto slotRva = static_cast<uint32_t>(curIatRva);
                if (std::find(slots.begin(), slots.end(), slotRva) == slots.end())
                    slots.push_back(slotRva);
            }
        }
    }

    return slots;
}

#ifdef _WIN32

namespace {

using ExitProcessFn = void (WINAPI *)(UINT);

struct HookState {
    std::mutex mutex;
    BeforeExitFn onBeforeExit{nullptr};
    void* context{nullptr};
    std::atomic<ExitProcessFn> realExitProcess{nullptr};
    bool ran{false};
};

// Intentionally leaked so a waiting thread never hits a destroyed mutex during process exit.
HookState& hookState() {
    static auto* state = new HookState();
    return *state;
}

ExitProcessFn resolveRealExitProcess(const HookState& st) noexcept {
    ExitProcessFn fn = st.realExitProcess.load(std::memory_order_acquire);
    return fn ? fn : &::ExitProcess;
}

void WINAPI exitProcessTrampoline(UINT exitCode) {
    thread_local bool inTrampoline = false;
    auto& st = hookState();

    if (inTrampoline) {
        resolveRealExitProcess(st)(exitCode);
        return;
    }
    inTrampoline = true;

    std::lock_guard<std::mutex> lock(st.mutex);
    uint32_t finalCode = exitCode;
    if (!st.ran && st.onBeforeExit) {
        st.ran = true;
        finalCode = static_cast<uint32_t>(st.onBeforeExit(exitCode, st.context));
    }

    // Hold st.mutex across real ExitProcess so a concurrent thread cannot race
    // with an unadjusted exit code or return from removeExitProcessHook to unmap
    // the image while this thread is still terminating. Same-thread re-entrancy
    // is already bypassed by inTrampoline above.
    resolveRealExitProcess(st)(finalCode);
}

} // namespace

bool installExitProcessHook(void* imageBase,
                            uint32_t sizeOfImage,
                            const ParsedImage& img,
                            BeforeExitFn onBeforeExit,
                            void* context,
                            ExitProcessHook& out) {
    out.patched.clear();
    out.active = false;

    if (!imageBase || sizeOfImage == 0 || !onBeforeExit)
        return false;

    auto* base = static_cast<uint8_t*>(imageBase);
    auto slotRvas = findExitProcessIatSlotRvas(base, sizeOfImage, img);
    if (slotRvas.empty())
        return false;

    ExitProcessFn realFn = nullptr;
    if (HMODULE k32 = GetModuleHandleA("kernel32.dll")) {
        realFn = reinterpret_cast<ExitProcessFn>(GetProcAddress(k32, "ExitProcess"));
    }
    if (!realFn)
        realFn = &::ExitProcess;

    auto& st = hookState();
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.realExitProcess.store(realFn, std::memory_order_release);
        st.onBeforeExit = onBeforeExit;
        st.context = context;
        st.ran = false;
    }

    const uint64_t trampolineAddr =
        reinterpret_cast<uint64_t>(&exitProcessTrampoline);

    for (uint32_t rva : slotRvas) {
        auto* slot = reinterpret_cast<uint64_t*>(base + rva);
        DWORD oldProt = 0;
        if (!VirtualProtect(slot, sizeof(uint64_t), PAGE_READWRITE, &oldProt)) {
            out.active = true;
            removeExitProcessHook(out);
            return false;
        }
        const uint64_t original = *slot;
        *slot = trampolineAddr;
        DWORD dummy = 0;
        VirtualProtect(slot, sizeof(uint64_t), oldProt, &dummy);
        out.patched.push_back(ExitHookSlot{slot, original});
    }

    out.active = true;
    return true;
}

void removeExitProcessHook(ExitProcessHook& hook) {
    if (!hook.active)
        return;

    // Clear callback under st.mutex before restoring IAT slots so no thread can
    // invoke onBeforeExit with a dangling context during or after unpatching.
    auto& st = hookState();
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.onBeforeExit = nullptr;
        st.context = nullptr;
    }

    for (const auto& entry : hook.patched) {
        if (!entry.slot)
            continue;
        DWORD oldProt = 0;
        if (VirtualProtect(entry.slot, sizeof(uint64_t), PAGE_READWRITE, &oldProt)) {
            *entry.slot = entry.original;
            DWORD dummy = 0;
            VirtualProtect(entry.slot, sizeof(uint64_t), oldProt, &dummy);
        }
    }

    hook.patched.clear();
    hook.active = false;
}

#endif // _WIN32

} // namespace ol::mapper
