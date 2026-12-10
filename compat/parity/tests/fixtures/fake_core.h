/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_FAKE_CORE_H
#define OL_PARITY_FAKE_CORE_H

#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fake {

// The fake image's ".olfx" section: a table of named site RVAs, ended by an all-zero entry.
struct FixEntry {
    char     name[12];
    uint32_t rva;
};

inline constexpr char kFixSection[] = ".olfx";
inline constexpr char kImportName[] = "fake_core.dll";
inline constexpr uint64_t kImageBase = 0x140000000ull;

inline constexpr char kHookA[] = "hook_a";
inline constexpr char kHookB[] = "hook_b";
inline constexpr char kMidC[]  = "mid_c";
inline constexpr char kRetD[]  = "ret_d";
inline constexpr char kNopE[]  = "nop_e";
inline constexpr char kCodeF[] = "code_f";
inline constexpr char kIatG[]  = "iat_g";
inline constexpr char kVtH[]   = "vt_h";
inline constexpr char kFnI[]   = "fn_i";
inline constexpr char kDpJ[]   = "dp_j";
inline constexpr char kDataK[] = "data_k";
inline constexpr char kInitL[] = "init_l";

inline constexpr uint8_t kDataBytes[8] = {'P', 'A', 'R', 'I', 'T', 'Y', '!', '!'};

#ifdef _WIN32

inline HMODULE selfModule() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&selfModule), &m);
    return m;
}

// Resolved through the export table so the address equals the one the worker reads from memmap core_exports.
inline uint64_t exportAddr(uint16_t ord) {
    return reinterpret_cast<uint64_t>(GetProcAddress(selfModule(), MAKEINTRESOURCEA(ord)));
}

inline uint8_t* site(uint8_t* base, const char* name) {
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, kFixSection, sizeof kFixSection) != 0)
            continue;
        for (auto* e = reinterpret_cast<const FixEntry*>(base + sec->VirtualAddress); e->name[0]; ++e) {
            if (std::strncmp(e->name, name, sizeof e->name) == 0)
                return base + e->rva;
        }
    }
    return nullptr;
}

// Code writes go through VirtualProtect; keepWritable leaves the page RWX so the worker records a protect change.
inline bool writeCode(uint8_t* p, const void* src, size_t n, bool keepWritable = false) {
    if (!p)
        return false;
    DWORD old = 0;
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old))
        return false;
    std::memcpy(p, src, n);
    if (!keepWritable && !VirtualProtect(p, n, old, &old))
        return false;
    return FlushInstructionCache(GetCurrentProcess(), p, n) != 0;
}

// The fake image's .rdata, .data and .idata are mapped writable, as the real image's are.
inline bool writeSlot(uint8_t* p, uint64_t value) {
    if (!p)
        return false;
    std::memcpy(p, &value, sizeof value);
    return true;
}

inline uint8_t* sectionStart(uint8_t* base, const char* name) {
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::strncmp(reinterpret_cast<const char*>(sec->Name), name, sizeof sec->Name) == 0)
            return base + sec->VirtualAddress;
    }
    return nullptr;
}

inline bool hookAbs(uint8_t* p, uint64_t target) {
    uint8_t code[14] = {0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(code + 6, &target, 8);
    return writeCode(p, code, sizeof code);
}

inline bool hookRel(uint8_t* p, uint64_t target) {
    if (!p)
        return false;
    int64_t rel = static_cast<int64_t>(target) - static_cast<int64_t>(reinterpret_cast<uint64_t>(p) + 5);
    if (rel != static_cast<int32_t>(rel))
        return false;
    uint8_t code[5] = {0xE9};
    int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(code + 1, &rel32, 4);
    return writeCode(p, code, sizeof code);
}

// An RX trampoline within rel32 reach below the image that jumps back to resume.
inline uint8_t* trampolineNear(uint8_t* image, uint64_t resume) {
    const uint64_t top = (reinterpret_cast<uint64_t>(image) - 0x100000) & ~0xFFFFull;
    for (uint64_t a = top; a > top - 0x40000000; a -= 0x10000) {
        auto* p = static_cast<uint8_t*>(VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!p)
            continue;
        uint8_t code[14] = {0xFF, 0x25, 0, 0, 0, 0};
        std::memcpy(code + 6, &resume, 8);
        std::memcpy(p, code, sizeof code);
        DWORD old = 0;
        if (!VirtualProtect(p, 0x1000, PAGE_EXECUTE_READ, &old))
            return nullptr;
        return p;
    }
    return nullptr;
}

template <typename Ch>
const Ch* heapString(const Ch* s, size_t n) {
    auto* p = static_cast<Ch*>(HeapAlloc(GetProcessHeap(), 0, (n + 1) * sizeof(Ch)));
    if (p) {
        std::memcpy(p, s, n * sizeof(Ch));
        p[n] = 0;
    }
    return p;
}

#endif

} // namespace fake

#endif
