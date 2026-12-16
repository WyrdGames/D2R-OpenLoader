// Wine check of the host.fn.is_town_level detour on a synthetic town-level predicate (stock towns + isCustomTownLevel).

#include "host_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace olp::host;

namespace {

constexpr size_t kImageSize = 0x1000;
constexpr uint32_t kStubRva = 0x100;
constexpr int32_t kStockTowns[] = {1, 40, 75, 103, 109};
constexpr int32_t kNonTowns[] = {0, 2, 138, -1};
constexpr int32_t kCustomTown = 138;

std::vector<uint8_t> buildSyntheticTownPredicate() {
    std::vector<uint8_t> code;
    code.push_back(0x31);
    code.push_back(0xC0);
    const size_t count = std::size(kStockTowns);
    const size_t hitOffset = 2 + count * 5 + 1;
    for (size_t i = 0; i < count; ++i) {
        code.push_back(0x83);
        code.push_back(0xF9);
        code.push_back(static_cast<uint8_t>(kStockTowns[i]));
        code.push_back(0x74);
        const size_t nextRip = 2 + (i + 1) * 5;
        code.push_back(static_cast<uint8_t>(hitOffset - nextRip));
    }
    code.push_back(0xC3);
    code.push_back(0xFF);
    code.push_back(0xC0);
    code.push_back(0xC3);
    return code;
}

int g_failures = 0;
bool g_customRegistered = false;
uint32_t g_lastQueried = 0;

void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

uint8_t OL_CALL customTownLevel(uint32_t levelId) noexcept {
    g_lastQueried = levelId;
    return g_customRegistered && levelId == static_cast<uint32_t>(kCustomTown) ? 1 : 0;
}

void checkStock(int32_t (*fn)(int32_t), const char* phase) {
    for (int32_t id : kStockTowns)
        check(fn(id) == 1, std::string(phase) + ": stock town " + std::to_string(id) + " is a town");
    for (int32_t id : kNonTowns)
        if (id != kCustomTown || !g_customRegistered)
            check(fn(id) == 0, std::string(phase) + ": level " + std::to_string(id) + " is not a town");
}

olp_bindings_t* tableFor(uint8_t* base, const char* name) {
    char text[512];
    std::snprintf(text, sizeof text,
                  "schema = \"olp-bindings/1\"\n\n[image]\nkey = \"town-level-test\"\ntime_date_stamp = 0x1\n"
                  "size_of_image = 0x%zx\nimage_base = 0x%llx\n\n[[binding]]\nname = \"%s\"\nkind = \"fn\"\n"
                  "rva = 0x%x\ngroups = []\nevidence = \"test\"\n",
                  kImageSize, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(base)), name, kStubRva);
    char err[256] = {};
    olp_bindings_t* table = olp_bindings_parse(text, std::strlen(text), err, sizeof err);
    if (!table) std::printf("table parse: %s\n", err);
    return table;
}

void testUnbound(uint8_t* base, const std::vector<uint8_t>& stub) {
    olp_bindings_t* table = tableFor(base, "host.fn.not_the_town_level");
    check(table != nullptr, "unrelated table parses");
    prepareTownLevelHook(table, base, kImageSize);
    installTownLevelHook();
    uint32_t checked = 0, restored = 0;
    removeTownLevelHook();
    verifyTownLevelSite(checked, restored);
    check(checked == 0 && restored == 0, "no binding: no site is checked");
    check(std::memcmp(base + kStubRva, stub.data(), stub.size()) == 0, "no binding: bytes untouched");
    olp_bindings_free(table);
}

void testHook(uint8_t* base, const std::vector<uint8_t>& stub) {
    uint8_t* target = base + kStubRva;
    const auto fn = reinterpret_cast<int32_t (*)(int32_t)>(target);
    checkStock(fn, "unhooked");

    olp_bindings_t* table = tableFor(base, "host.fn.is_town_level");
    check(table != nullptr, "town-level table parses");
    prepareTownLevelHook(table, base, kImageSize);
    olp_bindings_free(table);

    setDriversActive(true);
    setCustomTownLevelCallback(&customTownLevel);
    installTownLevelHook();
    check(std::memcmp(target, stub.data(), stub.size()) != 0, "hook patched the prologue");

    checkStock(fn, "hooked, nothing registered");
    check(g_lastQueried == static_cast<uint32_t>(kCustomTown), "non-town 138 reached isCustomTownLevel");

    g_lastQueried = 0;
    fn(-1);
    fn(0);
    fn(70000);
    check(g_lastQueried == 0, "ids <= 0 or > 65535 never reach isCustomTownLevel");
    fn(40);
    check(g_lastQueried == 0, "a stock town never reaches isCustomTownLevel");

    g_customRegistered = true;
    check(fn(kCustomTown) == 1, "registered custom level 138 is a town");
    checkStock(fn, "hooked, 138 registered");

    setDriversActive(false);
    check(fn(kCustomTown) == 0, "inactive drivers: 138 is not a town");
    check(fn(75) == 1, "inactive drivers: stock town 75 still a town");
    setDriversActive(true);

    g_customRegistered = false;
    check(fn(kCustomTown) == 0, "unregistered custom level 138 is not a town again");

    g_customRegistered = true;
    setCustomTownLevelCallback(nullptr);
    check(fn(kCustomTown) == 0, "cleared callback: 138 is not a town");
    checkStock(fn, "hooked, callback cleared");
    g_customRegistered = false;

    removeTownLevelHook();
    setDriversActive(false);
    check(std::memcmp(target, stub.data(), stub.size()) == 0, "remove restores every byte");
    checkStock(fn, "removed");

    uint32_t checked = 0, restored = 0;
    verifyTownLevelSite(checked, restored);
    check(checked == 1 && restored == 1, "verifyTownLevelSite reports 1/1 restored");
    checked = restored = 0;
    verifyTownLevelSite(checked, restored);
    check(checked == 0 && restored == 0, "verify resets its state");
}

}  // namespace

int main() {
    auto* base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kImageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    check(base != nullptr, "executable buffer allocated");
    if (!base) return 1;
    const std::vector<uint8_t> stub = buildSyntheticTownPredicate();
    std::memset(base, 0xcc, kImageSize);
    std::memcpy(base + kStubRva, stub.data(), stub.size());
    FlushInstructionCache(GetCurrentProcess(), base, kImageSize);

    testUnbound(base, stub);
    testHook(base, stub);

    VirtualFree(base, 0, MEM_RELEASE);
    std::printf("%s town_level_test failures=%d\n", g_failures ? "FAIL" : "PASS", g_failures);
    return g_failures ? 1 : 0;
}
