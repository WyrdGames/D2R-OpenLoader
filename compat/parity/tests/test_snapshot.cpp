/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include "ol_parity/memmap.h"
#include "ol_parity/protocol.h"
#include "ol_parity/snapshot.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace ol::parity;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

struct Block {
    uint8_t* p;
    size_t size;
    explicit Block(size_t n, DWORD prot = PAGE_READWRITE)
        : p(static_cast<uint8_t*>(VirtualAlloc(nullptr, n, MEM_RESERVE | MEM_COMMIT, prot))), size(n) {}
    ~Block() { VirtualFree(p, 0, MEM_RELEASE); }
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    Region region() const { return {p, size}; }
};

DWORD protectOf(const void* p) {
    MEMORY_BASIC_INFORMATION mbi{};
    VirtualQuery(p, &mbi, sizeof mbi);
    return mbi.Protect;
}

void testFnv() {
    CHECK(fnv1a64(nullptr, 0) == 0xcbf29ce484222325ull);
    const uint8_t a = 'a';
    CHECK(fnv1a64(&a, 1) == 0xaf63dc4c8601ec8cull);
    const char* foobar = "foobar";
    CHECK(fnv1a64(reinterpret_cast<const uint8_t*>(foobar), 6) == 0x85944171f73967e8ull);
}

void testOneByteWriteAndProtectFlip() {
    Block b(4 * kPageSize);
    for (size_t i = 0; i < b.size; ++i) b.p[i] = static_cast<uint8_t>(i * 7);
    const Region r = b.region();
    const Snapshot before = Snapshot::capture({&r, 1});

    b.p[kPageSize + 5] ^= 0xff;
    DWORD old = 0;
    CHECK(VirtualProtect(b.p + 2 * kPageSize, kPageSize, PAGE_EXECUTE_READ, &old));
    const Snapshot after = Snapshot::capture({&r, 1});

    std::vector<WriteRun> writes;
    std::vector<ProtectChange> protects;
    before.diff(after, writes, protects, nullptr);
    CHECK(writes.size() == 1);
    if (writes.size() == 1) {
        CHECK(writes[0].addr == b.p + kPageSize + 5);
        CHECK(writes[0].len == 1);
        CHECK(!writes[0].bulk);
        CHECK(writes[0].pages == 1);
        CHECK(writes[0].oldBytes.size() == 1 && writes[0].newBytes.size() == 1);
        CHECK(static_cast<uint8_t>(writes[0].oldBytes[0] ^ writes[0].newBytes[0]) == 0xff);
    }
    CHECK(protects.size() == 1);
    if (protects.size() == 1) {
        CHECK(protects[0].base == b.p + 2 * kPageSize);
        CHECK(protects[0].size == kPageSize);
        CHECK(protects[0].oldProtect == PAGE_READWRITE);
        CHECK(protects[0].newProtect == PAGE_EXECUTE_READ);
    }

    std::vector<uint64_t> h1, h2;
    before.pageHashes(h1);
    after.pageHashes(h2);
    CHECK(h1.size() == 4 && h2.size() == 4);
    if (h1.size() == 4 && h2.size() == 4) {
        CHECK(h1[0] == h2[0] && h1[1] != h2[1] && h1[2] == h2[2] && h1[3] == h2[3]);
        CHECK(h1[0] == fnv1a64(b.p, kPageSize));
    }

    const PageSet vol = volatilePages(before, after);
    CHECK(vol.size() == 2);
    CHECK(vol.count(reinterpret_cast<uintptr_t>(b.p + kPageSize)) == 1);
    CHECK(vol.count(reinterpret_cast<uintptr_t>(b.p + 2 * kPageSize)) == 1);

    // Make the written page read-only too, so restore has to lift protection to copy back.
    CHECK(VirtualProtect(b.p + kPageSize, kPageSize, PAGE_READONLY, &old));
    CHECK(before.restore(nullptr) == 1);
    CHECK(protectOf(b.p + kPageSize) == PAGE_READWRITE);
    CHECK(protectOf(b.p + 2 * kPageSize) == PAGE_READWRITE);
    CHECK(b.p[kPageSize + 5] == static_cast<uint8_t>((kPageSize + 5) * 7));

    const Snapshot restored = Snapshot::capture({&r, 1});
    before.diff(restored, writes, protects, nullptr);
    CHECK(writes.empty());
    CHECK(protects.empty());
    CHECK(before.restore(nullptr) == 0);
}

