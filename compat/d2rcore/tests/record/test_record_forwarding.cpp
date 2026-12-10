// SPDX-License-Identifier: LGPL-3.0-or-later

// Record mode must not change what the game sees: every guarded export gets the same arguments and gives back the
// same result as with record mode off.

#include "cr_harness.hpp"

#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_record.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace {

// Exports of the tables, world, other and items groups, which record mode guards.
constexpr size_t kGuardedExports = 81;

template <typename F>
void (*erase(F *fn))(void) {
    return reinterpret_cast<void (*)(void)>(fn);
}

// ── Game stand-ins ──────────────────────────────────────────

struct FakeVec {
    char *data;
    int64_t count;
    uint64_t capacity;
};
constexpr uint64_t kExternal = 1ull << 63;

void *g_create_arg = nullptr;
std::string g_create_text;
// Nonzero upper bits: a 32-bit result type would lose them.
void *const kSource = reinterpret_cast<void *>((uintptr_t{0x5ec0} << 48) | uintptr_t{0xc0de0});

void *create_excel_file(void *text) {
    g_create_arg = text;
    auto *v = static_cast<FakeVec *>(text);
    g_create_text.assign(v->data, static_cast<size_t>(v->count));
    return kSource;
}

void *mem_alloc(size_t n, size_t) { return std::malloc(n); }
void mem_free(void *p) { std::free(p); }

std::array<uintptr_t, 10> g_format_args{};
constexpr uint64_t kFormatResult = 0x0123456789abcdefull;

uint64_t item_format_properties(void *item, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5,
                                uintptr_t a6, uintptr_t a7, uintptr_t a8, uintptr_t a9, uintptr_t a10) {
    g_format_args = {reinterpret_cast<uintptr_t>(item), a2, a3, a4, a5, a6, a7, a8, a9, a10};
    return kFormatResult;
}

bool g_can_equip = false;
bool can_equip_item_pair(void *, void *, void *, int32_t, uint32_t) { return g_can_equip; }

void bind_game(ol::cr::Bindings &b, bool create_bound = true) {
    if (create_bound) b.set_fn("game.fn.CreateExcelFile.original", erase(&create_excel_file));
    b.set_fn("game.fn.mem_alloc", erase(&mem_alloc));
    b.set_fn("game.fn.mem_free", erase(&mem_free));
    b.set_field("game.field.vector.data", offsetof(FakeVec, data));
    b.set_field("game.field.vector.count", offsetof(FakeVec, count));
    b.set_field("game.field.vector.capacity", offsetof(FakeVec, capacity));
    b.set_fn("game.fn.item_format_properties", erase(&item_format_properties));
    b.set_fn("svc.grp02.can_equip_item_pair", erase(&can_equip_item_pair));
}

// ── Exports that hand the game a value from the game ────────

// 1184: the game passes the result on to CompileExcelFile as its source, on every path.
void check_create_excel_file(ol::cr::ExportTable &t) {
    auto create = t.find_by_ordinal<void *(void *)>(1184);

    char plain[] = "a\r\nb";
    FakeVec v1{plain, 4, 4};
    g_create_arg = nullptr;
    CR_CHECK(create(&v1) == kSource);
    CR_CHECK(g_create_arg == &v1);

    char roomy[8] = "a\nb";
    FakeVec v2{roomy, 3, sizeof(roomy)};
    CR_CHECK(create(&v2) == kSource);
    CR_CHECK(g_create_arg == &v2 && g_create_text == "a\r\nb");

    char *owned = static_cast<char *>(std::malloc(3));
    std::memcpy(owned, "a\nb", 3);
    FakeVec v3{owned, 3, 3};
    CR_CHECK(create(&v3) == kSource);
    CR_CHECK(g_create_arg == &v3 && g_create_text == "a\r\nb");
    std::free(v3.data);

    char shared[] = "a\nb";
    FakeVec v4{shared, 3, 3 | kExternal};
    CR_CHECK(create(&v4) == kSource);
    CR_CHECK(g_create_arg != &v4 && g_create_text == "a\r\nb");
}

