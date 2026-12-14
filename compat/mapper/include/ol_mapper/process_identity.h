/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_PROCESS_IDENTITY_H
#define OL_MAPPER_PROCESS_IDENTITY_H

#include "ol_mapper/mapper.h"
#include <cstdint>
#include <string>

namespace ol::mapper {

#ifdef _WIN32

struct IdentityResult {
    bool        ok{false};
    int         exitCode{0};
    std::string diagnostic;
};

// Points the process image base at the mapped view; needs a loader-backed MEM_IMAGE view and is idempotent.
IdentityResult alignProcessIdentity(MappedImage& mapped);

// Puts the previous image base back; freeMappedImage calls it before unmapping.
void restoreProcessIdentity(MappedImage& mapped);

// What documented APIs report about the process identity, for log lines.
struct IdentitySnapshot {
    void*    moduleHandleNull{nullptr};
    bool     match{false};
    uint32_t regionType{0};
    bool     allocationBaseMatch{false};
    uint32_t moduleFileNameNullLen{0};
    uint32_t moduleFileNameNullError{0};
    wchar_t  leaf[64]{};
};

IdentitySnapshot snapshotProcessIdentity(const void* exeBase);

#endif // _WIN32

} // namespace ol::mapper

#endif
