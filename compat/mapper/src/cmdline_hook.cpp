/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_mapper/cmdline_hook.h"

#include <cstring>

#ifdef _WIN32
#include "ol_mapper/utf8_path.h"
#include <atomic>
#include <cstddef>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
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

const char* baseDllName(const char* dllName) noexcept {
    const char* leaf = dllName;
    for (const char* p = dllName; *p != '\0'; ++p) {
        if (*p == '\\' || *p == '/')
            leaf = p + 1;
    }
    return leaf;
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

bool toImageRva(uint64_t value,
                bool isRva,
                uint64_t preferredBase,
                uint32_t sizeOfImage,
                uint32_t& outRva) noexcept {
    if (isRva) {
        if (value >= sizeOfImage)
            return false;
        outRva = static_cast<uint32_t>(value);
        return true;
    }
    if (value < preferredBase)
        return false;
    const uint64_t delta = value - preferredBase;
    if (delta >= sizeOfImage)
        return false;
    outRva = static_cast<uint32_t>(delta);
    return true;
}

void appendUniqueSlot(std::vector<CommandLineIatSlot>& slots, uint32_t rva, bool isWide) {
    for (const auto& existing : slots) {
        if (existing.rva == rva)
            return;
    }
    slots.push_back(CommandLineIatSlot{rva, isWide});
}

void scanThunkTable(const uint8_t* imageBase,
                    uint32_t sizeOfImage,
                    uint64_t preferredBase,
                    bool isRva,
                    const char* dllName,
                    uint32_t intRva,
                    uint32_t iatRva,
                    std::vector<CommandLineIatSlot>& slots) {
    for (uint32_t slotIndex = 0;; ++slotIndex) {
        const uint64_t curIntRva =
            static_cast<uint64_t>(intRva) + static_cast<uint64_t>(slotIndex) * sizeof(uint64_t);
        const uint64_t curIatRva =
            static_cast<uint64_t>(iatRva) + static_cast<uint64_t>(slotIndex) * sizeof(uint64_t);

        if (!inRange(curIntRva, sizeof(uint64_t), sizeOfImage) ||
            !inRange(curIatRva, sizeof(uint64_t), sizeOfImage)) {
            break;
        }

        uint64_t thunk = 0;
        std::memcpy(&thunk, imageBase + curIntRva, sizeof(thunk));
        if (thunk == 0)
            break;

        if ((thunk & kImportOrdinalFlag64) != 0)
            continue;

        uint32_t hintNameRva = 0;
        if (!toImageRva(thunk, isRva, preferredBase, sizeOfImage, hintNameRva))
            continue;

        if (!inRange(hintNameRva, 2, sizeOfImage))
            continue;

        const char* funcName = readBoundedCString(imageBase, sizeOfImage, hintNameRva + 2);
        if (!funcName)
            continue;

        bool isWide = false;
        if (isCommandLineImport(dllName, funcName, isWide))
            appendUniqueSlot(slots, static_cast<uint32_t>(curIatRva), isWide);
    }
}

} // namespace

std::string quoteWin32Arg(std::string_view arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos)
        return std::string(arg);

    std::string out;
    out.reserve(arg.size() + 2);
    out.push_back('"');

    size_t i = 0;
    while (i < arg.size()) {
        size_t backslashes = 0;
        while (i < arg.size() && arg[i] == '\\') {
            ++backslashes;
            ++i;
        }
        if (i == arg.size()) {
            out.append(backslashes * 2, '\\');
        } else if (arg[i] == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            ++i;
        } else {
            out.append(backslashes, '\\');
            out.push_back(arg[i]);
            ++i;
        }
    }

    out.push_back('"');
    return out;
}

std::string formatGameCommandLine(const std::string& imagePathUtf8,
                                  const std::string& modNameUtf8,
                                  const std::vector<std::string>& gameArgsUtf8) {
    std::string out;
    out.reserve(imagePathUtf8.size() + modNameUtf8.size() + 32);
    out.push_back('"');
    for (char c : imagePathUtf8) {
        if (c == '"')
            continue;
#ifdef _WIN32
        if (c == '/')
            c = '\\';
#endif
        out.push_back(c);
    }
    out.push_back('"');

    bool hasModFlag = false;
    for (const auto& a : gameArgsUtf8) {
        if (a == "-mod") {
            hasModFlag = true;
            break;
        }
    }

    if (!modNameUtf8.empty() && !hasModFlag) {
        out.append(" -mod ");
        out.append(quoteWin32Arg(modNameUtf8));
    }

    for (const auto& a : gameArgsUtf8) {
        out.push_back(' ');
        out.append(quoteWin32Arg(a));
    }

    return out;
}

bool isCommandLineImport(const char* dllName, const char* funcName, bool& isWide) noexcept {
    if (!dllName || !funcName)
        return false;

    bool wide = false;
    if (std::strcmp(funcName, "GetCommandLineW") == 0) {
        wide = true;
    } else if (std::strcmp(funcName, "GetCommandLineA") == 0) {
        wide = false;
    } else {
        return false;
    }

    const char* leaf = baseDllName(dllName);
    const bool dllMatch =
        iequals(leaf, "kernel32.dll") ||
        iequals(leaf, "kernelbase.dll") ||
        iequals(leaf, "d2rcore.dll") ||
        iequals(leaf, "openloadercompatcore.dll") ||
        istartsWith(leaf, "api-ms-win-core-processenvironment-");

    if (!dllMatch)
        return false;

    isWide = wide;
    return true;
}

