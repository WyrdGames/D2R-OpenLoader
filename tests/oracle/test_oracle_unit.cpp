// SPDX-License-Identifier: LGPL-3.0-or-later
#include "binding_hook.hpp"
#include "fake_game.hpp"
#include "json.hpp"
#include "protos.hpp"
#include "replay.hpp"
#include "runner.hpp"
#include "statlist_graph.hpp"
#include "table_rows.hpp"
#include "trace.hpp"
#include "value_bindings.hpp"

#include "openloader/compat/d2rcore_compose.h"

extern "C" uint32_t ol_cr_noname_1344_row_check(const char *cursor, const void *reader_ptr);

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <sys/mman.h>
#include <unistd.h>

#if defined(__SANITIZE_ADDRESS__)
extern "C" const char *__asan_default_options() { return "detect_leaks=0"; }
#endif

namespace {

int g_failed = 0;
int g_run = 0;

#define CHECK(expr)                                                                \
    do {                                                                           \
        ++g_run;                                                                   \
        if (!(expr)) {                                                             \
            ++g_failed;                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);   \
        }                                                                          \
    } while (0)

std::string read_all(const std::string &path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

uint64_t bits_of(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}

float float_of(uint64_t v) {
    uint32_t b = static_cast<uint32_t>(v);
    float f;
    std::memcpy(&f, &b, sizeof f);
    return f;
}

int64_t ptr_float(void *p, float f) { return static_cast<int64_t>(reinterpret_cast<uintptr_t>(p)) + static_cast<int64_t>(f * 10.0f); }

float int_int_float(int32_t a, int32_t b, float c) { return static_cast<float>(a - b) * c; }

uint64_t twelve(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6,
                uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11) {
    return a0 + 2 * a1 + 3 * a2 + 4 * a3 + 5 * a4 + 6 * a5 + 7 * a6 + 8 * a7 + 9 * a8 + 10 * a9 + 11 * a10 + 12 * a11;
}

void test_json() {
    std::string err;
    auto v = oracle::json::parse(R"({"k":"call","n":-5,"s":"a\"bé","arr":[1,2.5,true,null],"o":{}})", &err);
    CHECK(v.has_value());
    CHECK(v->get("k")->str == "call");
    CHECK(v->get("n")->is_int() && v->get("n")->i == -5);
    CHECK(v->get("s")->str == "a\"b\xc3\xa9");
    CHECK(v->get("arr")->arr.size() == 4 && !v->get("arr")->arr[1].is_int());
    CHECK(!oracle::json::parse("{\"a\":1,}", &err).has_value());
    CHECK(!oracle::json::parse("{\"a\":1} x", &err).has_value());
    std::string out;
    oracle::json::append_string(out, "q\"\n\x01");
    CHECK(out == "\"q\\\"\\n\\u0001\"");
}

void test_protos() {
    std::string why;
    oracle::Protos builtin = oracle::Protos::builtin();
    CHECK(builtin.find(1003) && builtin.find(1003)->ret == 'b');
    CHECK(builtin.find(1) == nullptr);
    for (uint32_t ord : {1003u, 1005u, 1085u, 1169u, 1229u, 1259u, 1355u, 2073u, 2074u})
        CHECK(builtin.find(ord) && oracle::proto_valid(*builtin.find(ord), &why));

    oracle::Protos t;
    const char *table = R"J({"v":1,"abi":"win64","ordinals":{
      "10":{"name":"A","sret":false,"variadic":false,"ret":{"kind":"int","size":2,"type":"int16_t"},
            "args":[{"kind":"ptr","type":"void *","const":false},{"kind":"float","type":"float"},
                    {"kind":"float","type":"double"},{"kind":"int","size":1,"type":"bool"},
                    {"kind":"fixed","size":8,"dump":8,"type":"T *","const":true},
                    {"kind":"cstr","type":"char *","const":true,"elem":1,"max":256},
                    {"kind":"fnptr","type":"void (*)(void)","const":false}]},
      "11":{"sret":true,"variadic":false,"ret":{"kind":"byref","type":"S"},
            "args":[{"kind":"int","size":4,"type":"int"},{"kind":"byref","type":"S"}]},
      "12":{"sret":false,"variadic":false,"ret":{"kind":"wstr","type":"wchar_t *","elem":2,"max":512},"args":[]}}})J";
    CHECK(t.load_sigtable_text(table, &why));
    CHECK(t.size() == 3);
    CHECK(t.find(10) && t.find(10)->args == "pfdbppp" && t.find(10)->ret == 'h');
    CHECK(t.find(11) && t.find(11)->args == "pir" && t.find(11)->ret == 'p');
    CHECK(t.find(12) && t.find(12)->args.empty() && t.find(12)->ret == 'p');
    CHECK(t.find(1003) == nullptr);

    oracle::Protos bad;
    CHECK(!bad.load_sigtable_text(R"({"v":2,"abi":"win64","ordinals":{}})", &why));
    CHECK(!bad.load_sigtable_text(R"({"v":1,"abi":"sysv","ordinals":{}})", &why));
    CHECK(!bad.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{"1":{"args":[{"kind":"int","size":3}],"ret":{"kind":"void"}}}})", &why));
    CHECK(why.find("ordinal 1") != std::string::npos);
    CHECK(!bad.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{"1":{"args":[],"ret":{"kind":"blob"}}}})", &why));
}

void test_invoke() {
    std::array<uint64_t, oracle::kArgSlots> a{};
    std::array<uint64_t, 4> x{};

    oracle::Proto pf{"pf", 'q'};
    a[0] = 1000;
    x[1] = bits_of(2.5f);
    auto r = oracle::invoke(reinterpret_cast<void *>(&ptr_float), oracle::pack_args(&pf, a, x), pf.ret);
    CHECK(r.rax == 1025);

    oracle::Proto iif{"iif", 'f'};
    a = {};
    x = {};
    a[0] = 0xdead000000000007ULL;
    a[1] = 3;
    x[2] = bits_of(1.5f);
    r = oracle::invoke(reinterpret_cast<void *>(&int_int_float), oracle::pack_args(&iif, a, x), iif.ret);
    CHECK(float_of(r.x0) == 6.0f);

    for (size_t k = 0; k < a.size(); ++k) a[k] = k + 1;
    r = oracle::invoke(reinterpret_cast<void *>(&twelve), oracle::pack_args(nullptr, a, x), 'q');
    CHECK(r.rax == 650);
}

void test_shadow() {
    oracle::Shadow s;
    oracle::Dump d{0x5000, {1, 2, 3, 4}};
    uint64_t local = s.load(d);
    CHECK(local != 0);
    CHECK(s.translate(0x5002) == local + 2);
    CHECK(s.translate(0x5004) == 0);
    CHECK(s.covers(0x5000, 4) && !s.covers(0x5002, 4));
    CHECK(s.load(oracle::Dump{0x5000, {9, 9}}) == local);
    CHECK(reinterpret_cast<uint8_t *>(local)[0] == 9 && reinterpret_cast<uint8_t *>(local)[2] == 3);
    uint64_t grown = s.reserve(0x5000, 128);
    CHECK(grown != local && s.covers(0x5000, 128));
    s.begin_call();
    CHECK(s.translate(0x5002) == 0 && !s.covers(0x5000, 4));
    CHECK(reinterpret_cast<uint8_t *>(local)[2] == 3);
    CHECK(oracle::pointer_like(0x10000) && !oracle::pointer_like(0xffff) && !oracle::pointer_like(0xffffffffffffffffULL));
}

void test_hook() {
    CHECK(oracle::hook::install());
    static oracle::hook::Sink sink{};
    oracle::hook::set_sink(&sink);
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    void *fn = ol_cr_bindings_get_fn(b, "game.fn.unit_probe");
    CHECK(oracle::hook::active());
    CHECK(fn != nullptr);
    CHECK(ol_cr_bindings_get_fn(b, "core.fn.unit_probe") != nullptr);
    CHECK(ol_cr_bindings_get_fn(b, "other.fn.unit_probe") == nullptr);
    void *var = ol_cr_bindings_get_var(b, "game.var.unit_probe");
    CHECK(var != nullptr && std::strcmp(oracle::hook::var_for_address(reinterpret_cast<uintptr_t>(var) + 8), "game.var.unit_probe") == 0);
    // Loader-host state the core declares is named core.<group>.<name>, not core.var.*: unbound, it is as absent.
    void *flag = ol_cr_bindings_get_var(b, "core.flag.startup_suppress");
    CHECK(flag != nullptr && std::strcmp(oracle::hook::var_for_address(reinterpret_cast<uintptr_t>(flag)), "core.flag.startup_suppress") == 0);
    void *table = ol_cr_bindings_get_var(b, "core.table.3.entries");
    CHECK(table != nullptr && std::strcmp(oracle::hook::var_for_address(reinterpret_cast<uintptr_t>(table)), "core.table.3.entries") == 0);
    CHECK(ol_cr_bindings_get_var(b, "core.var.debug_disabled_by_mod") != nullptr);
    // A core.* name the core does not declare is a mistyped lookup, and it stays the null it is instead of a guard slot.
    CHECK(ol_cr_bindings_get_var(b, "core.flag.startup_supress") == nullptr);
    CHECK(ol_cr_bindings_get_var(b, "core.flag.unit_probe") == nullptr);
    CHECK(ol_cr_bindings_get_var(b, "core.table.5.entries") == nullptr);
    CHECK(ol_cr_bindings_get_var(b, "core.table.3.entriez") == nullptr);
    CHECK(ol_cr_bindings_get_var(b, "core.var.unit_probe") == nullptr);
    CHECK(ol_cr_bindings_get_var(b, "other.var.unit_probe") == nullptr);
    CHECK(sink.len == 0);
    sink.in_call = 1;
    CHECK(reinterpret_cast<uint64_t (*)()>(fn)() == 0);
    reinterpret_cast<uint64_t (*)()>(fn)();
    ol_cr_binding_kind_t kind{};
    ol_cr_binding_value_t value{};
    CHECK(ol_cr_bindings_get(b, "game.slot.unit_probe", &kind, &value) && kind == OL_CR_BIND_FN && value.fn);
    oracle::hook::note("game.var.unit_probe");
    sink.in_call = 0;
    CHECK(std::string(sink.names, sink.len) == "game.fn.unit_probe, game.slot.unit_probe, game.var.unit_probe");
    // A guarded slot is retried against zeros once unguarded; arming again clears what the call stored there.
    oracle::hook::arm();
    CHECK(oracle::hook::unguard(reinterpret_cast<uintptr_t>(var) + 8));
    CHECK(*static_cast<volatile int *>(var) == 0);
    *static_cast<volatile int *>(var) = 5;
    CHECK(!oracle::hook::unguard(0x1000));
    oracle::hook::arm();
    CHECK(oracle::hook::unguard(reinterpret_cast<uintptr_t>(var)));
    CHECK(*static_cast<volatile int *>(var) == 0);
    ol_cr_bindings_destroy(b);
}

void test_hook_values() {
    static oracle::hook::Sink sink{};
    oracle::hook::set_sink(&sink);
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    ol_cr_bindings_set_field(b, "game.field.unit_zero", 0);
    ol_cr_bindings_set_field(b, "game.field.unit_set", 24);
    ol_cr_bindings_set_const(b, "game.const.unit_set", 7);
    sink.len = 0;
    sink.in_call = 1;
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_set") == 24);
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_zero") == 0);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_set") == 7);
    CHECK(sink.len == 0);
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_absent") == 0);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_absent") == 0);
    CHECK(ol_cr_bindings_get_field(b, "game.const.unit_set") == 0);
    CHECK(ol_cr_bindings_get_field(b, "other.field.unit_absent") == 0);
    sink.in_call = 0;
    CHECK(std::string(sink.names, sink.len) ==
          "game.field.unit_absent, game.const.unit_absent, game.const.unit_set");
    ol_cr_bindings_destroy(b);
}

void test_registration_misses() {
    static oracle::hook::Sink sink{};
    oracle::hook::set_sink(&sink);
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    ol_cr_bindings_set_const(b, "game.const.unit_reg_set", 3);
    sink.in_call = 0;
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_before") == 0);
    oracle::hook::begin_registration();
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_reg_set") == 3);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_reg_absent") == 0);
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_reg_absent") == 0);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_reg_absent") == 0);
    CHECK(ol_cr_bindings_get_const(b, "other.const.unit_reg_absent") == 0);
    CHECK(oracle::hook::end_registration() == "game.const.unit_reg_absent, game.field.unit_reg_absent");
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_after") == 0);
    CHECK(oracle::hook::end_registration().empty());
    CHECK(sink.len == 0);
    ol_cr_bindings_destroy(b);
}

using OpenFn = void *(*)(const char *);
OpenFn g_open_slot = nullptr;

void *forwards_unchanged(const char *path) { return g_open_slot(path); }

void *forwards_shifted(const char *path) { return g_open_slot(path + 1); }

void *forwards_twice(const char *path) {
    g_open_slot(path);
    return g_open_slot(path);
}

void *drops_return(const char *path) {
    g_open_slot(path);
    return nullptr;
}

oracle::Call path_call(uint64_t seq, uint32_t ord, uint64_t path, uint64_t rax) {
    oracle::Call c;
    c.seq = seq;
    c.ord = ord;
    c.a[0] = path;
    c.in[0] = oracle::Dump{path, {'a', '.', 'd', 0}};
    c.has_ret = true;
    c.rax = rax;
    return c;
}

void test_forward() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    g_open_slot = reinterpret_cast<OpenFn>(ol_cr_bindings_get_fn(b, "game.slot.archive_open"));
    CHECK(g_open_slot != nullptr);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9101, "ForwardsUnchanged", reinterpret_cast<void (*)(void)>(&forwards_unchanged));
    ol_cr_export_table_register(t, 9102, "ForwardsShifted", reinterpret_cast<void (*)(void)>(&forwards_shifted));
    ol_cr_export_table_register(t, 9103, "ForwardsTwice", reinterpret_cast<void (*)(void)>(&forwards_twice));
    ol_cr_export_table_register(t, 9104, "DropsReturn", reinterpret_cast<void (*)(void)>(&drops_return));
    oracle::Protos protos;
    CHECK(protos.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{
      "9101":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[{"kind":"cstr","type":"char *","elem":1,"max":256}]},
      "9102":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[{"kind":"cstr","type":"char *","elem":1,"max":256}]},
      "9103":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[{"kind":"cstr","type":"char *","elem":1,"max":256}]},
      "9104":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[{"kind":"cstr","type":"char *","elem":1,"max":256}]}}})",
                                    nullptr));
    oracle::Engine e(t, {}, protos);

    oracle::Outcome o = e.step(path_call(1, 9101, 0x20000100, 0x7000a000), nullptr);
    CHECK(o.status == oracle::kForwarded && o.detail == "game.slot.archive_open");
    CHECK(oracle::fake_game_forwarded().count == 1 && std::string(oracle::fake_game_forwarded().classes) == "q");
    oracle::Outcome again = e.step(path_call(2, 9101, 0x20000200, 0x7000a000), nullptr);
    CHECK(again.status == oracle::kForwarded);

    oracle::Call takes_handle;
    takes_handle.seq = 3;
    takes_handle.ord = 9101;
    takes_handle.a[0] = 0x7000a000;
    takes_handle.has_ret = true;
    oracle::Outcome passed = e.step(takes_handle, nullptr);
    CHECK(passed.status == oracle::kForwarded);
    CHECK(e.opaque_handle(oracle::fake_game_forwarded().args[0]));

    o = e.step(path_call(4, 9102, 0x20000100, 0x0), nullptr);
    CHECK(o.status == oracle::kForwardArgsDiffer && o.detail.find("arg0 core got") != std::string::npos);
    o = e.step(path_call(5, 9103, 0x20000100, 0x0), nullptr);
    CHECK(o.status == oracle::kForwardArgsDiffer && o.detail.find("called 2 times") != std::string::npos);
    o = e.step(path_call(6, 9104, 0x20000100, 0x7000b000), nullptr);
    CHECK(o.status == oracle::kDiffer && o.detail.find("instead of the slot's") != std::string::npos);
    CHECK(!e.opaque_handle(0x7000b000));

    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

using FloatSlotFn = void (*)(void *, float, int32_t);
FloatSlotFn g_float_slot = nullptr;

void forwards_float(void *self, float value, int32_t mode) { g_float_slot(self, value, mode); }

void forwards_wrong_float(void *self, float value, int32_t mode) { g_float_slot(self, value + 1.0f, mode); }

void forwards_wrong_mode(void *self, float value, int32_t mode) { g_float_slot(self, value, mode + 1); }

oracle::Call float_call(uint64_t seq, uint32_t ord, float value, uint64_t mode) {
    oracle::Call c;
    c.seq = seq;
    c.ord = ord;
    c.has_ret = true;
    c.a[2] = mode;
    c.x[1] = bits_of(value);
    return c;
}

void test_float_slot() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    g_float_slot = reinterpret_cast<FloatSlotFn>(ol_cr_bindings_get_fn(b, "game.slot.suppressed_118"));
    CHECK(g_float_slot != nullptr);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9801, "ForwardsFloat", reinterpret_cast<void (*)(void)>(&forwards_float));
    ol_cr_export_table_register(t, 9802, "ForwardsWrongFloat", reinterpret_cast<void (*)(void)>(&forwards_wrong_float));
    ol_cr_export_table_register(t, 9803, "ForwardsWrongMode", reinterpret_cast<void (*)(void)>(&forwards_wrong_mode));
    std::string sigs;
    for (int ord = 9801; ord <= 9803; ++ord)
        sigs += std::string(sigs.empty() ? "" : ",") + "\"" + std::to_string(ord) +
                R"J(":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"},{"kind":"float","type":"float"},{"kind":"int","size":4,"type":"int"}]})J";
    oracle::Protos typed;
    CHECK(typed.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{)" + sigs + "}}", nullptr));
    oracle::Protos none;

    oracle::Engine e(t, {}, typed);
    oracle::Outcome o = e.step(float_call(1, 9801, 2.5f, 7), nullptr);
    CHECK(o.status == oracle::kForwarded && o.detail == "game.slot.suppressed_118");
    CHECK(std::string(oracle::fake_game_forwarded().classes) == "qfi");
    CHECK(float_of(oracle::fake_game_forwarded().floats[0]) == 2.5f && oracle::fake_game_forwarded().args[1] == 7);
    o = e.step(float_call(2, 9802, 2.5f, 7), nullptr);
    CHECK(o.status == oracle::kForwardArgsDiffer && o.detail.find("float1 core got") != std::string::npos);
    o = e.step(float_call(3, 9803, 2.5f, 7), nullptr);
    CHECK(o.status == oracle::kForwardArgsDiffer && o.detail.find("arg2 core got 0x7, slot got 0x8") != std::string::npos);

    ol_cr_export_table_register(t, 118, "ForwardsKnownFloatSlot", reinterpret_cast<void (*)(void)>(&forwards_float));
    oracle::Protos stale;
    CHECK(stale.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{"118":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"int","size":8},{"kind":"int","size":8},{"kind":"int","size":4}]}}})J",
        nullptr));
    oracle::Protos right;
    CHECK(right.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{"118":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr"},{"kind":"float","type":"float"},{"kind":"int","size":4}]}}})J",
        nullptr));
    oracle::Call known118 = float_call(5, 118, 1.25f, 3);
    oracle::Engine stale_engine(t, {}, stale);
    o = stale_engine.step(known118, nullptr);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("prototype mismatch") != std::string::npos);
    CHECK(stale_engine.preflight(known118).has_value());
    oracle::Engine right_engine(t, {}, right);
    o = right_engine.step(known118, nullptr);
    CHECK(o.status == oracle::kForwarded);
    CHECK(float_of(oracle::fake_game_forwarded().floats[0]) == 1.25f && oracle::fake_game_forwarded().args[1] == 3);
    oracle::Engine unknown_engine(t, {}, none);
    o = unknown_engine.step(known118, nullptr);
    CHECK(o.status == oracle::kForwarded);

    oracle::Engine blind(t, {}, none);
    o = blind.step(float_call(4, 9801, 2.5f, 7), nullptr);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("no prototype") != std::string::npos);

    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

using LanguageFn = int (*)();
using FatalFn = void (*)(const char *);
LanguageFn g_language = nullptr;
FatalFn g_fatal = nullptr;
const ol_cr_bindings_t *g_fake_bindings = nullptr;

uint64_t returns_language() { return static_cast<uint64_t>(g_language()); }

uint64_t reads_session() { return ol_cr_bindings_get_var(g_fake_bindings, "game.var.client_session") ? 1 : 0; }

uint64_t raises_fatal() {
    g_fatal("unit fatal");
    return 0;
}

oracle::Call plain_call(uint64_t seq, uint32_t ord, uint64_t rax) {
    oracle::Call c;
    c.seq = seq;
    c.ord = ord;
    c.has_ret = true;
    c.rax = rax;
    return c;
}

void test_fake_data() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    g_fake_bindings = b;
    g_language = reinterpret_cast<LanguageFn>(ol_cr_bindings_get_fn(b, "game.fn.get_language"));
    g_fatal = reinterpret_cast<FatalFn>(ol_cr_bindings_get_fn(b, "game.fn.fatal_error"));
    CHECK(g_language && g_fatal);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9201, "ReturnsLanguage", reinterpret_cast<void (*)(void)>(&returns_language));
    ol_cr_export_table_register(t, 9202, "ReadsSession", reinterpret_cast<void (*)(void)>(&reads_session));
    ol_cr_export_table_register(t, 9203, "RaisesFatal", reinterpret_cast<void (*)(void)>(&raises_fatal));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    oracle::Outcome o = e.step(plain_call(1, 9201, 0), nullptr);
    CHECK(o.status == oracle::kFakeAgrees && o.detail == "fake data: game.fn.get_language");
    o = e.step(plain_call(2, 9201, 7), nullptr);
    CHECK(o.status == oracle::kFakeDiffers && o.detail.find("rax: want 0x7 got 0x0") != std::string::npos);
    o = e.step(plain_call(3, 9202, 1), nullptr);
    CHECK(o.status == oracle::kFakeAgrees && o.detail == "fake data: game.var.client_session");
    o = e.step(plain_call(4, 9203, 0), nullptr);
    CHECK(o.status == oracle::kDiffer && o.detail.find("fatal_error(\"unit fatal\")") != std::string::npos);
    o = e.step(plain_call(5, 9202, 1), nullptr);
    CHECK(oracle::fake_game_fatal().empty());

    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

uint64_t dirty_one() { return 0x1; }

uint64_t returns_zero() { return 0; }

uint64_t returns_all_ones() { return 0xffffffffULL; }

uint64_t returns_seven() { return 7; }

uint64_t returns_local_object() { return 0x20000; }

int g_gate_runs = 0;

uint64_t counts_runs() {
    ++g_gate_runs;
    return 0;
}

// The plugin-host getter reads the host's value, which the fake game binds to its documented default; the call is checked against
// it, tagged as fake data, and never needs_game for an absent host value.
ol_cr_bindings_t *g_host_bindings = nullptr;

uint64_t reads_plugin_host_value() {
    auto *v = static_cast<uint32_t *>(ol_cr_bindings_get_var(g_host_bindings, "core.plugin_host_value"));
    return v ? *v : 0;
}

void test_plugin_host_value() {
    g_host_bindings = ol_cr_bindings_create();
    oracle::fake_game_install(g_host_bindings);
    CHECK(ol_cr_bindings_get_var(g_host_bindings, "core.plugin_host_value") != nullptr);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 217, "GetPluginHostValue", reinterpret_cast<void (*)(void)>(&reads_plugin_host_value));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);
    oracle::Outcome o = e.step(plain_call(1, 217, 32), nullptr);
    CHECK(o.status == oracle::kFakeAgrees && o.detail.find("core.plugin_host_value (documented default)") != std::string::npos);
    o = e.step(plain_call(2, 217, 64), nullptr);
    CHECK(o.status == oracle::kFakeDiffers && o.detail.find("want 0x40 got 0x20") != std::string::npos);
    o = e.step(plain_call(3, 217, 0), nullptr);
    CHECK(o.status == oracle::kFakeDiffers);
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(g_host_bindings);
    g_host_bindings = nullptr;
}

void test_return_rules() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 132, "ApplyLocale", reinterpret_cast<void (*)(void)>(&returns_zero));
    ol_cr_export_table_register(t, 1200, "BoolResult", reinterpret_cast<void (*)(void)>(&dirty_one));
    oracle::Protos none;
    oracle::Protos typed;
    CHECK(typed.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{
      "132":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"int64_t"},"args":[{"kind":"int","size":4,"type":"int"}]},
      "1200":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},"args":[{"kind":"int","size":1,"type":"bool"}]}}})",
                                   nullptr));
    for (const oracle::Protos *protos : {&none, &typed}) {
        oracle::Engine e(t, {}, *protos);
        CHECK(e.step(plain_call(1, 1200, 0x101), nullptr).status == oracle::kMatch);
        CHECK(e.step(plain_call(2, 1200, 0xffffff01), nullptr).status == oracle::kMatch);
        oracle::Outcome o = e.step(plain_call(3, 1200, 0x0), nullptr);
        CHECK(o.status == oracle::kDiffer && o.detail.find("ret8: want 0x0 got 0x1") != std::string::npos);
        CHECK(e.step(plain_call(4, 1200, 0x100), nullptr).status == oracle::kDiffer);
        CHECK(e.step(plain_call(5, 132, 0xffffffffULL), nullptr).status == oracle::kNoComparison);
        CHECK(e.step(plain_call(6, 132, 0x5), nullptr).status == oracle::kNoComparison);
    }
    ol_cr_export_table_destroy(t);
}

