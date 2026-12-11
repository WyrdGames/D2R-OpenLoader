/*
 * test_render.cpp — Synthetic vectors for the item stat line renderer behind
 * export 1341 (docs/specs/d2rcore-compat/widestats.md §9.7).
 *
 * Every game function the renderer calls is replaced by a fake that appends
 * one line to an event log, so each vector checks the call order and the
 * arguments of every callee. All offsets, sizes and flag bits below are
 * synthetic test values supplied through the seam; none is a game value.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "widestats_types.hpp"
#include "widestats_internal.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports,
                                         const ol_cr_bindings_t* bindings);

namespace {

using namespace ws;

/* ── Synthetic layouts ───────────────────────────────────────────────── */

constexpr uint32_t kFlagExtended = 0x1;
constexpr uint32_t kIscFlagFMin = 1u << 13;
constexpr int32_t kRowCount = 300;
constexpr size_t kTextBytes = 512;

/* The wide arrays the renderer reads sit at the layout's own bindings: the base array
 * for a plain list, the full array for an extended one. The other members exist so the
 * layout bindings have offsets to name. */
struct FakeList {
    uint32_t flags;
    uint32_t pad;
    WideVec  base;
    WideVec  full;
    KeySet   changed;
    PoisonSources poison;
};

struct FakeTables {
    uint64_t       pad;
    uint64_t       statCount;
    const int16_t* order;
    uint64_t       orderCount;
    uint32_t       layerShiftWord;
};

struct FakeRow {
    int32_t tag;
    uint32_t flags;
};

/* The 16-byte optional-count struct, with guard bytes on both sides. */
struct OutRec {
    uint64_t count;
    uint8_t  present;
    uint8_t  tail[7];
};

struct FakeOut {
    uint8_t head[8];
    OutRec  rec;
    uint8_t after[8];
};

/* Property record: the field order differs from any real layout on purpose. */
struct FakeProp {
    int32_t  lo;
    int32_t  hi;
    uint32_t id;
    int32_t  match;
};

struct FakeUnit { int32_t tag; void* statList; uint8_t dataCtx; };

/* ── Fake world state ────────────────────────────────────────────────── */

std::vector<std::string> g_log;
FakeRow    g_rows[kRowCount];
FakeTables g_tables;
FakeList   g_list;
FakeUnit   g_unit;
std::vector<int16_t>   g_order;
std::vector<WideEntry> g_base;   /* the plain list's wide array */
std::vector<WideEntry> g_full;   /* the extended list's wide array */
const char* g_omit;              /* a binding name setup_bindings leaves out */
bool       g_tables_null;
char*      g_text;
const void* g_range;

std::set<std::pair<uint32_t, uint32_t>> g_assigns;
std::map<uint32_t, int32_t> g_funcs;
std::set<uint32_t> g_grouped_sids;
std::deque<int>    g_pair_results;
int  g_pair_default;
int  g_group_ok;
int  g_group_chk;
std::set<int32_t>  g_row_missing;
std::set<int32_t>  g_line_fails;
bool g_bullet_null;

void logf(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_log.emplace_back(buf);
}

const char* nm(const void* p) {
    if (!p) return "null";
    if (p == &g_unit) return "U";
    if (p == &g_list) return "L";
    if (p == g_text) return "T";
    if (p == g_range) return "R";
    return "?";
}

unsigned long long ull(uint64_t v) { return static_cast<unsigned long long>(v); }

/* ── Fake game functions ─────────────────────────────────────────────── */

void* fake_tables(uint8_t dc) {
    logf("tables:%u", dc);
    return g_tables_null ? nullptr : &g_tables;
}

void* fake_row(uint8_t dc, uint32_t sid) {
    logf("row:%u,%u", dc, sid);
    if (sid >= static_cast<uint32_t>(kRowCount)) return nullptr;
    if (g_row_missing.count(static_cast<int32_t>(sid))) return nullptr;
    return &g_rows[sid];
}

int32_t row_tag(const void* row) { return static_cast<const FakeRow*>(row)->tag; }

void fake_collect(void* unit, void* list, void* table, const void* props, void* opt) {
    g_range = table;
    const uint8_t* t = static_cast<const uint8_t*>(table);
    bool zero = true;
    for (int i = 0; i < 0x60; ++i) zero = zero && t[i] == 0;
    auto* out = static_cast<uint8_t*>(opt);
    uint64_t count;
    std::memcpy(&count, out, sizeof(count));
    logf("collect:%s,%s,%s,count=%llu,present=%u%s", nm(unit), nm(list), props ? "P" : "null",
         ull(count), out[8], zero ? "" : ",range-not-zeroed");
    out[8] = 0;
}

const char* fake_lookup(const NameView* v) {
    const std::string name(v->data, static_cast<size_t>(v->size));
    logf("lookup:%s", name.c_str());
    if (name == "newline") return "<n>";
    if (name == "KeyComma") return ",";
    if (name == "space") return " ";
    if (name == "ChroniclePropertyGroupListBullet") return g_bullet_null ? nullptr : "* ";
    return "?";
}

