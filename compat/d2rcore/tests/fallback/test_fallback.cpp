// SPDX-License-Identifier: LGPL-3.0-or-later

#include "cr_harness.hpp"

#include "openloader/compat/d2rcore_fallback.hpp"
#include "openloader/compat/d2rcore_field.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#if defined(__unix__)
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

std::atomic<std::size_t> g_allocations {0};

} // namespace

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size ? size : 1);
}
void* operator new(std::size_t size) {
    if (void* p = operator new(size, std::nothrow)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return operator new(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return operator new(size, std::nothrow); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }

namespace {

namespace fb = ol::cr::fallback;

std::mutex g_log_mutex;
std::vector<std::string> g_errors;
std::vector<std::string> g_warns;
bool g_in_gameplay = false;
std::vector<std::string> g_ended;

void log_error(const char* line) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_errors.emplace_back(line);
}
void log_warn(const char* line) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_warns.emplace_back(line);
}
bool in_gameplay() { return g_in_gameplay; }
void end_process(const char* where) { g_ended.emplace_back(where); }

struct Host {
    ol::cr::Bindings bindings;

    explicit Host(bool gameplayBinding = true, bool endBinding = true) {
        bindings.set_fn("core.log.error", reinterpret_cast<void (*)()>(&log_error));
        bindings.set_fn("core.log.warn", reinterpret_cast<void (*)()>(&log_warn));
        if (gameplayBinding) bindings.set_fn(OL_CR_FAULT_IN_GAMEPLAY, reinterpret_cast<void (*)()>(&in_gameplay));
        if (endBinding) bindings.set_fn(OL_CR_FAULT_END_PROCESS, reinterpret_cast<void (*)()>(&end_process));
        reset();
        fb::attach(bindings.get());
    }
    ~Host() { fb::attach(nullptr); }

    static void reset() {
        g_errors.clear();
        g_warns.clear();
        g_ended.clear();
        g_in_gameplay = false;
    }
};

struct Seen {
    uint8_t a = 0;
    uint16_t b = 0;
    int32_t c = 0;
    uint64_t d = 0;
    float e = 0;
    const void* f = nullptr;
    int calls = 0;
};
Seen g_seen;

uint64_t original(uint8_t a, uint16_t b, int32_t c, uint64_t d, float e, const void* f) {
    g_seen = {a, b, c, d, e, f, g_seen.calls + 1};
    return 0x1122334455667788ull;
}

int g_void_calls = 0;
void original_void(int x) { g_void_calls += x; }

constexpr uint32_t kOrdinal = 1234;

void test_ready_logs_once() {
    Host host;
    static fb::Site site{kOrdinal, "Export"};
    ol_cr_bindings_t* b = host.bindings.get();

    CR_CHECK(fb::ready(site));
    CR_CHECK(fb::ready(site, fb::need(b, "core.log.error", OL_CR_BIND_FN)));
    CR_CHECK(g_errors.empty() && g_warns.empty());

    const fb::Need unbound = fb::need(b, "game.fn.absent", OL_CR_BIND_FN);
    CR_CHECK(!unbound.bound);
    CR_CHECK(!fb::ready(site, fb::need(b, "core.log.error", OL_CR_BIND_FN), unbound));
    CR_CHECK(!fb::ready(site, unbound));
    CR_CHECK(!fb::ready(site, unbound));
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
    CR_CHECK(g_errors[0] == "Export: game.fn.absent is unbound; the added behaviour is skipped.");
    CR_CHECK(g_warns.empty());

    // A second unbound need on the same site is its own line, once.
    CR_CHECK(!fb::ready(site, fb::need(b, "game.fn.other", OL_CR_BIND_FN)));
    CR_CHECK(!fb::ready(site, fb::need(b, "game.fn.other", OL_CR_BIND_FN)));
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(2));

    // The binding of another kind, and a null function, are unbound.
    host.bindings.set_field("game.field.wrong_kind", 8);
    CR_CHECK(!fb::need(b, "game.field.wrong_kind", OL_CR_BIND_FN).bound);
    CR_CHECK(fb::need(b, "game.field.wrong_kind", OL_CR_BIND_FIELD).bound);
    host.bindings.set_fn("game.fn.null", nullptr);
    CR_CHECK(!fb::need(b, "game.fn.null", OL_CR_BIND_FN).bound);
    void (*cached)() = nullptr;
    CR_CHECK(!fb::need(cached, "cached").bound);
    CR_CHECK(fb::need(&g_in_gameplay, "cached").bound);
}