void test_exact_unless_pointer() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9301, "AllOnes", reinterpret_cast<void (*)(void)>(&returns_all_ones));
    ol_cr_export_table_register(t, 9302, "Seven", reinterpret_cast<void (*)(void)>(&returns_seven));
    ol_cr_export_table_register(t, 9303, "LocalObject", reinterpret_cast<void (*)(void)>(&returns_local_object));
    oracle::Protos protos;
    CHECK(protos.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{
      "9302":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[]},
      "9303":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[]}}})",
                                    nullptr));
    oracle::Engine e(t, {}, protos);

    oracle::Outcome o = e.step(plain_call(1, 9301, 0x10001), nullptr);
    CHECK(o.status == oracle::kDiffer && o.detail.find("rax: want 0x10001 got 0xffffffff") != std::string::npos);
    CHECK(e.step(plain_call(2, 9301, 0xffffffffULL), nullptr).status == oracle::kMatch);
    CHECK(e.step(plain_call(3, 9301, 0x10001), nullptr).status == oracle::kDiffer);

    CHECK(e.step(plain_call(4, 9302, 5), nullptr).status == oracle::kDiffer);
    CHECK(e.step(plain_call(5, 9302, 7), nullptr).status == oracle::kMatch);
    CHECK(e.step(plain_call(6, 9303, 0x10001), nullptr).status == oracle::kMatch);
    CHECK(e.step(plain_call(7, 9303, 0x10002), nullptr).status == oracle::kDiffer);
    ol_cr_export_table_destroy(t);
}

void test_unreplayable_ordinal() {
    struct Case {
        uint32_t ord;
        const char *reason;
    };
    const Case cases[] = {{1047, "RSI"}, {1051, "RBP"}, {1052, "RDI"}, {1064, "register-forwarded"},
                          {1065, "register-forwarded"}, {1072, "register-forwarded"}, {1073, "register-derived"},
                          {1208, "writer via caller stack; return unused"},
                          {1210, "stack frame"}, {1344, "RSI"},
                          {2040, "PrepareGame cannot run"}, {2042, "mapped image"}};
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    for (const Case &c : cases)
        ol_cr_export_table_register(t, c.ord, "RegisterInput", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);
    g_gate_runs = 0;
    uint64_t seq = 0;
    for (const Case &c : cases) {
        oracle::Outcome o = e.step(plain_call(++seq, c.ord, 1), nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find(c.reason) != std::string::npos);
        CHECK(e.preflight(plain_call(++seq, c.ord, 1)).has_value());
    }
    CHECK(g_gate_runs == 0);
    CHECK(e.step(plain_call(++seq, 1211, 0), nullptr).status == oracle::kUnimplemented);
    ol_cr_export_table_destroy(t);
}

// 2040 and 2042 return a bool in AL with noise above it. Only a recorded success is unreplayable (it needs a prepared core and the
// mapped image); a recorded failure runs, so a rejected null image or an InitializeGame before PrepareGame is still compared.
uint64_t returns_noise_false() { return 0x21846200; }

uint64_t returns_noise_true() { return 0xe2db1901; }

void test_prepare_game_rules() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 2040, "InitializeGame", reinterpret_cast<void (*)(void)>(&counts_runs));
    ol_cr_export_table_register(t, 2042, "PrepareGame", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);
    g_gate_runs = 0;
    for (uint32_t ord : {2040u, 2042u}) {
        const int none = g_gate_runs;
        oracle::Outcome o = e.step(plain_call(1, ord, 0x21846201), nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("recorded true") != std::string::npos);
        CHECK(e.preflight(plain_call(2, ord, 1)).has_value());
        CHECK(g_gate_runs == none);
        // A recorded false, with noise above AL or without, runs and is compared on AL alone.
        for (uint64_t recorded : {uint64_t{0}, uint64_t{0x21846200}, uint64_t{0xffffff00}}) {
            CHECK(!e.preflight(plain_call(3, ord, recorded)).has_value());
            const int before = g_gate_runs;
            CHECK(e.step(plain_call(4, ord, recorded), nullptr).status == oracle::kMatch);
            CHECK(g_gate_runs == before + 1);
        }
    }
    ol_cr_export_table_destroy(t);

    // The replay returning noise above AL agrees with a recorded bool in AL; a different AL differs.
    ol_cr_export_table_t *noisy = ol_cr_export_table_create();
    ol_cr_export_table_register(noisy, 2040, "InitializeGame", reinterpret_cast<void (*)(void)>(&returns_noise_false));
    ol_cr_export_table_register(noisy, 2042, "PrepareGame", reinterpret_cast<void (*)(void)>(&returns_noise_true));
    oracle::Engine n(noisy, {}, protos);
    CHECK(n.step(plain_call(5, 2040, 0x1100), nullptr).status == oracle::kMatch);
    oracle::Outcome o = n.step(plain_call(6, 2042, 0), nullptr);
    CHECK(o.status == oracle::kDiffer && o.detail.find("ret8: want 0x0 got 0x1") != std::string::npos);
    ol_cr_export_table_destroy(noisy);
}

// PrepareGame (2042) rejects a null image before it reads anything else, so a recorded failure with a null image replays even when
// its path argument has no dump. InitializeGame (2040) after a PrepareGame success that the replay could not reproduce runs an
// unprepared core: an agreement is then an early failure of a path the recording never took, and stays out of the strict match.
void test_prepare_game_state() {
    oracle::Protos protos;
    const char *table = R"J({"v":1,"abi":"win64","ordinals":{
      "2040":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[]},
      "2042":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
              "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":8,"type":"uint64_t"},
                      {"kind":"wstr","type":"const wchar_t *","const":true,"elem":2,"max":512},
                      {"kind":"int","size":4,"type":"uint32_t"}]}}})J";
    std::string why;
    CHECK(protos.load_sigtable_text(table, &why));
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 2040, "InitializeGame", reinterpret_cast<void (*)(void)>(&counts_runs));
    ol_cr_export_table_register(t, 2042, "PrepareGame", reinterpret_cast<void (*)(void)>(&counts_runs));
    auto prepare = [&](uint64_t seq, uint64_t image, uint64_t path, uint64_t rax) {
        oracle::Call c = plain_call(seq, 2042, rax);
        c.a[0] = image;
        c.a[1] = image ? 0x1000000 : 0;
        c.a[2] = path;
        c.a[3] = image ? 0x1234 : 0;
        return c;
    };
    {
        // The recorded failure with a null image: the path pointer has no dump and is never read.
        oracle::Engine e(t, {}, protos);
        g_gate_runs = 0;
        oracle::Outcome o = e.step(prepare(1, 0, 0x7f0000200000ULL, 0), nullptr);
        CHECK(o.status == oracle::kMatch && g_gate_runs == 1);
        // With an image, the pointers are read: no dump means no verdict.
        o = e.step(prepare(2, 0x7f0000100000ULL, 0x7f0000200000ULL, 0), nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("no dump") != std::string::npos && g_gate_runs == 1);
        // A null image that the recording says succeeded is a malformed or foreign record, and stays unreplayable as before.
        o = e.step(prepare(3, 0, 0x7f0000200000ULL, 1), nullptr);
        CHECK(o.status == oracle::kUnreplayable && g_gate_runs == 1);
    }
    {
        // InitializeGame before any PrepareGame success: the unprepared core is what the recording had; strict match.
        oracle::Engine e(t, {}, protos);
        g_gate_runs = 0;
        CHECK(e.step(plain_call(1, 2040, 0), nullptr).status == oracle::kMatch);
        // A PrepareGame failure does not prepare anything either.
        CHECK(e.step(prepare(2, 0, 0, 0), nullptr).status == oracle::kMatch);
        CHECK(e.step(plain_call(3, 2040, 0), nullptr).status == oracle::kMatch);
        CHECK(g_gate_runs == 3);
    }
    {
        // After a recorded PrepareGame success the replay never ran, a failing InitializeGame that the unprepared replay agrees with
        // is not evidence, and a disagreement still is.
        oracle::Engine e(t, {}, protos);
        g_gate_runs = 0;
        CHECK(e.step(plain_call(1, 2040, 0), nullptr).status == oracle::kMatch);
        CHECK(e.step(prepare(2, 0x7f0000100000ULL, 0x7f0000200000ULL, 1), nullptr).status == oracle::kUnreplayable);
        const int before = g_gate_runs;
        oracle::Outcome o = e.step(plain_call(3, 2040, 0), nullptr);
        CHECK(o.status == oracle::kNeedsGameRegistration && g_gate_runs == before + 1);
        CHECK(o.detail.find("PrepareGame success") != std::string::npos && o.detail.find("then match") != std::string::npos);
        // A recorded success of InitializeGame was and is unreplayable.
        CHECK(e.step(plain_call(4, 2040, 1), nullptr).status == oracle::kUnreplayable);
    }
    {
        // A disagreement is real whatever state the replay lacks: the core returned true where the recording had false.
        ol_cr_export_table_t *loud = ol_cr_export_table_create();
        ol_cr_export_table_register(loud, 2040, "InitializeGame", reinterpret_cast<void (*)(void)>(&returns_noise_true));
        ol_cr_export_table_register(loud, 2042, "PrepareGame", reinterpret_cast<void (*)(void)>(&counts_runs));
        oracle::Engine e(loud, {}, protos);
        CHECK(e.step(prepare(1, 0x7f0000100000ULL, 0x7f0000200000ULL, 1), nullptr).status == oracle::kUnreplayable);
        CHECK(e.step(plain_call(2, 2040, 0), nullptr).status == oracle::kDiffer);
        ol_cr_export_table_destroy(loud);
    }
    {
        // A malformed return record of PrepareGame leaves its success unknown: later calls are excluded too.
        oracle::Engine e(t, {}, protos);
        oracle::Call bad = prepare(1, 0x7f0000100000ULL, 0x7f0000200000ULL, 0);
        bad.ret_error = "ret record has a missing or malformed rax";
        CHECK(e.step(bad, nullptr).status == oracle::kUnreplayable);
        CHECK(e.step(plain_call(2, 2040, 0), nullptr).status == oracle::kNeedsGameRegistration);
    }
    ol_cr_export_table_destroy(t);

    // The runner settles calls the same way: the verdict of 2040 follows the PrepareGame success skipped before it.
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol_oracle_prep_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    ol_cr_export_table_t *rt = ol_cr_export_table_create();
    ol_cr_export_table_register(rt, 2040, "InitializeGame", reinterpret_cast<void (*)(void)>(&counts_runs));
    ol_cr_export_table_register(rt, 2042, "PrepareGame", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Engine re(rt, {}, protos);
    oracle::Trace trace;
    trace.calls.push_back(plain_call(1, 2040, 0));
    trace.calls.push_back(prepare(2, 0x7f0000100000ULL, 0x7f0000200000ULL, 1));
    trace.calls.push_back(plain_call(3, 2040, 0));
    for (oracle::Call &c : trace.calls) c.phase = oracle::kPhases[0];
    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    opt.batch = 2;
    std::string error;
    CHECK(oracle::run_isolated(trace, re, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"unreplayable\"") != std::string::npos);
    CHECK(line_of(3).find("\"status\":\"needs_game_registration\"") != std::string::npos);
    ol_cr_export_table_destroy(rt);
    fs::remove_all(dir);
}

// A uint8_t buffer the table calls a string is dumped up to its first NUL; a call that depends on the rest is not judged.
void test_byte_string_arg() {
    oracle::Protos t;
    std::string why;
    const char *table = R"J({"v":1,"abi":"win64","ordinals":{
      "9601":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
              "args":[{"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256}]},
      "9602":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
              "args":[{"kind":"cstr","type":"const char *","const":true,"elem":1,"max":256}]}}})J";
    CHECK(t.load_sigtable_text(table, &why));
    CHECK(t.find(9601) && t.find(9601)->byte_string_args == 1u);
    CHECK(t.find(9602) && t.find(9602)->byte_string_args == 0u);
    ol_cr_export_table_t *tab = ol_cr_export_table_create();
    ol_cr_export_table_register(tab, 9601, "ByteString", reinterpret_cast<void (*)(void)>(&counts_runs));
    ol_cr_export_table_register(tab, 9602, "Text", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Engine e(tab, {}, t);
    auto call_with = [&](uint64_t seq, uint32_t ord, std::vector<uint8_t> bytes) {
        oracle::Call c = plain_call(seq, ord, 0);
        c.a[0] = 0x7000 + seq * 0x100;
        c.in[0] = oracle::Dump{c.a[0], std::move(bytes)};
        return c;
    };
    g_gate_runs = 0;
    oracle::Outcome o = e.step(call_with(1, 9601, {0xac, 0x06, 0x00}), nullptr);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("stops at the first NUL") != std::string::npos);
    CHECK(g_gate_runs == 0);
    CHECK(e.step(call_with(2, 9601, {0xac, 0x06, 0x01}), nullptr).status != oracle::kUnreplayable);
    CHECK(e.step(call_with(3, 9602, {'a', 'b', 0}), nullptr).status != oracle::kUnreplayable);
    ol_cr_export_table_destroy(tab);
}

// A byte buffer the released spec pairs with a size argument is judged by what that size reads: 1134 with a size of 0 reads
// nothing (the spec makes it a no-op), and a dump that covers the size is enough whether or not it ends in a NUL. A size past the
// dump, or a buffer with no size argument at all, is still unreplayable.
void test_sized_buffer() {
    oracle::Protos t;
    const char *table = R"J({"v":1,"abi":"win64","ordinals":{
      "1134":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"int64_t"},
              "args":[{"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256},
                      {"kind":"int","size":4,"type":"uint32_t"}]},
      "1012":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"int64_t"},
              "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                      {"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256},
                      {"kind":"int","size":4,"type":"uint32_t"}]},
      "9603":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"int64_t"},
              "args":[{"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256},
                      {"kind":"int","size":4,"type":"uint32_t"}]}}})J";
    std::string why;
    CHECK(t.load_sigtable_text(table, &why));
    ol_cr_export_table_t *tab = ol_cr_export_table_create();
    for (uint32_t ord : {1134u, 1012u, 9603u})
        ol_cr_export_table_register(tab, ord, "Sized", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Engine e(tab, {}, t);
    // buf is arg 0 (or arg 2 for 1012); `dump` is what the shim captured, `none` leaves the pointer without a dump.
    auto call_with = [&](uint64_t seq, uint32_t ord, uint64_t size, std::vector<uint8_t> dump, bool none = false,
                         uint64_t rax = 0) {
        oracle::Call c = plain_call(seq, ord, rax);
        const int buf = ord == 1012 ? 2 : 0;
        c.a[static_cast<size_t>(buf)] = 0x7000 + seq * 0x100;
        c.a[static_cast<size_t>(buf) + 1] = size;
        if (!none) c.in[buf] = oracle::Dump{c.a[static_cast<size_t>(buf)], std::move(dump)};
        return c;
    };
    auto runs = [&](const oracle::Call &c, oracle::Outcome *out) {
        const int before = g_gate_runs;
        *out = e.step(c, nullptr);
        return g_gate_runs != before;
    };
    g_gate_runs = 0;
    oracle::Outcome o{oracle::kMatch, ""};
    // size 0 reads nothing: a one-byte NUL dump is enough, and so is no dump at all.
    CHECK(runs(call_with(1, 1134, 0, {0}), &o) && o.status == oracle::kMatch);
    // The register of a 32-bit argument carries noise above its low half.
    CHECK(runs(call_with(2, 1134, 0xdead00000000ULL, {0}), &o) && o.status == oracle::kMatch);
    CHECK(runs(call_with(3, 1134, 0, {}, true), &o) && o.status == oracle::kMatch);
    // The dump covers the size, NUL or not.
    CHECK(runs(call_with(4, 1134, 1, {0}), &o) && o.status == oracle::kMatch);
    CHECK(runs(call_with(5, 1134, 3, {0x42, 0x01, 0x00}), &o) && o.status == oracle::kMatch);
    CHECK(runs(call_with(6, 1134, 2, {0x42, 0x01, 0x00}), &o) && o.status == oracle::kMatch);
    // The size reaches past the dump: bytes the core would read were never recorded.
    CHECK(!runs(call_with(7, 1134, 5, {0x42, 0x00}), &o) && o.status == oracle::kUnreplayable);
    CHECK(o.detail.find("size argument (arg1) reads 5") != std::string::npos);
    CHECK(!runs(call_with(8, 1134, 0x100000003ULL, {0x42, 0x00}), &o) && o.status == oracle::kUnreplayable);
    CHECK(o.detail.find("reads 3") != std::string::npos);
    // A non-zero size with no dump at all is still unresolved.
    CHECK(!runs(call_with(9, 1134, 4, {}, true), &o) && o.status == oracle::kUnreplayable &&
          o.detail.find("no dump") != std::string::npos);
    // 1012 takes the packet in arg 2 and its size in arg 3.
    CHECK(runs(call_with(10, 1012, 3, {1, 2, 0}), &o) && o.status == oracle::kMatch);
    CHECK(!runs(call_with(11, 1012, 9, {1, 2, 0}), &o) && o.status == oracle::kUnreplayable &&
          o.detail.find("size argument (arg3) reads 9") != std::string::npos);
    // Without the bindings that name 1012's early exits, a size past the dump stays unreplayable whatever byte 0 holds.
    CHECK(!runs(call_with(13, 1012, 9, {0x01, 0x00}, false, 1), &o) && o.status == oracle::kUnreplayable);
    // With them, the decoder's early exits decide the call before the declared size is read (network.md, section 3.2): a wrong
    // opcode is rejected from byte 0, and a size at or below the minimum touches none of the packet. The captured return is
    // non-zero here and the core returns 0, so the call replays and differs instead of hiding as unreplayable.
    e.set_constants({{"game.const.client_chat_min_size", 4}, {"game.const.packet_client_chat", 0x42}});
    CHECK(runs(call_with(14, 1012, 9, {0x01, 0x00}, false, 1), &o) && o.status == oracle::kDiffer);
    CHECK(runs(call_with(15, 1012, 9, {0x01, 0x00}, false, 0), &o) && o.status == oracle::kMatch);
    CHECK(runs(call_with(16, 1012, 4, {0x42}, false, 1), &o) && o.status == oracle::kDiffer);
    // The right opcode and a size above the minimum still reads the payload the dump lacks.
    CHECK(!runs(call_with(17, 1012, 9, {0x42, 0x00}, false, 1), &o) && o.status == oracle::kUnreplayable &&
          o.detail.find("size argument (arg3) reads 9") != std::string::npos);
    // A size at or below the bound minimum reads none of the packet, so the pointer needs no dump either: the recorded return is
    // non-zero, the core returns 0, and the call replays and differs.
    CHECK(runs(call_with(19, 1012, 4, {}, true, 1), &o) && o.status == oracle::kDiffer);
    CHECK(runs(call_with(20, 1012, 4, {}, true, 0), &o) && o.status == oracle::kMatch);
    // Above the minimum the packet is read: no dump is still unresolved.
    CHECK(!runs(call_with(21, 1012, 5, {}, true, 1), &o) && o.status == oracle::kUnreplayable && o.detail.find("no dump") != std::string::npos);
    // 1134 has no early exit: byte 0 and the constants make no difference to it.
    CHECK(!runs(call_with(18, 1134, 9, {0x01, 0x00}, false, 1), &o) && o.status == oracle::kUnreplayable);
    e.set_constants({});
    // The minimum is not bound: the same call has no dump to read from.
    CHECK(!runs(call_with(22, 1012, 4, {}, true, 1), &o) && o.status == oracle::kUnreplayable);
    // A byte buffer the harness knows no size argument for is judged by the NUL fallback alone, whatever its other args hold.
    CHECK(!runs(call_with(12, 9603, 0, {0}), &o) && o.status == oracle::kUnreplayable &&
          o.detail.find("stops at the first NUL") != std::string::npos);
    ol_cr_export_table_destroy(tab);
}

// A packet decoder is judged unreplayable only when it needs bytes beyond the dump (which ends at the first NUL): a wrong
// opcode is rejected from byte 0 and replays, a length byte or payload past the dump does not.
uint64_t g_packet_runs = 0;

uint64_t packet_validator(const uint8_t *p) {
    ++g_packet_runs;
    if (p[0] != 0x42) return 0;
    return p[3] == 9 ? 1 : 0;
}