uint64_t fake_append(char* dst, uint64_t cap, const char* src) {
    logf("append:%s,%llu,%s", dst == g_text ? "T" : "line", ull(cap), src);
    const size_t len = std::strlen(dst);
    if (cap == 0 || len + 1 >= cap) return len;
    size_t room = static_cast<size_t>(cap) - len - 1;
    size_t n = std::strlen(src);
    if (n > room) n = room;
    std::memcpy(dst + len, src, n);
    dst[len + n] = 0;
    return len + n;
}

uint8_t fake_assigns(uint8_t dc, uint32_t id, uint32_t sid) {
    logf("assigns:%u,%u,%u", dc, id, sid);
    return g_assigns.count({id, sid}) ? 1 : 0;
}

int32_t fake_func(uint8_t dc, uint32_t id) {
    logf("func:%u,%u", dc, id);
    auto it = g_funcs.find(id);
    return it == g_funcs.end() ? 4 : it->second;
}

int32_t fake_grouped(void* table, uint32_t sid, char* text, uint64_t cap, uint8_t bullet) {
    logf("grouped:%s,%u,%s,%llu,%u", nm(table), sid, nm(text), ull(cap), bullet);
    return g_grouped_sids.count(sid) ? 1 : 0;
}

int32_t fake_pair(void* unit, void* list, uint32_t sid, uint32_t layer, int32_t a, int32_t b,
                  char* line, int32_t kind) {
    logf("pair:%s,%s,%u,%u,%d,%d,%d", nm(unit), nm(list), sid, layer, a, b, kind);
    int result = g_pair_default;
    if (!g_pair_results.empty()) {
        result = g_pair_results.front();
        g_pair_results.pop_front();
    }
    if (result) std::snprintf(line, 64, "P(%u,%u,%d,%d)", sid, layer, a, b);
    return result;
}

int32_t fake_scale(void* unit, uint32_t sid, int32_t value, void* row, void* opt, uint8_t flag) {
    const bool optOk = opt && *static_cast<uint64_t*>(opt) == 0;
    logf("scale:%s,%u,%d,row%d,%u%s", nm(unit), sid, value, row_tag(row), flag,
         optOk ? "" : ",bad-opt");
    return static_cast<int32_t>(static_cast<uint32_t>(value) + 1u);
}

int32_t fake_group(void* unit, void* list, uint32_t sid, int32_t scaled, void* row, int32_t* out) {
    logf("group:%s,%s,%u,%d,row%d%s", nm(unit), nm(list), sid, scaled, row_tag(row),
         *out == 1 ? "" : ",bad-out");
    *out = g_group_chk;
    return g_group_ok;
}

uint8_t fake_line(void* unit, void* row, int32_t scaled, uint32_t layer, uint8_t flag, char* line,
                  int32_t kind) {
    logf("line:%s,row%d,%d,%u,%u,%d", nm(unit), row_tag(row), scaled, layer, flag, kind);
    if (g_line_fails.count(row_tag(row))) return 0;
    std::snprintf(line, 64, "L%d=%d", row_tag(row), scaled);
    return 1;
}

/* ── Registration and per-test reset ─────────────────────────────────── */

bool kept(const char* name) { return !g_omit || std::strcmp(g_omit, name) != 0; }

void* fake_allocator() { return nullptr; }

#define REG_FN(b, name, fn) \
    do { if (kept(name)) (b).set_fn(name, reinterpret_cast<void (*)(void)>(fn)); } while (0)
#define FIELD(b, name, T, m) \
    do { if (kept(name)) (b).set_field(name, static_cast<intptr_t>(offsetof(T, m))); } while (0)
#define CONST(b, name, v) \
    do { if (kept(name)) (b).set_const(name, v); } while (0)

void setup_bindings(ol::cr::Bindings& b, intptr_t rangeSize = 0x60) {
    REG_FN(b, "game.fn.get_data_tables", fake_tables);
    REG_FN(b, "game.fn.ItemStatCostRow", fake_row);
    REG_FN(b, "game.fn.ItemPropertyRangeCollect", fake_collect);
    REG_FN(b, "game.fn.default_allocator", fake_allocator);
    REG_FN(b, "game.fn.LookupStringByName", fake_lookup);
    REG_FN(b, "game.fn.StringAppendBounded", fake_append);
    REG_FN(b, "game.fn.PropertyAssignsStat", fake_assigns);
    REG_FN(b, "game.fn.PropertyFunction", fake_func);
    REG_FN(b, "game.fn.FormatGroupedRangeLine", fake_grouped);
    REG_FN(b, "game.fn.FormatStatPairLine", fake_pair);
    REG_FN(b, "game.fn.ScaleStatDisplayValue", fake_scale);
    REG_FN(b, "game.fn.StatGroupCheck", fake_group);
    REG_FN(b, "game.fn.FormatStatLine", fake_line);

    FIELD(b, "game.field.StatRenderOut.count", OutRec, count);
    FIELD(b, "game.field.StatRenderOut.done", OutRec, present);
    FIELD(b, "game.field.StatList.flags", FakeList, flags);
    FIELD(b, "game.field.StatList.baseStats", FakeList, base);
    FIELD(b, "game.field.StatList.fullStats", FakeList, full);
    FIELD(b, "game.field.StatList.changedKeys", FakeList, changed);
    FIELD(b, "game.field.StatList.poisonSources", FakeList, poison);
    FIELD(b, "game.field.Unit.statList", FakeUnit, statList);
    FIELD(b, "game.field.Unit.dataCtx", FakeUnit, dataCtx);
    FIELD(b, "game.field.data_tables.stat_order", FakeTables, order);
    FIELD(b, "game.field.data_tables.stat_order_count", FakeTables, orderCount);
    FIELD(b, "game.field.data_tables.itemstatcost_count", FakeTables, statCount);
    FIELD(b, "game.field.data_tables.layer_shift_word", FakeTables, layerShiftWord);
    FIELD(b, "game.field.StatPropertyRecord.id", FakeProp, id);
    FIELD(b, "game.field.StatPropertyRecord.match", FakeProp, match);
    FIELD(b, "game.field.StatPropertyRecord.min", FakeProp, lo);
    FIELD(b, "game.field.StatPropertyRecord.max", FakeProp, hi);
    FIELD(b, "game.field.ItemStatCost.flags", FakeRow, flags);
    CONST(b, "game.const.isc_flag_fmin", kIscFlagFMin);
    CONST(b, "game.const.StatListFlagExtended", kFlagExtended);
    CONST(b, "game.const.StatRenderOutSize", 16);
    CONST(b, "game.const.StatRangeTableSize", rangeSize);
    CONST(b, "game.const.StatPropertyRecordSize", static_cast<intptr_t>(sizeof(FakeProp)));
}

