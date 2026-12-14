/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_EXIT_HOOK_H
#define OL_MAPPER_EXIT_HOOK_H

#include "ol_mapper/pe_defs.h"
#include <cstdint>
#include <vector>

namespace ol::mapper {

bool isExitProcessImport(const char* dllName, const char* funcName) noexcept;

std::vector<uint32_t> findExitProcessIatSlotRvas(const uint8_t* imageBase,
                                                 uint32_t sizeOfImage,
                                                 const ParsedImage& img);

#ifdef _WIN32
using BeforeExitFn = int (*)(uint32_t exitCode, void* context);

struct ExitHookSlot {
    uint64_t* slot;
    uint64_t  original;
};

struct ExitProcessHook {
    std::vector<ExitHookSlot> patched;
    bool active{false};
};

bool installExitProcessHook(void* imageBase,
                            uint32_t sizeOfImage,
                            const ParsedImage& img,
                            BeforeExitFn onBeforeExit,
                            void* context,
                            ExitProcessHook& out);

void removeExitProcessHook(ExitProcessHook& hook);
#endif

} // namespace ol::mapper

#endif