void testCoalesceBulkAndExclude() {
    Block b(8 * kPageSize);
    std::memset(b.p, 0, b.size);
    const Region r = b.region();
    const Snapshot before = Snapshot::capture({&r, 1});

    b.p[10] = 1;
    b.p[17] = 1;  // gap of 6: merges with 10
    b.p[40] = 1;
    b.p[48] = 1;  // gap of 7: merges with 40
    b.p[100] = 1;
    b.p[109] = 1;  // gap of 8: separate
    b.p[kPageSize - 2] = 1;
    b.p[kPageSize + 1] = 1;  // run across a page boundary
    std::memset(b.p + 3 * kPageSize, 0xaa, kPageSize + 1);  // bulk: 4097 bytes over 2 pages
    b.p[6 * kPageSize + 3] = 1;  // excluded page

    const Snapshot after = Snapshot::capture({&r, 1});
    PageSet exclude{reinterpret_cast<uintptr_t>(b.p + 6 * kPageSize)};
    std::vector<WriteRun> w;
    std::vector<ProtectChange> pc;
    before.diff(after, w, pc, &exclude);
    CHECK(pc.empty());
    CHECK(w.size() == 6);
    if (w.size() == 6) {
        CHECK(w[0].addr == b.p + 10 && w[0].len == 8);
        CHECK(w[1].addr == b.p + 40 && w[1].len == 9);
        CHECK(w[2].addr == b.p + 100 && w[2].len == 1);
        CHECK(w[3].addr == b.p + 109 && w[3].len == 1);
        CHECK(w[4].addr == b.p + kPageSize - 2 && w[4].len == 4 && w[4].pages == 2);
        CHECK(w[5].addr == b.p + 3 * kPageSize && w[5].len == kPageSize + 1);
        CHECK(w[5].bulk && w[5].oldBytes.empty() && w[5].newBytes.empty() && w[5].pages == 2);
        CHECK(w[5].fnvNew == fnv1a64(b.p + 3 * kPageSize, kPageSize + 1));
    }

    CHECK(before.restore(&exclude) == 4);
    CHECK(b.p[6 * kPageSize + 3] == 1);
    CHECK(b.p[3 * kPageSize] == 0 && b.p[10] == 0);
}

void testUnreadablePage() {
    Block b(2 * kPageSize);
    std::memset(b.p, 0x11, b.size);
    DWORD old = 0;
    CHECK(VirtualProtect(b.p + kPageSize, kPageSize, PAGE_NOACCESS, &old));
    const Region r = b.region();
    const Snapshot before = Snapshot::capture({&r, 1});
    CHECK(VirtualProtect(b.p + kPageSize, kPageSize, PAGE_READWRITE, &old));
    b.p[kPageSize] = 0x22;
    const Snapshot after = Snapshot::capture({&r, 1});
    std::vector<WriteRun> w;
    std::vector<ProtectChange> pc;
    before.diff(after, w, pc, nullptr);
    CHECK(w.empty());
    CHECK(pc.size() == 1 && pc[0].oldProtect == PAGE_NOACCESS && pc[0].newProtect == PAGE_READWRITE);
    std::vector<uint64_t> h;
    before.pageHashes(h);
    CHECK(h.size() == 2 && h[1] == fnv1a64(nullptr, 0));
    CHECK(before.restore(nullptr) == 0);
    CHECK(protectOf(b.p + kPageSize) == PAGE_NOACCESS);
}