void test_field_is_a_need() {
    Host host;
    static fb::Site site{kOrdinal + 1, "FieldExport"};
    const ol::cr::Field bound = ol::cr::find_field(host.bindings.get(), "game.field.unit.flags");
    CR_CHECK(!bound.bound);
    host.bindings.set_field("game.field.unit.flags", 0x40);
    const ol::cr::Field good = ol::cr::find_field(host.bindings.get(), "game.field.unit.flags");
    CR_CHECK(fb::ready(site, good));
    CR_CHECK(!fb::ready(site, bound));
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
    CR_CHECK(g_errors[0] == "FieldExport: game.field.unit.flags is unbound; the added behaviour is skipped.");
}

void test_missing_runtime_need() {
    Host host;
    static fb::Site site{kOrdinal + 2, "RuntimeExport"};
    CR_CHECK(!fb::missing(site, "the owner pointer"));
    CR_CHECK(!fb::missing(site, "the owner pointer"));
    CR_CHECK(!fb::missing(site, "the target"));
    CR_CHECK(g_errors.empty());
    CR_CHECK_EQ(g_warns.size(), static_cast<size_t>(2));
    CR_CHECK(g_warns[0] == "RuntimeExport: the owner pointer is missing; the added behaviour is skipped.");
}

void test_log_falls_back_to_stderr() {
    ol::cr::Bindings none;
    fb::attach(none.get());
    static fb::Site site{kOrdinal + 3, "NoSinkExport"};
    CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
    fb::attach(nullptr);
}

void test_forward() {
    Host host;
    static fb::Site site{kOrdinal + 4, "ForwardExport"};
    const int marker = 0;
    const uint64_t r = fb::forward(site, &original, uint8_t{0xA5}, uint16_t{0xBEEF}, int32_t{-7},
                                   uint64_t{0xFEDCBA9876543210ull}, 2.5f, static_cast<const void*>(&marker));
    CR_CHECK(r == 0x1122334455667788ull);
    CR_CHECK_EQ(g_seen.calls, 1);
    CR_CHECK_EQ(g_seen.a, static_cast<uint8_t>(0xA5));
    CR_CHECK_EQ(g_seen.b, static_cast<uint16_t>(0xBEEF));
    CR_CHECK_EQ(g_seen.c, static_cast<int32_t>(-7));
    CR_CHECK(g_seen.d == 0xFEDCBA9876543210ull);
    CR_CHECK(g_seen.e == 2.5f);
    CR_CHECK(g_seen.f == &marker);

    g_void_calls = 0;
    fb::forward(site, &original_void, 3);
    CR_CHECK_EQ(g_void_calls, 3);
    CR_CHECK(g_errors.empty() && g_warns.empty() && g_ended.empty());
}

// Spec test 4: with the original unbound, outside record mode the process ends through the host.
void test_forward_missing_original() {
    Host host;
    static fb::Site site{kOrdinal + 5, "NoOriginalExport"};
    uint64_t (*none)(uint8_t, uint16_t, int32_t, uint64_t, float, const void*) = nullptr;
    const uint64_t r = fb::forward(site, none, uint8_t{1}, uint16_t{2}, int32_t{3}, uint64_t{4}, 5.f, nullptr);
    CR_CHECK_EQ(r, static_cast<uint64_t>(0));
    CR_CHECK_EQ(g_ended.size(), static_cast<size_t>(1));
    CR_CHECK(g_ended[0] == "NoOriginalExport");
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
    // The site is ended: the added behaviour is off and nothing runs after the host's double returned.
    CR_CHECK(!fb::ready(site));
    g_seen = {};
    CR_CHECK_EQ(fb::forward(site, &original, uint8_t{0}, uint16_t{0}, int32_t{0}, uint64_t{0}, 0.f, nullptr), uint64_t{0});
    CR_CHECK_EQ(g_seen.calls, 0);
}