void sync_list() {
    const auto n = static_cast<int64_t>(g_base.size());
    const auto m = static_cast<int64_t>(g_full.size());
    g_list.base = {g_base.data(), n, n};
    g_list.full = {g_full.data(), m, m};
}

void reset() {
    g_log.clear();
    for (int32_t i = 0; i < kRowCount; ++i) g_rows[i] = {i, 0};
    g_order.clear();
    g_base.clear();
    g_full.clear();
    g_tables_null = false;
    g_range = nullptr;
    g_assigns.clear();
    g_funcs.clear();
    g_grouped_sids.clear();
    g_pair_results.clear();
    g_pair_default = 0;
    g_group_ok = 0;
    g_group_chk = 1;
    g_row_missing.clear();
    g_line_fails.clear();
    g_bullet_null = false;
    std::memset(&g_list, 0, sizeof(g_list));
    g_unit.tag = 1;
    std::memset(&g_tables, 0, sizeof(g_tables));
    g_tables.statCount = kRowCount;
}

void entry(std::vector<WideEntry>& v, uint32_t sid, uint32_t layer, int32_t value) {
    v.push_back({make_key(sid, layer), value, 0});
}

/* ── The call under test ─────────────────────────────────────────────── */

using RenderFn = void (*)(uint8_t, char*, int32_t, void*, void*, int32_t, int32_t*, const void*,
                          void*, uint8_t);

struct Call {
    uint8_t  dc = 3;
    int32_t  cap = static_cast<int32_t>(kTextBytes);
    bool     lineMode = false;
    int32_t  emitted = 0;
    bool     bullet = false;
    bool     useProps = false;     /* pass the property array */
    uint64_t propCount = 0;
    uint8_t  present = 0;
    bool     nullOut = false;
    bool     nullUnit = false;
    bool     nullList = false;
    bool     nullText = false;
    bool     nullEmitted = false;
    bool     negativeSpan = false;
    std::vector<FakeProp> props;
    char     text[kTextBytes] = {};
    FakeOut  out{};

    void run(RenderFn fn) {
        std::memset(&out, 0xEE, sizeof(out));
        out.rec.count = propCount;
        out.rec.present = present;
        g_text = nullText ? nullptr : text;
        sync_list();
        if (negativeSpan) g_list.base.count = -3;
        g_log.clear();
        fn(dc, g_text, cap, nullUnit ? nullptr : &g_unit, nullList ? nullptr : &g_list,
           lineMode ? 1 : 0, nullEmitted ? nullptr : &emitted,
           useProps ? static_cast<const void*>(props.data()) : nullptr,
           nullOut ? nullptr : static_cast<void*>(&out.rec), bullet ? 1 : 0);
    }
};

using Log = std::vector<std::string>;

bool log_is(const Log& want, const char* what) {
    ++cr_test::g_tests_run;
    if (g_log == want) return true;
    ++cr_test::g_tests_failed;
    std::fprintf(stderr, "FAIL %s: event log differs\n  want:\n", what);
    for (const auto& s : want) std::fprintf(stderr, "    %s\n", s.c_str());
    std::fprintf(stderr, "  got:\n");
    for (const auto& s : g_log) std::fprintf(stderr, "    %s\n", s.c_str());
    return false;
}

bool text_is(const Call& c, const char* want, const char* what) {
    ++cr_test::g_tests_run;
    if (std::strcmp(c.text, want) == 0) return true;
    ++cr_test::g_tests_failed;
    std::fprintf(stderr, "FAIL %s: text \"%s\", want \"%s\"\n", what, c.text, want);
    return false;
}

/* The tail every successful run opens with. */
Log opening(const char* collect, bool bullet = false) {
    Log l{"tables:3", collect, "lookup:newline", "lookup:KeyComma", "lookup:space"};
    if (bullet) l.emplace_back("lookup:ChroniclePropertyGroupListBullet");
    return l;
}