void test_packet_rule() {
    oracle::Protos protos;
    const char *table = R"J({"v":1,"abi":"win64","ordinals":{
      "1333":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
              "args":[{"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256}]},
      "1336":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
              "args":[{"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256}]},
      "1337":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
              "args":[{"kind":"cstr","type":"const uint8_t *","const":true,"elem":1,"max":256}]}}})J";
    CHECK(protos.load_sigtable_text(table, nullptr));
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    for (uint32_t ord : {1333u, 1336u, 1337u})
        ol_cr_export_table_register(t, ord, "Packet", reinterpret_cast<void (*)(void)>(&packet_validator));
    oracle::Engine e(t, {}, protos);
    auto call_with = [&](uint64_t seq, uint32_t ord, std::vector<uint8_t> bytes, uint64_t rax) {
        oracle::Call c = plain_call(seq, ord, rax);
        c.a[0] = 0x7000 + seq * 0x100;
        c.in[0] = oracle::Dump{c.a[0], std::move(bytes)};
        return c;
    };
    auto run = [&](uint64_t seq, uint32_t ord, std::vector<uint8_t> bytes, uint64_t rax, bool *ran) {
        const uint64_t before = g_packet_runs;
        oracle::Outcome o = e.step(call_with(seq, ord, std::move(bytes), rax), nullptr);
        *ran = g_packet_runs != before;
        return o;
    };
    bool ran = false;

    // 1337 needs the opcode and the length offset from the bindings table; without them it cannot be judged.
    oracle::Outcome o = run(1, 1337, {0x01, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("game.const.MonsterSpawnPacketId") != std::string::npos && !ran);

    // Only the opcode is bound: a wrong opcode is rejected from byte 0, so it replays without the length offset. The right opcode
    // needs the offset, and the detail names it.
    e.set_constants({{"game.const.MonsterSpawnPacketId", 0x42}});
    o = run(21, 1337, {0x01, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kMatch && ran);
    o = run(22, 1337, {0x01, 0x00}, 1, &ran);
    CHECK(o.status == oracle::kDiffer && ran);
    o = run(23, 1337, {0x42, 0x01, 0x00}, 1, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("game.const.MonsterSpawnLengthOffset") != std::string::npos && !ran);
    // Only the length offset is bound: the opcode is what decides, and it is missing.
    e.set_constants({{"game.const.MonsterSpawnLengthOffset", 3}});
    o = run(24, 1337, {0x01, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("game.const.MonsterSpawnPacketId") != std::string::npos && !ran);
    e.set_constants({{"game.const.MonsterSpawnPacketId", 0x42}, {"game.const.MonsterSpawnLengthOffset", 3},
                     {"game.const.MonsterSpawnMinLength", 5}, {"game.const.MonsterSpawnMaxLength", 40}});
    // A wrong opcode is rejected from byte 0 alone: replayed with the captured bytes, so a real difference shows.
    o = run(2, 1337, {0x01, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kMatch && ran);
    o = run(3, 1337, {0x01, 0x00}, 1, &ran);
    CHECK(o.status == oracle::kDiffer && o.detail.find("ret32: want 0x1 got 0x0") != std::string::npos && ran);
    // The right opcode and a length byte beyond the dump: the core needs bytes that were never captured.
    o = run(4, 1337, {0x42, 0x06, 0x00}, 1, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("length byte at +3 lies beyond the dump") != std::string::npos && !ran);
    // The length byte is captured but the payload it declares is not.
    o = run(5, 1337, {0x42, 0x01, 0x01, 0x09, 0x01, 0x01}, 1, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("declares 9 bytes") != std::string::npos && !ran);
    // Everything the decoder reads is captured: replayed.
    o = run(6, 1337, {0x42, 0x01, 0x01, 0x09, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00}, 1, &ran);
    CHECK(o.status == oracle::kMatch && ran);
    o = run(7, 1337, {0x42, 0x01, 0x01, 0x09, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kDiffer && ran);
    // A length outside the allowed range is rejected on the length alone.
    o = run(8, 1337, {0x42, 0x01, 0x01, 0x02, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kMatch && ran);

    // 1333 reads the length byte (at +1) before it looks at the opcode (62), so a one-byte dump is not enough.
    o = run(9, 1333, {0x00}, 0, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("length byte at +1") != std::string::npos && !ran);
    // The same with a wrong opcode and a non-zero recorded return: no opcode shortcut, the length is read first.
    o = run(13, 1333, {0x00}, 1, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("length byte at +1") != std::string::npos && !ran);
    o = run(10, 1333, {0x01, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kMatch && ran);
    // 1336 checks the opcode (168) first.
    o = run(11, 1336, {0xac, 0x06, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kMatch && ran);
    o = run(12, 1336, {0xa8, 0x00}, 0, &ran);
    CHECK(o.status == oracle::kUnreplayable && o.detail.find("length byte at +2 lies beyond the dump") != std::string::npos && !ran);
    ol_cr_export_table_destroy(t);
}

void test_malformed_registers() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol_oracle_unit_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    {
        std::ofstream f(dir / "trace.jsonl");
        const char *regs = R"("a":["0x0","0x0","0x0","0x0"],"s":[],"x":[])";
        auto call = [&](int seq) {
            f << R"({"k":"call","seq":)" << seq << R"(,"tid":1,"depth":0,"ord":9401,"t":)" << seq << "," << regs << "}\n";
        };
        call(1);
        f << R"({"k":"ret","seq":1,"rax":"0xzz","x0":"0x0"})" "\n";
        call(2);
        f << R"({"k":"ret","seq":2,"x0":"0x0"})" "\n";
        call(3);
        f << R"({"k":"ret","seq":3,"rax":"0x0","x0":"bad"})" "\n";
        call(4);
        f << R"({"k":"ret","seq":4,"rax":"0x0","x0":"0x0"})" "\n";
    }
    oracle::TracePaths paths;
    oracle::Trace trace;
    std::string error;
    CHECK(oracle::resolve_paths(dir.string(), &paths, &error) && oracle::load_trace(paths, &trace, &error));
    CHECK(trace.calls.size() == 4);
    if (trace.calls.size() == 4) {
        CHECK(!trace.calls[0].ret_error.empty() && !trace.calls[1].ret_error.empty() && !trace.calls[2].ret_error.empty());
        CHECK(trace.calls[3].ret_error.empty());
        ol_cr_export_table_t *t = ol_cr_export_table_create();
        ol_cr_export_table_register(t, 9401, "CountsRuns", reinterpret_cast<void (*)(void)>(&counts_runs));
        oracle::Protos protos;
        oracle::Engine e(t, {}, protos);
        g_gate_runs = 0;
        for (size_t k = 0; k < 3; ++k) {
            CHECK(e.preflight(trace.calls[k]).has_value());
            oracle::Outcome o = e.step(trace.calls[k], nullptr);
            CHECK(o.status == oracle::kUnreplayable && o.detail.find("ret record has a missing or malformed") != std::string::npos);
        }
        CHECK(g_gate_runs == 0);
        CHECK(!e.preflight(trace.calls[3]).has_value());
        CHECK(e.step(trace.calls[3], nullptr).status == oracle::kMatch);
        CHECK(g_gate_runs == 1);
        ol_cr_export_table_destroy(t);
    }
    fs::remove_all(dir);
}

uint64_t faults_when_run() {
    std::abort();
}


uint64_t reads_arg0(uint64_t p) { return *reinterpret_cast<volatile uint64_t *>(p + 8); }

// Follows a pointer-shaped word stored in the dumped argument.
uint64_t reads_through_dumped_word(uint64_t p) {
    return *reinterpret_cast<volatile uint64_t *>(*reinterpret_cast<volatile uint64_t *>(p) + 8);
}

void test_runner_verdicts() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol_oracle_run_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9501, "ReturnsZero", reinterpret_cast<void (*)(void)>(&returns_zero));
    ol_cr_export_table_register(t, 9502, "AbortsWhenRun", reinterpret_cast<void (*)(void)>(&faults_when_run));
    ol_cr_export_table_register(t, 9503, "ReturnsOne", reinterpret_cast<void (*)(void)>(&dirty_one));
    ol_cr_export_table_register(t, 9504, "ReturnsZeroOutsideTheGroup", reinterpret_cast<void (*)(void)>(&returns_zero));
    ol_cr_export_table_register(t, 9505, "ReadsThroughAnIntArg", reinterpret_cast<void (*)(void)>(&reads_arg0));
    ol_cr_export_table_register(t, 9506, "ReadsThroughADumpedWord", reinterpret_cast<void (*)(void)>(&reads_through_dumped_word));
    ol_cr_export_table_register(t, 168, "ReadsThroughADocumentedPointer", reinterpret_cast<void (*)(void)>(&reads_arg0));
    oracle::Protos protos;
    std::string proto_error;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{"9505":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
              "args":[{"kind":"int","size":8,"type":"uint64_t"}]},
              "9506":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
              "args":[{"kind":"ptr","type":"void *","elem":8,"max":8}]},
              "168":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
              "args":[{"kind":"int","size":8,"type":"uint64_t"}]}}})J", &proto_error));
    oracle::Engine e(t, {}, protos);
    e.set_registration_misses({{9501, "game.const.unit_a"}, {9502, "game.const.unit_a"}, {9503, "game.const.unit_a"}});

    oracle::Trace trace;
    trace.calls.push_back(plain_call(1, 9501, 0));
    trace.calls.push_back(plain_call(2, 9503, 0));
    oracle::Call bad = plain_call(3, 9502, 0);
    bad.ret_error = "ret record has a missing or malformed rax";
    trace.calls.push_back(bad);
    trace.calls.push_back(plain_call(4, 9502, 0));
    oracle::Call missing_export = plain_call(5, 9599, 0);
    trace.calls.push_back(missing_export);
    trace.calls.push_back(plain_call(6, 9504, 0));
    oracle::Call int_ptr = plain_call(7, 9505, 0);
    int_ptr.a[0] = 0x7f0000100000ULL;
    trace.calls.push_back(int_ptr);
    // The same read through an argument the released spec documents as a pointer.
    oracle::Call doc_ptr = plain_call(8, 168, 0);
    doc_ptr.a[0] = 0x7f0000100000ULL;
    trace.calls.push_back(doc_ptr);
    // A pointer-shaped word inside a dump, wrongly dereferenced by the core, stays a crash.
    oracle::Call dumped_word = plain_call(9, 9506, 0);
    dumped_word.a[0] = 0x7000;
    dumped_word.in[0] = oracle::Dump{0x7000, {0, 0, 0x10, 0, 0, 0x7f, 0, 0}};
    trace.calls.push_back(dumped_word);
    for (oracle::Call &c : trace.calls) c.phase = oracle::kPhases[0];

    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    opt.batch = 2;
    std::string error;
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"needs_game_registration\"") != std::string::npos);
    CHECK(line_of(1).find("game.const.unit_a (then match") != std::string::npos);
    CHECK(line_of(1).find("\"registration_miss\":\"game.const.unit_a\"") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"differ\"") != std::string::npos);
    CHECK(line_of(2).find("\"registration_miss\":\"game.const.unit_a\"") != std::string::npos);
    CHECK(line_of(3).find("\"status\":\"unreplayable\"") != std::string::npos);
    CHECK(line_of(3).find("registration_miss") == std::string::npos);
    CHECK(line_of(4).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(4).find("\"registration_miss\":\"game.const.unit_a\"") != std::string::npos);
    CHECK(line_of(6).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(6).find("registration_miss") == std::string::npos);
    CHECK(line_of(5).find("\"status\":\"unimplemented\"") != std::string::npos);
    // An int arg that merely looks like a pointer is a scalar the core wrongly dereferenced: a crash, not game memory.
    CHECK(line_of(7).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(9).find("\"status\":\"crash\"") != std::string::npos);
    // The released spec documents ordinal 168's first arg as a pointer the capture typed as an integer: game memory.
    CHECK(line_of(8).find("\"status\":\"unreplayable\"") != std::string::npos);
    CHECK(line_of(8).find("ptr arg0 faulted (documented as a pointer") != std::string::npos);
    ol_cr_export_table_destroy(t);
    fs::remove_all(dir);
}

// An ordinal that reaches an unbound variable runs in a throwaway process, so what the retried call changes never reaches a
// later call, and the outcome that came after the miss is kept.
int g_iso_state = 0;
int g_iso_state2 = 0;
ol_cr_bindings_t *g_iso_bindings = nullptr;

void touch_unbound_variable() {
    auto *v = static_cast<volatile int *>(ol_cr_bindings_get_var(g_iso_bindings, "game.var.unit_iso"));
    (void)*v;
}

uint64_t iso_touches_and_mutates() {
    touch_unbound_variable();
    g_iso_state = 1;
    return 0;
}

uint64_t iso_state() { return static_cast<uint64_t>(g_iso_state); }

uint64_t iso_touches_when_asked(uint64_t ask) {
    if (ask) touch_unbound_variable();
    g_iso_state2 = 7;
    return 0;
}

uint64_t iso_state2() { return static_cast<uint64_t>(g_iso_state2); }

void test_guard_isolation() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol_oracle_iso_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    CHECK(oracle::hook::install());
    g_iso_bindings = ol_cr_bindings_create();
    g_iso_state = g_iso_state2 = 0;
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9611, "TouchesAndMutates", reinterpret_cast<void (*)(void)>(&iso_touches_and_mutates));
    ol_cr_export_table_register(t, 9612, "ReadsState", reinterpret_cast<void (*)(void)>(&iso_state));
    ol_cr_export_table_register(t, 9613, "TouchesWhenAsked", reinterpret_cast<void (*)(void)>(&iso_touches_when_asked));
    ol_cr_export_table_register(t, 9614, "ReadsState2", reinterpret_cast<void (*)(void)>(&iso_state2));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    oracle::Trace trace;
    auto add = [&](uint32_t ord, uint64_t arg0, uint64_t rax) {
        oracle::Call c = plain_call(trace.calls.size() + 1, ord, rax);
        c.a[0] = arg0;
        c.phase = oracle::kPhases[0];
        trace.calls.push_back(c);
    };
    add(9611, 0, 0);  // 1: reaches the unbound variable, then changes state and returns what was recorded
    add(9612, 0, 0);  // 2: the state is untouched (a retry in place would have left 1 behind)
    add(9611, 0, 0);  // 3: the ordinal is now known to reach the variable
    add(9612, 0, 0);  // 4
    add(9613, 1, 0);  // 5: another ordinal reaches the variable on its first call
    add(9613, 0, 0);  // 6: the same ordinal without reaching it: its effects are applied
    add(9614, 0, 7);  // 7: the state call 6 set
    add(9614, 0, 7);  // 8: and again, past a batch boundary
    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    opt.batch = 2;
    std::string error;
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    for (int seq : {1, 3, 5}) {
        CHECK(line_of(seq).find("\"status\":\"needs_game\"") != std::string::npos);
        CHECK(line_of(seq).find("game.var.unit_iso") != std::string::npos);
        // What the call did after the miss is kept: it returned what was recorded.
        CHECK(line_of(seq).find("(then match") != std::string::npos);
        CHECK(line_of(seq).find("\"secondary\":\"match\"") != std::string::npos);
    }
    CHECK(line_of(2).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(4).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(6).find("\"status\":\"needs_game\"") == std::string::npos && line_of(6).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(7).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(8).find("\"status\":\"match\"") != std::string::npos);
    size_t lines = 0;
    for (char ch : results) lines += ch == '\n';
    CHECK(lines == 8);
    // The parent process saw none of it.
    CHECK(g_iso_state == 0 && g_iso_state2 == 0);
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(g_iso_bindings);
    g_iso_bindings = nullptr;
    fs::remove_all(dir);
}

// Retry permission belongs to the throwaway process alone. Two different ordinals that each reach an unbound variable, each
// followed at once by a read of what it changed, across a batch boundary: the second must not be retried in the live worker
// (a flag the first one's throwaway process left behind would let it commit its state).
int g_iso_a = 0;
int g_iso_b = 0;
int g_iso_c = 0;
volatile int *g_iso_shared_count = nullptr;

void touch_named_variable(const char *name) {
    auto *v = static_cast<volatile int *>(ol_cr_bindings_get_var(g_iso_bindings, name));
    (void)*v;
}

uint64_t iso_a_touches() {
    touch_named_variable("game.var.unit_iso_a");
    g_iso_a = 1;
    return 0;
}
uint64_t iso_a_read() { return static_cast<uint64_t>(g_iso_a); }
uint64_t iso_b_touches() {
    touch_named_variable("game.var.unit_iso_b");
    g_iso_b = 1;
    return 0;
}
uint64_t iso_b_read() { return static_cast<uint64_t>(g_iso_b); }

// arg 1: reaches the variable. arg 2: reaches it only the second time it runs anywhere (a counter in shared memory), so a
// throwaway process sees a clean run and the rerun that applies the effects does not.
uint64_t iso_c_touches_second_time(uint64_t mode) {
    if (mode == 1 || (mode == 2 && __sync_fetch_and_add(g_iso_shared_count, 1) >= 1)) touch_named_variable("game.var.unit_iso_c");
    g_iso_c = 1;
    // arg 3: never reaches the variable and returns how many times it has run anywhere (a second counter in shared memory), so
    // the throwaway process's probe returns 1 and the rerun that applies the effects returns 2.
    if (mode == 3) return static_cast<uint64_t>(__sync_add_and_fetch(g_iso_shared_count + 1, 1));
    return 0;
}
uint64_t iso_c_read() { return static_cast<uint64_t>(g_iso_c); }

void test_guard_isolation_retry_stays_local() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol_oracle_iso2_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    CHECK(oracle::hook::install());
    g_iso_bindings = ol_cr_bindings_create();
    g_iso_a = g_iso_b = g_iso_c = 0;
    void *shared = mmap(nullptr, 2 * sizeof(int), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(shared != MAP_FAILED);
    g_iso_shared_count = new (shared) int[2]{0, 0};
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9621, "ATouches", reinterpret_cast<void (*)(void)>(&iso_a_touches));
    ol_cr_export_table_register(t, 9622, "AReads", reinterpret_cast<void (*)(void)>(&iso_a_read));
    ol_cr_export_table_register(t, 9623, "BTouches", reinterpret_cast<void (*)(void)>(&iso_b_touches));
    ol_cr_export_table_register(t, 9624, "BReads", reinterpret_cast<void (*)(void)>(&iso_b_read));
    ol_cr_export_table_register(t, 9625, "CTouchesSecondTime", reinterpret_cast<void (*)(void)>(&iso_c_touches_second_time));
    ol_cr_export_table_register(t, 9626, "CReads", reinterpret_cast<void (*)(void)>(&iso_c_read));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    oracle::Trace trace;
    auto add = [&](uint32_t ord, uint64_t arg0, uint64_t rax = 0) {
        oracle::Call c = plain_call(trace.calls.size() + 1, ord, rax);
        c.a[0] = arg0;
        c.phase = oracle::kPhases[0];
        trace.calls.push_back(c);
    };
    add(9621, 0);  // 1: reaches the variable first (the ordinal becomes known), retried only in its throwaway process
    add(9622, 0);  // 2: nothing changed
    add(9623, 0);  // 3: a different ordinal reaches its own variable, past the batch boundary
    add(9624, 0);  // 4: its state is untouched too
    add(9625, 1);  // 5: reaches the variable: the ordinal is known now
    add(9625, 2);  // 6: clean in the throwaway process, then reaches it in the rerun that applies its effects
    add(9626, 0);  // 7: the rerun was not retried, so what it would have changed is not there
    add(9625, 3, 1);  // 8: clean both times; the probe returns the recorded 1, the live rerun returns 2
    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    opt.batch = 2;
    std::string error;
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    for (int seq : {1, 3, 5}) CHECK(line_of(seq).find("\"status\":\"needs_game\"") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(4).find("\"status\":\"match\"") != std::string::npos);
    // The throwaway process saw call 6 run clean, but the rerun that applies its effects reached the variable: that guard miss is
    // the verdict, and the clean probe is not a match.
    CHECK(line_of(6).find("\"status\":\"needs_game\"") != std::string::npos);
    CHECK(line_of(6).find("\"status\":\"match\"") == std::string::npos);
    CHECK(line_of(7).find("\"status\":\"match\"") != std::string::npos);
    // The live rerun is the call's verdict: the probe agreed with the recording, the rerun did not.
    CHECK(line_of(8).find("\"status\":\"differ\"") != std::string::npos);
    CHECK(line_of(8).find("\"status\":\"match\"") == std::string::npos);
    size_t lines = 0;
    for (char ch : results) lines += ch == '\n';
    CHECK(lines == 8);
    CHECK(g_iso_a == 0 && g_iso_b == 0 && g_iso_c == 0);
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(g_iso_bindings);
    g_iso_bindings = nullptr;
    munmap(shared, 2 * sizeof(int));
    fs::remove_all(dir);
}

// An invented bindings table: only const and field values are read, and the fake game's own bindings win.
void test_value_bindings() {
    const char *toml = R"(# invented table for the unit test
schema = "olp-bindings/1"

[image]
key = "unit-image"
size_of_image = 0x1000

[[binding]]
name = "game.const.unit_vb_hex"
kind = "const"
value = 0x2A
evidence_ref = "unit:ignored"

[[binding]]
name = "game.const.unit_vb_neg"
kind = "const"
value = -3 # comment

[[binding]]
name = "game.field.unit_vb_off"
kind = "field"
value = 1_6

[[binding]]
name = "game.field.unit_vb_neg_dec"
kind = "field"
value = -24

[[binding]]
name = "game.field.unit_vb_neg_hex"
kind = "field"
value = -0x1c

[[binding]]
name = "game.field.unit_vb_zero"
kind = "field"
value = 0

[[binding]]
name = "game.fn.unit_vb_fn"
kind = "fn"
rva = 0x10

[[binding]]
name = "game.var.unit_vb_var"
kind = "var"
value = 7

[[binding]]
name = "game.const.unit_vb_wrongkind"
kind = "field"
value = 5

[[binding]]
name = "game.const.unit_vb_bad"
kind = "const"
value = "text"

[[binding]]
name = "game.const.act_count"
kind = "const"
value = 99

[[stub]]
name = "game.const.unit_vb_stub"
policy = "off"
value = 4
)";
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    const intptr_t fake_acts = ol_cr_bindings_get_const(b, "game.const.act_count");
    CHECK(fake_acts != 99);
    std::istringstream in(toml);
    oracle::ValueBindingStats st;
    std::string err;
    CHECK(oracle::apply_value_bindings(in, b, &st, &err));
    CHECK(st.consts == 2 && st.fields == 4 && st.kept_fake == 1);
    CHECK(st.ignored == 4);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_vb_hex") == 42);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_vb_neg") == -3);
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_vb_off") == 16);
    CHECK(ol_cr_bindings_is_bound(b, "game.field.unit_vb_neg_dec", OL_CR_BIND_FIELD));
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_vb_neg_dec") == -24);
    CHECK(ol_cr_bindings_is_bound(b, "game.field.unit_vb_neg_hex", OL_CR_BIND_FIELD));
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_vb_neg_hex") == -28);
    CHECK(ol_cr_bindings_is_bound(b, "game.field.unit_vb_zero", OL_CR_BIND_FIELD));
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_vb_zero") == 0);
    CHECK(!ol_cr_bindings_is_bound(b, "game.field.unit_vb_unbound", OL_CR_BIND_FIELD));
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_vb_unbound") == 0);
    CHECK(ol_cr_bindings_get_const(b, "game.const.act_count") == fake_acts);
    ol_cr_binding_kind_t kind;
    ol_cr_binding_value_t value{};
    CHECK(!ol_cr_bindings_get(b, "game.const.unit_vb_bad", &kind, &value));
    CHECK(!ol_cr_bindings_get(b, "game.const.unit_vb_wrongkind", &kind, &value));
    CHECK(!ol_cr_bindings_get(b, "game.const.unit_vb_stub", &kind, &value));
    // Functions and variables stay unbound: the lookup hands out the miss-recording stand-in, never a table value.
    CHECK(oracle::hook::var_for_address(reinterpret_cast<uintptr_t>(ol_cr_bindings_get_var(b, "game.var.unit_vb_var"))) !=
          nullptr);
    CHECK(!oracle::load_value_bindings("/nonexistent/dir/table.toml", b, &st, &err));
    CHECK(!oracle::load_value_bindings("/some/where/evidence/table.toml", b, &st, &err) &&
          err.find("evidence") != std::string::npos);
    ol_cr_bindings_destroy(b);
}

// Text inside a value that spans lines is part of that value: a key that is not read can hold lines that look like
// bindings, and none of them is one.
void test_bindings_multiline_values() {
    const char *toml = R"TOML(schema = "olp-bindings/1"

[[binding]]
name = "game.const.unit_ml_real"
kind = "const"
value = 5
evidence_ref = """
name = "game.const.unit_ml_smuggled"
kind = "const"
value = 77
[[binding]]
name = "game.const.unit_ml_second"
kind = "const"
value = 78
"""
note = '''
value = 99
'''
refs = [
  "a",   # value = 100
  "name = 'game.const.unit_ml_array'",
  "]",
]
tail = { text = "x" }

[[binding]]
name = "game.field.unit_ml_field"
kind = "field"
value = 12

[[binding]]
name = "game.const.unit_ml_value_text"
kind = "const"
value = """
7
"""
)TOML";
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    std::istringstream in(toml);
    oracle::ValueBindingStats st;
    std::string err;
    CHECK(oracle::apply_value_bindings(in, b, &st, &err));
    CHECK(st.consts == 1 && st.fields == 1 && st.ignored == 1);
    CHECK(ol_cr_bindings_get_const(b, "game.const.unit_ml_real") == 5);
    CHECK(ol_cr_bindings_get_field(b, "game.field.unit_ml_field") == 12);
    ol_cr_binding_kind_t kind;
    ol_cr_binding_value_t value{};
    for (const char *name : {"game.const.unit_ml_smuggled", "game.const.unit_ml_second", "game.const.unit_ml_array",
                             "game.const.unit_ml_value_text"})
        CHECK(!ol_cr_bindings_get(b, name, &kind, &value));
    ol_cr_bindings_destroy(b);

    // A value that never closes, or a line that is no `key = value`, stops the read instead of binding from a guess.
    const std::string head = "[[binding]]\nname = \"game.const.unit_ml_open\"\nkind = \"const\"\nvalue = 3\n";
    for (const std::string &bad : {head + "ref = \"\"\"\nvalue = 4\n", head + "ref = [\n\"a\",\n", head + "ref = \"open\n",
                                   head + "stray line\n", std::string("[[binding\nname = \"x\"\n")}) {
        ol_cr_bindings_t *c = ol_cr_bindings_create();
        std::istringstream bad_in(bad);
        oracle::ValueBindingStats bst;
        std::string bad_err;
        CHECK(!oracle::apply_value_bindings(bad_in, c, &bst, &bad_err) && !bad_err.empty());
        CHECK(ol_cr_bindings_get_const(c, "game.const.unit_ml_open") == 0);
        ol_cr_bindings_destroy(c);
    }
}

// A symlink that resolves into an evidence directory is refused as the evidence file itself is, whatever it is called.
void test_bindings_symlink_into_evidence() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / ("ol_oracle_vb_" + std::to_string(::getpid()));
    fs::remove_all(root);
    fs::create_directories(root / "evidence");
    fs::create_directories(root / "plain");
    const char *table = "[[binding]]\nname = \"game.const.unit_vb_link\"\nkind = \"const\"\nvalue = 9\n";
    {
        std::ofstream(root / "evidence" / "x.toml") << table;
        std::ofstream(root / "plain" / "y.toml") << table;
    }
    std::error_code ec;
    fs::create_symlink(root / "evidence" / "x.toml", root / "plain" / "alias.toml", ec);
    CHECK(!ec);
    fs::create_directory_symlink(root / "evidence", root / "plain" / "dir_alias", ec);
    CHECK(!ec);
    fs::create_symlink("alias.toml", root / "plain" / "chain.toml", ec);
    CHECK(!ec);
    fs::create_symlink(root / "plain" / "y.toml", root / "plain" / "ok_link.toml", ec);
    CHECK(!ec);

    for (const char *name : {"alias.toml", "dir_alias/x.toml", "chain.toml"}) {
        ol_cr_bindings_t *b = ol_cr_bindings_create();
        oracle::ValueBindingStats st;
        std::string err;
        CHECK(!oracle::load_value_bindings((root / "plain" / name).string(), b, &st, &err));
        CHECK(err.find("evidence") != std::string::npos);
        CHECK(st.consts == 0 && ol_cr_bindings_get_const(b, "game.const.unit_vb_link") == 0);
        ol_cr_bindings_destroy(b);
    }
    // A path that names the evidence directory and leaves it again is refused as given, before it is normalised.
    for (const std::string &name : {(root / "evidence" / ".." / "plain" / "y.toml").string(), (root / "evidence" / "..").string(),
                                    (root / "plain" / ".." / "evidence" / "x.toml").string()}) {
        ol_cr_bindings_t *b = ol_cr_bindings_create();
        oracle::ValueBindingStats st;
        std::string err;
        CHECK(!oracle::load_value_bindings(name, b, &st, &err));
        CHECK(err.find("evidence") != std::string::npos);
        CHECK(st.consts == 0 && ol_cr_bindings_get_const(b, "game.const.unit_vb_link") == 0);
        ol_cr_bindings_destroy(b);
    }
    // A symlink to an ordinary file still loads, and so does the file itself.
    for (const char *name : {"ok_link.toml", "y.toml"}) {
        ol_cr_bindings_t *b = ol_cr_bindings_create();
        oracle::ValueBindingStats st;
        std::string err;
        CHECK(oracle::load_value_bindings((root / "plain" / name).string(), b, &st, &err));
        CHECK(st.consts == 1 && ol_cr_bindings_get_const(b, "game.const.unit_vb_link") == 9);
        ol_cr_bindings_destroy(b);
    }
    fs::remove_all(root);
}

uint64_t sum_fourteen(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6,
                      uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11, uint64_t a12, uint64_t a13) {
    return a0 + a1 * 2 + a2 * 3 + a3 * 4 + a4 * 5 + a5 * 6 + a6 * 7 + a7 * 8 + a8 * 9 + a9 * 10 + a10 * 11 +
           a11 * 12 + a12 * 13 + a13 * 14;
}

void write_out_u32(uint32_t *out, uint32_t v) { *out = v; }

void void_uses_fake_data() {
    auto *fn = reinterpret_cast<int (*)()>(ol_cr_bindings_get_fn(g_host_bindings, "game.fn.get_language"));
    if (fn) (void)fn();
}

using NativeCreateFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
NativeCreateFn g_native_create_slot = nullptr;

uint64_t forwards_fourteen(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6,
                           uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11, uint64_t a12,
                           uint64_t a13) {
    return g_native_create_slot(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13);
}

