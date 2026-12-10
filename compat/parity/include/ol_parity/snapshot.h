/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_PARITY_SNAPSHOT_H
#define OL_PARITY_SNAPSHOT_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <vector>

namespace ol::parity {

inline constexpr size_t kPageSize = 4096;
inline constexpr size_t kCoalesceGap = 8;
inline constexpr size_t kBulkThreshold = 4096;

struct Region {
    uint8_t* base;
    size_t size;
};

// A changed run; gaps under kCoalesceGap merge. Runs longer than kBulkThreshold are bulk: no bytes, page count and FNV only.
struct WriteRun {
    uint8_t* addr{nullptr};
    size_t len{0};
    bool bulk{false};
    std::vector<uint8_t> oldBytes;
    std::vector<uint8_t> newBytes;
    uint32_t pages{0};
    uint64_t fnvNew{0};
};

// Win32 PAGE_* values.
struct ProtectChange {
    uint8_t* base{nullptr};
    size_t size{0};
    uint32_t oldProtect{0};
    uint32_t newProtect{0};
};

// Page-aligned addresses.
using PageSet = std::set<uintptr_t>;

uint64_t fnv1a64(const uint8_t* data, size_t len);

class Snapshot {
public:
    Snapshot();
    Snapshot(Snapshot&&) noexcept;
    Snapshot& operator=(Snapshot&&) noexcept;
    ~Snapshot();

    static Snapshot capture(std::span<const Region> regions);

    // Changes from *this to after; runs are in ascending address order, protections compare per page.
    void diff(const Snapshot& after, std::vector<WriteRun>& writes, std::vector<ProtectChange>& protects,
              const PageSet* exclude) const;

    // Copies differing pages back into live memory and resets changed protections; returns pages copied.
    size_t restore(const PageSet* exclude) const;

    // FNV-1a-64 per 4 KiB page over every region, in region then address order.
    void pageHashes(std::vector<uint64_t>& out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

PageSet volatilePages(const Snapshot& a, const Snapshot& b);

} // namespace ol::parity

#endif