const char* kCollectPlain = "collect:U,L,null,count=0,present=0";

void cat(Log& l, std::initializer_list<const char*> more) {
    for (const char* s : more) l.emplace_back(s);
}

/* Order list and span helpers. */
void order(std::initializer_list<int16_t> ids) {
    g_order.assign(ids.begin(), ids.end());
    g_tables.order = g_order.data();
    g_tables.orderCount = g_order.size();
}

ol_cr_export_table_t* g_exports = nullptr;
RenderFn render() {
    return reinterpret_cast<RenderFn>(ol_cr_export_table_find_by_ordinal(g_exports, 1341));
}

/* ── Vectors ─────────────────────────────────────────────────────────── */

void test_plain_path() {
    /* P1: no property records; a plain stat is scaled, group-checked and formatted. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call c;
    c.run(render());
    Log want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,4", "append:T,512,L7=101"});
    log_is(want, "P1");
    text_is(c, "L7=101", "P1");
    CR_CHECK_EQ(c.emitted, 1);
    CR_CHECK_EQ(c.out.rec.present, 0);
    CR_CHECK_EQ(c.out.rec.count, 0u);

    /* P2: a later line in inline mode is joined by comma and space. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call c2;
    c2.emitted = 1;
    std::strcpy(c2.text, "x");
    c2.run(render());
    text_is(c2, "x, L7=101", "P2");
    want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,4", "append:T,512,,", "append:T,512, ", "append:T,512,L7=101"});
    log_is(want, "P2");

    /* P3: line mode appends the newline token to the line first, never a comma. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call c3;
    c3.lineMode = true;
    c3.emitted = 1;
    c3.run(render());
    text_is(c3, "L7=101<n>", "P3");
    want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,4", "append:line,256,<n>", "append:T,512,L7=101<n>"});
    log_is(want, "P3");

    /* P4: the bullet comes before the text; it is looked up only when asked for. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call c4;
    c4.lineMode = true;
    c4.bullet = true;
    c4.run(render());
    text_is(c4, "* L7=101<n>", "P4");
    want = opening(kCollectPlain, true);
    cat(want, {"grouped:R,7,T,512,1", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,4", "append:line,256,<n>", "append:T,512,* ",
               "append:T,512,L7=101<n>"});
    log_is(want, "P4");

    /* P5: inline order is comma, space, bullet, text; a missing bullet string is empty. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_bullet_null = true;
    Call c5;
    c5.bullet = true;
    c5.emitted = 1;
    c5.run(render());
    text_is(c5, ", L7=101", "P5");

    /* P6: the capacity argument reaches every text append and bounds the text. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call c6;
    c6.cap = 5;
    c6.run(render());
    text_is(c6, "L7=1", "P6");
    ++cr_test::g_tests_run;
    if (g_log.back() != "append:T,5,L7=101") {
        ++cr_test::g_tests_failed;
        std::fprintf(stderr, "FAIL P6: capacity not passed to the append\n");
    }

    /* P7: the data selector byte reaches every table and row lookup. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call c7;
    c7.dc = 0xC8;
    c7.run(render());
    ++cr_test::g_tests_run;
    if (g_log.size() < 7 || g_log[0] != "tables:200" || g_log[6] != "row:200,7") {
        ++cr_test::g_tests_failed;
        std::fprintf(stderr, "FAIL P7: data selector not forwarded\n");
    }
}

void test_property_matching() {
    /* M1: records passed but the optional flag clear, or flag set but no array: plain. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    FakeProp rec{5, 9, 10, 0};
    Call a;
    a.useProps = true;
    a.props = {rec};
    a.propCount = 1;
    a.present = 0;
    a.run(render());
    Log want = opening("collect:U,L,P,count=1,present=0");
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,4", "append:T,512,L7=101"});
    log_is(want, "M1a");
    CR_CHECK_EQ(a.out.rec.present, 0);
    Call b;
    b.present = 1;
    b.propCount = 1;
    b.run(render());
    want = opening("collect:U,L,null,count=1,present=1");
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,4", "append:T,512,L7=101"});
    log_is(want, "M1b");
    CR_CHECK_EQ(b.out.rec.present, 0);

    /* M2: records enabled with a zero count: nothing matches, but the grouped hook still runs. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    Call z;
    z.useProps = true;
    z.props = {rec};
    z.present = 1;
    z.propCount = 0;
    z.run(render());
    want = opening("collect:U,L,P,count=0,present=1");
    cat(want, {"grouped:R,7,T,512,0"});
    log_is(want, "M2");
    CR_CHECK_EQ(z.emitted, 0);

    /* M3: kind 5 matches the layer exactly and carries the record's range. */
    reset();
    order({7});
    entry(g_base, 7, 3, 100);
    g_assigns = {{10, 7}};
    g_funcs[10] = 5;
    g_pair_default = 1;
    Call k5;
    k5.dc = 0xC8;
    k5.useProps = true;
    k5.props = {FakeProp{5, 9, 10, 3}};
    k5.propCount = 1;
    k5.present = 1;
    k5.run(render());
    want = {"tables:200", "collect:U,L,P,count=1,present=1", "lookup:newline", "lookup:KeyComma",
            "lookup:space", "assigns:200,10,7", "func:200,10", "grouped:R,7,T,512,0",
            "pair:U,L,7,3,5,9,5", "append:T,512,P(7,3,5,9)"};
    log_is(want, "M3");
    text_is(k5, "P(7,3,5,9)", "M3");
    CR_CHECK_EQ(k5.emitted, 1);

    /* M4: kind 5 with a different layer is skipped; nothing is found. */
    k5.props = {FakeProp{5, 9, 10, 4}};
    k5.emitted = 0;
    k5.text[0] = 0;
    k5.run(render());
    want = {"tables:200", "collect:U,L,P,count=1,present=1", "lookup:newline", "lookup:KeyComma",
            "lookup:space", "assigns:200,10,7", "func:200,10", "grouped:R,7,T,512,0"};
    log_is(want, "M4");

    /* M5: kind 6 compares the layer shifted right by the table's low five shift bits. */
    reset();
    order({7});
    entry(g_base, 7, 0x1230, 100);
    g_tables.layerShiftWord = 0x24; /* low five bits: 4 */
    g_assigns = {{10, 7}};
    g_funcs[10] = 6;
    Call k6;
    k6.useProps = true;
    k6.props = {FakeProp{5, 0, 10, 0x123}};
    k6.propCount = 1;
    k6.present = 1;
    g_pair_default = 1;
    k6.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "pair:U,L,7,4656,5,0,6",
               "append:T,512,P(7,4656,5,0)"});
    log_is(want, "M5");

    /* M6: kind 6 with a nonzero upper bound carries no range: the plain path runs, kind 6. */
    k6.props = {FakeProp{5, 9, 10, 0x123}};
    k6.emitted = 0;
    k6.text[0] = 0;
    k6.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "row:3,7",
               "scale:U,7,100,row7,0", "group:U,L,7,101,row7", "line:U,row7,101,4656,0,6",
               "append:T,512,L7=101"});
    log_is(want, "M6");

    /* M7: kind 6 shifts a layer with the top bit set arithmetically. */
    reset();
    order({7});
    entry(g_base, 7, 0xFFFFFF00u, 100);
    g_tables.layerShiftWord = 8;
    g_assigns = {{10, 7}};
    g_funcs[10] = 6;
    g_pair_default = 1;
    Call k6n;
    k6n.useProps = true;
    k6n.props = {FakeProp{5, 0, 10, -1}};
    k6n.propCount = 1;
    k6n.present = 1;
    k6n.run(render());
    ++cr_test::g_tests_run;
    if (k6n.emitted != 1) {
        ++cr_test::g_tests_failed;
        std::fprintf(stderr, "FAIL M7: top-bit layer did not match the shifted record\n");
    }

    /* M8: kinds 2 to 4 carry no range; kinds 0, 1 and 7 and above take the record's range. */
    for (int32_t kind : {2, 3, 4}) {
        reset();
        order({7});
        entry(g_base, 7, 0, 100);
        g_assigns = {{10, 7}};
        g_funcs[10] = kind;
        Call k;
        k.useProps = true;
        k.props = {FakeProp{5, 9, 10, 0}};
        k.propCount = 1;
        k.present = 1;
        k.run(render());
        char want_line[64];
        std::snprintf(want_line, sizeof(want_line), "line:U,row7,101,0,0,%d", kind);
        ++cr_test::g_tests_run;
        bool ok = !g_log.empty();
        bool sawPair = false, sawLine = false;
        for (const auto& s : g_log) {
            sawPair = sawPair || s.rfind("pair:", 0) == 0;
            sawLine = sawLine || s == want_line;
        }
        if (!ok || sawPair || !sawLine) {
            ++cr_test::g_tests_failed;
            std::fprintf(stderr, "FAIL M8 kind %d: expected plain path with this kind\n", kind);
        }
    }
    for (int32_t kind : {0, 7, 9}) {
        reset();
        order({7});
        entry(g_base, 7, 0, 100);
        g_assigns = {{10, 7}};
        g_funcs[10] = kind;
        g_pair_default = 1;
        Call k;
        k.useProps = true;
        k.props = {FakeProp{5, 9, 10, 0}};
        k.propCount = 1;
        k.present = 1;
        k.run(render());
        char want_pair[64];
        std::snprintf(want_pair, sizeof(want_pair), "pair:U,L,7,0,5,9,%d", kind);
        bool sawPair = false;
        for (const auto& s : g_log) sawPair = sawPair || s == want_pair;
        CR_CHECK(sawPair);
        text_is(k, "P(7,0,5,9)", "M8 range kinds");
    }
    /* Equal range ends: no pair attempt, the plain path with that kind. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_assigns = {{10, 7}};
    g_funcs[10] = 7;
    g_pair_default = 1;
    Call eq;
    eq.useProps = true;
    eq.props = {FakeProp{3, 3, 10, 0}};
    eq.propCount = 1;
    eq.present = 1;
    eq.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "row:3,7",
               "scale:U,7,100,row7,0", "group:U,L,7,101,row7", "line:U,row7,101,0,0,7",
               "append:T,512,L7=101"});
    log_is(want, "M8 equal ends");

    /* M9: kind 1 retries the pair with the stat's own value on both ends. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_assigns = {{10, 7}};
    g_funcs[10] = 1;
    g_pair_results = {0, 1};
    Call k1;
    k1.useProps = true;
    k1.props = {FakeProp{5, 9, 10, 0}};
    k1.propCount = 1;
    k1.present = 1;
    k1.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "pair:U,L,7,0,5,9,1",
               "pair:U,L,7,0,100,100,1", "append:T,512,P(7,0,100,100)"});
    log_is(want, "M9a");

    /* Equal ends: only the retry is tried; when it fails the plain path runs with kind 1. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_assigns = {{10, 7}};
    g_funcs[10] = 1;
    Call k1b;
    k1b.useProps = true;
    k1b.props = {FakeProp{4, 4, 10, 0}};
    k1b.propCount = 1;
    k1b.present = 1;
    k1b.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "pair:U,L,7,0,100,100,1",
               "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,0,1", "append:T,512,L7=101"});
    log_is(want, "M9b");

    /* Unequal ends and both attempts fail: the entry is dropped before any row lookup. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_assigns = {{10, 7}};
    g_funcs[10] = 1;
    Call k1c;
    k1c.useProps = true;
    k1c.props = {FakeProp{5, 9, 10, 0}};
    k1c.propCount = 1;
    k1c.present = 1;
    k1c.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "pair:U,L,7,0,5,9,1",
               "pair:U,L,7,0,100,100,1"});
    log_is(want, "M9c");
    CR_CHECK_EQ(k1c.emitted, 0);

    /* A successful first attempt is not retried. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_assigns = {{10, 7}};
    g_funcs[10] = 1;
    g_pair_default = 1;
    Call k1d;
    k1d.useProps = true;
    k1d.props = {FakeProp{5, 9, 10, 0}};
    k1d.propCount = 1;
    k1d.present = 1;
    k1d.run(render());
    want = opening("collect:U,L,P,count=1,present=1");
    cat(want, {"assigns:3,10,7", "func:3,10", "grouped:R,7,T,512,0", "pair:U,L,7,0,5,9,1",
               "append:T,512,P(7,0,5,9)"});
    log_is(want, "M9d");

    /* M10: record filters: oversized ids, non-assigning ids and negative kinds are passed over,
     * and the first record that matches ends the scan. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_assigns = {{20, 7}, {30, 7}, {40, 7}};
    g_funcs[20] = -1;
    g_funcs[30] = 5;   /* wrong layer */
    g_funcs[40] = 2;
    Call f;
    f.useProps = true;
    f.props = {FakeProp{1, 1, 0x8000, 0}, FakeProp{1, 1, 11, 0}, FakeProp{1, 1, 20, 0},
               FakeProp{1, 1, 30, 9}, FakeProp{1, 1, 40, 0}, FakeProp{1, 1, 50, 0}};
    f.propCount = 6;
    f.present = 1;
    f.run(render());
    want = opening("collect:U,L,P,count=6,present=1");
    cat(want, {"assigns:3,11,7", "assigns:3,20,7", "func:3,20", "assigns:3,30,7", "func:3,30",
               "assigns:3,40,7", "func:3,40", "grouped:R,7,T,512,0", "row:3,7",
               "scale:U,7,100,row7,0", "group:U,L,7,101,row7", "line:U,row7,101,0,0,2",
               "append:T,512,L7=101"});
    log_is(want, "M10");
}