void test_many_args() {
    std::string sig = R"({"v":1,"abi":"win64","ordinals":{"210":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[)";
    for (int k = 0; k < 14; ++k) {
        if (k) sig += ",";
        sig += R"({"kind":"int","size":8,"type":"uint64_t"})";
    }
    sig += "]}}}";
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(sig, &err));
    const oracle::Proto *p = protos.find(210);
    CHECK(p != nullptr && p->args.size() == 14 && p->ret == 'q');

    std::array<uint64_t, oracle::kArgSlots> a{};
    for (size_t k = 0; k < 14; ++k) a[k] = k + 1;
    oracle::Packed packed = oracle::pack_args(p, a, {});
    oracle::InvokeResult r = oracle::invoke(reinterpret_cast<void *>(&sum_fourteen), packed, 'q');
    uint64_t want = 0;
    for (uint64_t k = 0; k < 14; ++k) want += (k + 1) * (k + 1);
    CHECK(r.rax == want);

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 210, "Sum14", reinterpret_cast<void (*)(void)>(&sum_fourteen));
    oracle::Engine e(t, {}, protos);
    oracle::Call full = plain_call(1, 210, want);
    full.a = a;
    full.recorded_args = 14;
    CHECK(e.step(full, nullptr).status == oracle::kMatch);

    oracle::Call short_trace = full;
    short_trace.seq = 2;
    short_trace.recorded_args = 12;
    oracle::Outcome blocked = e.step(short_trace, nullptr);
    CHECK(blocked.status == oracle::kUnreplayable && blocked.detail.find("trace recorded 12") != std::string::npos);

    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    g_native_create_slot = reinterpret_cast<NativeCreateFn>(ol_cr_bindings_get_fn(b, "game.fn.native_game_create"));
    CHECK(g_native_create_slot != nullptr);
    ol_cr_export_table_t *tf = ol_cr_export_table_create();
    ol_cr_export_table_register(tf, 210, "Fwd14", reinterpret_cast<void (*)(void)>(&forwards_fourteen));
    oracle::Engine ef(tf, {}, protos);
    oracle::Call fwd = full;
    fwd.seq = 3;
    fwd.rax = 0x42;
    oracle::Outcome fo = ef.step(fwd, nullptr);
    CHECK(fo.status == oracle::kForwarded && fo.detail == "game.fn.native_game_create");
    CHECK(oracle::fake_game_forwarded().args[13] == 14);
    ol_cr_export_table_destroy(tf);
    ol_cr_bindings_destroy(b);
    ol_cr_export_table_destroy(t);
}

void test_no_comparison() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    g_host_bindings = b;
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9701, "VoidVoid", reinterpret_cast<void (*)(void)>(&returns_zero));
    ol_cr_export_table_register(t, 9702, "VoidArg", reinterpret_cast<void (*)(void)>(&returns_zero));
    ol_cr_export_table_register(t, 9703, "VoidOut", reinterpret_cast<void (*)(void)>(&write_out_u32));
    ol_cr_export_table_register(t, 9704, "VoidFake", reinterpret_cast<void (*)(void)>(&void_uses_fake_data));
    oracle::Protos protos;
    CHECK(protos.load_sigtable_text(R"({"v":1,"abi":"win64","ordinals":{
      "9701":{"sret":false,"variadic":false,"ret":{"kind":"void","type":"void"},"args":[]},
      "9702":{"sret":false,"variadic":false,"ret":{"kind":"void","type":"void"},"args":[{"kind":"int","size":4,"type":"int"}]},
      "9703":{"sret":false,"variadic":false,"ret":{"kind":"void","type":"void"},"args":[{"kind":"fixed","size":4,"dump":4,"type":"uint32_t *","const":false},{"kind":"int","size":4,"type":"uint32_t"}]},
      "9704":{"sret":false,"variadic":false,"ret":{"kind":"void","type":"void"},"args":[]}}})",
                                    nullptr));
    oracle::Engine e(t, {}, protos);

    oracle::Outcome vv = e.step(plain_call(1, 9701, 0), nullptr);
    CHECK(vv.status == oracle::kNoComparison && vv.detail.find("void(void)") != std::string::npos);

    oracle::Outcome va = e.step(plain_call(2, 9702, 0), nullptr);
    CHECK(va.status == oracle::kNoComparison && va.detail.find("no out buffers") != std::string::npos);

    oracle::Outcome vf = e.step(plain_call(3, 9704, 0), nullptr);
    CHECK(vf.status == oracle::kNoComparison);

    oracle::Call with_out = plain_call(4, 9703, 0);
    with_out.a[0] = 0x20001000;
    with_out.a[1] = 0x11223344;
    with_out.in[0] = oracle::Dump{0x20001000, {0, 0, 0, 0}};
    with_out.out[0] = oracle::Dump{0x20001000, {0x44, 0x33, 0x22, 0x11}};
    CHECK(e.step(with_out, nullptr).status == oracle::kMatch);

    with_out.seq = 5;
    with_out.out[0] = oracle::Dump{0x20001000, {0x99, 0x33, 0x22, 0x11}};
    CHECK(e.step(with_out, nullptr).status == oracle::kDiffer);

    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
    g_host_bindings = nullptr;
}

void test_is_bound_miss() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::hook::Sink sink{};
    sink.in_call = 1;
    oracle::hook::set_sink(&sink);
    CHECK(!ol_cr_bindings_is_bound(b, "game.fn.ft_get_char_index", OL_CR_BIND_FN));
    CHECK(std::string(sink.names, sink.len) == "game.fn.ft_get_char_index");
    CHECK(!ol_cr_bindings_is_bound(b, "core.config.floor_item_display_limit", OL_CR_BIND_VAR));
    CHECK(std::string(sink.names, sink.len) == "game.fn.ft_get_char_index, core.config.floor_item_display_limit");
    oracle::hook::set_sink(nullptr);
    ol_cr_bindings_destroy(b);
}
void test_fake_game_registration_and_resize() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    // Cached at registration with no real single value: left unbound so the miss still demotes the verdict.
    CHECK(!ol_cr_bindings_is_bound(b, "game.const.loader_plugin_frame_size", OL_CR_BIND_CONST));
    CHECK(!ol_cr_bindings_is_bound(b, "game.field.level_entry.activation_count", OL_CR_BIND_FIELD));
    CHECK(ol_cr_bindings_is_bound(b, "game.fn.stat_desc_order_resize", OL_CR_BIND_FN));
    using ResizeFn = void (*)(void *, uint64_t);
    auto resize = reinterpret_cast<ResizeFn>(ol_cr_bindings_get_fn(b, "game.fn.stat_desc_order_resize"));
    CHECK(resize != nullptr);
    struct Vec {
        uint16_t *data;
        uint64_t size;
        uint64_t capacity;
    } v{reinterpret_cast<uint16_t *>(0xdeadbeefULL), 99, 99};
    oracle::fake_game_begin_call(0);
    resize(&v, 4);
    CHECK(oracle::fake_game_fake_data().find("game.fn.stat_desc_order_resize") != std::string::npos);
    CHECK(v.data != nullptr && v.size == 4 && v.capacity >= 4);
    v.data[0] = 11;
    v.data[3] = 44;
    CHECK(v.data[0] == 11 && v.data[3] == 44);
    resize(&v, 0);
    CHECK(v.data == nullptr && v.size == 0);
    ol_cr_bindings_destroy(b);
}
struct ViewTarget {
    const char *data;
    uint64_t len;
};

uint32_t sum_view_bytes(const ViewTarget *v) {
    if (!v || !v->data) return 0;
    uint32_t s = 0;
    for (uint64_t i = 0; i < v->len; ++i) s += static_cast<uint8_t>(v->data[i]);
    return s;
}

struct ContainerStruct {
    uint64_t count;
    const uint8_t *entries;
};

int64_t entry_offset_and_touch(ContainerStruct *c, const uint8_t *elem) {
    if (!c || !c->entries || !elem) return -1;
    c->count += 1;
    return elem - c->entries;
}

uint64_t read_nested_ptr(const uint64_t *outer) {
    const auto *mid = reinterpret_cast<const uint64_t *>(outer[0]);
    return mid[0];
}

void test_hidden_and_sub_parsing() {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / ("ol_oracle_hidden_" + std::to_string(getpid()));
    fs::create_directories(dir);
    fs::path tr_path = dir / "trace.jsonl";
    {
        std::ofstream f(tr_path);
        f << "{\"k\":\"call\",\"seq\":1,\"tid\":7,\"depth\":0,\"ord\":1344,\"t\":10,"
          << "\"a\":[\"0x20001010\",\"0x0\",\"0x0\",\"0x0\"],\"s\":[],\"x\":[\"0x0\",\"0x0\",\"0x0\",\"0x0\"],"
          << "\"in\":{\"0\":{\"p\":\"0x20001010\",\"n\":4,\"hex\":\"45787000\"}},"
          << "\"hidden\":{\"rsi\":{\"p\":\"0x30001000\",\"n\":4,\"hex\":\"01020304\"}},"
          << "\"sub\":[{\"p\":\"0x20001000\",\"n\":4,\"hex\":\"636f6c00\"}]}\n";
        f << "{\"k\":\"ret\",\"seq\":1,\"tid\":7,\"ord\":1344,\"t\":20,\"rax\":\"0x1\",\"x0\":\"0x0\","
          << "\"hidden_out\":{\"rsi\":{\"p\":\"0x30001000\",\"n\":4,\"hex\":\"01020305\"}},"
          << "\"sub_out\":[{\"p\":\"0x20001000\",\"n\":4,\"hex\":\"636f6c00\"}]}\n";
    }
    oracle::TracePaths paths;
    oracle::Trace tr;
    std::string err;
    CHECK(oracle::resolve_paths(tr_path.string(), &paths, &err));
    CHECK(oracle::load_trace(paths, &tr, &err));
    CHECK(tr.calls.size() == 1);
    const oracle::Call &c = tr.calls[0];
    CHECK(c.hidden.count("rsi") == 1 && c.hidden.at("rsi").p == 0x30001000ULL && c.hidden.at("rsi").bytes.size() == 4);
    CHECK(c.hidden_out.count("rsi") == 1 && c.hidden_out.at("rsi").bytes[3] == 5);
    CHECK(c.sub.size() == 1 && c.sub[0].p == 0x20001000ULL && c.sub[0].bytes.size() == 4);
    CHECK(c.sub_out.size() == 1 && c.sub_out[0].p == 0x20001000ULL);
    fs::remove_all(dir);
}

void test_ordinal_1344_replay() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 1344, "TxtExpansionRowTest",
                                reinterpret_cast<void (*)(void)>(&ol_cr_noname_1344_row_check));
    oracle::Protos protos = oracle::Protos::builtin();
    oracle::Engine e(t, {}, protos);

    auto make_reader = [](uint64_t base, uint64_t size, uint32_t cols) {
        std::vector<uint8_t> buf(40, 0);
        std::memcpy(buf.data() + 0, &base, sizeof base);
        std::memcpy(buf.data() + 8, &size, sizeof size);
        std::memcpy(buf.data() + 0x24, &cols, sizeof cols);
        return buf;
    };

    // Missing reader->base dump stays unreplayable instead of faulting or fabricating header bytes.
    {
        oracle::Call c = plain_call(1, 1344, 1);
        c.a[0] = 0x20001020ULL;
        c.a[1] = 0x11111111ULL;
        c.in[0] = oracle::Dump{0x20001020ULL, {'f', 'o', 'o', '\0'}};
        c.hidden["rsi"] = oracle::Dump{0x30001000ULL, make_reader(0x20001000ULL, 0x1000, 2)};
        oracle::Outcome o = e.step(c, nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("reader->base") != std::string::npos);
    }

    // Header has a *comment column first and a real column second; row at offset 500 matches "Expansion" -> returns 0.
    {
        const uint64_t base = 0x20001000ULL;
        const uint64_t cur = base + 500;
        oracle::Call c = plain_call(2, 1344, 0);
        c.a[0] = cur;
        c.a[1] = 0xdeadbeefULL;
        std::string hdr("*note\0Name\0\n", 12);
        std::string row("skip\0Expansion\0\n", 16);
        c.in[0] = oracle::Dump{cur, std::vector<uint8_t>(row.begin(), row.end())};
        c.hidden["rsi"] = oracle::Dump{0x30001000ULL, make_reader(base, 0x4000, 2)};
        c.sub.push_back(oracle::Dump{base, std::vector<uint8_t>(hdr.begin(), hdr.end())});
        CHECK(e.step(c, nullptr).status == oracle::kMatch);

        c.seq = 3;
        c.rax = 1;
        CHECK(e.step(c, nullptr).status == oracle::kDiffer);
    }

    // Non-Expansion row returns 1 and matches recorded 1.
    {
        const uint64_t base = 0x20002000ULL;
        const uint64_t cur = base + 16;
        oracle::Call c = plain_call(4, 1344, 1);
        c.a[0] = cur;
        c.a[1] = 0xdeadbeefULL;
        std::string hdr("Name\0Val\0\n", 10);
        std::string row("cursor_pass\0hd\0\n", 16);
        c.in[0] = oracle::Dump{cur, std::vector<uint8_t>(row.begin(), row.end())};
        c.hidden["rsi"] = oracle::Dump{0x30002000ULL, make_reader(base, 0x4000, 2)};
        c.sub.push_back(oracle::Dump{base, std::vector<uint8_t>(hdr.begin(), hdr.end())});
        CHECK(e.step(c, nullptr).status == oracle::kMatch);
    }

    // Cursor offset near UINT64_MAX must not wrap around kMaxContiguousSpan.
    {
        const uint64_t base = 0x20003000ULL;
        const uint64_t cur = ~uint64_t{0} - 4;
        oracle::Call c = plain_call(5, 1344, 1);
        c.a[0] = cur;
        c.in[0] = oracle::Dump{cur, {'a', 'b', 'c', '\0'}};
        c.hidden["rsi"] = oracle::Dump{0x30003000ULL, make_reader(base, ~uint64_t{0}, 1)};
        c.sub.push_back(oracle::Dump{base, {'N', '\0', '\n'}});
        const oracle::Outcome o = e.step(c, nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("contiguous shadow cap") != std::string::npos);
    }

    ol_cr_export_table_destroy(t);
}

void test_secondary_pointer_chasing() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9801, "SumView", reinterpret_cast<void (*)(void)>(&sum_view_bytes));
    ol_cr_export_table_register(t, 9802, "EntryOff", reinterpret_cast<void (*)(void)>(&entry_offset_and_touch));
    ol_cr_export_table_register(t, 9803, "NestedPtr", reinterpret_cast<void (*)(void)>(&read_nested_ptr));
    oracle::Protos protos;
    const char *table = R"J({"v":1,"abi":"win64","ordinals":{
      "9801":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},
              "args":[{"kind":"ptr","type":"const void *"}]},
      "9802":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"int64_t"},
              "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"const void *"}]},
      "9803":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
              "args":[{"kind":"ptr","type":"const void *"}]}
    }})J";
    std::string err;
    CHECK(protos.load_sigtable_text(table, &err));
    oracle::Engine e(t, {}, protos);

    // str_view-like struct whose embedded data pointer targets a "sub" dump.
    {
        const uint64_t view_p = 0x40001000ULL;
        const uint64_t data_p = 0x40002000ULL;
        std::vector<uint8_t> view_bytes(16, 0);
        uint64_t len = 4;
        std::memcpy(view_bytes.data() + 0, &data_p, 8);
        std::memcpy(view_bytes.data() + 8, &len, 8);
        oracle::Call c = plain_call(1, 9801, 'A' + 'B' + 'C' + 'D');
        c.a[0] = view_p;
        c.in[0] = oracle::Dump{view_p, view_bytes};
        c.sub.push_back(oracle::Dump{data_p, {'A', 'B', 'C', 'D'}});
        CHECK(e.step(c, nullptr).status == oracle::kMatch);
    }

    // Embedded pointer into a coalesced region with an interior pointer arg + out-buffer comparison with relocated pointer.
    {
        const uint64_t cont_p = 0x50001000ULL;
        const uint64_t arr_p = 0x50002000ULL;
        const uint64_t elem_p = arr_p + 32;
        std::vector<uint8_t> in_cont(16, 0), out_cont(16, 0);
        uint64_t cnt0 = 7, cnt1 = 8;
        std::memcpy(in_cont.data() + 0, &cnt0, 8);
        std::memcpy(in_cont.data() + 8, &arr_p, 8);
        std::memcpy(out_cont.data() + 0, &cnt1, 8);
        std::memcpy(out_cont.data() + 8, &arr_p, 8);
        oracle::Call c = plain_call(2, 9802, 32);
        c.a[0] = cont_p;
        c.a[1] = elem_p;
        c.in[0] = oracle::Dump{cont_p, in_cont};
        c.in[1] = oracle::Dump{elem_p, std::vector<uint8_t>(32, 0x11)};
        c.sub.push_back(oracle::Dump{arr_p, std::vector<uint8_t>(64, 0x22)});
        c.out[0] = oracle::Dump{cont_p, out_cont};
        CHECK(e.step(c, nullptr).status == oracle::kMatch);

        // Real difference in out[0] is still caught.
        c.seq = 3;
        uint64_t wrong_cnt = 99;
        std::memcpy(c.out[0].bytes.data() + 0, &wrong_cnt, 8);
        CHECK(e.step(c, nullptr).status == oracle::kDiffer);
    }

    // Depth-1 limit: pointers inside a "sub" dump are NOT relocated even when they match another dump.
    {
        const uint64_t outer_p = 0x60001000ULL;
        const uint64_t mid_p = 0x60002000ULL;
        const uint64_t leaf_p = 0x60003000ULL;
        std::vector<uint8_t> outer_b(8, 0), mid_b(8, 0);
        std::memcpy(outer_b.data(), &mid_p, 8);
        std::memcpy(mid_b.data(), &leaf_p, 8);
        oracle::Call c = plain_call(4, 9803, leaf_p);
        c.a[0] = outer_p;
        c.in[0] = oracle::Dump{outer_p, outer_b};
        c.sub.push_back(oracle::Dump{mid_p, mid_b});
        c.sub.push_back(oracle::Dump{leaf_p, std::vector<uint8_t>(8, 0xAB)});
        CHECK(e.step(c, nullptr).status == oracle::kMatch);
    }

    ol_cr_export_table_destroy(t);
}

// The fake allocator's object, the way the core calls it: entry 1 allocates, entry 4 frees.
void *stat_alloc(ol_cr_bindings_t *b, size_t bytes) {
    auto source = reinterpret_cast<void *(*)()>(ol_cr_bindings_get_fn(b, "game.fn.default_allocator"));
    void *self = source();
    void **table = *static_cast<void ***>(self);
    return reinterpret_cast<void *(*)(void *, size_t, size_t)>(table[1])(self, bytes, 16);
}

ol_cr_bindings_t *g_stat_bindings = nullptr;

// Reads the word at +16 of the list an argument's word at +8 points to.
uint64_t reads_through_list(const char *unit) {
    const char *list;
    std::memcpy(&list, unit + 8, sizeof list);
    uint64_t v;
    std::memcpy(&v, list + 16, sizeof v);
    return v;
}

// Follows unit -> list -> array, the chain whose middle link arrives as a "sub" dump.
uint64_t reads_through_array(const char *unit) {
    const char *list;
    std::memcpy(&list, unit + 8, sizeof list);
    const char *array;
    std::memcpy(&array, list, sizeof array);
    uint64_t v;
    std::memcpy(&v, array, sizeof v);
    return v;
}

// Grows the array of a {data, count} header the way the core grows a stat array.
void grows_array(uint64_t *header, uint64_t count) {
    header[0] = reinterpret_cast<uintptr_t>(stat_alloc(g_stat_bindings, 16));
    header[1] = count;
}

void test_stat_allocator() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    void *block = stat_alloc(b, 32);
    CHECK(block && oracle::fake_game_allocated(reinterpret_cast<uintptr_t>(block)));
    void *self = reinterpret_cast<void *(*)()>(ol_cr_bindings_get_fn(b, "game.fn.default_allocator"))();
    auto release = reinterpret_cast<void (*)(void *, void *)>((*static_cast<void ***>(self))[4]);
    uint64_t recorded_memory = 0;
    release(self, &recorded_memory);
    release(self, block);
    CHECK(!oracle::fake_game_allocated(reinterpret_cast<uintptr_t>(block)));
    ol_cr_bindings_destroy(b);
}

void test_table_rows() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_rows_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    std::ofstream(dir / "rows.bin", std::ios::binary) << "aaaabbbb";
    auto manifest = [&](int count) {
        std::ofstream(dir / "manifest.jsonl")
            << R"({"k":"table","phase":"load","name":"ItemStatCost","ds":3,"row_size":4,"count":9,"file":"absent"})" << "\n"
            << R"({"k":"table","phase":"final","name":"ItemStatCost","ds":3,"row_size":4,"count":)" << count
            << R"(,"file":"rows.bin"})" << "\n";
    };
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::TableContexts contexts;
    std::string error;
    manifest(3);
    CHECK(!oracle::bind_table_rows(dir.string(), b, &contexts, &error));
    manifest(2);
    CHECK(oracle::bind_table_rows(dir.string(), b, &contexts, &error));
    CHECK(contexts.item_stat_cost == 1 && contexts.char_stats == 0);
    CHECK(!ol_cr_bindings_is_bound(b, "game.fn.CharStatsRow", OL_CR_BIND_FN));
    auto row = reinterpret_cast<const char *(*)(uint8_t, uint32_t)>(ol_cr_bindings_get_fn(b, "game.fn.ItemStatCostRow"));
    auto count = reinterpret_cast<int32_t (*)(uint8_t)>(ol_cr_bindings_get_fn(b, "game.fn.ItemStatCostRowCount"));
    CHECK(row && std::memcmp(row(3, 1), "bbbb", 4) == 0);
    CHECK(row(3, 2) == nullptr && count(3) == 2);
    CHECK(row(2, 0) == nullptr);
    std::ofstream(dir / "manifest.jsonl", std::ios::app)
        << R"({"k":"table","phase":"final","name":"CharStats","ds":3,"row_size":2,"count":4,"file":"rows.bin"})" << "\n";
    CHECK(oracle::bind_table_rows(dir.string(), b, &contexts, &error) && contexts.char_stats == 1);
    auto cls = reinterpret_cast<const char *(*)(uint8_t, int32_t)>(ol_cr_bindings_get_fn(b, "game.fn.CharStatsRow"));
    CHECK(cls && std::memcmp(cls(3, 2), "bb", 2) == 0);
    CHECK(cls(3, 4) == nullptr && cls(3, -1) == nullptr && cls(2, 0) == nullptr);
    ol_cr_bindings_destroy(b);
    fs::remove_all(dir);
}

void test_unrecorded_stat_memory() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_stat_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9701, "ThroughList", reinterpret_cast<void (*)(void)>(&reads_through_list));
    ol_cr_export_table_register(t, 9702, "ThroughListElsewhere", reinterpret_cast<void (*)(void)>(&reads_through_list));
    ol_cr_export_table_register(t, 9703, "ThroughArray", reinterpret_cast<void (*)(void)>(&reads_through_array));
    ol_cr_export_table_register(t, 9704, "GrowsArray", reinterpret_cast<void (*)(void)>(&grows_array));
    ol_cr_export_table_register(t, 1254, "ShortUnit", reinterpret_cast<void (*)(void)>(&returns_zero));
    ol_cr_export_table_register(t, 1320, "ShortItem", reinterpret_cast<void (*)(void)>(&returns_zero));
    oracle::Protos protos;
    std::string error;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "9701":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "9702":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "9703":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "9704":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":8,"type":"uint64_t"}]},
          "1254":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1320":{"sret":false,"variadic":false,"ret":{"kind":"int","size":1,"type":"bool"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"int","size":4,"type":"uint32_t"}]}}})J", &error));
    g_stat_bindings = ol_cr_bindings_create();
    oracle::fake_game_install(g_stat_bindings);
    oracle::Engine e(t, {}, protos);
    e.set_stat_layout({9701, 9703, 9704, 1254}, {{8, "unit.list", true}, {16, "game.field.Unit.dataCtx", false}});

    const uint64_t unit_p = 0x70001000ULL, list_p = 0x7f0000300000ULL, array_p = 0x70003000ULL;
    std::vector<uint8_t> unit(16, 0);
    std::memcpy(unit.data() + 8, &list_p, 8);
    oracle::Trace trace;
    for (uint32_t ord : {9701u, 9702u}) {
        oracle::Call c = plain_call(trace.calls.size() + 1, ord, 0);
        c.a[0] = unit_p;
        c.in[0] = oracle::Dump{unit_p, unit};
        trace.calls.push_back(c);
    }
    oracle::Call chain = plain_call(3, 9703, 0x1122);
    chain.a[0] = unit_p;
    chain.in[0] = oracle::Dump{unit_p, unit};
    std::vector<uint8_t> list(8, 0), array(8, 0);
    std::memcpy(list.data(), &array_p, 8);
    array[0] = 0x22;
    array[1] = 0x11;
    chain.sub = {oracle::Dump{list_p, list}, oracle::Dump{array_p, array}};
    trace.calls.push_back(chain);

    const uint64_t header_p = 0x70004000ULL, before_p = 0x70005000ULL, after_p = 0x70006000ULL;
    std::vector<uint8_t> in(16, 0), out(16, 0);
    std::memcpy(in.data(), &before_p, 8);
    std::memcpy(out.data(), &after_p, 8);
    out[8] = 3;
    for (uint64_t count : {3u, 4u}) {
        oracle::Call c = plain_call(trace.calls.size() + 1, 9704, 0);
        c.a[0] = header_p;
        c.a[1] = count;
        c.in[0] = oracle::Dump{header_p, in};
        c.out[0] = oracle::Dump{header_p, out};
        trace.calls.push_back(c);
    }
    // A Unit.dataCtx deep read on 1254 checks arg0 (parent Unit*), never arg1 (StatList*).
    oracle::Call shortened = plain_call(6, 1254, 0);
    shortened.a[0] = unit_p;
    shortened.a[1] = 0x70007000ULL;
    shortened.in[1] = oracle::Dump{0x70007000ULL, std::vector<uint8_t>(16, 0)};
    shortened.in[0] = oracle::Dump{unit_p, unit};
    trace.calls.push_back(shortened);
    // The item reader reads the unit's data context from the item argument, which is dumped only 16 bytes here;
    // running it would read past the replay's copy of the item.
    oracle::Call item = plain_call(7, 1320, 0);
    item.a[0] = unit_p;
    item.a[1] = 0x70007000ULL;
    item.a[2] = 0x70008000ULL;
    item.a[3] = 0x69;
    item.in[0] = oracle::Dump{unit_p, unit};
    item.in[1] = oracle::Dump{0x70007000ULL, std::vector<uint8_t>(16, 0)};
    item.in[2] = oracle::Dump{0x70008000ULL, std::vector<uint8_t>(16, 0)};
    trace.calls.push_back(item);
    oracle::Call parent_ok = plain_call(8, 1254, 0);
    parent_ok.a[0] = unit_p;
    parent_ok.a[1] = 0x70007000ULL;
    parent_ok.in[0] = oracle::Dump{unit_p, std::vector<uint8_t>(24, 0)};
    parent_ok.in[1] = oracle::Dump{0x70007000ULL, std::vector<uint8_t>(16, 0)};
    trace.calls.push_back(parent_ok);
    for (oracle::Call &c : trace.calls) c.phase = oracle::kPhases[0];

    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        const std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        const size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"unreplayable\"") != std::string::npos);
    CHECK(line_of(1).find("did not dump, through unit.list") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(3).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(4).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(4).find("newly allocated arrays not compared") != std::string::npos);
    CHECK(line_of(5).find("\"status\":\"differ\"") != std::string::npos);
    CHECK(line_of(6).find("arg0 is dumped 16 bytes; the call reads game.field.Unit.dataCtx past them") != std::string::npos);
    CHECK(line_of(7).find("\"status\":\"unreplayable\"") != std::string::npos);
    CHECK(line_of(7).find("arg0 is dumped 16 bytes; the call reads game.field.Unit.dataCtx past them") != std::string::npos);
    CHECK(line_of(8).find("\"status\":\"match\"") != std::string::npos);
    ol_cr_bindings_destroy(g_stat_bindings);
    ol_cr_export_table_destroy(t);
    fs::remove_all(dir);
}

