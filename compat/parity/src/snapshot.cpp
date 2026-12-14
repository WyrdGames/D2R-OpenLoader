/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/snapshot.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <system_error>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ol::parity {

namespace {

constexpr uint64_t kFnvOffset = 0xcbf29ce484222325ull;
constexpr uint64_t kFnvPrime = 0x100000001b3ull;

constexpr uint32_t kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
constexpr uint32_t kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
constexpr uint32_t kExecutable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

// Page protections are stored per page; 0 means not committed.
bool readable(uint32_t prot) { return (prot & kReadable) != 0 && (prot & PAGE_GUARD) == 0; }
bool writable(uint32_t prot) { return (prot & kWritable) != 0 && (prot & PAGE_GUARD) == 0; }
bool executable(uint32_t prot) { return (prot & kExecutable) != 0; }

// Copy-on-write image pages materialize from WRITECOPY to READWRITE on first write on Windows
// without any VirtualProtect call; treat them as equivalent access permissions in diff/restore.
uint32_t canonicalProtect(uint32_t prot) {
    const uint32_t base = prot & 0xffu;
    const uint32_t mods = prot & ~0xffu;
    if (base == PAGE_WRITECOPY) return PAGE_READWRITE | mods;
    if (base == PAGE_EXECUTE_WRITECOPY) return PAGE_EXECUTE_READWRITE | mods;
    return prot;
}

[[noreturn]] void throwLastError(const char* what) {
    throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), what);
}

struct RegionData {
    uint8_t* base{nullptr};
    size_t size{0};
    std::vector<uint32_t> prot;
    std::vector<uint8_t> bytes;  // zero where the page was not readable

    size_t pageLen(size_t page) const { return std::min(kPageSize, size - page * kPageSize); }
};

// One VirtualQuery per allocation run, not per page.
std::vector<uint32_t> queryProtections(uint8_t* base, size_t size) {
    std::vector<uint32_t> prot((size + kPageSize - 1) / kPageSize, 0);
    size_t off = 0;
    while (off < size) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(base + off, &mbi, sizeof mbi) == 0) throwLastError("VirtualQuery");
        const auto runEnd = static_cast<size_t>(static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize - base);
        const size_t end = std::min(runEnd, size);
        const uint32_t p = mbi.State == MEM_COMMIT ? mbi.Protect : 0;
        for (size_t page = off / kPageSize; page * kPageSize < end; ++page) prot[page] = p;
        off = end;
    }
    return prot;
}

const RegionData& matching(const std::vector<RegionData>& regions, size_t i, const RegionData& other) {
    if (i >= regions.size() || regions[i].base != other.base || regions[i].size != other.size)
        throw std::invalid_argument("snapshots cover different regions");
    return regions[i];
}

bool excluded(const PageSet* exclude, const uint8_t* page) {
    return exclude != nullptr && exclude->count(reinterpret_cast<uintptr_t>(page)) != 0;
}

class RunBuilder {
public:
    RunBuilder(const RegionData& a, const RegionData& b, std::vector<WriteRun>& out) : a_(a), b_(b), out_(out) {}
    ~RunBuilder() { flush(); }

    void changed(size_t pos) {
        if (open_ && pos - end_ < kCoalesceGap) {
            end_ = pos + 1;
            return;
        }
        flush();
        open_ = true;
        start_ = pos;
        end_ = pos + 1;
    }

    void flush() {
        if (!open_) return;
        open_ = false;
        WriteRun run;
        run.addr = a_.base + start_;
        run.len = end_ - start_;
        run.pages = static_cast<uint32_t>((end_ - 1) / kPageSize - start_ / kPageSize + 1);
        if (run.len > kBulkThreshold) {
            run.bulk = true;
            run.fnvNew = fnv1a64(b_.bytes.data() + start_, run.len);
        } else {
            run.oldBytes.assign(a_.bytes.begin() + start_, a_.bytes.begin() + end_);
            run.newBytes.assign(b_.bytes.begin() + start_, b_.bytes.begin() + end_);
            run.fnvNew = fnv1a64(run.newBytes.data(), run.len);
        }
        out_.push_back(std::move(run));
    }

private:
    const RegionData& a_;
    const RegionData& b_;
    std::vector<WriteRun>& out_;
    bool open_{false};
    size_t start_{0};
    size_t end_{0};
};

void diffBytes(const RegionData& a, const RegionData& b, size_t off, size_t len, RunBuilder& runs) {
    const uint8_t* pa = a.bytes.data() + off;
    const uint8_t* pb = b.bytes.data() + off;
    if (std::memcmp(pa, pb, len) == 0) return;
    size_t i = 0;
    for (; i + 8 <= len; i += 8) {
        uint64_t wa, wb;
        std::memcpy(&wa, pa + i, 8);
        std::memcpy(&wb, pb + i, 8);
        if (wa == wb) continue;
        for (size_t j = i; j < i + 8; ++j)
            if (pa[j] != pb[j]) runs.changed(off + j);
    }
    for (; i < len; ++i)
        if (pa[i] != pb[i]) runs.changed(off + i);
}

} // namespace

uint64_t fnv1a64(const uint8_t* data, size_t len) {
    uint64_t h = kFnvOffset;
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= kFnvPrime;
    }
    return h;
}

struct Snapshot::Impl {
    std::vector<RegionData> regions;
};

Snapshot::Snapshot() : impl_(std::make_unique<Impl>()) {}
Snapshot::Snapshot(Snapshot&&) noexcept = default;
Snapshot& Snapshot::operator=(Snapshot&&) noexcept = default;
Snapshot::~Snapshot() = default;