void test_fallback_and_hooks() {
    /* F1: the grouped-range hook short-circuits the entry; the next entry still renders. */
    reset();
    order({7, 8});
    entry(g_base, 7, 0, 100);
    entry(g_base, 8, 0, 50);
    g_grouped_sids = {7};
    Call c;
    c.run(render());
    Log want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "grouped:R,8,T,512,0", "row:3,8", "scale:U,8,50,row8,0",
               "group:U,L,8,51,row8", "line:U,row8,51,0,0,4", "append:T,512,L8=51"});
    log_is(want, "F1");
    CR_CHECK_EQ(c.emitted, 1);

    /* F2: the group check decides the flag and can defer the line to a later member. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_group_ok = 1;
    g_group_chk = 0;
    Call d;
    d.run(render());
    want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7"});
    log_is(want, "F2a");
    CR_CHECK_EQ(d.emitted, 0);
    g_group_chk = 1;
    d.run(render());
    want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,100,row7,0", "group:U,L,7,101,row7",
               "line:U,row7,101,0,1,4", "append:T,512,L7=101"});
    log_is(want, "F2b");
    g_group_ok = 0;
    g_group_chk = 0;   /* ignored when the check reports no group */
    d.text[0] = 0;
    d.emitted = 0;
    d.run(render());
    text_is(d, "L7=101", "F2c");

    /* F3: a missing cost row or a failed line drops the entry without touching the output. */
    reset();
    order({7});
    entry(g_base, 7, 0, 100);
    g_row_missing = {7};
    Call e;
    e.run(render());
    want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7"});
    log_is(want, "F3a");
    g_row_missing.clear();
    g_line_fails = {7};
    e.run(render());
    CR_CHECK_EQ(e.emitted, 0);
    text_is(e, "", "F3b");

    /* F4: stats 23 and 24 fold into 21 and 22 when the primary is present. */
    reset();
    order({24, 23});
    entry(g_base, 21, 0, 1);
    entry(g_base, 22, 0, 2);
    entry(g_base, 23, 0, 8);
    entry(g_base, 24, 0, 9);
    Call f;
    f.run(render());
    want = opening(kCollectPlain);
    cat(want, {"grouped:R,24,T,512,0", "row:3,24", "scale:U,24,9,row24,0",
               "group:U,L,24,10,row24", "line:U,row24,10,0,0,4", "row:3,22",
               "grouped:R,23,T,512,0", "row:3,23", "scale:U,23,8,row23,0",
               "group:U,L,23,9,row23", "line:U,row23,9,0,0,4", "row:3,21"});
    log_is(want, "F4a");
    CR_CHECK_EQ(f.emitted, 0);
    text_is(f, "", "F4a");
    /* When the primary figures are zero, both lines are drawn. */
    g_base.clear();
    entry(g_base, 22, 0, 0);
    entry(g_base, 23, 0, 8);
    entry(g_base, 24, 0, 9);
    f.run(render());
    text_is(f, "L24=10, L23=9", "F4b");
    /* 24 folds only into 22, and 23 only into 21. */
    g_base.clear();
    entry(g_base, 21, 0, 4);
    entry(g_base, 23, 0, 8);
    entry(g_base, 24, 0, 9);
    f.text[0] = 0;
    f.emitted = 0;
    f.run(render());
    text_is(f, "L24=10", "F4c");
}