// Synthetic stat-list graphs in a layout of the test's own.
namespace gt {

constexpr size_t kHdr = 128;
constexpr intptr_t kUnitAt = 0, kOwner = 8, kParent = 16, kNext = 24, kPrev = 32, kFirst = 40, kSecond = 48, kFlags = 56,
                   kRemoveCb = 64, kBase = 72, kFull = 96, kOwnerType = 120, kChanged = 128, kPoison = 152, kStatCb = 176,
                   kStatCbCtx = 184;
constexpr intptr_t kType = 0, kClass = 4, kDataCtx = 8, kStatList = 16, kId = 24, kAct = 32;
constexpr uint32_t kExtended = 0x80000000u;
constexpr uint64_t kRoot = 0x20000000, kChild = 0x20010000, kUnitP = 0x30000000, kAct1 = 0x31000000, kCbFn = 0x40000040,
                   kCbOffset = 0x40, kCbCtx = 0x7001;

struct Entry {
    uint32_t stat;
    int32_t value;
};

struct List {
    uint64_t p = 0;
    uint32_t flags = 0;
    uint64_t unit = 0, owner = 0, parent = 0, next = 0, first = 0;
    std::vector<Entry> base{}, full{};
    bool callback = false;
    // A non-extended list the recorder reports at its game size: header bytes from `sz` on are zero.
    size_t sz = 0;
};

void bind_layout(ol_cr_bindings_t *b) {
    const std::pair<const char *, intptr_t> fields[] = {
        {"game.field.StatList.unit", kUnitAt},          {"game.field.StatList.ownerUnit", kOwner},
        {"game.field.StatList.parent", kParent},        {"game.field.StatList.next", kNext},
        {"game.field.StatList.prev", kPrev},            {"game.field.StatList.firstModifier", kFirst},
        {"game.field.StatList.secondModifierHead", kSecond}, {"game.field.StatList.flags", kFlags},
        {"game.field.StatList.removeCallback", kRemoveCb},   {"game.field.StatList.baseStats", kBase},
        {"game.field.StatList.fullStats", kFull},       {"game.field.StatList.ownerType", kOwnerType},
        {"game.field.StatList.changedKeys", kChanged},  {"game.field.StatList.poisonSources", kPoison},
        {"game.field.StatList.statChangeCallback", kStatCb}, {"game.field.StatList.statChangeCallbackCtx", kStatCbCtx},
        {"game.field.Unit.type", kType},                {"game.field.Unit.classId", kClass},
        {"game.field.Unit.dataCtx", kDataCtx},          {"game.field.Unit.statList", kStatList},
        {"game.field.Unit.id", kId},                    {"game.field.Unit.act", kAct},
    };
    for (const auto &[name, off] : fields) ol_cr_bindings_set_field(b, name, off);
    ol_cr_bindings_set_const(b, "game.const.StatListFlagExtended", static_cast<intptr_t>(kExtended));
}

std::string hex_of(const std::vector<uint8_t> &bytes) {
    std::string s;
    for (uint8_t v : bytes) {
        char buf[3];
        std::snprintf(buf, sizeof buf, "%02x", v);
        s += buf;
    }
    return s;
}

std::string q(uint64_t v) { return "\"" + oracle::hex(v) + "\""; }

template <class T>
void put(std::vector<uint8_t> &b, intptr_t off, T v) {
    std::memcpy(b.data() + off, &v, sizeof v);
}

std::string array_json(const std::vector<Entry> &entries, uint64_t p) {
    std::vector<uint8_t> bytes(entries.size() * 16);
    for (size_t k = 0; k < entries.size(); ++k) {
        put(bytes, static_cast<intptr_t>(k * 16), static_cast<uint64_t>(entries[k].stat) << 32);
        put(bytes, static_cast<intptr_t>(k * 16 + 8), entries[k].value);
    }
    return "{\"p\":" + q(p) + ",\"n\":" + std::to_string(bytes.size()) + ",\"hex\":\"" + hex_of(bytes) + "\"}";
}

std::string list_json(const List &l) {
    std::vector<uint8_t> hdr(kHdr);
    put(hdr, kUnitAt, l.unit);
    put(hdr, kOwner, l.owner);
    put(hdr, kParent, l.parent);
    put(hdr, kNext, l.next);
    put(hdr, kFirst, l.first);
    put(hdr, kFlags, l.flags);
    for (auto [vec, entries] : {std::pair{kBase, &l.base}, std::pair{kFull, &l.full}}) {
        if (entries->empty()) continue;
        put(hdr, vec, l.p + static_cast<uint64_t>(vec) * 256);
        put(hdr, vec + 8, static_cast<int64_t>(entries->size()));
        put(hdr, vec + 16, static_cast<int64_t>(entries->size()));
    }
    if (l.sz) std::fill(hdr.begin() + static_cast<intptr_t>(std::min(l.sz, hdr.size())), hdr.end(), uint8_t{0});
    std::string s = "{\"p\":" + q(l.p) + ",\"via\":\"a\"" + (l.sz ? ",\"sz\":" + std::to_string(l.sz) : "") + ",\"hdr\":\"" +
                    hex_of(hdr) + "\"";
    if (!l.base.empty()) s += ",\"base\":" + array_json(l.base, l.p + kBase * 256);
    if (!l.full.empty()) s += ",\"full\":" + array_json(l.full, l.p + kFull * 256);
    if (l.callback) s += ",\"cb\":[" + q(kCbFn) + "," + q(kCbCtx) + "]";
    return s + "}";
}

struct Recording {
    std::string text = "{\"k\":\"graphcfg\",\"v\":1,\"ords\":[1246,1249,1254],\"hdr\":128}\n";

    void call(uint64_t seq, uint32_t ord, std::array<uint64_t, 5> a, uint64_t rax) {
        const std::string s = std::to_string(seq);
        text += "{\"k\":\"call\",\"seq\":" + s + ",\"tid\":1,\"depth\":0,\"ord\":" + std::to_string(ord) + ",\"t\":" + s +
                ",\"a\":[" + q(a[0]) + "," + q(a[1]) + "," + q(a[2]) + "," + q(a[3]) + "],\"s\":[" + q(a[4]) + "]}\n";
        text += "{\"k\":\"ret\",\"seq\":" + s + ",\"tid\":1,\"rax\":" + q(rax) + ",\"x0\":\"0x0\"}\n";
    }

    void graph(uint64_t seq, uint32_t ord, const char *phase, const std::string &args, std::vector<uint64_t> start,
               const std::vector<List> &lists, const std::string &trunc = "") {
        text += "{\"k\":\"graph\",\"seq\":" + std::to_string(seq) + ",\"ord\":" + std::to_string(ord) + ",\"phase\":\"" +
                phase + "\",\"args\":{" + args + "},\"start\":[";
        for (size_t k = 0; k < start.size(); ++k) text += (k ? "," : "") + q(start[k]);
        text += "],\"lists\":[";
        for (size_t k = 0; k < lists.size(); ++k) text += (k ? "," : "") + list_json(lists[k]);
        text += "],\"units\":[{\"p\":" + q(kUnitP) + ",\"type\":1,\"classId\":2,\"act\":" + q(kAct1) +
                ",\"dataCtx\":3}],\"trunc\":[" + trunc + "]}\n";
        if (std::any_of(lists.begin(), lists.end(), [](const List &l) { return l.callback; }))
            text += "{\"k\":\"cb\",\"seq\":" + std::to_string(seq) + ",\"phase\":\"" + phase +
                    "\",\"note\":\"statChangeCallback set\",\"list\":" + q(kRoot) + ",\"fn\":" + q(kCbFn) +
                    ",\"ctx\":" + q(kCbCtx) + ",\"rva\":" + q(kCbOffset) + "}\n";
    }

    void game_call(uint64_t seq, uint64_t parent, const char *name, uint64_t rva, std::array<uint64_t, 4> a, uint64_t rax,
                   const std::string &out = "") {
        text += "{\"k\":\"gbp\",\"seq\":" + std::to_string(seq) + ",\"parent\":" + std::to_string(parent) + ",\"name\":\"" +
                name + "\",\"rva\":" + q(rva) + ",\"a\":[" + q(a[0]) + "," + q(a[1]) + "," + q(a[2]) + "," + q(a[3]) +
                "],\"rax\":" + q(rax) + ",\"out\":{" + out + "}}\n";
    }

    void skip(uint64_t seq, uint32_t ord, const char *why) {
        text += "{\"k\":\"graphskip\",\"seq\":" + std::to_string(seq) + ",\"tid\":1,\"ord\":" + std::to_string(ord) +
                ",\"why\":\"" + why + "\"}\n";
    }

    void tables(const char *trigger) {
        text += std::string("{\"k\":\"tables\",\"seq\":9,\"t\":1,\"dir\":\"tabledump\",\"entries\":2,\"trigger\":\"") + trigger +
                "\"}\n";
    }

    // A child under an extended root: the child's base gains `stat` and the root's full array follows.
    void list_set(uint64_t seq, uint32_t stat, int32_t value, uint64_t rax, int32_t recorded, bool callback = false,
                  size_t child_sz = 0) {
        const std::string args = "\"1\":" + q(kChild);
        List root{kRoot, kExtended, 0, kUnitP, 0, 0, kChild};
        List child{kChild, 0, 0, kUnitP, kRoot};
        child.sz = child_sz;
        root.callback = callback;
        call(seq, 1246, {3, kChild, stat, static_cast<uint32_t>(value), 0}, rax);
        graph(seq, 1246, "in", args, {kChild}, {child, root});
        if (recorded) child.base = root.full = {{stat, recorded}};
        graph(seq, 1246, "out", args, {kChild}, {child, root});
    }
};

struct Loaded {
    oracle::Trace trace;
    oracle::GraphSet graphs;
};

Loaded load(const Recording &r) {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / ("ol_oracle_graph_" + std::to_string(::getpid()) + ".jsonl");
    std::ofstream(path) << r.text;
    Loaded l;
    oracle::TracePaths paths{path.string(), "", ""};
    std::string error;
    CHECK(oracle::load_trace(paths, &l.trace, &error));
    CHECK(oracle::load_graphs(path.string(), &l.graphs, &error));
    fs::remove(path);
    return l;
}

ol_cr_bindings_t *g_bindings = nullptr;

std::vector<uint64_t> g_forwarded_keys;
void forwarded_export(void *, void *, void *, uint64_t key, int32_t, int32_t) { g_forwarded_keys.push_back(key); }

// A stand-in for 1246: sets the child's base entry, the parent's full entry and tells the parent's callback.
bool set_list(uint8_t, uint8_t *list, uint32_t stat, int32_t value, uint32_t) {
    if (!value) return false;
    uint8_t *root = nullptr;
    std::memcpy(&root, list + kParent, sizeof root);
    for (auto [at, vec] : {std::pair{list, kBase}, std::pair{root, kFull}}) {
        auto *e = static_cast<uint8_t *>(oracle::fake_game_alloc(16));
        const uint64_t key = static_cast<uint64_t>(stat) << 32;
        std::memset(e, 0, 16);
        std::memcpy(e, &key, 8);
        std::memcpy(e + 8, &value, 4);
        const int64_t one = 1;
        std::memcpy(at + vec, &e, 8);
        std::memcpy(at + vec + 8, &one, 8);
        std::memcpy(at + vec + 16, &one, 8);
    }
    void (*cb)(void *, void *, void *, uint64_t, int32_t, int32_t) = nullptr;
    std::memcpy(&cb, root + kStatCb, sizeof cb);
    if (cb) {
        void *ctx = nullptr, *owner = nullptr;
        std::memcpy(&ctx, root + kStatCbCtx, sizeof ctx);
        std::memcpy(&owner, root + kOwner, sizeof owner);
        cb(ctx, owner, nullptr, static_cast<uint64_t>(stat) << 32, 0, value);
    }
    return true;
}

// A stand-in for 1249 that stores what TimeOfDay answers for the unit's act.
bool set_from_time(uint8_t *unit, uint32_t stat, int32_t, uint32_t) {
    void *act = nullptr;
    uint8_t *list = nullptr;
    std::memcpy(&act, unit + kAct, sizeof act);
    std::memcpy(&list, unit + kStatList, sizeof list);
    auto tod = reinterpret_cast<int32_t (*)(void *, int32_t *)>(ol_cr_bindings_get_fn(g_bindings, "game.fn.TimeOfDay"));
    int32_t time = 0;
    const int32_t phase = tod(act, &time);
    auto *e = static_cast<uint8_t *>(oracle::fake_game_alloc(16));
    const uint64_t key = static_cast<uint64_t>(stat) << 32;
    const int32_t value = time + phase;
    std::memset(e, 0, 16);
    std::memcpy(e, &key, 8);
    std::memcpy(e + 8, &value, 4);
    const int64_t one = 1;
    std::memcpy(list + kBase, &e, 8);
    std::memcpy(list + kBase + 8, &one, 8);
    std::memcpy(list + kBase + 16, &one, 8);
    return true;
}

// A stand-in for 1254 that follows the child's next link.
void follows_next(uint8_t *, uint8_t *list, int32_t) {
    volatile uint8_t *next = nullptr;
    std::memcpy(&next, list + kNext, sizeof(void *));
    next[0] = 1;
}

} // namespace gt

bool has(const oracle::Outcome &o, std::string_view status, const char *detail) {
    const bool ok = o.status == status && o.detail.find(detail) != std::string::npos;
    if (!ok) std::fprintf(stderr, "  got %.*s: %s\n", static_cast<int>(o.status.size()), o.status.data(), o.detail.c_str());
    return ok;
}

void test_graph_verdicts() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    gt::bind_layout(b);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 1246, "SetList", reinterpret_cast<void (*)(void)>(&gt::set_list));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    gt::Recording r;
    r.list_set(1, 7, 5, 1, 5);
    r.list_set(2, 7, 5, 1, 6);
    r.list_set(3, 7, 0, 0, 0);
    r.list_set(4, 7, 5, 0, 5);
    r.list_set(5, 7, 5, 1, 5, true);
    r.call(6, 1246, {3, gt::kChild, 7, 5, 0}, 1);
    r.graph(6, 1246, "in", "\"1\":" + gt::q(gt::kChild), {gt::kChild}, {{gt::kChild}}, "{\"what\":\"entries\"}");
    r.graph(6, 1246, "out", "\"1\":" + gt::q(gt::kChild), {gt::kChild}, {{gt::kChild}});
    r.call(7, 1246, {3, gt::kChild, 7, 5, 0}, 1);
    r.graph(7, 1246, "in", "\"1\":" + gt::q(gt::kChild), {gt::kChild}, {{gt::kChild}});
    const gt::Loaded l = gt::load(r);
    CHECK(l.graphs.in.size() == 7 && l.graphs.out.size() == 6 && l.graphs.callback_rva.at(gt::kCbFn) == gt::kCbOffset);
    CHECK(l.trace.calls.size() == 7 && l.trace.skipped_records == l.graphs.records);

    e.set_graphs(&l.graphs, oracle::graph_layout(b));
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kMatch, ""));
    CHECK(has(e.step(l.trace.calls[1], nullptr), oracle::kDiffer, "value 5, recorded key 0x700000000 value 6"));
    CHECK(has(e.step(l.trace.calls[2], nullptr), oracle::kNoComparison, "no-op"));
    CHECK(has(e.step(l.trace.calls[3], nullptr), oracle::kDiffer, "ret8"));
    CHECK(has(e.step(l.trace.calls[4], nullptr), oracle::kNoComparison, "callbacks_unrecorded: return and lists agree; image offset 0x40"));
    CHECK(has(e.step(l.trace.calls[5], nullptr), oracle::kUnreplayable, "graph truncated (entries)"));
    CHECK(has(e.step(l.trace.calls[6], nullptr), oracle::kUnreplayable, "no return graph"));

    e.set_graphs(&l.graphs, oracle::GraphLayout{});
    oracle::GraphLayout unbound;
    ol_cr_bindings_t *empty = ol_cr_bindings_create();
    unbound = oracle::graph_layout(empty);
    ol_cr_bindings_destroy(empty);
    e.set_graphs(&l.graphs, unbound);
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kUnreplayable, "need game.field.StatList.flags"));
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

// A hand-built graph of two non-extended lists in a layout whose modifier, owner, full and callback fields lie past 144 bytes.
struct SizedGraph {
    static constexpr intptr_t kU = 0, kPar = 16, kNxt = 24, kPrv = 32, kFlg = 56, kBas = 72, kFirstMod = 152, kSecondMod = 160,
                              kOwn = 168, kFul = 176, kChg = 216, kPsn = 240, kCb = 400, kCbCtx = 408;
    static constexpr uint64_t kA = 0x50000000, kB = 0x50010000, kJunkUnit = 0x50020000;
    oracle::GraphLayout layout;
    oracle::Graph in, out;

    explicit SizedGraph(size_t size) {
        layout.flags = kFlg, layout.unit = kU, layout.owner_unit = kOwn, layout.parent = kPar, layout.next = kNxt, layout.prev = kPrv;
        layout.first_modifier = kFirstMod, layout.second_modifier = kSecondMod, layout.base = kBas, layout.full = kFul;
        layout.changed_keys = kChg, layout.poison_sources = kPsn, layout.stat_callback = kCb, layout.stat_callback_ctx = kCbCtx;
        layout.unit_type = 0, layout.unit_class = 4, layout.unit_data_ctx = 8, layout.unit_stat_list = 16;
        layout.extended = gt::kExtended;
        in.ord = 1246;
        in.args[1] = kA;
        in.start.push_back(kA);
        for (uint64_t p : {kA, kB}) {
            oracle::GraphList l;
            l.p = p;
            l.size = size;
            l.hdr.assign(200, 0);
            gt::put(l.hdr, kBas, p + 1);
            gt::put(l.hdr, kBas + 8, int64_t{1});
            gt::put(l.hdr, kBas + 16, int64_t{1});
            l.base.assign(16, 0);
            if (p == kA) {
                // The header tail the recorder zeroes for a sized list; here it holds links a full-size list would follow.
                gt::put(l.hdr, kFirstMod, kB);
                gt::put(l.hdr, kOwn, kJunkUnit);
            }
            in.lists.push_back(l);
        }
        out = in;
    }
};

void test_graph_sized_lists() {
    // The sized list is rebuilt at its recorded size and has no modifier, owner, full or bookkeeping fields.
    SizedGraph sized(144);
    oracle::GraphMemory m;
    CHECK(m.build(sized.in, sized.out, sized.layout).empty());
    CHECK(m.list_size(SizedGraph::kA) == 144 && m.list_size(SizedGraph::kB) == 144);
    CHECK(m.reach({m.list(SizedGraph::kA)}) == std::set<uint64_t>{SizedGraph::kA});
    CHECK(m.unit(SizedGraph::kJunkUnit) == 0);
    oracle::Graph only_a = sized.out;
    only_a.lists.pop_back();
    CHECK(m.compare(only_a, {m.list(SizedGraph::kA)}).empty());

    // The same bytes in a list of the full layout follow the modifier link and keep the owner.
    SizedGraph full(0);
    oracle::GraphMemory big;
    CHECK(big.build(full.in, full.out, full.layout).empty());
    CHECK(big.list_size(SizedGraph::kA) > 400);
    CHECK((big.reach({big.list(SizedGraph::kA)}) == std::set<uint64_t>{SizedGraph::kA, SizedGraph::kB}));

    // A record that contradicts its size is refused, not silently reshaped.
    SizedGraph flagged(144);
    gt::put(flagged.in.lists[0].hdr, SizedGraph::kFlg, gt::kExtended);
    flagged.out = flagged.in;
    CHECK(oracle::GraphMemory().build(flagged.in, flagged.out, flagged.layout).find("extended flag") != std::string::npos);
    SizedGraph callback(144);
    callback.in.lists[0].cb_fn = 0x40;
    callback.out = callback.in;
    CHECK(oracle::GraphMemory().build(callback.in, callback.out, callback.layout).find("callback") != std::string::npos);
    SizedGraph tiny(60);
    CHECK(oracle::GraphMemory().build(tiny.in, tiny.out, tiny.layout).find("cannot hold") != std::string::npos);
    SizedGraph arrays(144);
    arrays.in.lists[0].full.assign(16, 0);
    arrays.out = arrays.in;
    CHECK(oracle::GraphMemory().build(arrays.in, arrays.out, arrays.layout).find("full array") != std::string::npos);
}

void test_graph_format_additions() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    gt::bind_layout(b);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 1246, "SetList", reinterpret_cast<void (*)(void)>(&gt::set_list));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    // graphcfg keys the harness does not know are ignored; a sized child replays like a full one and a mismatch still differs.
    gt::Recording r;
    r.text = "{\"k\":\"graphcfg\",\"v\":1,\"ords\":[1246],\"hdr\":128,\"nonext\":144,\"arm\":\"ingame\",\"rate\":100,\"burst\":300,"
             "\"lists_cap\":128,\"entries_cap\":8192,\"future\":{\"x\":[1,2]}}\n";
    r.list_set(1, 7, 5, 1, 5, false, 112);
    r.list_set(2, 7, 5, 1, 6, false, 112);
    r.list_set(3, 7, 5, 1, 5);
    // A skipped call has a call and ret record and no graph.
    r.call(4, 1246, {3, gt::kChild, 7, 5, 0}, 1);
    r.skip(4, 1246, "rate");
    r.call(5, 1246, {3, gt::kChild, 7, 5, 0}, 1);
    r.skip(5, 1246, "rate");
    r.tables("join");
    r.tables("mark");
    const gt::Loaded l = gt::load(r);
    CHECK(l.trace.calls.size() == 5 && l.graphs.in.size() == 3 && l.graphs.out.size() == 3);
    CHECK(l.graphs.skipped.size() == 2 && l.graphs.skipped.at(4) == "rate");
    CHECK(l.trace.skipped_records == l.graphs.records);
    CHECK(l.graphs.in.at(1).lists[0].size == 112 && l.graphs.in.at(1).lists[1].size == 0);
    CHECK(l.graphs.tables_trigger == "mark" && l.graphs.tables_dir == "tabledump");

    e.set_graphs(&l.graphs, oracle::graph_layout(b));
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kMatch, ""));
    CHECK(has(e.step(l.trace.calls[1], nullptr), oracle::kDiffer, "value 5, recorded key 0x700000000 value 6"));
    CHECK(has(e.step(l.trace.calls[2], nullptr), oracle::kMatch, ""));
    CHECK(has(e.step(l.trace.calls[3], nullptr), oracle::kUnreplayable, "graph skipped (rate)"));
    CHECK(has(e.step(l.trace.calls[4], nullptr), oracle::kUnreplayable, "graph skipped (rate)"));

    // The mark dump wins in either order, a lone join is taken, and a trace without records names none.
    for (const std::vector<const char *> &order : std::vector<std::vector<const char *>>{{"mark", "join"}, {"join", "mark"}, {"join"}, {}}) {
        gt::Recording tr;
        for (const char *trigger : order) tr.tables(trigger);
        const gt::Loaded tl = gt::load(tr);
        const std::string want = order.empty() ? "" : std::find(order.begin(), order.end(), std::string("mark")) != order.end() ? "mark" : "join";
        CHECK(tl.graphs.tables_trigger == want);
        CHECK(tl.graphs.tables_dir == (order.empty() ? "" : "tabledump"));
    }
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

void test_graph_callbacks() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    gt::bind_layout(b);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 1246, "SetList", reinterpret_cast<void (*)(void)>(&gt::set_list));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    const uint64_t key = uint64_t{7} << 32;
    gt::Recording r;
    for (uint64_t seq : {1u, 2u, 3u}) r.list_set(seq, 7, 5, 1, 5, true);
    r.game_call(10, 1, "rva_40", gt::kCbOffset, {gt::kCbCtx, gt::kUnitP, 0, key}, 0);
    r.game_call(11, 2, "rva_40", gt::kCbOffset, {gt::kCbCtx, gt::kUnitP, 0, key + 1}, 0);
    const gt::Loaded l = gt::load(r);
    e.set_graphs(&l.graphs, oracle::graph_layout(b));
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kMatch, ""));
    CHECK(has(e.step(l.trace.calls[1], nullptr), oracle::kDiffer, "statChangeCallback: 1 calls, recorded 1, first difference at 0"));
    CHECK(has(e.step(l.trace.calls[2], nullptr), oracle::kDiffer, "statChangeCallback: 1 calls, recorded 0"));
    CHECK(gt::g_forwarded_keys.empty());

    // A callback the bindings name as a thunk into a compat export is recorded, then runs that export.
    ol_cr_export_table_register(t, 9001, "Forwarded", reinterpret_cast<void (*)(void)>(&gt::forwarded_export));
    ol_cr_bindings_set_const(b, "game.const.export_thunk.Forwarded", static_cast<intptr_t>(gt::kCbOffset));
    ol_cr_bindings_set_const(b, "game.const.export_thunk.Missing", 0x80);
    const auto thunks = oracle::export_thunks(b, t);
    CHECK(thunks.size() == 1 && thunks.at(gt::kCbOffset) == &gt::forwarded_export);
    e.set_graphs(&l.graphs, oracle::graph_layout(b), thunks);
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kMatch, ""));
    CHECK((gt::g_forwarded_keys == std::vector<uint64_t>{key}));
    gt::g_forwarded_keys.clear();
    e.set_graphs(&l.graphs, oracle::graph_layout(b), {{gt::kCbOffset + 8, &gt::forwarded_export}});
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kMatch, ""));
    CHECK(gt::g_forwarded_keys.empty());
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
}

