/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

#include "ol_parity/jsonl.h"

using namespace ol::parity::json;

namespace {

int g_failures = 0;

void check(bool ok, const char* what, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, what);
        ++g_failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

std::string roundTrip(const char* text) {
    Value v;
    std::string err;
    if (!parse(text, v, &err)) return "parse error: " + err;
    return emit(v);
}

bool rejects(const char* text) {
    Value v;
    std::string err;
    bool ok = parse(text, v, &err);
    return !ok && !err.empty() && v.isNull();
}

void testScalars() {
    Value v;
    CHECK(parse("null", v, nullptr) && v.isNull());
    CHECK(parse(" true ", v, nullptr) && v.type() == Type::Bool && v.asBool());
    CHECK(parse("false", v, nullptr) && v.type() == Type::Bool && !v.asBool());
    CHECK(parse("-42", v, nullptr) && v.type() == Type::Int && v.asInt() == -42);
    CHECK(parse("9223372036854775807", v, nullptr) && v.asInt() == INT64_MAX);
    CHECK(parse("-9223372036854775808", v, nullptr) && v.asInt() == INT64_MIN);
    CHECK(parse("18446744073709551616", v, nullptr) && v.type() == Type::Double);
    CHECK(parse("1.5", v, nullptr) && v.type() == Type::Double && v.asDouble() == 1.5);
    CHECK(parse("2e3", v, nullptr) && v.type() == Type::Double && v.asDouble() == 2000.0);
    CHECK(parse("0", v, nullptr) && v.type() == Type::Int && v.asInt() == 0);
}

void testStrings() {
    Value v;
    CHECK(parse(R"("a\"b\\c\/d\n\t")", v, nullptr) && v.asString() == "a\"b\\c/d\n\t");
    CHECK(parse(R"("\u00e9")", v, nullptr) && v.asString() == "\xc3\xa9");
    CHECK(parse(R"("\ud83d\ude00")", v, nullptr) && v.asString() == "\xf0\x9f\x98\x80");
    CHECK(emit(Value::string("\xc3\xa9")) == R"("\u00e9")");
    CHECK(emit(Value::string("\xf0\x9f\x98\x80")) == R"("\ud83d\ude00")");
    CHECK(emit(Value::string(std::string("a\x01\x7f", 3))) == R"("a\u0001\u007f")");
    CHECK(emit(Value::string("q\"\\")) == R"("q\"\\")");
    CHECK(emit(Value::string("\xff")) == R"("\u00ff")");
    CHECK(roundTrip(R"("\u4e2d\ud83d\ude00x")") == R"("\u4e2d\ud83d\ude00x")");
}

void testContainers() {
    const char* rec =
        R"({"k":"case","case":"strings/synthetic/1202/0003","ord":1202,"prelude":false,)"
        R"("args":[{"k":"int","v":"0x5"},{"k":"null"}],"bufs":{"b0":{"size":64,"hex":"00ff"}},"ms":1.25})";
    CHECK(roundTrip(rec) == rec);
    CHECK(roundTrip(" { \"a\" : [ 1 , [ ] , { } ] } \n") == R"({"a":[1,[],{}]})");

    Value v;
    CHECK(parse(rec, v, nullptr));
    CHECK(v.find("ord") && v.find("ord")->asInt() == 1202);
    CHECK(v.find("missing") == nullptr);
    CHECK(v.find("args")->items().size() == 2);
    CHECK(v.find("args")->items()[0].find("v")->asString() == "0x5");
    CHECK(v.find("args")->find("k") == nullptr);

    Value o = Value::object();
    o.set("z", Value::integer(1));
    o.set("a", Value::string("x"));
    o.set("z", Value::integer(2));
    Value arr;
    arr.push(Value::boolean(true));
    arr.push(Value());
    o.set("arr", std::move(arr));
    o.set("d", Value::number(0.001));
    CHECK(emit(o) == R"({"z":2,"a":"x","arr":[true,null],"d":0.001})");
    CHECK(emit(Value::number(std::numeric_limits<double>::infinity())) == "null");
}

void testRejects() {
    CHECK(rejects(""));
    CHECK(rejects("{"));
    CHECK(rejects("[1,]"));
    CHECK(rejects("{\"a\":1,}"));
    CHECK(rejects("{\"a\":1 \"b\":2}"));
    CHECK(rejects("{\"a\":1,\"a\":2}"));
    CHECK(rejects("01"));
    CHECK(rejects("1."));
    CHECK(rejects("-"));
    CHECK(rejects("tru"));
    CHECK(rejects("\"abc"));
    CHECK(rejects("\"a\nb\""));
    CHECK(rejects("\"\\x\""));
    CHECK(rejects("\"\\ud83d\""));
    CHECK(rejects("\"\\ude00\""));
    CHECK(rejects("1 2"));
    CHECK(rejects("{} x"));
    std::string deep(100, '[');
    deep += std::string(100, ']');
    CHECK(rejects(deep.c_str()));
}

void testHex() {
    CHECK(hex(0) == "0x0");
    CHECK(hex(0x1234abcd) == "0x1234abcd");
    CHECK(hex(0xffffffffffffffffull) == "0xffffffffffffffff");
    uint64_t v = 0;
    CHECK(parseHex("0x0", v) && v == 0);
    CHECK(parseHex("0x60000000000", v) && v == 0x60000000000ull);
    CHECK(parseHex("0xFFFFFFFFFFFFFFFF", v) && v == 0xffffffffffffffffull);
    CHECK(!parseHex("0x", v));
    CHECK(!parseHex("12", v));
    CHECK(!parseHex("0x1g", v));
    CHECK(!parseHex("0x10000000000000000", v));

    const uint8_t bytes[] = {0x00, 0x7f, 0xa5, 0xff};
    CHECK(hexBytes(bytes, 4) == "007fa5ff");
    CHECK(hexBytes(bytes, 0).empty());
    std::vector<uint8_t> out{1};
    CHECK(parseHexBytes("007FA5ff", out) && out.size() == 4 && std::memcmp(out.data(), bytes, 4) == 0);
    CHECK(parseHexBytes("", out) && out.empty());
    out = {9};
    CHECK(!parseHexBytes("abc", out) && out.size() == 1);
    CHECK(!parseHexBytes("zz", out));
}

} // namespace

int main() {
    testScalars();
    testStrings();
    testContainers();
    testRejects();
    testHex();
    if (g_failures) {
        std::fprintf(stderr, "test_jsonl: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("test_jsonl: ok");
    return 0;
}