void testProtectAndSpaceNames() {
    CHECK(protectName(PAGE_NOACCESS) == "NA");
    CHECK(protectName(PAGE_READONLY) == "R");
    CHECK(protectName(PAGE_READWRITE) == "RW");
    CHECK(protectName(PAGE_WRITECOPY) == "WC");
    CHECK(protectName(PAGE_EXECUTE) == "X");
    CHECK(protectName(PAGE_EXECUTE_READ) == "RX");
    CHECK(protectName(PAGE_EXECUTE_READWRITE) == "RWX");
    CHECK(protectName(PAGE_EXECUTE_WRITECOPY) == "WCX");
    CHECK(protectName(PAGE_READWRITE | PAGE_GUARD) == "RW+G");
    CHECK(protectName(PAGE_READWRITE | PAGE_GUARD | PAGE_NOCACHE) == "RW+G+NC");
    CHECK(std::string(spaceName(Space::TlsHost)) == "tlshost");
    CHECK(std::string(spaceName(Space::Alloc)) == "alloc");
    CHECK(std::string(roleName(ModuleRole::Core)) == "core");
    CHECK(std::string(roleName(ModuleRole::Worker)) == "worker");
}

void testMemMap() {
    Block image(16 * kPageSize);
    Block stub(kPageSize, PAGE_EXECUTE_READWRITE);
    const HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    const MemMap map = capture(image.p, image.size, k32);

    CHECK(map.imageBase == reinterpret_cast<uint64_t>(image.p) && map.imageSize == image.size);
    int cores = 0, workers = 0, systems = 0;
    for (const ModuleInfo& m : map.modules) {
        cores += m.role == ModuleRole::Core;
        workers += m.role == ModuleRole::Worker;
        systems += m.role == ModuleRole::System;
    }
    CHECK(cores == 1 && workers == 1 && systems >= 1);

    bool stubListed = false;
    for (const ExecRegion& e : map.execRegions) {
        if (e.base == reinterpret_cast<uint64_t>(stub.p)) stubListed = e.protect == PAGE_EXECUTE_READWRITE;
        CHECK(!(e.base < map.imageBase + map.imageSize && map.imageBase < e.base + e.size));
    }
    CHECK(stubListed);

    CHECK(!map.coreExports.empty());
    const auto k32base = reinterpret_cast<uint64_t>(k32);
    int resolved = 0;
    for (const CoreExport& e : map.coreExports) {
        const auto viaOrd = reinterpret_cast<uint64_t>(GetProcAddress(k32, MAKEINTRESOURCEA(e.ord)));
        if (viaOrd == k32base + e.rva) ++resolved;
    }
    CHECK(resolved > 0);
    if (!map.coreExports.empty()) {
        const CoreExport e = map.coreExports.front();
        const AddrRef ref = classify(map, k32base + e.rva);
        CHECK(ref.space == Space::Core && ref.offset == e.rva && ref.ord == static_cast<int32_t>(e.ord));
        CHECK(ref.index >= 0 && map.modules[static_cast<size_t>(ref.index)].base == k32base);
    }

    CHECK(classify(map, 0).space == Space::Null);
    AddrRef ref = classify(map, reinterpret_cast<uint64_t>(image.p) + 0x123);
    CHECK(ref.space == Space::Image && ref.offset == 0x123);
    ref = classify(map, OLPAR_ARENA_BASE + 0x40);
    CHECK(ref.space == Space::Arena && ref.offset == 0x40);
    ref = classify(map, reinterpret_cast<uint64_t>(stub.p) + 0x10);
    CHECK(ref.space == Space::Alloc && ref.offset == 0x10 && ref.ord == -1);
    CHECK(ref.index >= 0 && map.execRegions[static_cast<size_t>(ref.index)].base == reinterpret_cast<uint64_t>(stub.p));
    ref = classify(map, reinterpret_cast<uint64_t>(&g_failures));
    CHECK(ref.space == Space::Worker);
    CHECK(classify(map, 0x10).space == Space::Other);

    const std::string json = toJson(map, "prepare");
    CHECK(json.rfind("{\"phase\":\"prepare\",\"image\":{\"base\":\"0x", 0) == 0);
    CHECK(json.find("\"role\":\"core\"") != std::string::npos);
    CHECK(json.find("\"protect\":\"RWX\"") != std::string::npos);
    CHECK(json.find("\"core_exports\":[{\"ord\":") != std::string::npos);
    if (std::getenv("OL_PARITY_PRINT_MEMMAP")) std::puts(json.c_str());

    const MemMap coreOnly = capture(nullptr, 0, nullptr);
    CHECK(coreOnly.coreExports.empty());
    CHECK(toJson(coreOnly, "load").rfind("{\"phase\":\"load\",\"image\":null,", 0) == 0);
}