std::vector<std::string> read_lines(const std::filesystem::path& p) {
    std::vector<std::string> out;
    std::ifstream in(p);
    std::string line;
    while (std::getline(in, line))
        if (!line.empty() && line[0] != '#') out.push_back(line);
    return out;
}

bool has_row(const std::vector<std::string>& rows, const std::string& ordinal, const std::string& kind, const std::string& detail) {
    for (const auto& r : rows) {
        const size_t t0 = r.find('\t');
        const size_t t1 = r.find('\t', t0 + 1);
        const size_t t2 = r.find('\t', t1 + 1);
        const size_t t3 = r.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;
        if (r.substr(0, t0) == ordinal && r.substr(t1 + 1, t2 - t1 - 1) == kind && r.substr(t3 + 1) == detail) return true;
    }
    return false;
}

// Spec test 4 in record mode, and spec section 5: every occurrence records `unbound`.
void test_record_mode() {
    Host host;
    static fb::Site site{kOrdinal + 6, "RecordExport"};
    const std::filesystem::path path = std::filesystem::current_path() / "fallback_record.tsv";
    CR_CHECK(ol_cr_record_open(path.string().c_str()));

    CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
    CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
    CR_CHECK(!fb::missing(site, "the owner"));

    uint64_t (*none)(uint8_t, uint16_t, int32_t, uint64_t, float, const void*) = nullptr;
    const uint64_t r = fb::forward(site, none, uint8_t{1}, uint16_t{2}, int32_t{3}, uint64_t{4}, 5.f, nullptr);
    CR_CHECK_EQ(r, static_cast<uint64_t>(0));
    CR_CHECK(g_ended.empty());

    ol_cr_record_flush();
    const std::vector<std::string> rows = read_lines(path);
    ol_cr_record_close();
    std::filesystem::remove(path);

    CR_CHECK(has_row(rows, "1240", "unbound", "game.fn.absent"));
    CR_CHECK(has_row(rows, "1240", "unbound", "the owner"));
    CR_CHECK(has_row(rows, "1240", "unbound", "original unbound"));
    bool counted_twice = false;
    for (const auto& row : rows)
        if (row.find("game.fn.absent") != std::string::npos) counted_twice = row.substr(row.find('\t') + 1, 1) == "2";
    CR_CHECK(counted_twice);
    // One log line for the need, in spite of two calls.
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
}

// Spec test 6, outside gameplay: the added behaviour is switched off, once, and the original runs.
void test_fault_outside_gameplay() {
    Host host;
    static fb::Site site{kOrdinal + 7, "FaultExport"};
    CR_CHECK(fb::ready(site));
    CR_CHECK(!site.switched_off());

    fb::fault(site, "an exception");
    CR_CHECK(site.switched_off());
    CR_CHECK(!fb::ready(site));
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
    CR_CHECK(g_errors[0] == "FaultExport: its added behaviour raised an exception; it is switched off and the game's original runs.");
    CR_CHECK(g_ended.empty());

    fb::fault(site, "an exception");
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));

    g_seen = {};
    const uint64_t r = fb::forward(site, &original, uint8_t{9}, uint16_t{8}, int32_t{7}, uint64_t{6}, 1.f, nullptr);
    CR_CHECK(r == 0x1122334455667788ull);
    CR_CHECK_EQ(g_seen.calls, 1);
    CR_CHECK(!fb::ready(site));
}

// Spec test 6, in gameplay: the host ends the process with the export's name, and the original does not run after it.
void test_fault_in_gameplay() {
    Host host;
    static fb::Site site{kOrdinal + 8, "GameplayFaultExport"};
    g_in_gameplay = true;
    g_seen = {};
    fb::fault(site, "an exception");
    CR_CHECK_EQ(g_ended.size(), static_cast<size_t>(1));
    CR_CHECK(g_ended[0] == "GameplayFaultExport");
    CR_CHECK(!site.switched_off());
    const uint64_t r = fb::forward(site, &original, uint8_t{9}, uint16_t{8}, int32_t{7}, uint64_t{6}, 1.f, nullptr);
    CR_CHECK_EQ(r, uint64_t{0});
    CR_CHECK_EQ(g_seen.calls, 0);
    CR_CHECK(!fb::ready(site));
}