void test_wide_entries() {
    /* W1: a run of one stat over several layers; zero values skipped; full 32-bit values. */
    reset();
    order({7});
    entry(g_base, 6, 9, 1);
    entry(g_base, 7, 0, 0x7ffffffe);
    entry(g_base, 7, 2, 0);
    entry(g_base, 7, 0x80000001u, INT32_MIN);
    entry(g_base, 7, 0xffffffffu, -3);
    entry(g_base, 8, 0, 5);
    Call c;
    c.run(render());
    text_is(c, "L7=2147483647, L7=-2147483647, L7=-2", "W1");
    Log want = opening(kCollectPlain);
    cat(want, {"grouped:R,7,T,512,0", "row:3,7", "scale:U,7,2147483646,row7,0",
               "group:U,L,7,2147483647,row7", "line:U,row7,2147483647,0,0,4",
               "append:T,512,L7=2147483647", "grouped:R,7,T,512,0", "row:3,7",
               "scale:U,7,-2147483648,row7,0", "group:U,L,7,-2147483647,row7",
               "line:U,row7,-2147483647,2147483649,0,4", "append:T,512,,", "append:T,512, ",
               "append:T,512,L7=-2147483647", "grouped:R,7,T,512,0", "row:3,7",
               "scale:U,7,-3,row7,0", "group:U,L,7,-2,row7", "line:U,row7,-2,4294967295,0,4",
               "append:T,512,,", "append:T,512, ", "append:T,512,L7=-2"});
    log_is(want, "W1 log");

    /* W2: ordering walks the order list; ids that are negative, or at or past the row count,
     * are skipped without any call. */
    reset();
    order({-1, -32768, 300, 301, 299, 7});
    entry(g_base, 7, 0, 10);
    entry(g_base, 299, 0, 20);
    entry(g_base, 300, 0, 30);
    Call d;
    d.run(render());
    text_is(d, "L299=21, L7=11", "W2");
    ++cr_test::g_tests_run;
    int groupedCalls = 0;
    for (const auto& s : g_log) groupedCalls += s.rfind("grouped:", 0) == 0;
    if (groupedCalls != 2) {
        ++cr_test::g_tests_failed;
        std::fprintf(stderr, "FAIL W2: %d grouped calls\n", groupedCalls);
    }

    /* W3: the extended flag selects the second vector; otherwise the first. */
    reset();
    order({7});
    entry(g_base, 7, 0, 11);
    entry(g_full, 7, 0, 22);
    Call e;
    e.run(render());
    text_is(e, "L7=12", "W3 plain");
    g_list.flags = kFlagExtended;
    Call e2;
    e2.run(render());
    text_is(e2, "L7=23", "W3 extended");

    /* W4: empty and negative-count spans find nothing and never read the data pointer. */
    reset();
    order({7});
    Call f;
    f.run(render());
    CR_CHECK_EQ(f.emitted, 0);
    entry(g_base, 7, 0, 10);
    Call f2;
    f2.negativeSpan = true;
    f2.run(render());
    CR_CHECK_EQ(f2.emitted, 0);
    text_is(f2, "", "W4");

    /* W5: a stat missing from a large span is not confused with a neighbour; a stat whose
     * first match lies in the middle is found by the search. */
    reset();
    order({33, 40});
    for (uint32_t s = 1; s <= 39; ++s) entry(g_base, s, 0, 100 + static_cast<int32_t>(s));
    entry(g_base, 33, 7, 5);
    std::sort(g_base.begin(), g_base.end(),
              [](const WideEntry& a, const WideEntry& b) { return a.key < b.key; });
    Call h;
    h.run(render());
    text_is(h, "L33=134, L33=6", "W5");

    /* W6: no order entries: the renderer returns after setting up its tokens. */
    reset();
    g_tables.orderCount = 0;
    entry(g_base, 7, 0, 10);
    Call i;
    i.run(render());
    log_is(opening(kCollectPlain), "W6");
}

