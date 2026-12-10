// SPDX-License-Identifier: LGPL-3.0-or-later
#include "binding_hook.hpp"
#include "json.hpp"
#include "protos.hpp"
#include "replay.hpp"

#include <cstdio>
#include <cstring>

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
    ol_cr_bindings_destroy(b);
}

} // namespace

int main() {
    test_json();
    test_protos();
    test_invoke();
    test_shadow();
    test_hook();
    std::printf("%d checks, %d failed\n", g_run, g_failed);
    return g_failed ? 1 : 0;
}
