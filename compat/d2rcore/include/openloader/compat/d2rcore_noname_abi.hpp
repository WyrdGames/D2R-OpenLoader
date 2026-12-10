// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_NONAME_ABI_HPP
#define OPENLOADER_COMPAT_D2RCORE_NONAME_ABI_HPP

#include <cstdint>

// Call shapes of the NONAME exports the game calls; see docs/specs/d2rcore-compat/noname.md.
namespace ol::cr::noname_abi {

using MainInit = int32_t(int32_t a, void* b, void* c);                    // ordinal 100
using TlsArchiveOpen = void*(const char* path, bool flag);                // ordinal 133
using ArchiveLookup = void*(const char* name, bool flag);                 // ordinal 134

} // namespace ol::cr::noname_abi

#endif