void test_graph_game_functions() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_graphfn_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    gt::g_bindings = ol_cr_bindings_create();
    oracle::fake_game_install(gt::g_bindings);
    gt::bind_layout(gt::g_bindings);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 1249, "FromTime", reinterpret_cast<void (*)(void)>(&gt::set_from_time));
    ol_cr_export_table_register(t, 1254, "FollowsNext", reinterpret_cast<void (*)(void)>(&gt::follows_next));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    gt::Recording r;
    auto timed = [&](uint64_t seq, int32_t value) {
        const std::string args = "\"0\":" + gt::q(gt::kUnitP);
        gt::List list{gt::kRoot, 0, gt::kUnitP, gt::kUnitP};
        r.call(seq, 1249, {gt::kUnitP, 7, 1, 0, 0}, 1);
        r.graph(seq, 1249, "in", args, {gt::kRoot}, {list});
        list.base = {{7, value}};
        r.graph(seq, 1249, "out", args, {gt::kRoot}, {list});
    };
    timed(1, 782);
    timed(2, 782);
    r.game_call(10, 1, "TimeOfDay", 0x200, {gt::kAct1, 0, 0, 0}, 5, "\"1\":{\"p\":\"0x50000000\",\"n\":4,\"hex\":\"09030000\"}");
    const std::string args = "\"0\":" + gt::q(gt::kUnitP) + ",\"1\":" + gt::q(gt::kChild);
    const gt::List root{gt::kRoot, gt::kExtended, gt::kUnitP, gt::kUnitP};
    gt::List child{gt::kChild, 0, 0, gt::kUnitP};
    child.next = 0x66000000;
    r.call(3, 1254, {gt::kUnitP, gt::kChild, 1, 0, 0}, 0);
    r.graph(3, 1254, "in", args, {gt::kRoot, gt::kChild}, {root, child});
    r.graph(3, 1254, "out", args, {gt::kRoot, gt::kChild}, {root, child});
    gt::Loaded l = gt::load(r);
    e.set_graphs(&l.graphs, oracle::graph_layout(gt::g_bindings));

    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    std::string error;
    CHECK(oracle::run_isolated(l.trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        const std::string at_seq = "{\"seq\":" + std::to_string(seq) + ",";
        const size_t at = results.find(at_seq);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"fake_agrees\"") != std::string::npos);
    CHECK(line_of(2).find("another call's record") != std::string::npos);
    CHECK(line_of(3).find("did not dump, through game.field.StatList.next") != std::string::npos);

    l.graphs.game_calls.clear();
    CHECK(oracle::run_isolated(l.trace, e, opt, &error));
    CHECK(read_all(opt.results_path).find("needs_game: game.fn.TimeOfDay") != std::string::npos);

    // Outside a graph replay the queue and block functions stay a binding miss.
    oracle::hook::Sink sink{};
    sink.in_call = 1;
    oracle::hook::set_sink(&sink);
    auto block = reinterpret_cast<int32_t (*)(uint32_t, int32_t)>(
        ol_cr_bindings_get_fn(gt::g_bindings, "game.fn.BlockStatDecrease"));
    oracle::fake_game_begin_call(0);
    oracle::fake_game_begin_graph_call({true, {}, {}});
    CHECK(block(7, 0) == 1 && sink.len == 0);
    oracle::fake_game_begin_call(0);
    CHECK(block(7, 0) == 0 && std::string(sink.names, sink.len) == "game.fn.BlockStatDecrease");
    sink.len = 0;
    auto hub = reinterpret_cast<void *(*)()>(ol_cr_bindings_get_fn(gt::g_bindings, "game.fn.EventHub"));
    CHECK(hub() == nullptr && std::string(sink.names, sink.len) == "game.fn.EventHub");
    oracle::hook::set_sink(nullptr);
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(gt::g_bindings);
    fs::remove_all(dir);
}

// The real wide-stat exports over a graph with all-zero ItemStatCost rows: the bound layout is the one the core reads.
void test_graph_widestats_core() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_graphws_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    std::ofstream(dir / "rows.bin", std::ios::binary) << std::string(16 * 512, '\0');
    std::ofstream(dir / "manifest.jsonl")
        << R"({"k":"table","phase":"final","name":"ItemStatCost","ds":3,"row_size":512,"count":16,"file":"rows.bin"})" << "\n";
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    oracle::fake_game_install(b);
    gt::bind_layout(b);
    ol_cr_bindings_set_const(b, "game.const.UnitTypeItem", 4);
    ol_cr_bindings_set_const(b, "game.const.UnitTypePlayer", 1);
    ol_cr_bindings_set_const(b, "game.const.StatListFlagInactive", 0x40000000);
    ol_cr_bindings_set_const(b, "game.const.StatListFlagDisabledOrRemoved", 0x2000);
    oracle::TableContexts contexts;
    std::string error;
    CHECK(oracle::bind_table_rows(dir.string(), b, &contexts, &error));
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    size_t count = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&count);
    for (size_t g = 0; g < count; ++g)
        if (std::string_view(groups[g].name) == "widestats") groups[g].reg(t, b);
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    gt::Recording r;
    r.list_set(1, 7, 5, 1, 5);
    const std::string args = "\"0\":" + gt::q(gt::kUnitP) + ",\"1\":" + gt::q(gt::kChild);
    gt::List root{gt::kRoot, gt::kExtended, gt::kUnitP, gt::kUnitP};
    gt::List child{gt::kChild, 0, 0, gt::kUnitP};
    child.base = {{7, 9}};
    r.call(2, 1254, {gt::kUnitP, gt::kChild, 1, 0, 0}, 0);
    r.graph(2, 1254, "in", args, {gt::kRoot, gt::kChild}, {root, child});
    root.first = gt::kChild;
    root.full = {{7, 9}};
    child.parent = gt::kRoot;
    child.unit = gt::kUnitP;
    r.graph(2, 1254, "out", args, {gt::kRoot, gt::kChild}, {root, child});
    const std::string unit_args = "\"0\":" + gt::q(gt::kUnitP);
    gt::List own{gt::kRoot, gt::kExtended, gt::kUnitP, gt::kUnitP};
    own.base = own.full = {{7, 2}};
    r.call(3, 1249, {gt::kUnitP, 7, 5, 0, 0}, 1);
    r.graph(3, 1249, "in", unit_args, {gt::kRoot}, {own});
    own.base = own.full = {{7, 5}};
    r.graph(3, 1249, "out", unit_args, {gt::kRoot}, {own});
    const gt::Loaded l = gt::load(r);
    e.set_graphs(&l.graphs, oracle::graph_layout(b));
    CHECK(has(e.step(l.trace.calls[0], nullptr), oracle::kMatch, ""));
    CHECK(has(e.step(l.trace.calls[1], nullptr), oracle::kMatch, ""));
    // A second pass over the same graphs starts from the recording again.
    CHECK(has(e.step(l.trace.calls[1], nullptr), oracle::kMatch, ""));
    for (int pass = 0; pass < 2; ++pass) {
        const oracle::Outcome raised = e.step(l.trace.calls[2], nullptr);
        CHECK(has(raised, oracle::kMatch, "") && raised.stat_gains == 1);
        const std::vector<oracle::StatGain> &gains = oracle::fake_game_stat_gains();
        CHECK(gains.size() == 1 && gains[0].unit && gains[0].stat == 7 && gains[0].delta == 3);
        CHECK(oracle::result_line(l.trace.calls[2], raised).find("\"stat_gains\":1") != std::string::npos);
    }
    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(b);
    fs::remove_all(dir);
}

uint64_t reads_arg0_off20(uint64_t a0) {
    return *reinterpret_cast<const volatile uint64_t *>(a0 + 0x20);
}

uint64_t reads_arg1_off18(uint64_t, uint64_t a1) {
    return *reinterpret_cast<const volatile uint64_t *>(a1 + 0x18);
}

uint64_t reads_embedded_off8_plus18(const uint8_t *p) {
    uint64_t target = 0;
    std::memcpy(&target, p + 8, sizeof target);
    return *reinterpret_cast<const volatile uint64_t *>(target + 0x18);
}

uint64_t reads_unrelated_shadow_va(const uint8_t *) {
    return *reinterpret_cast<const volatile uint64_t *>(static_cast<uintptr_t>(0x212500018ULL));
}

void test_asan_shadow_fault_matching() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_asan_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 102, "DocPtrArg0", reinterpret_cast<void (*)(void)>(&reads_arg0_off20));
    ol_cr_export_table_register(t, 103, "DocPtrArg1", reinterpret_cast<void (*)(void)>(&reads_arg1_off18));
    ol_cr_export_table_register(t, 168, "DocPtr168", reinterpret_cast<void (*)(void)>(&reads_arg0_off20));
    ol_cr_export_table_register(t, 9711, "StatShadowField", reinterpret_cast<void (*)(void)>(&reads_embedded_off8_plus18));
    ol_cr_export_table_register(t, 9712, "UnscopedShadowField", reinterpret_cast<void (*)(void)>(&reads_embedded_off8_plus18));
    ol_cr_export_table_register(t, 9713, "StatUnrelatedShadow", reinterpret_cast<void (*)(void)>(&reads_unrelated_shadow_va));
    oracle::Protos protos;
    std::string error;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "102":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                 "args":[{"kind":"int","size":8,"type":"intptr_t"}]},
          "103":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                 "args":[{"kind":"int","size":8,"type":"intptr_t"},{"kind":"int","size":8,"type":"intptr_t"}]},
          "168":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                 "args":[{"kind":"int","size":8,"type":"intptr_t"}]},
          "9711":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9712":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9713":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"}]}}})J",
        &error));
    oracle::Engine e(t, {}, protos);
    e.set_stat_layout({9711, 9713}, {{8, "unit.shadow_ptr", true}});

    oracle::Trace trace;
    auto push_doc = [&](uint32_t ord, uint64_t a0, uint64_t a1) {
        oracle::Call c = plain_call(trace.calls.size() + 1, ord, 0);
        c.a[0] = a0;
        c.a[1] = a1;
        c.phase = oracle::kPhases[0];
        trace.calls.push_back(c);
    };
    push_doc(102, 0x88001000ULL, 0);
    push_doc(103, 0x10, 0x210001000ULL);
    push_doc(168, 0x210001000ULL, 0);

    auto push_emb = [&](uint32_t ord, uint64_t target) {
        oracle::Call c = plain_call(trace.calls.size() + 1, ord, 0);
        c.a[0] = 0x70010000ULL;
        std::vector<uint8_t> buf(16, 0);
        std::memcpy(buf.data() + 8, &target, sizeof target);
        c.in[0] = oracle::Dump{c.a[0], buf};
        c.phase = oracle::kPhases[0];
        trace.calls.push_back(c);
    };
    push_emb(9711, 0x88001000ULL);
    push_emb(9711, 0x210001000ULL);
    push_emb(9712, 0x88001000ULL);
    push_emb(9713, 0x88001000ULL);

    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        const std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        const size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"unreplayable\"") != std::string::npos &&
          line_of(1).find("ptr arg0 faulted") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"unreplayable\"") != std::string::npos &&
          line_of(2).find("ptr arg1 faulted") != std::string::npos);
    CHECK(line_of(3).find("\"status\":\"unreplayable\"") != std::string::npos &&
          line_of(3).find("ptr arg0 faulted") != std::string::npos);
    CHECK(line_of(4).find("\"status\":\"unreplayable\"") != std::string::npos &&
          line_of(4).find("did not dump, through unit.shadow_ptr") != std::string::npos);
    CHECK(line_of(5).find("\"status\":\"unreplayable\"") != std::string::npos &&
          line_of(5).find("did not dump, through unit.shadow_ptr") != std::string::npos);
    CHECK(line_of(6).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(7).find("\"status\":\"crash\"") != std::string::npos);

    ol_cr_export_table_destroy(t);
    fs::remove_all(dir);
}

uint64_t synth_168_modes(const uint8_t *req, uint64_t mode) {
    if (mode == 0) {
        uint64_t s0 = 0, s24 = 0;
        std::memcpy(&s0, req + 0, 8);
        std::memcpy(&s24, req + 24, 8);
        return s0 ^ s24;
    }
    if (mode == 1) {
        uint64_t known = 0;
        std::memcpy(&known, req + 16, 8);
        return *reinterpret_cast<const volatile uint64_t *>(known + 8);
    }
    uint64_t unknown = 0;
    std::memcpy(&unknown, req + 24, 8);
    return *reinterpret_cast<const volatile uint64_t *>(unknown);
}

void test_embedded_known_pointers_preserve_scalars() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_emb_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 168, "Synth168", reinterpret_cast<void (*)(void)>(&synth_168_modes));
    oracle::Protos protos;
    std::string error;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "168":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                 "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":8,"type":"uint64_t"}]}}})J",
        &error));
    oracle::Engine e(t, {}, protos);
    e.set_fields({{"game.field.archive_request.build_info_path", 16}});

    const uint64_t req_p = 0x70020000ULL;
    const uint64_t scalar0 = 0x88002000ULL;
    const uint64_t known_p = 0x88003000ULL;
    const uint64_t undescribed_p = 0x89004000ULL;
    std::vector<uint8_t> req(40, 0);
    std::memcpy(req.data() + 0, &scalar0, 8);
    std::memcpy(req.data() + 16, &known_p, 8);
    std::memcpy(req.data() + 24, &undescribed_p, 8);

    oracle::Trace trace;
    for (uint64_t mode : {0ULL, 1ULL, 2ULL}) {
        oracle::Call c = plain_call(trace.calls.size() + 1, 168, scalar0 ^ undescribed_p);
        c.a[0] = req_p;
        c.a[1] = mode;
        c.in[0] = oracle::Dump{req_p, req};
        c.phase = oracle::kPhases[0];
        trace.calls.push_back(c);
    }

    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        const std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        const size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"unreplayable\"") != std::string::npos &&
          line_of(2).find("game.field.archive_request.build_info_path") != std::string::npos);
    CHECK(line_of(3).find("\"status\":\"crash\"") != std::string::npos);

    ol_cr_export_table_destroy(t);
    fs::remove_all(dir);
}

void test_pointer_arithmetic_and_deep_read_guards() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    for (uint32_t ord : {192u, 1013u, 1031u, 1038u, 1156u, 1176u, 1177u, 1181u, 1182u, 1227u, 1228u, 1253u, 1295u, 1301u, 1334u, 1335u})
        ol_cr_export_table_register(t, ord, "CountRun", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    std::string error;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "192":{"sret":false,"variadic":false,"ret":{"kind":"int","size":1,"type":"bool"},"args":[{"kind":"ptr","type":"void *"}]},
          "1013":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1031":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"int64_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1038":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"int","size":4,"type":"uint32_t"},{"kind":"cstr","type":"const char *"},
                          {"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"ptr","type":"void *"},{"kind":"int","size":8,"type":"size_t"},
                          {"kind":"ptr","type":"void *"}]},
          "1156":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1176":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1177":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"int","size":4,"type":"int32_t"},{"kind":"int","size":4,"type":"int32_t"}]},
          "1181":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1182":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"size_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1227":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"ptr","type":"uint8_t **"},{"kind":"ptr","type":"uint8_t *"}]},
          "1228":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"ptr","type":"const uint8_t **"},{"kind":"ptr","type":"const uint8_t *"}]},
          "1253":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1295":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1301":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1334":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1335":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]}}})J",
        &error));

    oracle::Engine e(t, {}, protos);
    e.set_fields({
        {"game.field.tc.entries", 16},
        {"game.field.vector.data", 0},
        {"game.field.vector.count", 8},
        {"game.field.byte_span.begin", 0},
        {"game.field.byte_span.end", 8},
        {"game.field.Unit.dataCtx", 32},
        {"game.field.game.monster_regions", 40},
        {"game.field.tables.gems.count", 48},
        {"game.field.tables.item_types.count", 56},
        {"game.field.roster_record.alt_name", 24},
        {"game.field.excel_field.type", 4},
    });
    e.set_constants({
        {"game.const.tc_entry_element_size", 16},
        {"game.const.roster_alt_name_max", 16},
        {"game.const.excel_field_stride", 8},
        {"game.const.excel_field_end", 99},
    });

    g_gate_runs = 0;
    uint64_t seq = 0;

    // 1177: unbacked vec->data is pre-blocked; backed contiguous span covering cnt*es runs; partial dump is pre-blocked.
    {
        const uint64_t tc_p = 0x71001000ULL, arr_p = 0x71002000ULL, e_p = arr_p + 16;
        std::vector<uint8_t> tc(40, 0);
        int64_t cnt = 2;
        std::memcpy(tc.data() + 16, &arr_p, 8);
        std::memcpy(tc.data() + 24, &cnt, 8);
        oracle::Call c = plain_call(++seq, 1177, 0);
        c.a[0] = tc_p;
        c.a[1] = e_p;
        c.in[0] = oracle::Dump{tc_p, tc};
        c.in[1] = oracle::Dump{e_p, std::vector<uint8_t>(16, 0)};
        CHECK(e.step(c, nullptr).status == oracle::kUnreplayable && g_gate_runs == 0);

        c.seq = ++seq;
        c.sub = {oracle::Dump{arr_p, std::vector<uint8_t>(32, 0)}};
        CHECK(e.step(c, nullptr).status == oracle::kNoComparison && g_gate_runs == 1);

        int64_t big_cnt = 4;
        std::memcpy(c.in[0].bytes.data() + 24, &big_cnt, 8);
        c.seq = ++seq;
        CHECK(e.step(c, nullptr).status == oracle::kUnreplayable && g_gate_runs == 1);
    }

    // 1176: non-null unbacked tc.entries.data is pre-blocked; null data runs cleanly.
    {
        const uint64_t tc_p = 0x71003000ULL, arr_p = 0x88005000ULL;
        std::vector<uint8_t> tc(40, 0);
        std::memcpy(tc.data() + 16, &arr_p, 8);
        oracle::Call c = plain_call(++seq, 1176, 0);
        c.a[0] = tc_p;
        c.in[0] = oracle::Dump{tc_p, tc};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kUnreplayable && g_gate_runs == before);

        uint64_t zero = 0;
        std::memcpy(c.in[0].bytes.data() + 16, &zero, 8);
        c.seq = ++seq;
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);
    }

    // 1228: unbacked *cursor is pre-blocked; contiguously backed *cursor..end runs cleanly.
    {
        const uint64_t unit_p = 0x71004000ULL, cur_slot_p = 0x71005000ULL, buf_p = 0x71006000ULL, end_p = buf_p + 16;
        std::vector<uint8_t> slot(8, 0);
        std::memcpy(slot.data(), &buf_p, 8);
        oracle::Call c = plain_call(++seq, 1228, 0);
        c.a[0] = 0;
        c.a[1] = unit_p;
        c.a[2] = cur_slot_p;
        c.a[3] = end_p;
        c.in[1] = oracle::Dump{unit_p, std::vector<uint8_t>(48, 0)};
        c.in[2] = oracle::Dump{cur_slot_p, slot};
        c.in[3] = oracle::Dump{end_p, std::vector<uint8_t>(2, 0)};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kUnreplayable && g_gate_runs == before);

        c.seq = ++seq;
        c.sub = {oracle::Dump{buf_p, std::vector<uint8_t>(16, 0)}};
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);
    }

    // 192 & 1031: unbacked span.begin (< end) is pre-blocked; empty span runs cleanly.
    for (uint32_t ord : {192u, 1031u}) {
        const uint64_t p = 0x71007000ULL, b_p = 0x88006000ULL, e_p = b_p + 12;
        std::vector<uint8_t> span(16, 0);
        std::memcpy(span.data() + 0, &b_p, 8);
        std::memcpy(span.data() + 8, &e_p, 8);
        oracle::Call c = plain_call(++seq, ord, 0);
        c.a[0] = p;
        c.in[0] = oracle::Dump{p, span};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kUnreplayable && g_gate_runs == before);

        std::fill(c.in[0].bytes.begin(), c.in[0].bytes.end(), 0);
        c.seq = ++seq;
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);
    }

    // 1038: cubemain without end entry in fields dump is pre-blocked; with end entry runs cleanly.
    {
        const uint64_t name_p = 0x71008000ULL, fld_p = 0x71009000ULL;
        oracle::Call c = plain_call(++seq, 1038, 0);
        c.a[1] = name_p;
        c.a[4] = fld_p;
        c.in[1] = oracle::Dump{name_p, {'c', 'u', 'b', 'e', 'm', 'a', 'i', 'n', '\0'}};
        c.in[4] = oracle::Dump{fld_p, std::vector<uint8_t>(16, 0)};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kUnreplayable && g_gate_runs == before);

        int32_t end_marker = 99;
        std::memcpy(c.in[4].bytes.data() + 12, &end_marker, 4);
        c.seq = ++seq;
        CHECK(e.step(c, nullptr).status == oracle::kNoComparison && g_gate_runs == before + 1);
    }

    // Deep-read short dumps: 1013 (with extent), 1156, 1181, 1182, 1227, 1253, 1295 (arg 0 & 1), 1301, 1334, 1335.
    auto check_short = [&](uint32_t ord, int arg, size_t len) {
        oracle::Call c = plain_call(++seq, ord, 0);
        const uint64_t p = 0x7100a000ULL + seq * 0x100;
        c.a[static_cast<size_t>(arg)] = p;
        c.in[arg] = oracle::Dump{p, std::vector<uint8_t>(len, 0)};
        const int before = g_gate_runs;
        const oracle::Outcome o = e.step(c, nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("past them") != std::string::npos && g_gate_runs == before);
    };
    check_short(1013, 0, 32);
    check_short(1156, 0, 32);
    check_short(1181, 0, 32);
    check_short(1182, 0, 32);
    check_short(1227, 1, 24);
    check_short(1253, 0, 24);
    check_short(1295, 0, 24);
    check_short(1295, 1, 24);
    check_short(1301, 1, 24);
    check_short(1334, 0, 24);
    check_short(1335, 0, 24);

    // Null arg1 on 1295 with an empty dump record must not trigger a short-dump block.
    {
        oracle::Call c = plain_call(++seq, 1295, 0);
        c.a[0] = 0x7100f000ULL;
        c.a[1] = 0;
        c.in[0] = oracle::Dump{c.a[0], std::vector<uint8_t>(48, 0)};
        c.in[1] = oracle::Dump{0, {}};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);
    }

    // Negative field offset must not underflow and falsely block a deep read.
    e.set_fields({{"game.field.Unit.dataCtx", -8}});
    {
        oracle::Call c = plain_call(++seq, 1253, 0);
        c.a[0] = 0x71010000ULL;
        c.in[0] = oracle::Dump{c.a[0], std::vector<uint8_t>(16, 0)};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kNoComparison && g_gate_runs == before + 1);
    }

    ol_cr_export_table_destroy(t);
}

void write_overlapping_out(uint8_t *a, uint8_t *b) {
    std::memset(a, 0xAA, 16);
    std::memset(b, 0xBB, 8);
}

uint8_t g_handle_storage[16] = {0x11, 0x11, 0x11, 0x11};
void *returns_handle_storage() { return g_handle_storage; }
uint64_t reads_first_byte(const uint8_t *p) { return p ? p[0] : 0xff; }

void test_shadow_overflow_and_overlapping_out() {
    oracle::Shadow s;
    s.load(oracle::Dump{0x5000, {1, 2, 3, 4}});
    CHECK(s.covers(0x5000, 4));
    CHECK(!s.covers(0x5000, ~size_t{0} - 0x4000));
    CHECK(!s.covers(0x5002, ~size_t{0}));

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9721, "OverlapOut", reinterpret_cast<void (*)(void)>(&write_overlapping_out));
    ol_cr_export_table_register(t, 9722, "ReturnsHandle", reinterpret_cast<void (*)(void)>(&returns_handle_storage));
    ol_cr_export_table_register(t, 9723, "ReadsByte", reinterpret_cast<void (*)(void)>(&reads_first_byte));
    oracle::Protos protos;
    std::string error;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "9721":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "9722":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[]},
          "9723":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"}]}}})J",
        &error));
    oracle::Engine e(t, {}, protos);

    const uint64_t base = 0x72001000ULL;
    oracle::Call c = plain_call(1, 9721, 0);
    c.a[0] = base;
    c.a[1] = base + 4;
    c.in[0] = oracle::Dump{base, std::vector<uint8_t>(16, 0)};
    c.in[1] = oracle::Dump{base + 4, std::vector<uint8_t>(8, 0)};
    std::vector<uint8_t> want0(16, 0xAA);
    std::memset(want0.data() + 4, 0xBB, 8);
    c.out[0] = oracle::Dump{base, want0};
    c.out[1] = oracle::Dump{base + 4, std::vector<uint8_t>(8, 0xBB)};
    CHECK(e.step(c, nullptr).status == oracle::kMatch);

    // A mismatch in out[0] must not clobber the overlapping shadow bytes before out[1] is compared.
    c.seq = 2;
    c.out[0].bytes[4] = 0xCC;
    const oracle::Outcome diff = e.step(c, nullptr);
    CHECK(diff.status == oracle::kDiffer);
    CHECK(diff.detail.find("out arg0 differs at +4") != std::string::npos);
    CHECK(diff.detail.find("out arg1 differs") == std::string::npos);

    // Shadow dumps take precedence over an earlier returned handle at the same recorded address.
    const uint64_t rec_h = 0x72009000ULL;
    CHECK(e.step(plain_call(3, 9722, rec_h), nullptr).status == oracle::kMatch);
    oracle::Call use_handle = plain_call(4, 9723, 0x11);
    use_handle.a[0] = rec_h;
    CHECK(e.step(use_handle, nullptr).status == oracle::kMatch);
    oracle::Call use_dump = plain_call(5, 9723, 0x5A);
    use_dump.a[0] = rec_h;
    use_dump.in[0] = oracle::Dump{rec_h, {0x5A, 0, 0, 0, 0, 0, 0, 0}};
    CHECK(e.step(use_dump, nullptr).status == oracle::kMatch);

    ol_cr_export_table_destroy(t);
}