void test_unbound_in_gameplay_counts_as_outside() {
    Host host(false, true);
    static fb::Site site{kOrdinal + 9, "NoGameplayFnExport"};
    fb::fault(site, "an exception");
    CR_CHECK(g_ended.empty());
    CR_CHECK(site.switched_off());
}

// A new registry starts every site again: its logged needs and its fault latch.
void test_attach_resets_sites() {
    static fb::Site site{kOrdinal + 10, "ResetExport"};
    {
        Host host;
        CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
        fb::fault(site, "an exception");
        CR_CHECK(site.switched_off());
        CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(2));
    }
    Host again;
    CR_CHECK(fb::ready(site));
    CR_CHECK(!site.switched_off());
    CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
}

// More distinct needs than a site remembers: the first sixteen log once each, one more line says nothing else is logged.
void test_many_needs() {
    Host host;
    static fb::Site site{kOrdinal + 11, "ManyNeedsExport"};
    std::vector<std::string> names;
    for (int i = 0; i < 20; ++i) names.push_back("game.fn.need_" + std::to_string(i));
    for (int round = 0; round < 2; ++round)
        for (const auto& n : names) (void)fb::ready(site, fb::Need{false, n.c_str()});
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(fb::Site::kMaxLogged + 1));
}

// Many threads find the same need missing: one line, no lost line.
void test_threads_log_once() {
    Host host;
    static fb::Site site{kOrdinal + 12, "ThreadedExport"};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
        threads.emplace_back([] {
            for (int i = 0; i < 2000; ++i) (void)fb::ready(site, fb::Need{false, "game.fn.absent"});
        });
    for (auto& t : threads) t.join();
    CR_CHECK_EQ(g_errors.size(), static_cast<size_t>(1));
}

// Spec test 8: after the first report, a fallback call allocates nothing.
void test_fallback_costs_no_allocation() {
    Host host;
    static fb::Site site{kOrdinal + 13, "CostExport"};
    CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
    CR_CHECK(!fb::missing(site, "the owner"));
    const size_t before = g_allocations.load();
    uint64_t sum = 0;
    for (int i = 0; i < 5000; ++i) {
        CR_CHECK(!fb::ready(site, fb::Need{false, "game.fn.absent"}));
        CR_CHECK(!fb::missing(site, "the owner"));
        sum += fb::forward(site, &original, uint8_t{1}, uint16_t{2}, int32_t{3}, uint64_t{4}, 5.f, nullptr);
    }
    CR_CHECK_EQ(g_allocations.load(), before);
    CR_CHECK(sum != 0);
}

#if defined(__unix__)
// A host without core.fault.end_process cannot end the process, so the helper aborts rather than run on.
void test_missing_end_process_aborts() {
    const pid_t pid = fork();
    CR_CHECK(pid >= 0);
    if (pid == 0) {
        Host host(true, false);
        static fb::Site site{kOrdinal + 14, "AbortExport"};
        std::signal(SIGABRT, SIG_DFL);
        g_in_gameplay = true;
        fb::fault(site, "an exception");
        _exit(0);
    }
    int status = 0;
    CR_CHECK(waitpid(pid, &status, 0) == pid);
    CR_CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}
#endif

} // namespace

int main() {
    test_ready_logs_once();
    test_field_is_a_need();
    test_missing_runtime_need();
    test_log_falls_back_to_stderr();
    test_forward();
    test_forward_missing_original();
    test_record_mode();
    test_fault_outside_gameplay();
    test_fault_in_gameplay();
    test_unbound_in_gameplay_counts_as_outside();
    test_attach_resets_sites();
    test_many_needs();
    test_threads_log_once();
    test_fallback_costs_no_allocation();
#if defined(__unix__)
    test_missing_end_process_aborts();
#endif

    std::printf("test_fallback: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
