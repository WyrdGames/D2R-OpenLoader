/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_MEMMAP_H
#define OL_PARITY_MEMMAP_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ol::parity {

enum class ModuleRole { Core, Image, TlsHost, Worker, Host, System };

enum class Space { Null, Image, Arena, Core, Alloc, Host, TlsHost, Worker, System, Heap, Other };

const char* roleName(ModuleRole role);
const char* spaceName(Space space);

// "R", "RW", "RX", "RWX", "WC", "NA" and so on from a Win32 PAGE_* value; guard and nocache bits suffix "+G"/"+NC".
std::string protectName(uint32_t protect);

struct ModuleInfo {
    std::string name;
    ModuleRole role{ModuleRole::System};
    uint64_t base{0};
    uint64_t size{0};
};

// A private executable region outside every module and outside the image.
struct ExecRegion {
    uint64_t base{0};
    uint64_t size{0};
    uint32_t protect{0};
    uint64_t allocBase{0};
};

// Read from the loaded core's export directory (headers only); rva is relative to the core base.
struct CoreExport {
    uint32_t ord{0};
    uint32_t rva{0};
};

struct MemMap {
    uint64_t imageBase{0};
    uint64_t imageSize{0};
    std::vector<ModuleInfo> modules;
    std::vector<ExecRegion> execRegions;
    std::vector<CoreExport> coreExports;
};

struct AddrRef {
    Space space{Space::Null};
    uint64_t offset{0};  // rva in a module or the image; offset in the arena or an exec region
    int32_t ord{-1};     // core export ordinal when addr equals its address exactly
    int32_t index{-1};   // modules[] index, or execRegions[] index for Alloc
};

#ifdef _WIN32
// imageBase may be null (core-only mode). core is the HMODULE serving the core DLL name.
MemMap capture(const void* imageBase, size_t imageSize, HMODULE core);
#endif

// One memmap.json phase object, PROTOCOL.md "memmap.json".
std::string toJson(const MemMap& map, const char* phase);

// Never dereferences addr; outside the map it asks VirtualQuery: committed private non-exec is Heap, exec is Alloc.
AddrRef classify(const MemMap& map, uint64_t addr);

} // namespace ol::parity

#endif