volatile int *g_fault_iso_starts = nullptr;
int g_fault_iso_local = 0;

uint64_t fault_iso_start() {
    __sync_add_and_fetch(g_fault_iso_starts, 1);
    return 0;
}

uint64_t fault_iso_target(uint64_t crash_now) {
    if (crash_now) return *reinterpret_cast<const volatile uint64_t *>(static_cast<uintptr_t>(0x212600000ULL));
    g_fault_iso_local = 42;
    return 1;
}

uint64_t fault_iso_read_local() { return static_cast<uint64_t>(g_fault_iso_local); }

void test_core_fn_hook_and_fault_isolation() {
    ol_cr_bindings_t *b = ol_cr_bindings_create();
    static oracle::hook::Sink sink{};
    oracle::hook::set_sink(&sink);
    sink.len = 0;
    sink.in_call = 1;
    for (const char *req : {"core.reload.on_game_created", "core.reload.on_regions_releasing",
                            "core.reload.room_flags", "core.reload.suppress_room_population",
                            "core.herald.forget_game", "core.debug.mod_disabled_debug"}) {
        void *fn = ol_cr_bindings_get_fn(b, req);
        CHECK(fn != nullptr);
        CHECK(reinterpret_cast<uint64_t (*)()>(fn)() == 0);
    }
    sink.in_call = 0;
    CHECK(std::string(sink.names, sink.len).find("core.reload.room_flags") != std::string::npos);
    CHECK(std::string(sink.names, sink.len).find("core.herald.forget_game") != std::string::npos);
    for (const char *opt_fn : {"core.reload.phase", "core.reload.load_screen_hold",
                               "core.overlay.render_plugin_frame", "core.settings.stash_set_materials_limit",
                               "core.log.error"}) {
        CHECK(ol_cr_bindings_get_fn(b, opt_fn) == nullptr);
    }
    oracle::hook::set_sink(nullptr);
    ol_cr_bindings_destroy(b);

    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_fiso_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    void *shared = mmap(nullptr, sizeof(int), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(shared != MAP_FAILED);
    g_fault_iso_starts = new (shared) int{0};
    g_fault_iso_local = 0;

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9731, "BatchStart", reinterpret_cast<void (*)(void)>(&fault_iso_start));
    ol_cr_export_table_register(t, 9732, "FlakyOrd", reinterpret_cast<void (*)(void)>(&fault_iso_target));
    ol_cr_export_table_register(t, 9733, "ReadLocal", reinterpret_cast<void (*)(void)>(&fault_iso_read_local));
    oracle::Protos protos;
    oracle::Engine e(t, {}, protos);

    oracle::Trace trace;
    auto add = [&](uint32_t ord, uint64_t a0, uint64_t rax) {
        oracle::Call c = plain_call(trace.calls.size() + 1, ord, rax);
        c.a[0] = a0;
        c.phase = oracle::kPhases[0];
        trace.calls.push_back(c);
    };
    add(9731, 0, 0);
    add(9732, 1, 0);
    add(9732, 1, 0);
    add(9732, 1, 0);
    add(9732, 0, 1);
    add(9733, 0, 42);

    oracle::RunOptions opt;
    opt.results_path = (dir / "results.jsonl").string();
    opt.stderr_path = (dir / "stderr.log").string();
    opt.batch = 16;
    std::string error;
    CHECK(oracle::run_isolated(trace, e, opt, &error));
    const std::string results = read_all(opt.results_path);
    auto line_of = [&](int seq) {
        const std::string key = "{\"seq\":" + std::to_string(seq) + ",";
        const size_t at = results.find(key);
        return at == std::string::npos ? std::string() : results.substr(at, results.find('\n', at) - at);
    };
    CHECK(line_of(1).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(2).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(3).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(4).find("\"status\":\"crash\"") != std::string::npos);
    CHECK(line_of(5).find("\"status\":\"match\"") != std::string::npos);
    CHECK(line_of(6).find("\"status\":\"match\"") != std::string::npos);
    // Only the first fault of 9732 restarts the batch; subsequent faults stay isolated in throwaway probes.
    CHECK(*g_fault_iso_starts == 2);
    CHECK(g_fault_iso_local == 0);

    ol_cr_export_table_destroy(t);
    munmap(shared, sizeof(int));
    g_fault_iso_starts = nullptr;
    fs::remove_all(dir);
}

ol_cr_bindings_t *g_alloc_test_bindings = nullptr;
uint64_t g_recycled_static_obj = 0;
void *g_interior_base = nullptr;

void *alloc_and_store_ret(uint64_t *slot) {
    auto alloc = reinterpret_cast<void *(*)(size_t, size_t)>(ol_cr_bindings_get_fn(g_alloc_test_bindings, "game.fn.mem_alloc"));
    void *p = alloc ? alloc(32, 16) : nullptr;
    if (slot) *slot = reinterpret_cast<uintptr_t>(p);
    return p;
}

void alloc_and_store_void(uint64_t *slot) { (void)alloc_and_store_ret(slot); }

void *returns_static_recycled() { return &g_recycled_static_obj; }

void *alloc_with_byte(uint64_t val) {
    auto alloc = reinterpret_cast<void *(*)(size_t, size_t)>(ol_cr_bindings_get_fn(g_alloc_test_bindings, "game.fn.mem_alloc"));
    auto *p = static_cast<uint8_t *>(alloc ? alloc(64, 16) : nullptr);
    if (p) p[0] = static_cast<uint8_t>(val);
    return p;
}

void free_ptr_arg(void *p) {
    auto release = reinterpret_cast<void (*)(void *)>(ol_cr_bindings_get_fn(g_alloc_test_bindings, "game.fn.mem_free"));
    if (release) release(p);
}

void *free_and_return_same_addr(void *p) {
    free_ptr_arg(p);
    return p;
}

void *alloc_and_return_interior() {
    auto alloc = reinterpret_cast<void *(*)(size_t, size_t)>(ol_cr_bindings_get_fn(g_alloc_test_bindings, "game.fn.mem_alloc"));
    g_interior_base = alloc ? alloc(64, 16) : nullptr;
    return g_interior_base ? static_cast<uint8_t *>(g_interior_base) + 16 : nullptr;
}

void test_mem_alloc_and_recycled_handle() {
    g_alloc_test_bindings = ol_cr_bindings_create();
    oracle::fake_game_install(g_alloc_test_bindings);
    auto alloc = reinterpret_cast<void *(*)(size_t, size_t)>(ol_cr_bindings_get_fn(g_alloc_test_bindings, "game.fn.mem_alloc"));
    auto release = reinterpret_cast<void (*)(void *)>(ol_cr_bindings_get_fn(g_alloc_test_bindings, "game.fn.mem_free"));
    CHECK(alloc && release);

    (void)oracle::fake_game_take_freed();
    oracle::fake_game_begin_call(0);
    void *same_call_blk = alloc(48, 16);
    const uint64_t same_addr = reinterpret_cast<uintptr_t>(same_call_blk);
    CHECK(same_call_blk && oracle::fake_game_allocated(same_addr) && oracle::fake_game_allocated_this_call(same_addr));
    release(same_call_blk);
    CHECK(!oracle::fake_game_allocated(same_addr) && !oracle::fake_game_allocated_this_call(same_addr));
    const auto freed_same = oracle::fake_game_take_freed();
    CHECK(freed_same.size() == 1 && freed_same[0].first == same_addr && freed_same[0].second >= 48);
    CHECK(oracle::fake_game_take_freed().empty());

    oracle::fake_game_begin_call(0);
    void *block = alloc(64, 16);
    const uint64_t addr = reinterpret_cast<uintptr_t>(block);
    CHECK(block && oracle::fake_game_allocated(addr) && oracle::fake_game_allocated_this_call(addr));
    CHECK(oracle::fake_game_allocated_this_call(addr + 32));
    uint64_t non_owned = 0;
    release(&non_owned);
    CHECK(oracle::fake_game_take_freed().empty());
    oracle::fake_game_begin_call(0);
    CHECK(oracle::fake_game_allocated(addr) && !oracle::fake_game_allocated_this_call(addr));
    release(block);
    CHECK(!oracle::fake_game_allocated(addr));
    CHECK(oracle::fake_game_take_freed().size() == 1);

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 9741, "AllocRet", reinterpret_cast<void (*)(void)>(&alloc_and_store_ret));
    ol_cr_export_table_register(t, 9742, "StaticRet", reinterpret_cast<void (*)(void)>(&returns_static_recycled));
    ol_cr_export_table_register(t, 9743, "AllocVoid", reinterpret_cast<void (*)(void)>(&alloc_and_store_void));
    ol_cr_export_table_register(t, 9744, "AllocByte", reinterpret_cast<void (*)(void)>(&alloc_with_byte));
    ol_cr_export_table_register(t, 9745, "FreeArg", reinterpret_cast<void (*)(void)>(&free_ptr_arg));
    ol_cr_export_table_register(t, 9746, "FreeReuse", reinterpret_cast<void (*)(void)>(&free_and_return_same_addr));
    ol_cr_export_table_register(t, 9747, "ReadByte", reinterpret_cast<void (*)(void)>(&reads_first_byte));
    ol_cr_export_table_register(t, 9748, "AllocInterior", reinterpret_cast<void (*)(void)>(&alloc_and_return_interior));
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "9741":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9742":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[]},
          "9743":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9744":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},
                  "args":[{"kind":"int","size":8,"type":"uint64_t"}]},
          "9745":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9746":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9747":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"}]},
          "9748":{"sret":false,"variadic":false,"ret":{"kind":"ptr","type":"void *"},"args":[]}}})J",
        &err));
    oracle::Engine e(t, {}, protos);

    const uint64_t hdr_p = 0x73001000ULL, rec_blk = 0x73009000ULL;
    std::vector<uint8_t> out_rec(8, 0);
    std::memcpy(out_rec.data(), &rec_blk, 8);
    auto make_alloc_call = [&](uint64_t seq, uint32_t ord, uint64_t rax) {
        oracle::Call c = plain_call(seq, ord, rax);
        c.a[0] = hdr_p;
        c.in[0] = oracle::Dump{hdr_p, std::vector<uint8_t>(8, 0)};
        c.out[0] = oracle::Dump{hdr_p, out_rec};
        return c;
    };
    CHECK(e.step(make_alloc_call(1, 9741, rec_blk), nullptr).status == oracle::kMatch);
    // Recycled recorded address rebound when the current call freshly allocates a new block.
    CHECK(e.step(make_alloc_call(2, 9741, rec_blk), nullptr).status == oracle::kMatch);
    // Non-allocated object must still fail when returning a different object for an existing recorded handle.
    const oracle::Outcome bad = e.step(plain_call(3, 9742, rec_blk), nullptr);
    CHECK(bad.status == oracle::kDiffer && bad.detail.find("maps to a different replay object") != std::string::npos);
    // Void call writing a fake_mem_alloc block into out arg0 is accepted by accept_allocated.
    const oracle::Outcome void_ok = e.step(make_alloc_call(4, 9743, 0), nullptr);
    CHECK(void_ok.status == oracle::kMatch && void_ok.detail.find("newly allocated") != std::string::npos);

    // Freeing a handle evicts it from the handle map so later calls never UAF-resolve it.
    const uint64_t rec1 = 0x73101000ULL;
    oracle::Call c_alloc1 = plain_call(5, 9744, rec1);
    c_alloc1.a[0] = 0x5A;
    CHECK(e.step(c_alloc1, nullptr).status == oracle::kMatch);
    oracle::Call c_read1 = plain_call(6, 9747, 0x5A);
    c_read1.a[0] = rec1;
    CHECK(e.step(c_read1, nullptr).status == oracle::kMatch);
    oracle::Call c_free1 = plain_call(7, 9745, 0);
    c_free1.a[0] = rec1;
    CHECK(e.step(c_free1, nullptr).status == oracle::kNoComparison);
    oracle::Call c_uaf = plain_call(8, 9747, 0x5A);
    c_uaf.a[0] = rec1;
    CHECK(e.step(c_uaf, nullptr).status == oracle::kUnreplayable);

    // Reusing an evicted address for a new recorded handle succeeds instead of falsely differing.
    const uint64_t rec2 = 0x73102000ULL, rec3 = 0x73103000ULL;
    oracle::Call c_alloc2 = plain_call(9, 9744, rec2);
    c_alloc2.a[0] = 0x77;
    CHECK(e.step(c_alloc2, nullptr).status == oracle::kMatch);
    oracle::Call c_reuse = plain_call(10, 9746, rec3);
    c_reuse.a[0] = rec2;
    CHECK(e.step(c_reuse, nullptr).status == oracle::kMatch);
    oracle::Call c_stale = plain_call(11, 9747, 0x77);
    c_stale.a[0] = rec2;
    CHECK(e.step(c_stale, nullptr).status == oracle::kUnreplayable);

    // Interior pointers inside a freed span are also evicted before prepare().
    const uint64_t rec_inner = 0x73104000ULL;
    g_interior_base = nullptr;
    CHECK(e.step(plain_call(12, 9748, rec_inner), nullptr).status == oracle::kMatch);
    CHECK(g_interior_base != nullptr);
    oracle::fake_game_free(g_interior_base);
    g_interior_base = nullptr;
    oracle::Call c_inner = plain_call(13, 9747, 0);
    c_inner.a[0] = rec_inner;
    CHECK(e.step(c_inner, nullptr).status == oracle::kUnreplayable);

    ol_cr_export_table_destroy(t);
    ol_cr_bindings_destroy(g_alloc_test_bindings);
    g_alloc_test_bindings = nullptr;
}

ol_cr_bindings_t *g_bs_test_bindings = nullptr;

uint32_t reads_bitstream_via_binding(void *reader, uint32_t bits) {
    auto fn = reinterpret_cast<uint32_t (*)(void *, uint32_t, uint64_t, uint64_t)>(
        ol_cr_bindings_get_fn(g_bs_test_bindings, "game.fn.bit_reader_read"));
    return fn ? fn(reader, bits, 0, 0) : 0;
}

void test_bitstream_buffer_and_overflow_binding() {
    const std::vector<const char *> fnames = oracle::replay_field_names();
    auto has_field = [&](const char *want) {
        for (const char *n : fnames)
            if (std::strcmp(n, want) == 0) return true;
        return false;
    };
    CHECK(has_field("game.field.bit_reader.overflow"));
    CHECK(has_field("game.field.BitStream.error"));

    g_bs_test_bindings = ol_cr_bindings_create();
    oracle::fake_game_install(g_bs_test_bindings);
    CHECK(ol_cr_bindings_get_field(g_bs_test_bindings, "game.field.bit_reader.overflow") == 4);

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    for (uint32_t ord : {1207u, 1209u, 1229u, 1237u, 1238u})
        ol_cr_export_table_register(t, ord, "BitRead", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "1207":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":4,"type":"uint32_t"}]},
          "1209":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":4,"type":"uint32_t"}]},
          "1229":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":4,"type":"uint32_t"}]},
          "1237":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":4,"type":"uint32_t"}]},
          "1238":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"int","size":4,"type":"uint32_t"}]}}})J",
        &err));
    oracle::Engine e(t, {}, protos);
    const uint64_t bs_p = 0x74001000ULL, buf_p = 0x88007000ULL;
    std::vector<uint8_t> bs(16, 0);
    std::memcpy(bs.data(), &buf_p, 8);
    g_gate_runs = 0;
    uint64_t seq = 0;
    auto make_bs_call = [&](uint32_t ord) {
        oracle::Call c = plain_call(++seq, ord, 0);
        c.a[0] = bs_p;
        c.in[0] = oracle::Dump{bs_p, bs};
        return c;
    };
    // Without BitStream.buffer bound (synthetic mode), 1229 still replays.
    CHECK(e.step(make_bs_call(1229), nullptr).status == oracle::kMatch && g_gate_runs == 1);

    e.set_fields({{"game.field.BitStream.buffer", 0},
                  {"game.field.bit_reader.overflow", 0x28},
                  {"game.field.BitStream.error", 0x24}});
    // Short dumps stopping before bit_reader.overflow (1229) or BitStream.error (1207/1209/1237/1238) are pre-blocked.
    {
        oracle::Call short_1229 = plain_call(++seq, 1229, 0);
        short_1229.a[0] = bs_p;
        short_1229.in[0] = oracle::Dump{bs_p, std::vector<uint8_t>(0x2b, 0)};
        const int before = g_gate_runs;
        const oracle::Outcome o = e.step(short_1229, nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("game.field.bit_reader.overflow") != std::string::npos &&
              g_gate_runs == before);
    }
    for (uint32_t ord : {1207u, 1209u, 1237u, 1238u}) {
        oracle::Call short_err = plain_call(++seq, ord, 0);
        short_err.a[0] = bs_p;
        short_err.in[0] = oracle::Dump{bs_p, std::vector<uint8_t>(0x27, 0)};
        const int before = g_gate_runs;
        const oracle::Outcome o = e.step(short_err, nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find("game.field.BitStream.error") != std::string::npos &&
              g_gate_runs == before);
    }

    bs.assign(0x30, 0);
    std::memcpy(bs.data(), &buf_p, 8);
    for (uint32_t ord : {1207u, 1209u, 1229u, 1237u, 1238u}) {
        const int before = g_gate_runs;
        const oracle::Outcome blocked = e.step(make_bs_call(ord), nullptr);
        CHECK(blocked.status == oracle::kUnreplayable &&
              blocked.detail.find("game.field.BitStream.buffer") != std::string::npos && g_gate_runs == before);
    }
    oracle::Call backed = make_bs_call(1229);
    backed.sub = {oracle::Dump{buf_p, std::vector<uint8_t>(16, 0)}};
    CHECK(e.step(backed, nullptr).status == oracle::kMatch && g_gate_runs == 2);

    oracle::Call null_buf = make_bs_call(1207);
    std::fill(null_buf.in[0].bytes.begin(), null_buf.in[0].bytes.end(), 0);
    CHECK(e.step(null_buf, nullptr).status == oracle::kMatch && g_gate_runs == 3);
    ol_cr_export_table_destroy(t);

    // Without --bindings, fake_bit_reader_read stays untagged (synthetic mode); with real BitStream bindings, it tags fake data.
    ol_cr_export_table_t *tr = ol_cr_export_table_create();
    ol_cr_export_table_register(tr, 1207, "BitRead1207", reinterpret_cast<void (*)(void)>(&reads_bitstream_via_binding));
    ol_cr_export_table_register(tr, 1229, "BitRead1229", reinterpret_cast<void (*)(void)>(&reads_bitstream_via_binding));
    oracle::Engine er(tr, {}, protos);
    {
        oracle::Call c = plain_call(++seq, 1229, 0x2a);
        c.a[0] = bs_p;
        c.a[1] = 8;
        c.in[0] = oracle::Dump{bs_p, {0x2a, 0, 0, 0, 0, 0, 0, 0}};
        CHECK(er.step(c, nullptr).status == oracle::kMatch);
    }
    const char *toml = R"(schema = "olp-bindings/1"
[[binding]]
name = "game.field.bit_reader.overflow"
kind = "field"
value = 0x28

[[binding]]
name = "game.field.BitStream.buffer"
kind = "field"
value = 0x0

[[binding]]
name = "game.const.act_count"
kind = "const"
value = 99
)";
    std::istringstream in(toml);
    oracle::ValueBindingStats st;
    CHECK(oracle::apply_value_bindings(in, g_bs_test_bindings, &st, &err));
    CHECK(st.fields == 2 && st.kept_fake == 1);
    CHECK(ol_cr_bindings_get_field(g_bs_test_bindings, "game.field.bit_reader.overflow") == 0x28);
    CHECK(ol_cr_bindings_get_const(g_bs_test_bindings, "game.const.act_count") != 99);
    er.set_fields({{"game.field.BitStream.buffer", 0},
                   {"game.field.bit_reader.overflow", 0x28},
                   {"game.field.BitStream.error", 0x24}});
    {
        oracle::Call c_null_ok = plain_call(++seq, 1207, 0);
        c_null_ok.a[0] = bs_p;
        c_null_ok.a[1] = 8;
        c_null_ok.in[0] = oracle::Dump{bs_p, std::vector<uint8_t>(0x30, 0)};
        const oracle::Outcome o_ok = er.step(c_null_ok, nullptr);
        CHECK(o_ok.status == oracle::kFakeAgrees && o_ok.detail.find("game.fn.bit_reader_read") != std::string::npos);

        c_null_ok.seq = ++seq;
        c_null_ok.rax = 1;
        const oracle::Outcome o_diff = er.step(c_null_ok, nullptr);
        CHECK(o_diff.status == oracle::kFakeDiffers && o_diff.detail.find("game.fn.bit_reader_read") != std::string::npos);
    }
    {
        oracle::Call c_backed = plain_call(++seq, 1229, 0xdeadbeefULL);
        c_backed.a[0] = bs_p;
        c_backed.a[1] = 32;
        c_backed.in[0] = oracle::Dump{bs_p, bs};
        c_backed.sub = {oracle::Dump{buf_p, std::vector<uint8_t>(16, 0)}};
        const oracle::Outcome o_backed = er.step(c_backed, nullptr);
        CHECK((o_backed.status == oracle::kFakeAgrees || o_backed.status == oracle::kFakeDiffers) &&
              o_backed.detail.find("game.fn.bit_reader_read") != std::string::npos);
    }
    oracle::fake_game_set_real_bitstream(false);
    ol_cr_export_table_destroy(tr);
    ol_cr_bindings_destroy(g_bs_test_bindings);
    g_bs_test_bindings = nullptr;
}

uint64_t dirty_upper_one() { return 0x101; }
uint64_t returns_two() { return 2; }

void test_polish_ordinal_rules() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    for (uint32_t ord : {1041u, 1092u, 1173u, 2u, 1043u})
        ol_cr_export_table_register(t, ord, "Zero", reinterpret_cast<void (*)(void)>(&returns_zero));
    for (uint32_t ord : {1080u, 1081u})
        ol_cr_export_table_register(t, ord, "CleanOne", reinterpret_cast<void (*)(void)>(&dirty_one));
    for (uint32_t ord : {112u, 114u, 1106u})
        ol_cr_export_table_register(t, ord, "Blocked", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "2":{"sret":false,"variadic":false,"ret":{"kind":"int","size":1,"type":"bool"},"args":[]},
          "1041":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[]},
          "1043":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[]},
          "1080":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[]},
          "1081":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[]},
          "1092":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[]},
          "1173":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},"args":[]}}})J",
        &err));
    oracle::Engine e(t, {}, protos);
    uint64_t seq = 0;

    for (uint32_t ord : {1041u, 1092u, 1173u})
        CHECK(e.step(plain_call(++seq, ord, 0xdeadbeefULL), nullptr).status == oracle::kNoComparison);

    for (uint32_t ord : {1080u, 1081u}) {
        CHECK(e.step(plain_call(++seq, ord, 0x55aa01), nullptr).status == oracle::kMatch);
        const oracle::Outcome d = e.step(plain_call(++seq, ord, 0x55aa00), nullptr);
        CHECK(d.status == oracle::kDiffer && d.detail.find("ret8: want 0x0 got 0x1") != std::string::npos);
    }

    // Class 'B' requires clean 32-bit 0/1 from our core; dirty upper bits or non-bool values on our side fail with differ.
    {
        ol_cr_export_table_t *tz = ol_cr_export_table_create();
        for (uint32_t ord : {1080u, 1081u})
            ol_cr_export_table_register(tz, ord, "CleanZero", reinterpret_cast<void (*)(void)>(&returns_zero));
        oracle::Engine ez(tz, {}, protos);
        for (uint32_t ord : {1080u, 1081u})
            CHECK(ez.step(plain_call(++seq, ord, 0x55aa00), nullptr).status == oracle::kMatch);
        ol_cr_export_table_destroy(tz);

        ol_cr_export_table_t *td = ol_cr_export_table_create();
        for (uint32_t ord : {1080u, 1081u})
            ol_cr_export_table_register(td, ord, "DirtyUpper", reinterpret_cast<void (*)(void)>(&dirty_upper_one));
        oracle::Engine ed(td, {}, protos);
        for (uint32_t ord : {1080u, 1081u}) {
            const oracle::Outcome d1 = ed.step(plain_call(++seq, ord, 0x101), nullptr);
            CHECK(d1.status == oracle::kDiffer && d1.detail.find("upper bits nonzero") != std::string::npos);
            const oracle::Outcome d2 = ed.step(plain_call(++seq, ord, 0x1), nullptr);
            CHECK(d2.status == oracle::kDiffer && d2.detail.find("upper bits nonzero") != std::string::npos);
        }
        ol_cr_export_table_destroy(td);

        ol_cr_export_table_t *t2 = ol_cr_export_table_create();
        ol_cr_export_table_register(t2, 1080, "Two", reinterpret_cast<void (*)(void)>(&returns_two));
        oracle::Engine e2(t2, {}, protos);
        const oracle::Outcome d_two = e2.step(plain_call(++seq, 1080, 0x2), nullptr);
        CHECK(d_two.status == oracle::kDiffer && d_two.detail.find("non-bool") != std::string::npos);
        ol_cr_export_table_destroy(t2);
    }

    const oracle::Outcome f2_ok = e.step(plain_call(++seq, 2, 0), nullptr);
    CHECK(f2_ok.status == oracle::kFakeAgrees && f2_ok.detail.find("core.session.has_active_mod") != std::string::npos);
    const oracle::Outcome f2_diff = e.step(plain_call(++seq, 2, 1), nullptr);
    CHECK(f2_diff.status == oracle::kFakeDiffers && f2_diff.detail.find("core.session.has_active_mod") != std::string::npos);

    const oracle::Outcome f1043_ok = e.step(plain_call(++seq, 1043, 0), nullptr);
    CHECK(f1043_ok.status == oracle::kFakeAgrees &&
          f1043_ok.detail.find("core.settings.save_format_extended") != std::string::npos);
    const oracle::Outcome f1043_diff = e.step(plain_call(++seq, 1043, 1), nullptr);
    CHECK(f1043_diff.status == oracle::kFakeDiffers &&
          f1043_diff.detail.find("core.settings.save_format_extended") != std::string::npos);

    g_gate_runs = 0;
    for (auto [ord, needle] : {std::pair{112u, "no-op"}, std::pair{114u, "no-op"}, std::pair{1106u, "RDI"}}) {
        const oracle::Outcome u = e.step(plain_call(++seq, ord, 0), nullptr);
        CHECK(u.status == oracle::kUnreplayable && u.detail.find(needle) != std::string::npos);
        CHECK(e.preflight(plain_call(++seq, ord, 0)).has_value());
    }
    CHECK(g_gate_runs == 0);
    ol_cr_export_table_destroy(t);
}