void testCopyOnWriteEquivalence() {
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(2 * kPageSize), nullptr);
    CHECK(mapping != nullptr);
    if (!mapping) return;
    auto* view = static_cast<uint8_t*>(MapViewOfFile(mapping, FILE_MAP_COPY, 0, 0, 2 * kPageSize));
    CHECK(view != nullptr);
    if (!view) {
        CloseHandle(mapping);
        return;
    }

    const Region r{view, 2 * kPageSize};
    const Snapshot before = Snapshot::capture({&r, 1});
    view[17] = 0x5A;
    const Snapshot after = Snapshot::capture({&r, 1});

    std::vector<WriteRun> writes;
    std::vector<ProtectChange> protects;
    before.diff(after, writes, protects, nullptr);
    CHECK(writes.size() == 1);
    CHECK(protects.empty());

    CHECK(before.restore(nullptr) == 1);
    CHECK(view[17] == 0);
    const Snapshot restored = Snapshot::capture({&r, 1});
    before.diff(restored, writes, protects, nullptr);
    CHECK(writes.empty());
    CHECK(protects.empty());

    UnmapViewOfFile(view);
    CloseHandle(mapping);
}

void timeArena() {
    constexpr size_t kSize = 64ull << 20;
    Block b(kSize);
    for (size_t i = 0; i < kSize; i += kPageSize) b.p[i] = static_cast<uint8_t>(i >> 12);
    const Region r = b.region();
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    const Snapshot before = Snapshot::capture({&r, 1});
    const auto t1 = Clock::now();
    for (size_t i = 0; i < kSize; i += 97 * kPageSize) b.p[i + 13] ^= 0x5a;
    const Snapshot after = Snapshot::capture({&r, 1});
    const auto t2 = Clock::now();
    std::vector<WriteRun> w;
    std::vector<ProtectChange> pc;
    before.diff(after, w, pc, nullptr);
    const auto t3 = Clock::now();
    const size_t copied = before.restore(nullptr);
    const auto t4 = Clock::now();
    const size_t touched = (kSize + 97 * kPageSize - 1) / (97 * kPageSize);
    CHECK(w.size() == touched);
    CHECK(copied == touched);
    auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
    std::printf("TIMING 64 MiB: capture %.1f ms, diff %.1f ms (%zu runs), restore %.1f ms (%zu pages)\n",
                ms(t1 - t0), ms(t3 - t2), w.size(), ms(t4 - t3), copied);
}

} // namespace

int main() {
    testFnv();
    testOneByteWriteAndProtectFlip();
    testCoalesceBulkAndExclude();
    testUnreadablePage();
    testCopyOnWriteEquivalence();
    testProtectAndSpaceNames();
    testMemMap();
    timeArena();
    if (g_failures != 0) {
        std::printf("%d check(s) failed\n", g_failures);
        return 1;
    }
    std::puts("OK test_snapshot");
    return 0;
}