void test_guards() {
    /* G1: the out struct's present byte is cleared on every path that reaches the function,
     * and neighbouring bytes keep their values. */
    struct Case { const char* name; void (*tweak)(Call&); };
    static const Case cases[] = {
        {"null unit", [](Call& c) { c.nullUnit = true; }},
        {"null list", [](Call& c) { c.nullList = true; }},
        {"null text", [](Call& c) { c.nullText = true; }},
        {"null emitted", [](Call& c) { c.nullEmitted = true; }},
        {"zero capacity", [](Call& c) { c.cap = 0; }},
        {"negative capacity", [](Call& c) { c.cap = -4; }},
    };
    for (const Case& k : cases) {
        reset();
        order({7});
        entry(g_base, 7, 0, 10);
        Call c;
        c.present = 1;
        c.propCount = 2;
        k.tweak(c);
        c.run(render());
        ++cr_test::g_tests_run;
        bool ok = c.out.rec.present == 0 && c.out.rec.count == 2 && c.emitted == 0 && c.text[0] == 0;
        for (uint8_t byte : c.out.head) ok = ok && byte == 0xEE;
        for (uint8_t byte : c.out.rec.tail) ok = ok && byte == 0xEE;
        for (uint8_t byte : c.out.after) ok = ok && byte == 0xEE;
        if (!ok || !g_log.empty()) {
            ++cr_test::g_tests_failed;
            std::fprintf(stderr, "FAIL G1 %s: out not cleared cleanly, or callees ran\n", k.name);
            for (const auto& s : g_log) std::fprintf(stderr, "    %s\n", s.c_str());
        }
    }

    /* G2: no data tables: only the table lookup happens; present is cleared. */
    reset();
    order({7});
    entry(g_base, 7, 0, 10);
    g_tables_null = true;
    Call t;
    t.present = 1;
    t.run(render());
    log_is({"tables:3"}, "G2");
    CR_CHECK_EQ(t.out.rec.present, 0);

    /* G3: a null out pointer renders nothing. */
    reset();
    order({7});
    entry(g_base, 7, 0, 10);
    Call n;
    n.nullOut = true;
    n.run(render());
    CR_CHECK(g_log.empty());
    CR_CHECK_EQ(n.emitted, 0);

    /* G4: a binding the renderer needs is missing: nothing is drawn and no callee runs, but
     * a set present byte is still cleared and the count is left alone. Each name below is
     * left out in turn: a function, a field, a constant, and the layout bindings. */
    static const char* const kOmitted[] = {
        "game.fn.ItemPropertyRangeCollect", "game.fn.FormatStatLine", "game.fn.get_data_tables",
        "game.field.StatPropertyRecord.max", "game.field.data_tables.layer_shift_word",
        "game.const.StatPropertyRecordSize", "game.const.StatListFlagExtended",
        "game.fn.default_allocator", "game.field.StatList.fullStats", "game.field.Unit.statList",
    };
    for (const char* omitted : kOmitted) {
        g_omit = omitted;
        ol::cr::Bindings partial;
        setup_bindings(partial);
        g_omit = nullptr;
        ol::cr::ExportTable table;
        ol_cr_register_widestats(table.get(), partial.get());
        auto fn = reinterpret_cast<RenderFn>(
            ol_cr_export_table_find_by_ordinal(table.get(), 1341));
        reset();
        order({7});
        entry(g_base, 7, 0, 10);
        Call m;
        m.present = 1;
        m.propCount = 2;
        m.run(fn);
        ++cr_test::g_tests_run;
        const bool ok = g_log.empty() && m.emitted == 0 && m.text[0] == 0 &&
                        m.out.rec.present == 0 && m.out.rec.count == 2;
        if (!ok) {
            ++cr_test::g_tests_failed;
            std::fprintf(stderr, "FAIL G4 without %s: drew, called a callee, or left present set\n",
                         omitted);
            for (const auto& l : g_log) std::fprintf(stderr, "    %s\n", l.c_str());
        }
    }

    /* An oversized range-table constant is refused as well. */
    {
        ol::cr::Bindings big;
        setup_bindings(big, 4096);
        ol::cr::ExportTable table2;
        ol_cr_register_widestats(table2.get(), big.get());
        auto fn2 = reinterpret_cast<RenderFn>(
            ol_cr_export_table_find_by_ordinal(table2.get(), 1341));
        reset();
        order({7});
        entry(g_base, 7, 0, 10);
        Call m2;
        m2.present = 1;
        m2.run(fn2);
        CR_CHECK(g_log.empty());
        CR_CHECK_EQ(m2.out.rec.present, 0);
    }
}

} // namespace

int main() {
    ol::cr::Bindings bindings;
    ol::cr::ExportTable exports;
    setup_bindings(bindings);
    ol_cr_register_widestats(exports.get(), bindings.get());
    g_exports = exports.get();

    test_plain_path();
    test_property_matching();
    test_fallback_and_hooks();
    test_wide_entries();
    test_guards();

    std::fprintf(stderr, "Render tests: %d assertions, %d failed\n", cr_test::g_tests_run,
                 cr_test::g_tests_failed);
    return cr_test::g_tests_failed ? 1 : 0;
}
