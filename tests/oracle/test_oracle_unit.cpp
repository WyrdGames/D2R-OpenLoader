// SPDX-License-Identifier: LGPL-3.0-or-later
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
    std::string_view why;
    CHECK(oracle::proto_table_valid(&why));
    CHECK(oracle::find_proto(1003) && oracle::find_proto(1003)->ret == 'b');
    CHECK(oracle::find_proto(1) == nullptr);
}

void test_invoke() {
    std::array<uint64_t, oracle::kArgSlots> a{};
    std::array<uint64_t, 4> x{};

    oracle::Proto pf{0, "pf", 'q'};
    a[0] = 1000;
    x[1] = bits_of(2.5f);
    auto r = oracle::invoke(reinterpret_cast<void *>(&ptr_float), oracle::pack_args(&pf, a, x), pf.ret);
    CHECK(r.rax == 1025);

    oracle::Proto iif{0, "iif", 'f'};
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
    CHECK(oracle::pointer_like(0x10000) && !oracle::pointer_like(0xffff) && !oracle::pointer_like(0xffffffffffffffffULL));
}

} // namespace

int main() {
    test_json();
    test_protos();
    test_invoke();
    test_shadow();
    std::printf("%d checks, %d failed\n", g_run, g_failed);
    return g_failed ? 1 : 0;
}
