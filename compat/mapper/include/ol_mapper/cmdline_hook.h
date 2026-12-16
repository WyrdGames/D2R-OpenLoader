/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_CMDLINE_HOOK_H
#define OL_MAPPER_CMDLINE_HOOK_H

#include "ol_mapper/pe_defs.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ol::mapper {

// Quotes one argument per Win32 CommandLineToArgvW / MSVC CRT rules (portable).
std::string quoteWin32Arg(std::string_view arg);

// Synthesizes "<imagePath>" [-mod <modName>] [gameArgs...] in UTF-8, omitting duplicate -mod.
std::string formatGameCommandLine(const std::string& imagePathUtf8,
                                  const std::string& modNameUtf8,
                                  const std::vector<std::string>& gameArgsUtf8);

// Matches GetCommandLineW/A from kernel32, kernelbase, d2rcore, openloadercompatcore, or processenvironment api-set.
bool isCommandLineImport(const char* dllName, const char* funcName, bool& isWide) noexcept;

struct CommandLineIatSlot {
    uint32_t rva{};
    bool     isWide{false};
};

// Bounds-checked scan of both regular Import Directory and Delay-Load Import Directory.
std::vector<CommandLineIatSlot> findCommandLineIatSlots(const uint8_t* imageBase,
                                                        uint32_t sizeOfImage,
                                                        const ParsedImage& img);

#ifdef _WIN32

struct PatchedCmdLineSlot {
    uint64_t* slot{nullptr};
    uint64_t  original{0};
};

struct CommandLineHook {
    std::vector<PatchedCmdLineSlot> patched;
    bool     pebPatched{false};
    uint16_t origPebLen{0};
    uint16_t origPebMaxLen{0};
    wchar_t* origPebBuf{nullptr};
    bool     active{false};
};

// Installs IAT hooks for GetCommandLineW/A and swaps PEB CommandLine; returns false on invalid UTF-8 or VirtualProtect failure.
bool installCommandLineHook(void* imageBase,
                            uint32_t sizeOfImage,
                            const ParsedImage& img,
                            const std::string& commandLineUtf8,
                            CommandLineHook& out);

void removeCommandLineHook(CommandLineHook& hook);

#endif // _WIN32

} // namespace ol::mapper

#endif