std::vector<CommandLineIatSlot> findCommandLineIatSlots(const uint8_t* imageBase,
                                                        uint32_t sizeOfImage,
                                                        const ParsedImage& img) {
    std::vector<CommandLineIatSlot> slots;

    if (!imageBase || sizeOfImage == 0)
        return slots;

    if (img.opt.NumberOfRvaAndSizes > kDirEntryImport) {
        const uint32_t impRva  = img.opt.DataDirectories[kDirEntryImport].VirtualAddress;
        const uint32_t impSize = img.opt.DataDirectories[kDirEntryImport].Size;
        if (impRva != 0 && impSize != 0) {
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
                scanThunkTable(imageBase, sizeOfImage, img.opt.ImageBase, true,
                               dllName, iltRva, desc.FirstThunk, slots);
            }
        }
    }

    if (img.opt.NumberOfRvaAndSizes > kDirEntryDelayImport) {
        const uint32_t dlRva  = img.opt.DataDirectories[kDirEntryDelayImport].VirtualAddress;
        const uint32_t dlSize = img.opt.DataDirectories[kDirEntryDelayImport].Size;
        if (dlRva != 0 && dlSize != 0) {
            uint64_t descRva = dlRva;
            while (inRange(descRva, sizeof(DelayLoadDescriptor), sizeOfImage)) {
                DelayLoadDescriptor desc{};
                std::memcpy(&desc, imageBase + descRva, sizeof(desc));
                if (desc.DllNameRVA == 0)
                    break;
                descRva += sizeof(DelayLoadDescriptor);

                if (desc.ImportAddressTableRVA == 0 || desc.ImportNameTableRVA == 0)
                    continue;

                const bool isRva = (desc.Attributes & 1u) != 0;
                uint32_t dllNameRva = 0;
                uint32_t intRva = 0;
                uint32_t iatRva = 0;
                if (!toImageRva(desc.DllNameRVA, isRva, img.opt.ImageBase, sizeOfImage, dllNameRva) ||
                    !toImageRva(desc.ImportNameTableRVA, isRva, img.opt.ImageBase, sizeOfImage, intRva) ||
                    !toImageRva(desc.ImportAddressTableRVA, isRva, img.opt.ImageBase, sizeOfImage, iatRva)) {
                    continue;
                }

                const char* dllName = readBoundedCString(imageBase, sizeOfImage, dllNameRva);
                if (!dllName)
                    continue;

                scanThunkTable(imageBase, sizeOfImage, img.opt.ImageBase, isRva,
                               dllName, intRva, iatRva, slots);
            }
        }
    }

    return slots;
}

#ifdef _WIN32

namespace {

static_assert(sizeof(void*) == 8, "command line hook PEB layout is x64 only");

struct UnicodeString64 {
    uint16_t Length;
    uint16_t MaximumLength;
    uint32_t pad;
    wchar_t* Buffer;
};
static_assert(sizeof(UnicodeString64) == 16, "UNICODE_STRING size on x64");
static_assert(offsetof(UnicodeString64, Buffer) == 8, "UNICODE_STRING Buffer offset on x64");

struct RtlUserProcessParametersPrefix {
    uint8_t         reserved[0x70];
    UnicodeString64 CommandLine;
};
static_assert(offsetof(RtlUserProcessParametersPrefix, CommandLine) == 0x70,
              "RTL_USER_PROCESS_PARAMETERS CommandLine offset");

struct PebPrefix {
    uint8_t                         reserved[0x20];
    RtlUserProcessParametersPrefix* ProcessParameters;
};
static_assert(offsetof(PebPrefix, ProcessParameters) == 0x20,
              "PEB ProcessParameters offset");

PebPrefix* currentPeb() noexcept {
    return reinterpret_cast<PebPrefix*>(__readgsqword(0x60));
}

struct CmdLineHookState {
    std::mutex mutex;
    std::atomic<wchar_t*> activeWide{nullptr};
    std::atomic<char*>    activeAnsi{nullptr};
    std::vector<std::unique_ptr<wchar_t[]>> ownedWide;
    std::vector<std::unique_ptr<char[]>>    ownedAnsi;
};

// Intentionally leaked so returned command-line buffers and the mutex stay valid through process exit.
CmdLineHookState& hookState() {
    static auto* state = new CmdLineHookState();
    return *state;
}

std::optional<std::string> wideToAnsi(std::wstring_view wide) {
    if (wide.empty())
        return std::string();
    if (wide.size() > static_cast<size_t>((std::numeric_limits<int>::max)()))
        return std::nullopt;
    const int srcLen = static_cast<int>(wide.size());
    const int len = WideCharToMultiByte(CP_ACP, 0, wide.data(), srcLen, nullptr, 0, nullptr, nullptr);
    if (len <= 0)
        return std::nullopt;
    std::string ansi(static_cast<size_t>(len), '\0');
    if (WideCharToMultiByte(CP_ACP, 0, wide.data(), srcLen, ansi.data(), len, nullptr, nullptr) != len)
        return std::nullopt;
    return ansi;
}

LPWSTR WINAPI hookGetCommandLineW() {
    auto& st = hookState();
    if (wchar_t* p = st.activeWide.load(std::memory_order_acquire))
        return p;
    return ::GetCommandLineW();
}

LPSTR WINAPI hookGetCommandLineA() {
    auto& st = hookState();
    if (char* p = st.activeAnsi.load(std::memory_order_acquire))
        return p;
    return ::GetCommandLineA();
}

} // namespace

