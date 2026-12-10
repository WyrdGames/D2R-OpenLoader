// SPDX-License-Identifier: LGPL-3.0-or-later

#include "cr_harness.hpp"

#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_record.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>

#if defined(__unix__)
#include <sys/wait.h>
#include <unistd.h>
#include <csignal>
#endif

namespace {

struct Row {
    uint32_t ordinal = 0;
    uint64_t count = 0;
    std::string kind, caller, detail;
};

std::vector<Row> read_rows(const std::filesystem::path &p) {
    std::vector<Row> rows;
    std::ifstream in(p);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> cols;
        size_t start = 0;
        for (int i = 0; i < 4; ++i) {
            size_t tab = line.find('\t', start);
            if (tab == std::string::npos) return {};
            cols.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        cols.push_back(line.substr(start));
        rows.push_back({static_cast<uint32_t>(std::stoul(cols[0])), std::stoull(cols[1]),
                        cols[2], cols[3], cols[4]});
    }
    return rows;
}

const Row *find_row(const std::vector<Row> &rows, uint32_t ordinal, const std::string &kind,
                    const std::string &detail) {
    for (const auto &r : rows)
        if (r.ordinal == ordinal && r.kind == kind && r.detail == detail) return &r;
    return nullptr;
}

bool caller_in_test(const Row *r) {
    return r && r->caller.rfind("ol_cr_record_tests", 0) == 0 &&
           r->caller.find("+0x") != std::string::npos;
}

// ctest runs each test in its own build directory.
std::filesystem::path temp_file(const char *name) {
    return std::filesystem::current_path() / name;
}

using PlaceBorderFn = bool (*)(uint8_t, void *, void *, void *);
using LoadLevelsFn = void (*)(uint8_t);
using IsCharmUsableFn = int32_t (*)(void *, void *);
// No export records a placeholder any more, so the test expands the same macro itself. The helper is not
// inlined, so the recorded caller is the return address into this test.
constexpr uint32_t kPlaceholderOrdinal = 1;
#if defined(_MSC_VER)
#define OL_CR_TEST_NOINLINE __declspec(noinline)
#else
#define OL_CR_TEST_NOINLINE __attribute__((noinline))
#endif
OL_CR_TEST_NOINLINE void record_placeholder_row() {
    OL_CR_RECORD_PLACEHOLDER(kPlaceholderOrdinal);
}
// Table checks stop startup with this exit code (tables_internal.h).
constexpr int kTableCheckExitCode = 211;
const char *const kLevelsUnavailable =
    "Table check failed: Levels: row storage is unavailable. "
    "D2RLoader stopped startup instead of running the game with this table.";

#if defined(__unix__)
// A negative exit_code expects SIGABRT; otherwise the child must exit with that code.
template <typename F>
bool child_stops(F fn, int exit_code = -1) {
    std::fflush(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        std::FILE *null_err = std::freopen("/dev/null", "w", stderr);
        (void)null_err;
        fn();
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (exit_code < 0) return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
    return WIFEXITED(status) && WEXITSTATUS(status) == exit_code;
}
#endif

void test_off_mode(ol::cr::ExportTable &off) {
    CR_CHECK(!ol_cr_record_enabled());
    CR_CHECK(!ol_cr_record(1, OL_CR_KIND_FATAL, "ignored", nullptr));

    ol::cr::Bindings empty;
    CR_CHECK_EQ(ol_cr_register_all(off.get(), empty.get()), size_t{OL_CR_EXPORT_TOTAL});
    const char *missing = ol_cr_first_unbound_required(empty.get());
    const char *first_listed = nullptr;
    size_t group_count = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&group_count);
    for (size_t i = 0; i < group_count && !first_listed; ++i)
        if (groups[i].required) first_listed = groups[i].required->name;
    CR_CHECK(missing && first_listed && std::string(missing) == first_listed);

#if defined(__unix__)
    auto place = off.find_by_ordinal<std::remove_pointer_t<PlaceBorderFn>>(1355);
    CR_CHECK(place != nullptr);
    CR_CHECK(child_stops([&] { (void)place(0, nullptr, nullptr, nullptr); }));
    auto levels = off.find_by_ordinal<std::remove_pointer_t<LoadLevelsFn>>(1162);
    CR_CHECK(child_stops([&] { levels(0); }, kTableCheckExitCode));
#endif
}

void test_record_mode(ol::cr::ExportTable &off) {
    const auto path = temp_file("record.tsv");
    CR_CHECK(!ol_cr_record_open(nullptr));
    CR_CHECK(ol_cr_record_open(path.string().c_str()));
    CR_CHECK(ol_cr_record_enabled());
    CR_CHECK(std::filesystem::exists(path));

    ol::cr::Bindings empty;
    ol::cr::ExportTable on;
    CR_CHECK_EQ(ol_cr_register_all(on.get(), empty.get()), size_t{OL_CR_EXPORT_TOTAL});
    CR_CHECK(ol_cr_first_unbound_required(empty.get()) == nullptr);

    // Checks that can stop the run are guarded only in record mode; other exports are unchanged.
    CR_CHECK(on.find_by_ordinal<void()>(1355) != off.find_by_ordinal<void()>(1355));
    CR_CHECK(on.find_by_ordinal<void()>(1162) != off.find_by_ordinal<void()>(1162));
    CR_CHECK(on.find_by_ordinal<void()>(220) == off.find_by_ordinal<void()>(220));

    record_placeholder_row();
    record_placeholder_row();
    record_placeholder_row();
    CR_CHECK(find_row(read_rows(path), kPlaceholderOrdinal, "placeholder", "") != nullptr);

    auto charm = on.find_by_ordinal<std::remove_pointer_t<IsCharmUsableFn>>(1054);
    CR_CHECK_EQ(charm(nullptr, nullptr), 0);

    auto place = on.find_by_ordinal<std::remove_pointer_t<PlaceBorderFn>>(1355);
    CR_CHECK(!place(1, nullptr, nullptr, nullptr));
    CR_CHECK(!place(1, nullptr, nullptr, nullptr));

    auto levels = on.find_by_ordinal<std::remove_pointer_t<LoadLevelsFn>>(1162);
    levels(0);

    // Two exports that miss one binding through a shared helper each get their own row.
    on.find_by_ordinal<const char *(const void *)>(1201)(nullptr);
    on.find_by_ordinal<const char *(uint32_t)>(1202)(1);
    on.find_by_ordinal<const char *(uint32_t)>(1202)(2);

#if defined(__unix__)
    // A memory-safety check still aborts in record mode, after its record reaches the file.
    ol::cr::Bindings layout;
    for (const char *name : {"game.field.tables.item_stat_cost_count", "game.field.tables.item_stat_cost_data",
                             "game.field.tables.item_stat_desc_order", "game.field.item_stat_cost.desc_func",
                             "game.field.item_stat_cost.desc_priority"})
        CR_CHECK(layout.set_field(name, 0));
    CR_CHECK(layout.set_const("game.const.item_stat_cost_row_size", 0));
    CR_CHECK(layout.set_fn("game.fn.stat_desc_order_resize", &cr_test::stub_fn));
    ol::cr::ExportTable bound;
    ol_cr_register_all(bound.get(), layout.get());
    auto stat_order = bound.find_by_ordinal<void(void *)>(1223);
    int32_t oversized[4] = {32769, 0, 0, 0};
    CR_CHECK(child_stops([&] { stat_order(oversized); }));
    const auto flushed = read_rows(path);
    const Row *hard = find_row(flushed, 1223, "abort",
                               "Cannot load ItemStatCost: the table exceeds 32,768 rows.");
    CR_CHECK(hard && hard->count == 1);
#endif

    ol_cr_record_close();
    CR_CHECK(!ol_cr_record_enabled());
    CR_CHECK(!ol_cr_record(1, OL_CR_KIND_FATAL, "after close", nullptr));

    const auto rows = read_rows(path);
    CR_CHECK(!rows.empty());

    const Row *req = find_row(rows, 0, "required", "game.fn.platform_factory");
    CR_CHECK(req && req->count == 1);

    const Row *label = find_row(rows, kPlaceholderOrdinal, "placeholder", "");
    CR_CHECK(label && label->count == 3);
    CR_CHECK(caller_in_test(label));

    const Row *unbound = find_row(rows, 1054, "unbound", "game.fn.item_is_usable");
    CR_CHECK(unbound && unbound->count == 1);
    CR_CHECK(caller_in_test(unbound));

    const Row *border = find_row(rows, 1355, "fatal",
        "Outdoor map generation stopped because a secondary-border argument is null (detail=0).");
    CR_CHECK(border && border->count == 2);
    CR_CHECK(caller_in_test(border));

    const Row *shared_1201 = find_row(rows, 1201, "unbound", "game.var.missing_text");
    const Row *shared_1202 = find_row(rows, 1202, "unbound", "game.var.missing_text");
    CR_CHECK(shared_1201 && shared_1201->count == 1);
    CR_CHECK(shared_1202 && shared_1202->count == 2);

    const Row *table = find_row(rows, 1162, "fatal", kLevelsUnavailable);
    CR_CHECK(table && table->count == 1);
    CR_CHECK(caller_in_test(table));
    CR_CHECK(find_row(rows, 1162, "unbound", "game.fn.get_data_tables") != nullptr);

    bool sorted = true;
    for (size_t i = 1; i < rows.size(); ++i)
        if (rows[i - 1].ordinal > rows[i].ordinal) sorted = false;
    CR_CHECK(sorted);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

int run_env_mode() {
    const char *env = std::getenv(OL_CR_RECORD_ENV);
    CR_CHECK(env && *env);
    CR_CHECK(ol_cr_record_enabled());
    CR_CHECK(ol_cr_record(7, OL_CR_KIND_FATAL, "from env", nullptr));
    CR_CHECK(ol_cr_record(7, OL_CR_KIND_FATAL, "from env", nullptr));
    CR_CHECK(ol_cr_record(7, OL_CR_KIND_FATAL, "from env", nullptr));
    ol_cr_record_flush();
    if (env) {
        const auto rows = read_rows(env);
        const Row *r = find_row(rows, 7, "fatal", "from env");
        CR_CHECK(r && r->count == 3);
    }
    ol_cr_record_close();
    if (env) {
        std::error_code ec;
        std::filesystem::remove(env, ec);
    }
    return 0;
}

} // namespace

// An empty OL_COMPAT_RECORD, or 0, off, false or no in any case, leaves record mode off.
void run_env_off_mode() {
    CR_CHECK(std::getenv(OL_CR_RECORD_ENV) != nullptr);
    CR_CHECK(!ol_cr_record_enabled());
    CR_CHECK(!ol_cr_record(7, OL_CR_KIND_FATAL, "ignored", nullptr));
}

int main(int argc, char **argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "env") {
        run_env_mode();
    } else if (mode == "env-off") {
        run_env_off_mode();
    } else {
        ol::cr::ExportTable off;
        test_off_mode(off);
        test_record_mode(off);
    }
    std::printf("%d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