// 1109: all ten arguments reach the game function, and its result comes back.
void check_format_item_properties(ol::cr::ExportTable &t) {
    using Fn = uint64_t(void *, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                        uintptr_t, uintptr_t);
    auto format = t.find_by_ordinal<Fn>(1109);
    int item = 0;
    std::array<uintptr_t, 10> want{reinterpret_cast<uintptr_t>(&item)};
    for (size_t i = 1; i < want.size(); ++i) want[i] = 0xfeedface00000000ull + i * 0x1111u;
    g_format_args = {};
    CR_CHECK(format(&item, want[1], want[2], want[3], want[4], want[5], want[6], want[7], want[8], want[9]) ==
             kFormatResult);
    CR_CHECK(g_format_args == want);
}

// 1080 and 1081: the game tests all 32 bits of the result.
void check_can_equip_item_pair(ol::cr::ExportTable &t) {
    for (uint32_t ordinal : {1080u, 1081u}) {
        auto can_equip = t.find_by_ordinal<int32_t(void *, void *, void *, int32_t, uint32_t)>(ordinal);
        g_can_equip = true;
        CR_CHECK_EQ(can_equip(nullptr, nullptr, nullptr, 4, 5), 1);
        g_can_equip = false;
        CR_CHECK_EQ(can_equip(nullptr, nullptr, nullptr, 4, 5), 0);
    }
}

// 1184 without its original logs that and returns null before it reads or changes the text.
void check_create_excel_file_unbound() {
    ol::cr::Bindings unbound;
    bind_game(unbound, false);
    ol::cr::ExportTable t;
    ol_cr_register_all(t.get(), unbound.get());
    auto create = t.find_by_ordinal<void *(void *)>(1184);

    char *owned = static_cast<char *>(std::malloc(3));
    std::memcpy(owned, "a\nb", 3);
    FakeVec v{owned, 3, 3};
    g_create_arg = nullptr;
    CR_CHECK(create(&v) == nullptr);
    CR_CHECK(g_create_arg == nullptr);
    CR_CHECK(v.data == owned && v.count == 3 && v.capacity == 3);
    CR_CHECK(std::memcmp(owned, "a\nb", 3) == 0);
    std::free(owned);
}

void check_game_results(ol::cr::ExportTable &t) {
    check_create_excel_file(t);
    check_format_item_properties(t);
    check_can_equip_item_pair(t);
}

// Every guarded entry forwards its export's own parameter types unchanged, and passes the result back.
void check_every_guard(ol::cr::ExportTable &on, ol::cr::ExportTable &off) {
    size_t guarded = 0;
    const size_t n = ol_cr_export_table_count(on.get());
    for (size_t i = 0; i < n; ++i) {
        uint32_t ordinal = 0;
        if (!ol_cr_export_table_entry_at(on.get(), i, &ordinal, nullptr)) continue;
        auto entry_on = on.find_by_ordinal<void()>(ordinal);
        auto entry_off = off.find_by_ordinal<void()>(ordinal);
        auto check = ol::cr::record::forwarding_check(entry_on);
        if (entry_on == entry_off) {
            CR_CHECK(check == nullptr);
            continue;
        }
        ++guarded;
        const bool ok = check && check(entry_on, entry_off);
        if (!ok) std::fprintf(stderr, "ordinal %u: the record-mode guard does not forward exactly\n", ordinal);
        CR_CHECK(ok);
    }
    CR_CHECK_EQ(guarded, kGuardedExports);
}

} // namespace

int main() {
    ol::cr::Bindings b;
    bind_game(b);

    ol::cr::ExportTable off;
    CR_CHECK(!ol_cr_record_enabled());
    ol_cr_register_all(off.get(), b.get());
    check_game_results(off);
    check_create_excel_file_unbound();

    const auto path = std::filesystem::current_path() / "forwarding.tsv";
    CR_CHECK(ol_cr_record_open(path.string().c_str()));
    ol::cr::ExportTable on;
    ol_cr_register_all(on.get(), b.get());
    check_every_guard(on, off);
    check_game_results(on);
    check_create_excel_file_unbound();
    ol_cr_record_close();

    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::printf("%d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