bool installCommandLineHook(void* imageBase,
                            uint32_t sizeOfImage,
                            const ParsedImage& img,
                            const std::string& commandLineUtf8,
                            CommandLineHook& out) {
    out.patched.clear();
    out.pebPatched = false;
    out.origPebLen = 0;
    out.origPebMaxLen = 0;
    out.origPebBuf = nullptr;
    out.active = false;

    if (!imageBase || sizeOfImage == 0)
        return false;

    auto wideOpt = utf8ToWide(commandLineUtf8);
    if (!wideOpt)
        return false;
    auto ansiOpt = wideToAnsi(*wideOpt);
    if (!ansiOpt)
        return false;

    auto wideBuf = std::make_unique<wchar_t[]>(wideOpt->size() + 1);
    std::memcpy(wideBuf.get(), wideOpt->c_str(), (wideOpt->size() + 1) * sizeof(wchar_t));
    wchar_t* const activeWidePtr = wideBuf.get();

    auto ansiBuf = std::make_unique<char[]>(ansiOpt->size() + 1);
    std::memcpy(ansiBuf.get(), ansiOpt->c_str(), ansiOpt->size() + 1);
    char* const activeAnsiPtr = ansiBuf.get();

    auto* base = static_cast<uint8_t*>(imageBase);
    const auto slots = findCommandLineIatSlots(base, sizeOfImage, img);

    auto& st = hookState();
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.ownedWide.push_back(std::move(wideBuf));
        st.ownedAnsi.push_back(std::move(ansiBuf));
        st.activeWide.store(activeWidePtr, std::memory_order_release);
        st.activeAnsi.store(activeAnsiPtr, std::memory_order_release);
    }

    const uint64_t wideHookAddr = reinterpret_cast<uint64_t>(&hookGetCommandLineW);
    const uint64_t ansiHookAddr = reinterpret_cast<uint64_t>(&hookGetCommandLineA);

    for (const auto& s : slots) {
        auto* slot = reinterpret_cast<uint64_t*>(base + s.rva);
        DWORD oldProt = 0;
        if (!VirtualProtect(slot, sizeof(uint64_t), PAGE_READWRITE, &oldProt)) {
            out.active = true;
            removeCommandLineHook(out);
            return false;
        }
        const uint64_t original = *slot;
        *slot = s.isWide ? wideHookAddr : ansiHookAddr;
        DWORD dummy = 0;
        VirtualProtect(slot, sizeof(uint64_t), oldProt, &dummy);
        out.patched.push_back(PatchedCmdLineSlot{slot, original});
    }

    {
        std::lock_guard<std::mutex> lock(st.mutex);
        PebPrefix* peb = currentPeb();
        constexpr size_t kMaxWideChars = (0xFFFEu / sizeof(wchar_t)) - 1u;
        if (peb && peb->ProcessParameters && wideOpt->size() <= kMaxWideChars) {
            UnicodeString64& cmd = peb->ProcessParameters->CommandLine;
            out.origPebLen = cmd.Length;
            out.origPebMaxLen = cmd.MaximumLength;
            out.origPebBuf = cmd.Buffer;
            out.pebPatched = true;
            cmd.Length = static_cast<uint16_t>(wideOpt->size() * sizeof(wchar_t));
            cmd.MaximumLength = static_cast<uint16_t>((wideOpt->size() + 1) * sizeof(wchar_t));
            cmd.Buffer = activeWidePtr;
        }
    }

    out.active = true;
    return true;
}

void removeCommandLineHook(CommandLineHook& hook) {
    if (!hook.active)
        return;

    auto& st = hookState();
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        if (hook.pebPatched) {
            if (PebPrefix* peb = currentPeb(); peb && peb->ProcessParameters) {
                UnicodeString64& cmd = peb->ProcessParameters->CommandLine;
                cmd.Length = hook.origPebLen;
                cmd.MaximumLength = hook.origPebMaxLen;
                cmd.Buffer = hook.origPebBuf;
            }
        }
        st.activeWide.store(nullptr, std::memory_order_release);
        st.activeAnsi.store(nullptr, std::memory_order_release);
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
    hook.pebPatched = false;
    hook.origPebLen = 0;
    hook.origPebMaxLen = 0;
    hook.origPebBuf = nullptr;
    hook.active = false;
}

#endif // _WIN32

} // namespace ol::mapper