Snapshot Snapshot::capture(std::span<const Region> regions) {
    Snapshot snap;
    snap.impl_->regions.reserve(regions.size());
    for (const Region& r : regions) {
        if (reinterpret_cast<uintptr_t>(r.base) % kPageSize != 0 || r.size == 0)
            throw std::invalid_argument("snapshot region must be page-aligned and non-empty");
        RegionData d;
        d.base = r.base;
        d.size = r.size;
        d.prot = queryProtections(r.base, r.size);
        d.bytes.assign(r.size, 0);
        for (size_t page = 0; page < d.prot.size(); ++page)
            if (readable(d.prot[page]))
                std::memcpy(d.bytes.data() + page * kPageSize, r.base + page * kPageSize, d.pageLen(page));
        snap.impl_->regions.push_back(std::move(d));
    }
    return snap;
}

void Snapshot::diff(const Snapshot& after, std::vector<WriteRun>& writes, std::vector<ProtectChange>& protects,
                    const PageSet* exclude) const {
    writes.clear();
    protects.clear();
    if (after.impl_->regions.size() != impl_->regions.size())
        throw std::invalid_argument("snapshots cover different regions");
    for (size_t r = 0; r < impl_->regions.size(); ++r) {
        const RegionData& a = impl_->regions[r];
        const RegionData& b = matching(after.impl_->regions, r, a);
        RunBuilder runs(a, b, writes);
        bool protOpen = false;
        for (size_t page = 0; page < a.prot.size(); ++page) {
            uint8_t* addr = a.base + page * kPageSize;
            const size_t len = a.pageLen(page);
            if (excluded(exclude, addr)) {
                runs.flush();
                protOpen = false;
                continue;
            }
            const uint32_t pa = canonicalProtect(a.prot[page]);
            const uint32_t pb = canonicalProtect(b.prot[page]);
            if (pa == pb) {
                protOpen = false;
            } else if (protOpen && protects.back().oldProtect == pa &&
                       protects.back().newProtect == pb) {
                protects.back().size += len;
            } else {
                protects.push_back({addr, len, pa, pb});
                protOpen = true;
            }
            if (!readable(a.prot[page]) || !readable(b.prot[page])) {
                runs.flush();
                continue;
            }
            diffBytes(a, b, page * kPageSize, len, runs);
        }
    }
    std::sort(writes.begin(), writes.end(), [](const WriteRun& x, const WriteRun& y) { return x.addr < y.addr; });
    std::sort(protects.begin(), protects.end(),
              [](const ProtectChange& x, const ProtectChange& y) { return x.base < y.base; });
}

size_t Snapshot::restore(const PageSet* exclude) const {
    size_t copied = 0;
    for (const RegionData& d : impl_->regions) {
        const std::vector<uint32_t> live = queryProtections(d.base, d.size);
        for (size_t page = 0; page < d.prot.size(); ++page) {
            uint8_t* addr = d.base + page * kPageSize;
            const size_t len = d.pageLen(page);
            const uint32_t saved = d.prot[page];
            uint32_t cur = live[page];
            if (excluded(exclude, addr)) continue;
            if (saved == 0) {
                if (cur != 0 && !VirtualFree(addr, len, MEM_DECOMMIT)) throwLastError("VirtualFree");
                continue;
            }
            if (cur == 0) {
                if (VirtualAlloc(addr, len, MEM_COMMIT, PAGE_READWRITE) == nullptr) throwLastError("VirtualAlloc");
                cur = PAGE_READWRITE;
            }
            const uint8_t* want = d.bytes.data() + page * kPageSize;
            if (readable(saved) && (!readable(cur) || std::memcmp(addr, want, len) != 0)) {
                if (!writable(cur)) {
                    const DWORD tmp = executable(saved) ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
                    DWORD old = 0;
                    if (!VirtualProtect(addr, len, tmp, &old)) throwLastError("VirtualProtect");
                    cur = tmp;
                }
                if (std::memcmp(addr, want, len) != 0) {
                    std::memcpy(addr, want, len);
                    ++copied;
                    if (executable(saved)) FlushInstructionCache(GetCurrentProcess(), addr, len);
                }
            }
            if (canonicalProtect(cur) != canonicalProtect(saved)) {
                DWORD old = 0;
                if (!VirtualProtect(addr, len, saved, &old)) throwLastError("VirtualProtect");
            }
        }
    }
    return copied;
}

void Snapshot::pageHashes(std::vector<uint64_t>& out) const {
    out.clear();
    for (const RegionData& d : impl_->regions)
        for (size_t page = 0; page < d.prot.size(); ++page)
            out.push_back(readable(d.prot[page]) ? fnv1a64(d.bytes.data() + page * kPageSize, d.pageLen(page))
                                                 : kFnvOffset);
}

PageSet volatilePages(const Snapshot& a, const Snapshot& b) {
    std::vector<WriteRun> writes;
    std::vector<ProtectChange> protects;
    a.diff(b, writes, protects, nullptr);
    PageSet pages;
    auto addRange = [&](const uint8_t* lo, size_t len) {
        const uintptr_t first = reinterpret_cast<uintptr_t>(lo) & ~(uintptr_t{kPageSize} - 1);
        for (uintptr_t p = first; p < reinterpret_cast<uintptr_t>(lo) + len; p += kPageSize) pages.insert(p);
    };
    for (const WriteRun& w : writes) addRange(w.addr, w.len);
    for (const ProtectChange& c : protects) addRange(c.base, c.size);
    return pages;
}

} // namespace ol::parity