void test_polish_deep_reads_and_1044() {
    const std::vector<const char *> fnames = oracle::replay_field_names();
    auto has_field = [&](const char *want) {
        for (const char *n : fnames)
            if (std::strcmp(n, want) == 0) return true;
        return false;
    };
    for (const char *n : {"game.field.Game.dataCtx", "game.field.Unit.type", "game.field.unit.data_set",
                          "game.field.chat_data.dirty", "game.field.Unit.dataCtx", "game.field.StatList.baseStats",
                          "game.field.BitStream.buffer", "game.field.bit_reader.overflow", "game.field.BitStream.error"})
        CHECK(has_field(n));

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    for (uint32_t ord : {1016u, 1044u, 1156u, 1203u, 1223u, 1224u, 1232u, 1233u, 1234u, 1256u, 1276u, 1286u, 1288u,
                         1300u, 1328u, 1329u, 1332u, 1373u})
        ol_cr_export_table_register(t, ord, "CountRun", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "1016":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1044":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"ptr","type":"void **"},{"kind":"ptr","type":"void **"}]},
          "1156":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1203":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1223":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1224":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1232":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1233":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1234":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"uint32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1256":{"sret":false,"variadic":false,"ret":{"kind":"int","size":1,"type":"bool"},"args":[{"kind":"ptr","type":"void *"}]},
          "1276":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1286":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1288":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[{"kind":"ptr","type":"void *"}]},
          "1300":{"sret":false,"variadic":false,"ret":{"kind":"void"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1328":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1329":{"sret":false,"variadic":false,"ret":{"kind":"void"},"args":[{"kind":"ptr","type":"void *"}]},
          "1332":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]},
          "1373":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},"args":[{"kind":"ptr","type":"void *"}]}}})J",
        &err));
    oracle::Engine e(t, {}, protos);
    e.set_fields({
        {"game.field.chat_data.dirty", 40},
        {"game.field.Unit.dataCtx", 48},
        {"game.field.Unit.type", 0},
        {"game.field.unit.data_set", 56},
        {"game.field.Game.dataCtx", 64},
        {"game.field.StatList.baseStats", 16},
        {"game.field.unit.data", 8},
        {"game.field.game.monster_regions", 16},
        {"game.field.game.game_version", 96},
        {"game.field.game.superunique_spawned", 112},
        {"game.field.str_view.data", 0},
        {"game.field.str_view.length", 8},
        {"game.field.tables.item_stat_desc_order", 32},
    });
    e.set_constants({
        {"game.const.UnitTypePlayer", 0},
        {"game.const.UnitTypeItem", 4},
    });

    g_gate_runs = 0;
    uint64_t seq = 0;
    auto check_short = [&](uint32_t ord, size_t len, const char *field) {
        oracle::Call c = plain_call(++seq, ord, 0);
        const uint64_t p = 0x75001000ULL + seq * 0x100;
        c.a[0] = p;
        c.in[0] = oracle::Dump{p, std::vector<uint8_t>(len, 0)};
        const int before = g_gate_runs;
        const oracle::Outcome o = e.step(c, nullptr);
        CHECK(o.status == oracle::kUnreplayable && o.detail.find(field) != std::string::npos &&
              o.detail.find("past them") != std::string::npos && g_gate_runs == before);
    };
    check_short(1016, 40, "game.field.chat_data.dirty");
    check_short(1223, 55, "game.field.tables.item_stat_desc_order");
    check_short(1224, 48, "game.field.Unit.dataCtx");
    check_short(1232, 59, "game.field.unit.data_set");
    check_short(1233, 59, "game.field.unit.data_set");
    check_short(1234, 59, "game.field.unit.data_set");

    // 1223 with 56 bytes covers the 24-byte item_stat_desc_order vector at +32 and runs cleanly.
    {
        oracle::Call c = plain_call(++seq, 1223, 0);
        c.a[0] = 0x75004c00ULL;
        c.in[0] = oracle::Dump{c.a[0], std::vector<uint8_t>(56, 0)};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kNoComparison && g_gate_runs == before + 1);
    }

    // 1328 blocks short Game.dataCtx only when both g and u are non-null.
    {
        oracle::Call c = plain_call(++seq, 1328, 0);
        c.a[0] = 0x75004d00ULL;
        c.a[1] = 0x75004e00ULL;
        c.in[0] = oracle::Dump{c.a[0], std::vector<uint8_t>(64, 0)};
        c.in[1] = oracle::Dump{c.a[1], std::vector<uint8_t>(16, 0)};
        const int before = g_gate_runs;
        const oracle::Outcome blocked = e.step(c, nullptr);
        CHECK(blocked.status == oracle::kUnreplayable &&
              blocked.detail.find("game.field.Game.dataCtx") != std::string::npos && g_gate_runs == before);

        c.seq = ++seq;
        c.a[1] = 0;
        c.in.erase(1);
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);
    }

    // 1332 blocks short Game.dataCtx when item is an item and u is null or non-player; a player unit runs so fn_UnitClient wins needs_game.
    {
        auto make_unit = [](int32_t kind) {
            std::vector<uint8_t> b(16, 0);
            std::memcpy(b.data(), &kind, sizeof kind);
            return b;
        };
        const uint64_t g_p = 0x75004f00ULL, u_p = 0x75005100ULL, item_p = 0x75005200ULL;
        auto make_1332 = [&](uint64_t u, int32_t utype, uint64_t item, int32_t itype) {
            oracle::Call c = plain_call(++seq, 1332, 0);
            c.a[0] = g_p;
            c.a[1] = u;
            c.a[2] = item;
            c.in[0] = oracle::Dump{g_p, std::vector<uint8_t>(64, 0)};
            if (u) c.in[1] = oracle::Dump{u, make_unit(utype)};
            if (item) c.in[2] = oracle::Dump{item, make_unit(itype)};
            return c;
        };
        const int r0 = g_gate_runs;
        CHECK(e.step(make_1332(0, 0, item_p, 4), nullptr).status == oracle::kUnreplayable && g_gate_runs == r0);
        CHECK(e.step(make_1332(u_p, 1, item_p, 4), nullptr).status == oracle::kUnreplayable && g_gate_runs == r0);
        CHECK(e.step(make_1332(u_p, 0, item_p, 4), nullptr).status == oracle::kMatch && g_gate_runs == r0 + 1);
        CHECK(e.step(make_1332(0, 0, item_p, 1), nullptr).status == oracle::kMatch && g_gate_runs == r0 + 2);
        CHECK(e.step(make_1332(0, 0, 0, 0), nullptr).status == oracle::kMatch && g_gate_runs == r0 + 3);
    }

    // Ordinals hitting unbound bindings before reading deep fields/pointers are not pre-blocked (preserving needs_game precedence).
    {
        // 1203 reads game.var.default_string_id before str_view.data.
        const uint64_t sv_p = 0x75005300ULL, unbacked_p = 0x88009500ULL;
        std::vector<uint8_t> sv(16, 0);
        uint64_t slen = 4;
        std::memcpy(sv.data() + 0, &unbacked_p, 8);
        std::memcpy(sv.data() + 8, &slen, 8);
        oracle::Call c1203 = plain_call(++seq, 1203, 0);
        c1203.a[0] = sv_p;
        c1203.in[0] = oracle::Dump{sv_p, sv};
        const int r0 = g_gate_runs;
        CHECK(e.step(c1203, nullptr).status == oracle::kMatch && g_gate_runs == r0 + 1);

        // 1156 covering monster_regions (at +16) runs past unbound build_monster_regions even without game_version/superunique_spawned.
        oracle::Call c1156 = plain_call(++seq, 1156, 0);
        c1156.a[0] = 0x75005400ULL;
        c1156.in[0] = oracle::Dump{c1156.a[0], std::vector<uint8_t>(24, 0)};
        CHECK(e.step(c1156, nullptr).status == oracle::kNoComparison && g_gate_runs == r0 + 2);

        // 1300 never reads Unit.dataCtx; 1256/1276/1286/1288/1329/1373 call unbound fn_* first.
        oracle::Call c1300 = plain_call(++seq, 1300, 0);
        c1300.a[1] = 0x75005500ULL;
        c1300.in[1] = oracle::Dump{c1300.a[1], std::vector<uint8_t>(16, 0)};
        CHECK(e.step(c1300, nullptr).status == oracle::kNoComparison && g_gate_runs == r0 + 3);
        int expected_runs = r0 + 3;
        for (uint32_t ord : {1256u, 1276u, 1286u, 1288u, 1329u, 1373u}) {
            oracle::Call cu = plain_call(++seq, ord, 0);
            cu.a[0] = 0x75005600ULL + seq * 0x40;
            cu.in[0] = oracle::Dump{cu.a[0], std::vector<uint8_t>(16, 0)};
            const oracle::Outcome o = e.step(cu, nullptr);
            CHECK((o.status == oracle::kMatch || o.status == oracle::kNoComparison) && g_gate_runs == ++expected_runs);
        }
    }

    // 1232 with 60 bytes covers the 4-byte unit.data_set at +56 and runs cleanly.
    {
        oracle::Call c = plain_call(++seq, 1232, 0);
        c.a[0] = 0x75005000ULL;
        c.in[0] = oracle::Dump{c.a[0], std::vector<uint8_t>(60, 0)};
        const int before = g_gate_runs;
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);
    }

    // 1044: unbacked *item in arg2 is pre-blocked; null or backed *item runs cleanly.
    {
        const uint64_t slot_p = 0x75006000ULL, item_p = 0x88009000ULL;
        std::vector<uint8_t> slot(8, 0);
        std::memcpy(slot.data(), &item_p, 8);
        oracle::Call c = plain_call(++seq, 1044, 0);
        c.a[2] = slot_p;
        c.in[2] = oracle::Dump{slot_p, slot};
        const int before = g_gate_runs;
        const oracle::Outcome blocked = e.step(c, nullptr);
        CHECK(blocked.status == oracle::kUnreplayable && blocked.detail.find("arg2 *item") != std::string::npos &&
              g_gate_runs == before);

        c.seq = ++seq;
        c.sub = {oracle::Dump{item_p, std::vector<uint8_t>(16, 0)}};
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 1);

        c.seq = ++seq;
        c.sub.clear();
        std::fill(c.in[2].bytes.begin(), c.in[2].bytes.end(), 0);
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == before + 2);
    }

    ol_cr_export_table_destroy(t);
}

void test_load_trace_gbp_unwind() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ol_oracle_gbpu_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto load_text = [&](const std::string &name, const std::string &body, oracle::Trace *tr, std::string *err) {
        const fs::path p = dir / name;
        std::ofstream(p) << body;
        oracle::TracePaths paths;
        return oracle::resolve_paths(p.string(), &paths, err) && oracle::load_trace(paths, tr, err);
    };
    const std::string call1 =
        "{\"k\":\"call\",\"seq\":1,\"tid\":7,\"depth\":0,\"ord\":1003,\"t\":10,"
        "\"a\":[\"0x0\",\"0x0\",\"0x0\",\"0x0\"],\"s\":[],\"x\":[\"0x0\",\"0x0\",\"0x0\",\"0x0\"]}\n"
        "{\"k\":\"ret\",\"seq\":1,\"tid\":7,\"ord\":1003,\"t\":20,\"rax\":\"0x1\",\"x0\":\"0x0\"}\n";
    {
        oracle::Trace tr;
        std::string err;
        const std::string body =
            call1 +
            "{\"k\":\"cb\",\"seq\":50,\"tid\":7,\"note\":\"unwind: ordinal 60000 closed without a return\"}\n"
            "{\"k\":\"cb\",\"seq\":51,\"tid\":7,\"note\":\"unwind: ordinal 61002 closed without a return\"}\n";
        CHECK(load_text("gbp_ok.jsonl", body, &tr, &err));
        CHECK(tr.calls.size() == 1 && tr.skipped_records == 2);
    }
    for (const std::pair<const char *, const char *> &bad : {
             std::pair{"real_ord.jsonl", "unwind: ordinal 59999 closed without a return"},
             std::pair{"non_ord.jsonl", "unwind: C++ exception"},
             std::pair{"bad_suffix.jsonl", "unwind: ordinal 61001x closed without a return"},
         }) {
        oracle::Trace tr;
        std::string err;
        const std::string body =
            call1 + "{\"k\":\"cb\",\"seq\":99,\"tid\":7,\"note\":\"" + bad.second + "\"}\n";
        CHECK(!load_text(bad.first, body, &tr, &err) && err.find("unwind for unknown seq 99") != std::string::npos);
    }
    fs::remove_all(dir);
}

void test_ord_4_and_1358_guards() {
    const std::vector<const char *> fnames = oracle::replay_field_names();
    auto has_field = [&](const char *want) {
        for (const char *n : fnames)
            if (std::strcmp(n, want) == 0) return true;
        return false;
    };
    CHECK(has_field("game.field.packet_reader.state"));
    CHECK(has_field("game.field.packet_reader.pending"));

    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 4, "RegisterCommand", reinterpret_cast<void (*)(void)>(&counts_runs));
    ol_cr_export_table_register(t, 1358, "ResetPacketStreamParser", reinterpret_cast<void (*)(void)>(&counts_runs));
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "4":{"sret":false,"variadic":false,"ret":{"kind":"int","size":1,"type":"bool"},
               "args":[{"kind":"fixed","size":72,"dump":72,"type":"const void *"}]},
          "1358":{"sret":false,"variadic":false,"ret":{"kind":"int","size":1,"type":"bool"},
                  "args":[{"kind":"ptr","type":"void *"}]}}})J",
        &err));
    oracle::Engine e(t, {}, protos);
    e.set_fields({
        {"game.field.packet_reader.pending", 48},
        {"game.field.packet_reader.state", 52},
    });

    g_gate_runs = 0;
    uint64_t seq = 0;

    // 1358: short dump stopping before packet_reader.state is pre-blocked; covering dump runs cleanly.
    {
        oracle::Call c = plain_call(++seq, 1358, 0);
        c.a[0] = 0x76001000ULL;
        c.in[0] = oracle::Dump{c.a[0], std::vector<uint8_t>(55, 0)};
        const oracle::Outcome blocked = e.step(c, nullptr);
        CHECK(blocked.status == oracle::kUnreplayable &&
              blocked.detail.find("game.field.packet_reader.state") != std::string::npos && g_gate_runs == 0);

        c.seq = ++seq;
        c.in[0].bytes.resize(56, 0);
        CHECK(e.step(c, nullptr).status == oracle::kMatch && g_gate_runs == 1);
    }

    // 4: unbacked string pointers inside CommandRegistration are pre-blocked according to structSize.
    {
        const uint64_t reg_p = 0x76002000ULL, name_p = 0x88010000ULL, desc_p = 0x88011000ULL, src_p = 0x88012000ULL,
                       cb_p = 0x88013000ULL;
        auto make_reg = [&](uint32_t sz, uint64_t name, uint64_t desc, uint64_t cb, uint64_t src) {
            std::vector<uint8_t> b(72, 0);
            std::memcpy(b.data() + 0, &sz, 4);
            std::memcpy(b.data() + 8, &name, 8);
            std::memcpy(b.data() + 16, &desc, 8);
            std::memcpy(b.data() + 24, &cb, 8);
            std::memcpy(b.data() + 56, &src, 8);
            oracle::Call c = plain_call(++seq, 4, 0);
            c.a[0] = reg_p;
            c.in[0] = oracle::Dump{reg_p, std::move(b)};
            return c;
        };

        const int r0 = g_gate_runs;
        const oracle::Outcome o_name = e.step(make_reg(72, name_p, 0, cb_p, 0), nullptr);
        CHECK(o_name.status == oracle::kUnreplayable &&
              o_name.detail.find("CommandRegistration.name") != std::string::npos && g_gate_runs == r0);

        oracle::Call c_desc = make_reg(72, name_p, desc_p, cb_p, 0);
        c_desc.sub = {oracle::Dump{name_p, {'c', 'm', 'd', '\0'}}};
        const oracle::Outcome o_desc = e.step(c_desc, nullptr);
        CHECK(o_desc.status == oracle::kUnreplayable &&
              o_desc.detail.find("CommandRegistration.description") != std::string::npos && g_gate_runs == r0);

        oracle::Call c_src = make_reg(72, name_p, 0, cb_p, src_p);
        c_src.sub = {oracle::Dump{name_p, {'c', 'm', 'd', '\0'}}};
        const oracle::Outcome o_src = e.step(c_src, nullptr);
        CHECK(o_src.status == oracle::kUnreplayable &&
              o_src.detail.find("CommandRegistration.source") != std::string::npos && g_gate_runs == r0);

        // structSize 40 ignores source (+56), and backed name runs cleanly.
        oracle::Call c_small = make_reg(40, name_p, 0, cb_p, src_p);
        c_small.sub = {oracle::Dump{name_p, {'c', 'm', 'd', '\0'}}};
        CHECK(e.step(c_small, nullptr).status == oracle::kMatch && g_gate_runs == r0 + 1);

        // Early-exit calls (structSize < 40 or null callback) do not dereference strings and run cleanly.
        CHECK(e.step(make_reg(32, name_p, desc_p, cb_p, src_p), nullptr).status == oracle::kMatch &&
              g_gate_runs == r0 + 2);
        CHECK(e.step(make_reg(72, name_p, desc_p, 0, src_p), nullptr).status == oracle::kMatch &&
              g_gate_runs == r0 + 3);

        // Short dump stopping before scope (+64) / access (+68) when structSize == 72 is pre-blocked; structSize == 64 fits.
        oracle::Call c_short_tail = make_reg(72, name_p, 0, cb_p, 0);
        c_short_tail.in[0].bytes.resize(64);
        c_short_tail.sub = {oracle::Dump{name_p, {'c', 'm', 'd', '\0'}}};
        const oracle::Outcome o_tail = e.step(c_short_tail, nullptr);
        CHECK(o_tail.status == oracle::kUnreplayable &&
              o_tail.detail.find("CommandRegistration needs 72") != std::string::npos && g_gate_runs == r0 + 3);

        oracle::Call c_fit_64 = make_reg(64, name_p, 0, cb_p, 0);
        c_fit_64.in[0].bytes.resize(64);
        c_fit_64.sub = {oracle::Dump{name_p, {'c', 'm', 'd', '\0'}}};
        CHECK(e.step(c_fit_64, nullptr).status == oracle::kMatch && g_gate_runs == r0 + 4);
    }

    ol_cr_export_table_destroy(t);
}

int32_t synth_1044_depth2(void *, void *, void **item_slot, void **) {
    const auto *item = static_cast<const uint8_t *>(*item_slot);
    const uint8_t *data = nullptr;
    uint64_t scalar = 0;
    std::memcpy(&data, item + 8, sizeof data);
    std::memcpy(&scalar, item + 16, sizeof scalar);
    return (static_cast<int32_t>(data[0]) << 8) | (scalar == 0x77003000ULL ? 1 : 0);
}

uint64_t synth_1174_depth2(const uint8_t *holder, void *) {
    const uint8_t *rows = nullptr;
    const uint8_t *vec_data = nullptr;
    std::memcpy(&rows, holder + 8, sizeof rows);
    std::memcpy(&vec_data, rows + 12, sizeof vec_data);
    return vec_data[0];
}

void test_sub_depth2_embedded_relocation() {
    ol_cr_export_table_t *t = ol_cr_export_table_create();
    ol_cr_export_table_register(t, 1044, "Depth2_1044", reinterpret_cast<void (*)(void)>(&synth_1044_depth2));
    ol_cr_export_table_register(t, 1174, "Depth2_1174", reinterpret_cast<void (*)(void)>(&synth_1174_depth2));
    oracle::Protos protos;
    std::string err;
    CHECK(protos.load_sigtable_text(
        R"J({"v":1,"abi":"win64","ordinals":{
          "1044":{"sret":false,"variadic":false,"ret":{"kind":"int","size":4,"type":"int32_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"},
                          {"kind":"ptr","type":"void **"},{"kind":"ptr","type":"void **"}]},
          "1174":{"sret":false,"variadic":false,"ret":{"kind":"int","size":8,"type":"uint64_t"},
                  "args":[{"kind":"ptr","type":"void *"},{"kind":"ptr","type":"void *"}]}}})J",
        &err));
    oracle::Engine e(t, {}, protos);
    e.set_fields({
        {"game.field.unit.data", 8},
        {"game.field.cube_rows_holder.rows", 8},
        {"game.field.vector.data", 12},
    });

    // 1044: depth-2 unit.data inside c.sub relocates while an adjacent scalar word holding data_p stays untouched.
    {
        const uint64_t slot_p = 0x77001000ULL, item_p = 0x77002000ULL, data_p = 0x77003000ULL;
        std::vector<uint8_t> slot(8, 0), item(24, 0);
        std::memcpy(slot.data(), &item_p, 8);
        std::memcpy(item.data() + 8, &data_p, 8);
        std::memcpy(item.data() + 16, &data_p, 8);
        oracle::Call c = plain_call(1, 1044, (0x5a << 8) | 1);
        c.a[2] = slot_p;
        c.in[2] = oracle::Dump{slot_p, slot};
        c.sub = {oracle::Dump{item_p, item}, oracle::Dump{data_p, {0x5a, 0, 0, 0, 0, 0, 0, 0}}};
        CHECK(e.step(c, nullptr).status == oracle::kMatch);
    }

    // 1174: unaligned depth-2 vector.data (+12) inside c.sub relocates and dereferences cleanly.
    {
        const uint64_t holder_p = 0x77004000ULL, rows_p = 0x77005000ULL, vec_p = 0x77006000ULL;
        std::vector<uint8_t> holder(16, 0), rows(24, 0);
        std::memcpy(holder.data() + 8, &rows_p, 8);
        std::memcpy(rows.data() + 12, &vec_p, 8);
        oracle::Call c = plain_call(2, 1174, 0x3c);
        c.a[0] = holder_p;
        c.in[0] = oracle::Dump{holder_p, holder};
        c.sub = {oracle::Dump{rows_p, rows}, oracle::Dump{vec_p, {0x3c, 0, 0, 0, 0, 0, 0, 0}}};
        CHECK(e.step(c, nullptr).status == oracle::kMatch);
    }

    ol_cr_export_table_destroy(t);
}

} // namespace

int main() {
    test_json();
    test_protos();
    test_invoke();
    test_many_args();
    test_no_comparison();
    test_is_bound_miss();
    test_fake_game_registration_and_resize();
    test_shadow();
    test_hook();
    test_hook_values();
    test_registration_misses();
    test_value_bindings();
    test_bindings_symlink_into_evidence();
    test_bindings_multiline_values();
    test_forward();
    test_float_slot();
    test_fake_data();
    test_return_rules();
    test_plugin_host_value();
    test_exact_unless_pointer();
    test_unreplayable_ordinal();
    test_prepare_game_rules();
    test_prepare_game_state();
    test_malformed_registers();
    test_byte_string_arg();
    test_sized_buffer();
    test_packet_rule();
    test_runner_verdicts();
    test_guard_isolation();
    test_guard_isolation_retry_stays_local();
    test_hidden_and_sub_parsing();
    test_ordinal_1344_replay();
    test_secondary_pointer_chasing();
    test_stat_allocator();
    test_table_rows();
    test_unrecorded_stat_memory();
    test_graph_verdicts();
    test_graph_sized_lists();
    test_graph_format_additions();
    test_graph_callbacks();
    test_graph_game_functions();
    test_graph_widestats_core();
    test_asan_shadow_fault_matching();
    test_embedded_known_pointers_preserve_scalars();
    test_pointer_arithmetic_and_deep_read_guards();
    test_shadow_overflow_and_overlapping_out();
    test_core_fn_hook_and_fault_isolation();
    test_mem_alloc_and_recycled_handle();
    test_bitstream_buffer_and_overflow_binding();
    test_polish_ordinal_rules();
    test_polish_deep_reads_and_1044();
    test_load_trace_gbp_unwind();
    test_ord_4_and_1358_guards();
    test_sub_depth2_embedded_relocation();
    std::printf("%d checks, %d failed\n", g_run, g_failed);
    return g_failed ? 1 : 0;
}
