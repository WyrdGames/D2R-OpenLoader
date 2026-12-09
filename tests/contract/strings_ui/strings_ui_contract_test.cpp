/* SPDX-License-Identifier: MIT
 * Contract tests for the client v1.1 strings UI service (ol_strings_ui_api).
 *
 * Gap IDs: TT-01, TT-02, TT-03, TT-04, TT-05, TT-08, TT-11, TT-12, UI-02,
 * UI-12, UI-13, DT-06, WU-09, IT-16, IT-17, IT-24. Also: graceful
 * degradation when unbound, hook chaining (priority, HANDLED, CONSUME),
 * text-sink and copy-out rules, structSize truncation of every output
 * struct and array stride, re-entrant callbacks, plugin unload.
 *
 * The host is the fakegame strings_ui site (tests/fakegame/sites/strings_ui):
 * its backend half plays the game's decision points through the core hooks.
 * Every check uses CHECK (always active), so -O2 -DNDEBUG runs all of them.
 */
#include <openloader/strings_ui/register.h>
#include <openloader/strings_ui/strings_ui_service.h>

#include "strings_ui_site.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if defined(OL_STRINGS_UI_HAVE_BRIDGE)
#include <openloader/gamedata/v1/register.h>
#include <openloader/gamedata/v1/data_service.h>
#include <openloader/units/register.h>
#include <openloader/units/unit_service.h>
#endif

using namespace openloader::strings_ui;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool cond, const char* what, const char* file, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failed;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, what);
    }
}
#define CHECK(cond) check((cond), #cond, __FILE__, __LINE__)

constexpr ol_plugin kPluginA{0xA1};
constexpr ol_plugin kPluginB{0xB2};
constexpr ol_plugin kPluginC{0xC3};

/* ---- test resolvers: handle = (type + 1) << 32 | id; 0xDEAD is stale ---- */

constexpr uint64_t kStale = 0xDEADull;

ol_unit H(uint32_t type, uint32_t id) { return ol_unit{(static_cast<uint64_t>(type) + 1u) << 32 | id}; }

bool TestUnitToRef(void*, ol_unit unit, ol_unit_ref* out) noexcept {
    if (unit.value == kStale || (unit.value >> 32) == 0) return false;
    *out = ol_unit_ref{static_cast<uint32_t>((unit.value >> 32) - 1u), static_cast<uint32_t>(unit.value & 0xFFFFFFFFu)};
    return true;
}
ol_unit TestRefToUnit(void*, ol_unit_ref ref) noexcept { return H(ref.type, ref.id); }
bool TestTableName(void*, ol_table table, char* buffer, size_t capacity) noexcept {
    const char* name = table.value == 7 ? "weapons" : table.value == 8 ? "skills" : nullptr;
    if (name == nullptr || std::strlen(name) >= capacity) return false;
    std::memcpy(buffer, name, std::strlen(name) + 1);
    return true;
}

Resolvers TestResolvers() {
    Resolvers r;
    r.unitToRef = TestUnitToRef;
    r.refToUnit = TestRefToUnit;
    r.tableName = TestTableName;
    return r;
}

/* ---- event and log capture ----------------------------------------------- */

struct Capture {
    std::vector<ol_event_tooltip> events;
    std::vector<std::string> logs;
};

void CaptureEvent(const ol_event* ev, void* ctx) noexcept {
    auto* c = static_cast<Capture*>(ctx);
    if (ev->eventId == OL_EVENT_TOOLTIP_SHOWN || ev->eventId == OL_EVENT_TOOLTIP_HIDDEN) {
        ol_event_tooltip t{};
        std::memcpy(&t, ev, sizeof(t));
        c->events.push_back(t);
    }
}
void CaptureLog(ol_plugin, const char* line, void* ctx) noexcept { static_cast<Capture*>(ctx)->logs.push_back(line); }

/* One service per test, current for the table's C entries, bound to the
 * fakegame backend unless told otherwise. */
struct Fixture {
    StringsUiService svc;
    Capture cap;
    const ol_strings_ui_api* t;
    explicit Fixture(bool bind = true) : t(svc.Table()) {
        ol_fakegame_strings_ui_reset();
        SetCurrentService(&svc);
        svc.SetResolvers(TestResolvers());
        svc.SetEventSink(CaptureEvent, &cap);
        svc.SetLogSink(CaptureLog, &cap);
        if (bind) CHECK(svc.SetBackend(&ol_fakegame_strings_ui_backend, nullptr));
    }
    ~Fixture() {
        SetCurrentService(nullptr);
        ol_fakegame_strings_ui_reset();
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;
};

std::string LineText(uint32_t i) { return ol_fakegame_strings_ui_line_text(i); }

ol_tooltip_line LineInfo(const ol_tooltip_editor* ed, uint32_t i) {
    ol_tooltip_line l{};
    l.structSize = sizeof(l);
    ed->getLine(ed->context, i, &l, nullptr);
    return l;
}

/* ---- plugin callbacks (all noexcept: they sit in OL_NOEXCEPT_TYPE slots) -- */

uint32_t OL_CALL FmtBracket(const ol_stat_format_query* q, const ol_uix_text_sink* text, void* ud) noexcept {
    auto* calls = static_cast<std::vector<ol_stat_format_query>*>(ud);
    if (calls != nullptr) calls->push_back(*q);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "[%u:%d]", q->statId, q->value);
    text->append(text->context, buf, OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}
uint32_t OL_CALL FmtPassAfterWriting(const ol_stat_format_query*, const ol_uix_text_sink* text, void*) noexcept {
    text->append(text->context, "garbage", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}
uint32_t OL_CALL FmtConsume(const ol_stat_format_query*, const ol_uix_text_sink* text, void*) noexcept {
    text->append(text->context, "eaten", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_CONSUME;
}

/* ===================================================================== */

void test_table_layout() {
    Fixture f(false);
    CHECK(f.t->structSize == OL_STRINGS_UI_API_V1_SIZE);
    CHECK(f.t->version == OL_STRINGS_UI_VERSION);
    const auto* slots = reinterpret_cast<const unsigned char*>(f.t) + offsetof(ol_strings_ui_api, registerStatFormatter);
    const size_t n = (OL_STRINGS_UI_API_V1_SIZE - offsetof(ol_strings_ui_api, registerStatFormatter)) / sizeof(void*);
    CHECK(n == 25u);
    for (size_t i = 0; i < n; ++i) {
        void* p = nullptr;
        std::memcpy(&p, slots + i * sizeof(void*), sizeof(p));
        CHECK(p != nullptr);
    }
    CHECK(f.svc.CoreHooks()->structSize == OL_STRINGS_UI_CORE_HOOKS_V1_SIZE);
    CHECK(OL_STRUCT_HAS_FIELD(f.t, ol_strings_ui_api, getItemCollection));
}

void test_unbound_degrades() {
    Fixture f(false);
    CHECK(!f.svc.Bound());
    ol_text_hook h{};
    /* Registrations work unbound; they reach the host once it binds. */
    CHECK(f.t->registerStatFormatter(kPluginA, 1, FmtBracket, nullptr, &h) == OL_OK);
    CHECK(h.value != 0);
    CHECK(f.t->setRangeVote(kPluginA, OL_RANGE_VOTE_SHOW) == OL_OK);
    int32_t shown = -1;
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_ERR_UNSUPPORTED);
    TextSink sink;
    CHECK(f.t->formatStatLine(kPluginA, 0, 0, 5, ol_unit{0}, sink.Sink()) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->formatItemProperties(kPluginA, H(4, 41), sink.Sink()) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->formatItemDescription(kPluginA, H(4, 41), sink.Sink()) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->formatSkillDescription(kPluginA, 36, H(0, 1), sink.Sink()) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->setWidgetLongText(kPluginA, ol_widget{5}, "x", 1) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->setWidgetLongTooltip(kPluginA, ol_widget{5}, "x", 1) == OL_ERR_UNSUPPORTED);
    ol_rect r{};
    CHECK(f.t->getTooltipBounds(kPluginA, 0, &r) == OL_ERR_UNSUPPORTED);
    char buf[64];
    size_t len = 0;
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), buf, sizeof(buf), &len) == OL_ERR_UNSUPPORTED);
    ol_skill_icon icon{};
    icon.structSize = sizeof(icon);
    CHECK(f.t->getSkillIcon(kPluginA, 36, &icon) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{7}, 0, OL_ASSET_ICON, buf, sizeof(buf), &len) == OL_ERR_UNSUPPORTED);
    ol_skill_level lv{};
    lv.structSize = sizeof(lv);
    CHECK(f.t->getSkillLevel(kPluginA, H(0, 1), 36, &lv) == OL_ERR_UNSUPPORTED);
    int64_t v = 0;
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 0, "EDmgMin", &v) == OL_ERR_UNSUPPORTED);
    uint32_t count = 0;
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), nullptr, 0, &count) == OL_ERR_UNSUPPORTED);
    int32_t allowed = 0;
    CHECK(f.t->canAffixRoll(kPluginA, H(4, 41), 100, &allowed) == OL_ERR_UNSUPPORTED);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_SELL, ol_unit{0}, &v) == OL_ERR_UNSUPPORTED);
    ol_item_collection col{};
    col.structSize = sizeof(col);
    CHECK(f.t->getItemCollection(kPluginA, H(4, 41), &col) == OL_ERR_UNSUPPORTED);
    /* getStringToSink needs neither backend nor localization: providers only. */
    CHECK(f.t->getStringToSink(kPluginA, 0, "NoSuchKey", nullptr, sink.Sink()) == OL_ERR_NOT_FOUND);

    /* Binding pushes what was registered before. */
    CHECK(ol_fakegame_strings_ui_bound() == 0);
    CHECK(f.svc.SetBackend(&ol_fakegame_strings_ui_backend, nullptr));
    CHECK(ol_fakegame_strings_ui_bound() == 1);
    CHECK(ol_fakegame_strings_ui_active_mask() == 0x1u);
    CHECK(ol_fakegame_strings_ui_range_vote() == OL_RANGE_VOTE_SHOW);
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 1);

    /* Unbinding: queries go back to UNSUPPORTED, hooks stay registered. */
    CHECK(f.svc.SetBackend(nullptr, nullptr));
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), buf, sizeof(buf), &len) == OL_ERR_UNSUPPORTED);
    CHECK(f.svc.HookCount() == 1u);

    /* No current service: every table entry answers UNAVAILABLE. */
    SetCurrentService(nullptr);
    CHECK(f.t->removeHook(kPluginA, h) == OL_ERR_UNAVAILABLE);
    CHECK(f.t->getStringToSink(kPluginA, 1, nullptr, nullptr, sink.Sink()) == OL_ERR_UNAVAILABLE);
    /* Core hooks with a null context pass. */
    CHECK(f.svc.CoreHooks()->statRange(ol_unit_ref{4, 41}, 0, 0, 1, 0, &allowed, &allowed, nullptr) == OL_DECIDE_PASS);
    SetCurrentService(&f.svc);
}

void test_backend_validation() {
    Fixture f(false);
    ol_strings_ui_backend be = ol_fakegame_strings_ui_backend;
    be.reserved = 1;
    CHECK(!f.svc.SetBackend(&be, nullptr));
    be = ol_fakegame_strings_ui_backend;
    be.structSize = 4;
    CHECK(!f.svc.SetBackend(&be, nullptr));
    CHECK(!f.svc.Bound());

    /* A backend whose structSize ends before getSkillIcon: later slots read
     * as NULL even though the struct holds pointers there. */
    be = ol_fakegame_strings_ui_backend;
    be.structSize = static_cast<uint32_t>(offsetof(ol_strings_ui_backend, getSkillIcon));
    CHECK(f.svc.SetBackend(&be, nullptr));
    char buf[128];
    size_t len = 0;
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), buf, sizeof(buf), &len) == OL_OK);
    ol_skill_icon icon{};
    icon.structSize = sizeof(icon);
    CHECK(f.t->getSkillIcon(kPluginA, 36, &icon) == OL_ERR_UNSUPPORTED);
    int64_t gold = 0;
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_BUY, ol_unit{0}, &gold) == OL_ERR_UNSUPPORTED);

    /* A failing bindCore leaves the service unbound. */
    be = ol_fakegame_strings_ui_backend;
    be.bindCore = [](const ol_strings_ui_core_hooks*, void*, void*) noexcept -> int32_t { return OL_ERR_INTERNAL; };
    CHECK(f.svc.SetBackend(nullptr, nullptr));
    CHECK(!f.svc.SetBackend(&be, nullptr));
    CHECK(!f.svc.Bound());
}

void test_tt01_stat_formatters() {
    Fixture f;
    const ol_tooltip_editor* ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(ed != nullptr);
    CHECK(LineText(1) == "+12 to Strength");
    CHECK(LineText(2) == "+100 Defense");

    std::vector<ol_stat_format_query> calls;
    ol_text_hook ha{};
    ol_text_hook hb{};
    CHECK(f.t->registerStatFormatter(kPluginA, 1, FmtBracket, &calls, &ha) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() & 0x1u);
    /* One override per stock id. */
    CHECK(f.t->registerStatFormatter(kPluginB, 1, FmtBracket, nullptr, &hb) == OL_ERR_CONFLICT);
    CHECK(f.t->registerStatFormatter(kPluginA, 1, FmtBracket, nullptr, &hb) == OL_ERR_CONFLICT);
    CHECK(f.t->registerStatFormatter(kPluginB, 0, FmtBracket, nullptr, &hb) == OL_ERR_INVALID_ARG);
    CHECK(f.t->registerStatFormatter(kPluginB, 2, nullptr, nullptr, &hb) == OL_ERR_INVALID_ARG);
    CHECK(f.t->registerStatFormatter(ol_plugin{0}, 2, FmtBracket, nullptr, &hb) == OL_ERR_INVALID_ARG);

    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(LineText(1) == "[0:12]");          /* desc 1: overridden */
    CHECK(LineText(2) == "+100 Defense");    /* desc 2: stock */
    CHECK(calls.size() == 1u);
    CHECK(calls[0].structSize == sizeof(ol_stat_format_query));
    CHECK(calls[0].descId == 1u && calls[0].statId == 0u && calls[0].value == 12);
    CHECK(calls[0].context == OL_STAT_CTX_ITEM_TOOLTIP);
    CHECK(calls[0].item.value == H(4, 41).value);

    /* A new plugin description id (>= OL_STAT_DESC_PLUGIN_FIRST) that the
     * data tables name. */
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_PLUGIN_DESC);
    CHECK(LineText(1) == "stat 500: 7");
    CHECK(f.t->registerStatFormatter(kPluginB, OL_FAKEGAME_PLUGIN_DESC_ID, FmtBracket, nullptr, &hb) == OL_OK);
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_PLUGIN_DESC);
    CHECK(LineText(1) == "[500:7]");

    /* Removing the override restores the stock wording. */
    CHECK(f.t->removeHook(kPluginA, ha) == OL_OK);
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(LineText(1) == "+12 to Strength");

    /* PASS discards what the formatter wrote; CONSUME counts as PASS + a log line. */
    CHECK(f.t->registerStatFormatter(kPluginA, 1, FmtPassAfterWriting, nullptr, &ha) == OL_OK);
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(LineText(1) == "+12 to Strength");
    CHECK(f.t->removeHook(kPluginA, ha) == OL_OK);
    CHECK(f.t->registerStatFormatter(kPluginA, 2, FmtConsume, nullptr, &ha) == OL_OK);
    const size_t logsBefore = f.cap.logs.size();
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(LineText(2) == "+100 Defense");
    CHECK(f.cap.logs.size() == logsBefore + 1u);
    (void)ed;
}

/* ---- TT-02 ---------------------------------------------------------------- */

struct SkillLog {
    std::vector<int> order;
    ol_skill_tooltip_query last{};
};

uint32_t OL_CALL SkillFirst(const ol_skill_tooltip_query* q, const ol_tooltip_editor* ed, void* ud) noexcept {
    auto* log = static_cast<SkillLog*>(ud);
    log->order.push_back(1);
    log->last = *q;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Final level: %u", q->finalLevel);
    ed->insertLine(ed->context, ed->count(ed->context), buf, nullptr);
    ed->setColor(ed->context, 0, 0xFF00FFu);
    return OL_DECIDE_PASS;
}
uint32_t OL_CALL SkillSecondHandles(const ol_skill_tooltip_query*, const ol_tooltip_editor* ed, void* ud) noexcept {
    static_cast<SkillLog*>(ud)->order.push_back(2);
    ed->setText(ed->context, 1, "Fire Damage: 24-48");
    return OL_DECIDE_HANDLED;
}
uint32_t OL_CALL SkillNeverRuns(const ol_skill_tooltip_query*, const ol_tooltip_editor* ed, void* ud) noexcept {
    static_cast<SkillLog*>(ud)->order.push_back(3);
    ed->removeLine(ed->context, 0);
    return OL_DECIDE_PASS;
}

void test_tt02_skill_tooltip_chain() {
    Fixture f;
    SkillLog log;
    ol_text_hook h1{}, h2{}, h3{};
    /* Registered out of order; priority sorts, ties keep registration order. */
    CHECK(f.t->addSkillTooltipListener(kPluginB, 10, SkillNeverRuns, &log, &h3) == OL_OK);
    CHECK(f.t->addSkillTooltipListener(kPluginA, -5, SkillFirst, &log, &h1) == OL_OK);
    CHECK(f.t->addSkillTooltipListener(kPluginC, 10, SkillSecondHandles, &log, &h2) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() & 0x2u);
    CHECK(f.t->addSkillTooltipListener(kPluginA, 0, nullptr, nullptr, &h1) == OL_ERR_INVALID_ARG);

    const ol_tooltip_editor* ed = ol_fakegame_strings_ui_skill_tooltip(36, ol_unit_ref{0, 1});
    CHECK(ed != nullptr);
    /* SkillNeverRuns has the same priority as SkillSecondHandles but was
     * registered first: it runs first. Re-register to fix the order. */
    CHECK(log.order.size() == 3u);
    CHECK(f.t->removeHook(kPluginB, h3) == OL_OK);
    CHECK(f.t->addSkillTooltipListener(kPluginB, 10, SkillNeverRuns, &log, &h3) == OL_OK);
    log.order.clear();
    ed = ol_fakegame_strings_ui_skill_tooltip(36, ol_unit_ref{0, 1});
    CHECK((log.order == std::vector<int>{1, 2}));
    CHECK(log.last.structSize == sizeof(ol_skill_tooltip_query));
    CHECK(log.last.skillId == 36u && log.last.baseLevel == 5u && log.last.finalLevel == 8u);
    CHECK(log.last.nextLevel == 1u);
    CHECK(log.last.unit.value == H(0, 1).value);
    CHECK(ed->count(ed->context) == 3u);
    CHECK(LineText(0) == "Fire Bolt");
    CHECK(LineText(1) == "Fire Damage: 24-48");
    CHECK(LineText(2) == "Final level: 8");
    CHECK(LineInfo(ed, 2).flags == OL_LINE_FLAG_PLUGIN);
    CHECK(LineInfo(ed, 0).color == 0xFF00FFu);
}

/* ---- TT-03 ---------------------------------------------------------------- */

struct RangeLog {
    std::vector<ol_stat_range_query> seen;
};

uint32_t OL_CALL RangeSuggest(const ol_stat_range_query* q, int32_t* mn, int32_t* mx, void* ud) noexcept {
    static_cast<RangeLog*>(ud)->seen.push_back(*q);
    *mn = 5;
    *mx = 25;
    return OL_DECIDE_PASS; /* an answer, but later providers still run */
}
uint32_t OL_CALL RangeWiden(const ol_stat_range_query* q, int32_t* mn, int32_t* mx, void* ud) noexcept {
    static_cast<RangeLog*>(ud)->seen.push_back(*q);
    *mn = q->rangeMin - 1;
    *mx = q->rangeMax + 1;
    return OL_DECIDE_HANDLED;
}
uint32_t OL_CALL RangeHideDefense(const ol_stat_range_query* q, int32_t*, int32_t*, void* ud) noexcept {
    static_cast<RangeLog*>(ud)->seen.push_back(*q);
    return q->statId == 31u ? OL_DECIDE_CONSUME : OL_DECIDE_PASS;
}

void test_tt03_ranges_and_votes() {
    Fixture f;
    const ol_strings_ui_core_hooks* hooks = f.svc.CoreHooks();
    int32_t mn = 10;
    int32_t mx = 20;
    /* No providers: PASS, values untouched. */
    CHECK(hooks->statRange(ol_unit_ref{4, 41}, 0, 0, 12, 1, &mn, &mx, &f.svc) == OL_DECIDE_PASS);
    CHECK(mn == 10 && mx == 20);

    RangeLog log;
    ol_text_hook h1{}, h2{}, h3{};
    CHECK(f.t->addStatRangeProvider(kPluginA, 1, RangeSuggest, &log, &h1) == OL_OK);
    CHECK(f.t->addStatRangeProvider(kPluginB, 2, RangeWiden, &log, &h2) == OL_OK);
    CHECK(f.t->addStatRangeProvider(kPluginC, 0, RangeHideDefense, &log, &h3) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() & 0x4u);

    CHECK(hooks->statRange(ol_unit_ref{4, 41}, 0, 0, 12, 1, &mn, &mx, &f.svc) == OL_DECIDE_HANDLED);
    CHECK(log.seen.size() == 3u);
    CHECK(log.seen[0].structSize == sizeof(ol_stat_range_query));
    CHECK(log.seen[0].hasRange == 1u && log.seen[0].rangeMin == 10 && log.seen[0].rangeMax == 20);
    CHECK(log.seen[0].item.value == H(4, 41).value && log.seen[0].value == 12);
    /* The second provider sees the previous provider's answer. */
    CHECK(log.seen[2].rangeMin == 5 && log.seen[2].rangeMax == 25);
    CHECK(mn == 4 && mx == 26);

    log.seen.clear();
    mn = 80;
    mx = 120;
    CHECK(hooks->statRange(ol_unit_ref{4, 41}, 31, 0, 100, 1, &mn, &mx, &f.svc) == OL_DECIDE_CONSUME);
    CHECK(log.seen.size() == 1u);
    CHECK(mn == 80 && mx == 120);

    /* Votes: HIDE beats SHOW; NONE withdraws; the modifier key decides with no vote. */
    int32_t shown = -1;
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 0);
    ol_fakegame_strings_ui_set_modifier(1);
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 1);
    ol_fakegame_strings_ui_set_modifier(0);
    CHECK(f.t->setRangeVote(kPluginA, OL_RANGE_VOTE_SHOW) == OL_OK);
    CHECK(ol_fakegame_strings_ui_range_vote() == OL_RANGE_VOTE_SHOW);
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 1);
    CHECK(f.t->setRangeVote(kPluginB, OL_RANGE_VOTE_HIDE) == OL_OK);
    CHECK(ol_fakegame_strings_ui_range_vote() == OL_RANGE_VOTE_HIDE);
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 0);
    CHECK(f.t->setRangeVote(kPluginB, OL_RANGE_VOTE_NONE) == OL_OK);
    CHECK(ol_fakegame_strings_ui_range_vote() == OL_RANGE_VOTE_SHOW);
    CHECK(f.t->setRangeVote(kPluginA, 3) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getRangesShown(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
    f.svc.OnPluginUnload(kPluginA);
    CHECK(ol_fakegame_strings_ui_range_vote() == OL_RANGE_VOTE_NONE);

    /* A backend without getRangesShown: the votes decide. */
    ol_strings_ui_backend be = ol_fakegame_strings_ui_backend;
    be.getRangesShown = nullptr;
    CHECK(f.svc.SetBackend(&be, nullptr));
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 0);
    CHECK(f.t->setRangeVote(kPluginC, OL_RANGE_VOTE_SHOW) == OL_OK);
    CHECK(f.t->getRangesShown(kPluginA, &shown) == OL_OK && shown == 1);
}

/* ---- TT-04 / TT-05 --------------------------------------------------------- */

void test_tt04_game_wording() {
    Fixture f;
    TextSink sink;
    CHECK(f.t->formatStatLine(kPluginA, 0, 0, 25, ol_unit{0}, sink.Sink()) == OL_OK);
    CHECK(sink.Text() == "+25 to Strength");
    sink.Reset();
    CHECK(f.t->formatItemProperties(kPluginA, H(4, 41), sink.Sink()) == OL_OK);
    CHECK(sink.Text() == "+12 to Strength\n+100 Defense");
    sink.Reset();
    CHECK(f.t->formatItemDescription(kPluginA, H(4, 40), sink.Sink()) == OL_OK);
    CHECK(sink.Text() == "Item 40\n+15 to Strength\n+30 to Life");
    sink.Reset();
    CHECK(f.t->formatSkillDescription(kPluginA, 36, H(0, 1), sink.Sink()) == OL_OK);
    CHECK(sink.Text() == "Fire Bolt\nFire Damage: 24-48");

    /* A plugin formatter applies to formatStatLine with context PLUGIN. */
    std::vector<ol_stat_format_query> calls;
    ol_text_hook h{};
    CHECK(f.t->registerStatFormatter(kPluginB, 1, FmtBracket, &calls, &h) == OL_OK);
    sink.Reset();
    CHECK(f.t->formatStatLine(kPluginA, 7, 0, 3, H(4, 40), sink.Sink()) == OL_OK);
    CHECK(sink.Text() == "[7:3]");
    CHECK(calls.size() == 1u && calls[0].context == OL_STAT_CTX_PLUGIN && calls[0].item.value == H(4, 40).value);

    /* Arguments. */
    CHECK(f.t->formatItemProperties(kPluginA, ol_unit{kStale}, sink.Sink()) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->formatStatLine(kPluginA, 0, 0, 1, ol_unit{kStale}, sink.Sink()) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->formatItemProperties(kPluginA, ol_unit{0}, sink.Sink()) == OL_ERR_INVALID_ARG);
    CHECK(f.t->formatItemProperties(kPluginA, H(4, 41), nullptr) == OL_ERR_INVALID_ARG);
    ol_uix_text_sink small = *sink.Sink();
    small.structSize = 8;
    CHECK(f.t->formatItemProperties(kPluginA, H(4, 41), &small) == OL_ERR_INVALID_ARG);
    CHECK(f.t->formatItemDescription(kPluginA, H(4, 99), sink.Sink()) == OL_ERR_NOT_FOUND);
}

ol_result OL_CALL LocLookupKey(ol_plugin, const char* key, uint32_t* outId) noexcept {
    if (std::strcmp(key, "Known") == 0) {
        *outId = 4000;
        return OL_OK;
    }
    if (std::strcmp(key, "Huge") == 0) {
        *outId = 4001;
        return OL_OK;
    }
    return OL_ERR_NOT_FOUND;
}
ol_result OL_CALL LocCopy(const std::string& s, char* b, size_t c, size_t* l) noexcept {
    *l = s.size();
    if (b == nullptr || c <= s.size()) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(b, s.c_str(), s.size() + 1);
    return OL_OK;
}
const std::string& HugeText() {
    static const std::string huge = [] {
        std::string s;
        while (s.size() < 100000u) s += "\xC3\xA9t\xC3\xA9 "; /* "été " (UTF-8) */
        return s;
    }();
    return huge;
}
ol_result OL_CALL LocGetString(ol_plugin, uint32_t id, const char* locale, char* b, size_t c, size_t* l) noexcept {
    if (id == 4000) return LocCopy(std::string("Known text/") + (locale != nullptr ? locale : "-"), b, c, l);
    if (id == 4001) return LocCopy(HugeText(), b, c, l);
    return OL_ERR_NOT_FOUND;
}
ol_result OL_CALL LocGetStringByKey(ol_plugin p, const char* key, const char* locale, char* b, size_t c,
                                    size_t* l) noexcept {
    uint32_t id = 0;
    if (LocLookupKey(p, key, &id) != OL_OK) return LocCopy(key, b, c, l); /* falls back to the key */
    return LocGetString(p, id, locale, b, c, l);
}
ol_result OL_CALL LocGetLocale(ol_plugin, char* b, size_t c, size_t* l) noexcept { return LocCopy("deDE", b, c, l); }

ol_localization_api FakeLocalization() {
    ol_localization_api api{};
    api.structSize = OL_LOCALIZATION_API_V1_SIZE;
    api.version = OL_API_VERSION;
    api.lookupKey = LocLookupKey;
    api.getString = LocGetString;
    api.getStringByKey = LocGetStringByKey;
    api.getLocale = LocGetLocale;
    return api;
}

void test_tt05_text_sinks() {
    /* The core's sink: at least 65536 bytes; past it LIMIT and the longest
     * prefix that ends on a character boundary. */
    TextSink sink;
    CHECK(sink.Sink()->structSize >= OL_UIX_TEXT_SINK_V1_SIZE);
    CHECK(sink.Sink()->maxBytes == 65536u);
    TextSink small(16);
    CHECK(small.Sink()->maxBytes == 65536u);
    const std::string big(65535, 'a');
    CHECK(sink.Sink()->append(sink.Sink()->context, big.data(), big.size()) == OL_OK);
    CHECK(sink.Sink()->append(sink.Sink()->context, "\xC3\xA9", 2) == OL_ERR_LIMIT);
    CHECK(sink.Text().size() == 65535u);
    CHECK(sink.Sink()->append(sink.Sink()->context, "b", OL_TEXT_NUL_TERMINATED) == OL_OK);
    CHECK(sink.Sink()->length(sink.Sink()->context) == 65536u);
    CHECK(sink.Sink()->append(sink.Sink()->context, nullptr, 0) == OL_OK);
    CHECK(sink.Sink()->append(sink.Sink()->context, nullptr, 3) == OL_ERR_INVALID_ARG);
    char out[8];
    size_t len = 0;
    CHECK(sink.Sink()->read(sink.Sink()->context, out, sizeof(out), &len) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(len == 65536u);
    CHECK(sink.Sink()->read(sink.Sink()->context, nullptr, 0, &len) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(sink.Sink()->read(sink.Sink()->context, nullptr, 4, &len) == OL_ERR_INVALID_ARG);
    CHECK(sink.Sink()->clear(sink.Sink()->context) == OL_OK && sink.Text().empty());

    /* getStringToSink: longer than any caller buffer. */
    Fixture f;
    const ol_localization_api loc = FakeLocalization();
    f.svc.SetLocalization(&loc);
    TextSink to;
    CHECK(f.t->getStringToSink(kPluginA, 0, "Known", "frFR", to.Sink()) == OL_OK);
    CHECK(to.Text() == "Known text/frFR");
    to.Reset();
    CHECK(f.t->getStringToSink(kPluginA, 4000, nullptr, nullptr, to.Sink()) == OL_OK);
    CHECK(to.Text() == "Known text/-");
    to.Reset();
    CHECK(f.t->getStringToSink(kPluginA, 4001, nullptr, nullptr, to.Sink()) == OL_ERR_LIMIT);
    CHECK(to.Text().size() <= 65536u && to.Text().size() > 65530u);
    CHECK(HugeText().compare(0, to.Text().size(), to.Text()) == 0);
    CHECK((static_cast<unsigned char>(to.Text().back()) & 0xC0u) != 0xC0u); /* no lead byte left dangling */
    CHECK(f.t->getStringToSink(kPluginA, 0, nullptr, nullptr, to.Sink()) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getStringToSink(kPluginA, 0, "", nullptr, to.Sink()) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getStringToSink(kPluginA, 1, nullptr, nullptr, nullptr) == OL_ERR_INVALID_ARG);

    /* Widget long text: no cap; NUL_TERMINATED measures; tooltip flag. */
    const std::string longText(200000, 'z');
    CHECK(f.t->setWidgetLongText(kPluginA, ol_widget{77}, longText.c_str(), longText.size()) == OL_OK);
    uint64_t widget = 0;
    int32_t tooltip = -1;
    size_t length = 0;
    char head[16];
    ol_fakegame_strings_ui_last_widget(&widget, &tooltip, &length, head, sizeof(head));
    CHECK(widget == 77u && tooltip == 0 && length == 200000u);
    CHECK(f.t->setWidgetLongTooltip(kPluginA, ol_widget{78}, "hover me", OL_TEXT_NUL_TERMINATED) == OL_OK);
    ol_fakegame_strings_ui_last_widget(&widget, &tooltip, &length, head, sizeof(head));
    CHECK(widget == 78u && tooltip == 1 && length == 8u && std::strcmp(head, "hover me") == 0);
    CHECK(f.t->setWidgetLongText(kPluginA, ol_widget{0}, "x", 1) == OL_ERR_INVALID_ARG);
    CHECK(f.t->setWidgetLongText(kPluginA, ol_widget{77}, nullptr, 3) == OL_ERR_INVALID_ARG);
    CHECK(f.t->setWidgetLongText(kPluginA, ol_widget{77}, nullptr, 0) == OL_OK);
}

/* ---- TT-08 ---------------------------------------------------------------- */

struct MissingLog {
    std::vector<ol_missing_string_query> seen;
};

uint32_t OL_CALL MissingFill(const ol_missing_string_query* q, const ol_uix_text_sink* text, void* ud) noexcept {
    static_cast<MissingLog*>(ud)->seen.push_back(*q);
    if (std::strncmp(q->key, "Mod", 3) != 0 && q->id != 9000) return OL_DECIDE_PASS;
    char buf[200];
    std::snprintf(buf, sizeof(buf), "<%s|%u|%s>", q->key, q->id, q->locale);
    text->append(text->context, buf, OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}
uint32_t OL_CALL MissingLast(const ol_missing_string_query*, const ol_uix_text_sink* text, void*) noexcept {
    text->append(text->context, "fallback", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}

void test_tt08_missing_strings() {
    Fixture f;
    MissingLog log;
    ol_text_hook h1{}, h2{};
    CHECK(f.t->addMissingStringProvider(kPluginA, 0, MissingFill, &log, &h1) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() & 0x8u);

    /* The host's decision point. */
    char buf[256];
    CHECK(ol_fakegame_strings_ui_missing_string(0, "ModRuneName", "enUS", buf, sizeof(buf)) == OL_DECIDE_HANDLED);
    CHECK(std::strcmp(buf, "<ModRuneName|0|enUS>") == 0);
    CHECK(ol_fakegame_strings_ui_missing_string(9000, nullptr, "enUS", buf, sizeof(buf)) == OL_DECIDE_HANDLED);
    CHECK(std::strcmp(buf, "<|9000|enUS>") == 0);
    CHECK(ol_fakegame_strings_ui_missing_string(0, "Other", "enUS", buf, sizeof(buf)) == OL_DECIDE_PASS);
    CHECK(buf[0] == '\0');
    CHECK(log.seen.back().structSize == sizeof(ol_missing_string_query));

    /* A key longer than the query's field is cut and stays terminated. */
    const std::string longKey = "Mod" + std::string(300, 'k');
    CHECK(ol_fakegame_strings_ui_missing_string(0, longKey.c_str(), "a-locale-tag-too-long", buf, sizeof(buf)) ==
          OL_DECIDE_HANDLED);
    CHECK(std::strlen(log.seen.back().key) == 127u);
    CHECK(std::strlen(log.seen.back().locale) == 15u);

    /* Priority: a later provider answers only what earlier ones pass. */
    CHECK(f.t->addMissingStringProvider(kPluginB, 5, MissingLast, nullptr, &h2) == OL_OK);
    CHECK(ol_fakegame_strings_ui_missing_string(0, "Other", "enUS", buf, sizeof(buf)) == OL_DECIDE_HANDLED);
    CHECK(std::strcmp(buf, "fallback") == 0);

    /* getStringToSink: localization first, providers for what it lacks,
     * with the current locale when none is asked for. */
    const ol_localization_api loc = FakeLocalization();
    f.svc.SetLocalization(&loc);
    CHECK(f.t->removeHook(kPluginB, h2) == OL_OK);
    TextSink to;
    CHECK(f.t->getStringToSink(kPluginC, 0, "ModUnknown", nullptr, to.Sink()) == OL_OK);
    CHECK(to.Text() == "<ModUnknown|0|deDE>");
    to.Reset();
    CHECK(f.t->getStringToSink(kPluginC, 0, "Known", nullptr, to.Sink()) == OL_OK);
    CHECK(to.Text() == "Known text/-");
    to.Reset();
    CHECK(f.t->getStringToSink(kPluginC, 31337, nullptr, "enUS", to.Sink()) == OL_ERR_NOT_FOUND);
    CHECK(to.Text().empty());
    CHECK(f.t->removeHook(kPluginA, h1) == OL_OK);
    CHECK((ol_fakegame_strings_ui_active_mask() & 0x8u) == 0u);
    CHECK(ol_fakegame_strings_ui_missing_string(0, "ModRuneName", "enUS", buf, sizeof(buf)) == OL_DECIDE_PASS);
}

/* ---- TT-11 ---------------------------------------------------------------- */

void test_tt11_loader_range_lines() {
    Fixture f;
    /* Ranges hidden: nothing is added. */
    const ol_tooltip_editor* ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 41}) == 0u);
    CHECK(ed->count(ed->context) == 3u);

    CHECK(f.t->setRangeVote(kPluginA, OL_RANGE_VOTE_SHOW) == OL_OK);

    /* Without a stock base-roll line: one loader line under each ranged stat line. */
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 41}) == 2u);
    CHECK(ed->count(ed->context) == 5u);
    CHECK(LineText(1) == "+12 to Strength");
    CHECK(LineText(2) == "(10-20)");
    CHECK(LineText(3) == "+100 Defense");
    CHECK(LineText(4) == "(80-120)");
    const ol_tooltip_line l2 = LineInfo(ed, 2);
    CHECK(l2.flags == (OL_LINE_FLAG_RANGE | OL_LINE_FLAG_LOADER_RANGE));
    CHECK(l2.statId == 0u && l2.rangeMin == 10 && l2.rangeMax == 20);
    /* At most one: a second pass adds nothing. */
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 41}) == 0u);
    CHECK(ed->count(ed->context) == 5u);

    /* With the stock base-roll line: none for that stat; none for a stat
     * without range data either. */
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_STOCK_RANGE);
    CHECK(ed->count(ed->context) == 4u);
    CHECK(LineText(2) == "Base: 10-20");
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 40}) == 0u);
    CHECK(ed->count(ed->context) == 4u);
    for (uint32_t i = 0; i < ed->count(ed->context); ++i) {
        CHECK((LineInfo(ed, i).flags & OL_LINE_FLAG_LOADER_RANGE) == 0u);
    }

    /* Providers shape the line: CONSUME hides it, HANDLED replaces it, and
     * a provider can give a stat without range data a range. */
    RangeLog log;
    ol_text_hook h1{}, h2{};
    CHECK(f.t->addStatRangeProvider(kPluginB, 0, RangeHideDefense, &log, &h1) == OL_OK);
    CHECK(f.t->addStatRangeProvider(kPluginC, 1, RangeWiden, &log, &h2) == OL_OK);
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 41}) == 1u);
    CHECK(LineText(2) == "(9-21)");
    CHECK(LineText(3) == "+100 Defense");
    CHECK(ed->count(ed->context) == 4u);
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_STOCK_RANGE);
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 40}) == 1u); /* life: provider widened 0..0 */
    CHECK(LineText(3) == "+30 to Life");
    CHECK(LineText(4) == "(-1-1)");

    /* A HIDE vote wins. */
    CHECK(f.t->setRangeVote(kPluginB, OL_RANGE_VOTE_HIDE) == OL_OK);
    ed = ol_fakegame_strings_ui_item_tooltip(OL_FAKEGAME_ITEM_NO_STOCK);
    CHECK(f.svc.ApplyLoaderRangeLines(ed, ol_unit_ref{4, 41}) == 0u);
    CHECK(f.svc.ApplyLoaderRangeLines(nullptr, ol_unit_ref{4, 41}) == 0u);
}

/* ---- TT-12 ---------------------------------------------------------------- */

void test_tt12_tooltip_bounds_and_events() {
    Fixture f;
    ol_rect r{};
    CHECK(f.t->getTooltipBounds(kPluginA, 0, &r) == OL_ERR_NOT_FOUND);
    const ol_rect shown{100, 50, 320, 240};
    ol_fakegame_strings_ui_show_tooltip(OL_TOOLTIP_ITEM, 0, ol_unit_ref{4, 41}, shown, 1);
    CHECK(f.cap.events.size() == 1u);
    const ol_event_tooltip& e = f.cap.events[0];
    CHECK(e.header.structSize == sizeof(ol_event_tooltip));
    CHECK(e.header.eventId == OL_EVENT_TOOLTIP_SHOWN);
    CHECK(e.header.source.value == 0u && e.header.sequence != 0u);
    CHECK(e.kind == OL_TOOLTIP_ITEM && e.id == 0u && e.subject.value == H(4, 41).value);
    CHECK(e.bounds.x == 100 && e.bounds.y == 50 && e.bounds.width == 320 && e.bounds.height == 240);
    CHECK(f.t->getTooltipBounds(kPluginA, 0, &r) == OL_OK);
    CHECK(r.x == 100 && r.width == 320);
    CHECK(f.t->getTooltipBounds(kPluginA, OL_TOOLTIP_ITEM, &r) == OL_OK);
    CHECK(f.t->getTooltipBounds(kPluginA, OL_TOOLTIP_SKILL, &r) == OL_ERR_NOT_FOUND);
    CHECK(f.t->getTooltipBounds(kPluginA, 9, &r) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getTooltipBounds(kPluginA, 0, nullptr) == OL_ERR_INVALID_ARG);

    ol_fakegame_strings_ui_show_tooltip(OL_TOOLTIP_SKILL, 36, ol_unit_ref{OL_UNIT_NONE, 0}, ol_rect{1, 2, 3, 4}, 1);
    CHECK(f.cap.events.size() == 2u && f.cap.events[1].id == 36u && f.cap.events[1].subject.value == 0u);
    CHECK(f.cap.events[1].header.sequence > f.cap.events[0].header.sequence);
    ol_fakegame_strings_ui_show_tooltip(OL_TOOLTIP_SKILL, 36, ol_unit_ref{OL_UNIT_NONE, 0}, ol_rect{1, 2, 3, 4}, 0);
    CHECK(f.cap.events.size() == 3u && f.cap.events[2].header.eventId == OL_EVENT_TOOLTIP_HIDDEN);
    CHECK(f.t->getTooltipBounds(kPluginA, 0, &r) == OL_ERR_NOT_FOUND);

    /* A host without getTooltipBounds: the core answers from tooltipShown. */
    ol_strings_ui_backend be = ol_fakegame_strings_ui_backend;
    be.getTooltipBounds = nullptr;
    CHECK(f.svc.SetBackend(&be, nullptr));
    ol_fakegame_strings_ui_show_tooltip(OL_TOOLTIP_UNIT, 0, ol_unit_ref{1, 2}, ol_rect{7, 8, 9, 10}, 1);
    ol_fakegame_strings_ui_show_tooltip(OL_TOOLTIP_ITEM, 0, ol_unit_ref{4, 40}, ol_rect{11, 12, 13, 14}, 1);
    CHECK(f.t->getTooltipBounds(kPluginA, 0, &r) == OL_OK && r.x == 11);  /* the newest */
    CHECK(f.t->getTooltipBounds(kPluginA, OL_TOOLTIP_UNIT, &r) == OL_OK && r.x == 7);
    ol_fakegame_strings_ui_show_tooltip(OL_TOOLTIP_ITEM, 0, ol_unit_ref{4, 40}, ol_rect{}, 0);
    CHECK(f.t->getTooltipBounds(kPluginA, 0, &r) == OL_OK && r.x == 7);
    /* Unknown kinds from the host are ignored. */
    const size_t before = f.cap.events.size();
    f.svc.CoreHooks()->tooltipShown(77, 0, ol_unit_ref{0, 0}, ol_rect{}, 1, &f.svc);
    CHECK(f.cap.events.size() == before);
}

/* ---- UI-02 ---------------------------------------------------------------- */

struct RowsSpec {
    const char* prefix;
    uint32_t claim;   /* rows the callback says it wrote */
    ol_result rc;
    ol_unit seenUnit{};
    uint32_t seenCapacity = 0;
};

ol_result OL_CALL FillRows(ol_unit unit, ol_sheet_row* rows, uint32_t capacity, uint32_t* outCount,
                           void* ud) noexcept {
    auto* spec = static_cast<RowsSpec*>(ud);
    spec->seenUnit = unit;
    spec->seenCapacity = capacity;
    for (uint32_t i = 0; i < capacity; ++i) {
        CHECK(rows[i].structSize == sizeof(ol_sheet_row));
        std::snprintf(rows[i].label, sizeof(rows[i].label), "%s%u", spec->prefix, i);
        std::snprintf(rows[i].value, sizeof(rows[i].value), "%u", i * 10u);
        rows[i].valueColor = 0x00FF00u;
    }
    if (capacity > 0) std::memset(rows[0].value, 'v', sizeof(rows[0].value)); /* unterminated */
    *outCount = spec->claim;
    return spec->rc;
}

void test_ui02_sheet_rows() {
    Fixture f;
    RowsSpec a{"A", 2, OL_OK};
    RowsSpec b{"B", 40, OL_OK}; /* claims more than maxRows */
    RowsSpec bad{"X", 1, OL_ERR_INTERNAL};
    ol_sheet_rows_desc d{};
    d.structSize = OL_SHEET_ROWS_DESC_V1_SIZE;
    d.section = OL_SHEET_SECTION_EXTRA;
    d.priority = 5;
    d.maxRows = 4;
    d.callback = FillRows;
    d.userData = &a;
    ol_text_hook ha{}, hb{}, hx{};
    CHECK(f.t->addSheetRows(kPluginA, &d, &ha) == OL_OK);
    d.priority = -1;
    d.maxRows = 3;
    d.userData = &b;
    CHECK(f.t->addSheetRows(kPluginB, &d, &hb) == OL_OK);
    d.userData = &bad;
    CHECK(f.t->addSheetRows(kPluginC, &d, &hx) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() & 0x10u);

    /* Validation of the desc (input struct). */
    ol_sheet_rows_desc v = d;
    v.structSize = OL_SHEET_ROWS_DESC_V1_SIZE - 1;
    CHECK(f.t->addSheetRows(kPluginA, &v, &hx) == OL_ERR_BAD_STRUCT_SIZE);
    v = d;
    v.maxRows = 33;
    CHECK(f.t->addSheetRows(kPluginA, &v, &hx) == OL_ERR_LIMIT);
    v.maxRows = 0;
    CHECK(f.t->addSheetRows(kPluginA, &v, &hx) == OL_ERR_INVALID_ARG);
    v = d;
    v.section = 9;
    CHECK(f.t->addSheetRows(kPluginA, &v, &hx) == OL_ERR_INVALID_ARG);
    v = d;
    v.callback = nullptr;
    CHECK(f.t->addSheetRows(kPluginA, &v, &hx) == OL_ERR_INVALID_ARG);
    CHECK(f.t->addSheetRows(kPluginA, nullptr, &hx) == OL_ERR_INVALID_ARG);

    ol_sheet_row rows[8]{};
    rows[0].structSize = sizeof(ol_sheet_row);
    uint32_t count = 0;
    CHECK(ol_fakegame_strings_ui_sheet_rows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1}, rows, 8, &count) == OL_OK);
    CHECK(count == 5u); /* B: 3 (clamped from 40), failing X: 0, A: 2 */
    CHECK(std::strcmp(rows[0].label, "B0") == 0 && std::strlen(rows[0].value) == 63u);
    CHECK(std::strcmp(rows[2].label, "B2") == 0);
    CHECK(std::strcmp(rows[3].label, "A0") == 0 && std::strcmp(rows[4].value, "10") == 0);
    CHECK(rows[4].structSize == sizeof(ol_sheet_row) && rows[4].valueColor == 0x00FF00u);
    CHECK(b.seenCapacity == 3u && a.seenCapacity == 4u && a.seenUnit.value == H(0, 1).value);
    CHECK(!f.cap.logs.empty());

    /* Other sections are untouched. */
    CHECK(ol_fakegame_strings_ui_sheet_rows(OL_SHEET_SECTION_COMBAT, ol_unit_ref{0, 1}, rows, 8, &count) == OL_OK);
    CHECK(count == 0u);

    /* Array copy-out: capacity short. */
    ol_sheet_row two[2]{};
    two[0].structSize = sizeof(ol_sheet_row);
    CHECK(ol_fakegame_strings_ui_sheet_rows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1}, two, 2, &count) ==
          OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 5u && std::strcmp(two[1].label, "B1") == 0);
    CHECK(ol_fakegame_strings_ui_sheet_rows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1}, nullptr, 0, &count) ==
          OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 5u);
    CHECK(ol_fakegame_strings_ui_sheet_rows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1}, nullptr, 3, &count) ==
          OL_ERR_INVALID_ARG);

    /* Stride of element 0, smaller: 80 bytes hold label but not value. */
    std::vector<unsigned char> narrow(80 * 5, 0xEE);
    uint32_t stride = 80;
    std::memcpy(narrow.data(), &stride, 4);
    CHECK(f.svc.CoreHooks()->sheetRows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1},
                                       reinterpret_cast<ol_sheet_row*>(narrow.data()), 5, &count, &f.svc) == OL_OK);
    for (uint32_t i = 0; i < 5; ++i) {
        uint32_t written = 0;
        std::memcpy(&written, narrow.data() + i * 80u, 4);
        CHECK(written == 80u);
    }
    CHECK(std::strcmp(reinterpret_cast<const char*>(narrow.data() + 80u * 3u + 16u), "A0") == 0);
    /* Larger stride: the tail past the v1.1 row is zero-filled, not overrun. */
    std::vector<unsigned char> wide(200 * 3, 0xEE);
    stride = 200;
    std::memcpy(wide.data(), &stride, 4);
    CHECK(f.svc.CoreHooks()->sheetRows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1},
                                       reinterpret_cast<ol_sheet_row*>(wide.data()), 3, &count, &f.svc) ==
          OL_ERR_BUFFER_TOO_SMALL);
    uint32_t written = 0;
    std::memcpy(&written, wide.data() + 200u, 4);
    CHECK(written == sizeof(ol_sheet_row));
    CHECK(wide[200u + 150u] == 0u && wide[200u * 2 + 199u] == 0u);
    /* Stride under 4. */
    stride = 3;
    std::memcpy(narrow.data(), &stride, 4);
    CHECK(f.svc.CoreHooks()->sheetRows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1},
                                       reinterpret_cast<ol_sheet_row*>(narrow.data()), 2, &count, &f.svc) ==
          OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.svc.CoreHooks()->sheetRows(OL_SHEET_SECTION_EXTRA, ol_unit_ref{0, 1}, rows, 8, nullptr, &f.svc) ==
          OL_ERR_INVALID_ARG);
}

/* ---- UI-12, UI-13, DT-06 --------------------------------------------------- */

void test_ui12_ui13_dt06_assets() {
    Fixture f;
    const char* art = "data/hd/global/ui/items/armor/helmet/cap_unique";
    char buf[128];
    size_t len = 0;
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::strcmp(buf, art) == 0 && len == std::strlen(art));
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), nullptr, 0, &len) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(len == std::strlen(art));
    char tight[8];
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), tight, sizeof(tight), &len) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(len == std::strlen(art));
    std::vector<char> exact(std::strlen(art) + 1);
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), exact.data(), exact.size(), &len) == OL_OK);
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), nullptr, 4, &len) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 41), buf, sizeof(buf), nullptr) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getItemArtPath(kPluginA, ol_unit{kStale}, buf, sizeof(buf), &len) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->getItemArtPath(kPluginA, H(4, 99), buf, sizeof(buf), &len) == OL_ERR_NOT_FOUND);

    ol_skill_icon icon{};
    icon.structSize = sizeof(icon);
    CHECK(f.t->getSkillIcon(kPluginA, 36, &icon) == OL_OK);
    CHECK(icon.structSize == sizeof(ol_skill_icon) && icon.frame == 2u && icon.frameDisabled == 3u);
    CHECK(std::strcmp(icon.spritePath, "data/hd/global/ui/spells/skillicon/sorceress") == 0);
    /* An older, shorter caller: only whole fields that fit. */
    struct OldIcon {
        uint32_t structSize, frame, frameDisabled, reserved;
        char guard[32];
    } old{};
    std::memset(&old, 0x5A, sizeof(old));
    old.structSize = 12;
    CHECK(f.t->getSkillIcon(kPluginA, 36, reinterpret_cast<ol_skill_icon*>(&old)) == OL_OK);
    CHECK(old.structSize == 12u && old.frame == 2u && old.frameDisabled == 3u);
    CHECK(static_cast<unsigned char>(old.guard[0]) == 0x5Au);
    old.structSize = 3;
    CHECK(f.t->getSkillIcon(kPluginA, 36, reinterpret_cast<ol_skill_icon*>(&old)) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.t->getSkillIcon(kPluginA, 36, nullptr) == OL_ERR_INVALID_ARG);
    icon.structSize = sizeof(icon);
    CHECK(f.t->getSkillIcon(kPluginA, 999, &icon) == OL_ERR_NOT_FOUND);

    CHECK(f.t->getRowAssetName(kPluginA, ol_table{7}, 0, OL_ASSET_MODEL, buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::strcmp(buf, "axe/hax") == 0 && len == 7u);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{8}, 36, OL_ASSET_EFFECT, buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::strcmp(buf, "missiles/firebolt") == 0);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{8}, 36, OL_ASSET_ICON, buf, 3, &len) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(len == 8u);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{8}, 36, OL_ASSET_SOUND, buf, sizeof(buf), &len) == OL_ERR_NOT_FOUND);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{9}, 0, OL_ASSET_ICON, buf, sizeof(buf), &len) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{7}, 0, 0, buf, sizeof(buf), &len) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{7}, 0, 5, buf, sizeof(buf), &len) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getRowAssetName(kPluginA, ol_table{0}, 0, 1, buf, sizeof(buf), &len) == OL_ERR_INVALID_ARG);
}

/* ---- WU-09 ---------------------------------------------------------------- */

void test_wu09_skills() {
    Fixture f;
    ol_skill_level lv{};
    lv.structSize = sizeof(lv);
    CHECK(f.t->getSkillLevel(kPluginA, H(0, 1), 36, &lv) == OL_OK);
    CHECK(lv.structSize == sizeof(ol_skill_level) && lv.skillId == 36u);
    CHECK(lv.baseLevel == 5u && lv.itemBonus == 2u && lv.otherBonus == 1u && lv.finalLevel == 8u);
    unsigned char raw[32];
    std::memset(raw, 0x77, sizeof(raw));
    uint32_t size = 14; /* cuts inside itemBonus: three whole fields fit */
    std::memcpy(raw, &size, 4);
    CHECK(f.t->getSkillLevel(kPluginA, H(0, 1), 36, reinterpret_cast<ol_skill_level*>(raw)) == OL_OK);
    std::memcpy(&size, raw, 4);
    CHECK(size == 12u);
    uint32_t base = 0;
    std::memcpy(&base, raw + 8, 4);
    CHECK(base == 5u && raw[12] == 0u && raw[13] == 0u && raw[14] == 0x77u);
    size = 0;
    std::memcpy(raw, &size, 4);
    CHECK(f.t->getSkillLevel(kPluginA, H(0, 1), 36, reinterpret_cast<ol_skill_level*>(raw)) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.t->getSkillLevel(kPluginA, H(0, 1), 37, &lv) == OL_ERR_NOT_FOUND);
    CHECK(f.t->getSkillLevel(kPluginA, ol_unit{kStale}, 36, &lv) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->getSkillLevel(kPluginA, ol_unit{0}, 36, &lv) == OL_ERR_INVALID_ARG);

    int64_t v = 0;
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 0, "EDmgMin", &v) == OL_OK && v == 24);
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 3, "EDmgMax", &v) == OL_OK && v == 18);
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 2, "ToHit", &v) == OL_OK && v == 20);
    v = 99;
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 2, "Param9", &v) == OL_ERR_NOT_FOUND && v == 99);
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 2, nullptr, &v) == OL_ERR_INVALID_ARG);
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 2, "", &v) == OL_ERR_INVALID_ARG);
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 2, "EDmgMin", nullptr) == OL_ERR_INVALID_ARG);
    const std::string longColumn(80, 'c');
    CHECK(f.t->evalSkillFormula(kPluginA, H(0, 1), 36, 2, longColumn.c_str(), &v) == OL_ERR_INVALID_ARG);
}

/* ---- IT-16 ---------------------------------------------------------------- */

void test_it16_stat_sources() {
    Fixture f;
    ol_item_stat_source src[4]{};
    src[0].structSize = sizeof(ol_item_stat_source);
    uint32_t count = 0;
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), src, 4, &count) == OL_OK);
    CHECK(count == 3u);
    CHECK(src[0].structSize == sizeof(ol_item_stat_source) && src[0].source == OL_STAT_SRC_BASE);
    CHECK(src[0].socketIndex == UINT32_MAX && src[0].value == 80);
    CHECK(src[1].source == OL_STAT_SRC_AFFIX && src[1].sourceId == 113u);
    CHECK(src[2].source == OL_STAT_SRC_SOCKET && src[2].socketIndex == 0u && src[2].statId == 0u);
    CHECK(src[3].structSize == 0u); /* untouched */

    /* Size query, short capacity. */
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3u);
    ol_item_stat_source two[2]{};
    two[0].structSize = sizeof(ol_item_stat_source);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), two, 2, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3u && two[1].sourceId == 113u);

    /* Stride from element 0: 20 bytes (statId..source). */
    std::vector<unsigned char> narrow(20 * 3, 0xEE);
    uint32_t stride = 20;
    std::memcpy(narrow.data(), &stride, 4);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), reinterpret_cast<ol_item_stat_source*>(narrow.data()), 3,
                                   &count) == OL_OK);
    for (uint32_t i = 0; i < 3; ++i) {
        uint32_t s = 0;
        uint32_t kind = 0;
        std::memcpy(&s, narrow.data() + i * 20u, 4);
        std::memcpy(&kind, narrow.data() + i * 20u + 16u, 4);
        CHECK(s == 20u && kind == (i == 0 ? 1u : i == 1 ? 2u : 5u));
    }
    /* Stride 48: zero-filled tails. */
    std::vector<unsigned char> wide(48 * 3, 0xEE);
    stride = 48;
    std::memcpy(wide.data(), &stride, 4);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), reinterpret_cast<ol_item_stat_source*>(wide.data()), 3,
                                   &count) == OL_OK);
    CHECK(wide[48 + 40] == 0u && wide[48 * 3 - 1] == 0u);
    stride = 2;
    std::memcpy(narrow.data(), &stride, 4);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), reinterpret_cast<ol_item_stat_source*>(narrow.data()), 3,
                                   &count) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), nullptr, 2, &count) == OL_ERR_INVALID_ARG);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 41), src, 4, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(f.t->enumItemStatSources(kPluginA, H(4, 40), src, 4, &count) == OL_ERR_NOT_FOUND);
    CHECK(f.t->enumItemStatSources(kPluginA, ol_unit{kStale}, src, 4, &count) == OL_ERR_STALE_HANDLE);

    int32_t allowed = -1;
    CHECK(f.t->canAffixRoll(kPluginA, H(4, 41), 113, &allowed) == OL_OK && allowed == 1);
    CHECK(f.t->canAffixRoll(kPluginA, H(4, 40), 113, &allowed) == OL_OK && allowed == 0);
    CHECK(f.t->canAffixRoll(kPluginA, H(4, 40), 100, &allowed) == OL_OK && allowed == 1);
    CHECK(f.t->canAffixRoll(kPluginA, H(4, 50), 100, &allowed) == OL_ERR_NOT_FOUND);
    CHECK(f.t->canAffixRoll(kPluginA, H(4, 41), 100, nullptr) == OL_ERR_INVALID_ARG);
}

/* ---- IT-17, IT-24 ------------------------------------------------------------ */

void test_it17_it24_prices_and_collection() {
    Fixture f;
    int64_t gold = 0;
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_SELL, ol_unit{0}, &gold) == OL_OK && gold == 500);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_BUY, ol_unit{0}, &gold) == OL_OK && gold == 2000);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_BUY, H(1, 9), &gold) == OL_OK && gold == 1900);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_REPAIR, ol_unit{0}, &gold) == OL_OK && gold == 125);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), 0, ol_unit{0}, &gold) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), 4, ol_unit{0}, &gold) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_SELL, ol_unit{kStale}, &gold) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->getItemPrice(kPluginA, H(4, 41), OL_PRICE_SELL, ol_unit{0}, nullptr) == OL_ERR_INVALID_ARG);

    ol_item_collection c{};
    c.structSize = sizeof(c);
    CHECK(f.t->getItemCollection(kPluginA, H(4, 41), &c) == OL_OK);
    CHECK(c.structSize == sizeof(ol_item_collection));
    CHECK(c.flags == (OL_COLLECTION_TRACKED | OL_COLLECTION_COLLECTED) && c.collectionId == 7u);
    CHECK(f.t->getItemCollection(kPluginA, H(4, 40), &c) == OL_OK);
    CHECK(c.flags == (OL_COLLECTION_TRACKED | OL_COLLECTION_NEW) && c.collectionId == 3u);
    struct Old {
        uint32_t structSize, flags, guard;
    } old{8, 0, 0xABCDu};
    CHECK(f.t->getItemCollection(kPluginA, H(4, 41), reinterpret_cast<ol_item_collection*>(&old)) == OL_OK);
    CHECK(old.structSize == 8u && old.flags == 3u && old.guard == 0xABCDu);
    old.structSize = 2;
    CHECK(f.t->getItemCollection(kPluginA, H(4, 41), reinterpret_cast<ol_item_collection*>(&old)) ==
          OL_ERR_BAD_STRUCT_SIZE);
    CHECK(f.t->getItemCollection(kPluginA, H(4, 41), nullptr) == OL_ERR_INVALID_ARG);
    CHECK(f.t->getItemCollection(kPluginA, H(4, 77), &c) == OL_ERR_NOT_FOUND);
}

/* ---- Handles and unload ------------------------------------------------------- */

void test_handles_and_unload() {
    Fixture f;
    ol_text_hook a1{}, a2{}, b1{};
    CHECK(f.t->addStatRangeProvider(kPluginA, 0, RangeWiden, nullptr, &a1) == OL_OK);
    CHECK(f.t->addMissingStringProvider(kPluginA, 0, MissingLast, nullptr, &a2) == OL_OK);
    CHECK(f.t->addSkillTooltipListener(kPluginB, 0, SkillNeverRuns, nullptr, &b1) == OL_OK);
    CHECK(a1.value != a2.value && a2.value != b1.value);
    CHECK(f.t->addStatRangeProvider(kPluginA, 0, RangeWiden, nullptr, nullptr) == OL_OK); /* outHook optional */
    CHECK(f.svc.HookCount() == 4u);
    CHECK(f.t->removeHook(kPluginB, a1) == OL_ERR_DENIED);
    CHECK(f.t->removeHook(kPluginA, ol_text_hook{0}) == OL_ERR_INVALID_ARG);
    CHECK(f.t->removeHook(kPluginA, ol_text_hook{999999}) == OL_ERR_NOT_FOUND);
    CHECK(f.t->removeHook(kPluginA, a1) == OL_OK);
    CHECK(f.t->removeHook(kPluginA, a1) == OL_ERR_STALE_HANDLE);
    CHECK(f.t->setRangeVote(kPluginA, OL_RANGE_VOTE_HIDE) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() == (0x2u | 0x4u | 0x8u));

    f.svc.OnPluginUnload(kPluginA);
    CHECK(f.svc.HookCount() == 1u);
    CHECK(ol_fakegame_strings_ui_active_mask() == 0x2u);
    CHECK(ol_fakegame_strings_ui_range_vote() == OL_RANGE_VOTE_NONE);
    CHECK(f.t->removeHook(kPluginA, a2) == OL_ERR_STALE_HANDLE);
    /* Handles are never reused. */
    ol_text_hook n{};
    CHECK(f.t->addStatRangeProvider(kPluginA, 0, RangeWiden, nullptr, &n) == OL_OK);
    CHECK(n.value > b1.value);
    f.svc.OnPluginUnload(kPluginB);
    f.svc.OnPluginUnload(kPluginA);
    CHECK(f.svc.HookCount() == 0u && ol_fakegame_strings_ui_active_mask() == 0u);
}

/* ---- Re-entrancy ------------------------------------------------------------- */

struct Reentry {
    const ol_strings_ui_api* t = nullptr;
    StringsUiService* svc = nullptr;
    ol_text_hook self{};
    ol_text_hook victim{};
    int calls = 0;
    int victimCalls = 0;
    ol_result inner = 1;
};

/* A formatter that formats the same stat again from inside itself. */
uint32_t OL_CALL FmtRecursive(const ol_stat_format_query* q, const ol_uix_text_sink* text, void* ud) noexcept {
    auto* r = static_cast<Reentry*>(ud);
    ++r->calls;
    TextSink inner;
    r->inner = r->t->formatStatLine(kPluginA, q->statId, q->layer, q->value + 1, ol_unit{0}, inner.Sink());
    std::string out = "<" + inner.Text() + ">";
    text->append(text->context, out.c_str(), out.size());
    return OL_DECIDE_HANDLED;
}

uint32_t OL_CALL SkillRemovesOthers(const ol_skill_tooltip_query*, const ol_tooltip_editor*, void* ud) noexcept {
    auto* r = static_cast<Reentry*>(ud);
    ++r->calls;
    CHECK(r->t->removeHook(kPluginA, r->self) == OL_OK);   /* itself */
    CHECK(r->t->removeHook(kPluginB, r->victim) == OL_OK); /* a later link */
    ol_text_hook added{};
    CHECK(r->t->addSkillTooltipListener(kPluginC, 100, SkillRemovesOthers, ud, &added) == OL_OK);
    CHECK(r->t->removeHook(kPluginC, added) == OL_OK);
    int32_t shown = 0;
    CHECK(r->t->getRangesShown(kPluginA, &shown) == OL_OK);
    return OL_DECIDE_PASS;
}
uint32_t OL_CALL SkillVictim(const ol_skill_tooltip_query*, const ol_tooltip_editor*, void* ud) noexcept {
    ++static_cast<Reentry*>(ud)->victimCalls;
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL MissingUnloadsItself(const ol_missing_string_query*, const ol_uix_text_sink* text, void* ud) noexcept {
    auto* r = static_cast<Reentry*>(ud);
    ++r->calls;
    r->svc->OnPluginUnload(kPluginA);
    text->append(text->context, "still here", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}

/* A backend whose setActiveHooks calls back into the service. */
StringsUiService* g_reentrantSvc = nullptr;
int g_reentrantPushes = 0;
int32_t OL_CALL ReentrantSetActive(uint32_t mask, uint32_t vote, void* ud) noexcept {
    ++g_reentrantPushes;
    int32_t shown = 0;
    g_reentrantSvc->GetRangesShown(kPluginA, &shown);
    /* The first push registers one more hook: the service pushes again. */
    if (g_reentrantPushes == 1) {
        ol_text_hook h{};
        g_reentrantSvc->AddMissingStringProvider(kPluginB, 0, MissingLast, nullptr, &h);
    }
    return ol_fakegame_strings_ui_backend.setActiveHooks(mask, vote, ud);
}

void test_reentrant_callbacks() {
    Fixture f;
    Reentry r;
    r.t = f.t;
    r.svc = &f.svc;

    /* Recursion through formatStatLine stops at the depth limit, no deadlock. */
    CHECK(f.t->registerStatFormatter(kPluginA, 1, FmtRecursive, &r, &r.self) == OL_OK);
    TextSink sink;
    CHECK(f.t->formatStatLine(kPluginA, 0, 0, 1, ol_unit{0}, sink.Sink()) == OL_OK);
    CHECK(r.calls == static_cast<int>(StringsUiService::kMaxDepth));
    CHECK(sink.Text().rfind("<<", 0) == 0);
    CHECK(sink.Text().find("+9 to Strength") != std::string::npos); /* the innermost level: stock wording */
    CHECK(f.t->removeHook(kPluginA, r.self) == OL_OK);

    /* A listener that removes itself and a later link: the later link is
     * not called; registering and removing from inside works. */
    r.calls = 0;
    CHECK(f.t->addSkillTooltipListener(kPluginA, 0, SkillRemovesOthers, &r, &r.self) == OL_OK);
    CHECK(f.t->addSkillTooltipListener(kPluginB, 1, SkillVictim, &r, &r.victim) == OL_OK);
    CHECK(ol_fakegame_strings_ui_skill_tooltip(36, ol_unit_ref{0, 1}) != nullptr);
    CHECK(r.calls == 1 && r.victimCalls == 0);
    CHECK(f.svc.HookCount() == 0u);

    /* A provider that unloads its own plugin mid-chain. */
    r.calls = 0;
    ol_text_hook h{};
    CHECK(f.t->addMissingStringProvider(kPluginA, 0, MissingUnloadsItself, &r, &h) == OL_OK);
    char buf[64];
    CHECK(ol_fakegame_strings_ui_missing_string(0, "Key", "enUS", buf, sizeof(buf)) == OL_DECIDE_HANDLED);
    CHECK(std::strcmp(buf, "still here") == 0 && r.calls == 1);
    CHECK(f.svc.HookCount() == 0u);

    /* A backend that re-enters from setActiveHooks; the last state wins. */
    ol_strings_ui_backend be = ol_fakegame_strings_ui_backend;
    be.setActiveHooks = ReentrantSetActive;
    g_reentrantSvc = &f.svc;
    g_reentrantPushes = 0;
    CHECK(f.svc.SetBackend(&be, nullptr));
    /* The nested push (mask 0x8) finished before the outer one (mask 0):
     * the service pushes again, so the host holds the newest mask. */
    CHECK(g_reentrantPushes >= 3);
    CHECK(ol_fakegame_strings_ui_active_mask() == 0x8u);
    CHECK(f.t->addStatRangeProvider(kPluginA, 0, RangeWiden, nullptr, &h) == OL_OK);
    CHECK(ol_fakegame_strings_ui_active_mask() == (0x4u | 0x8u));
    g_reentrantSvc = nullptr;
}

/* ---- Threads: registrations race decision points -------------------------------- */

uint32_t OL_CALL RangeCount(const ol_stat_range_query*, int32_t* mn, int32_t* mx, void* ud) noexcept {
    static_cast<std::atomic<int>*>(ud)->fetch_add(1);
    *mn = 1;
    *mx = 2;
    return OL_DECIDE_HANDLED;
}

void test_threads() {
    Fixture f;
    std::atomic<int> calls{0};
    std::atomic<bool> stop{false};
    std::thread writer([&] {
        for (int i = 0; i < 2000; ++i) {
            ol_text_hook h{};
            if (f.t->addStatRangeProvider(kPluginB, i % 7, RangeCount, &calls, &h) == OL_OK) {
                f.t->setRangeVote(kPluginB, static_cast<uint32_t>(i % 3));
                f.t->removeHook(kPluginB, h);
            }
        }
        stop = true;
    });
    int rounds = 0;
    while (!stop.load() || rounds < 10) {
        int32_t mn = 0;
        int32_t mx = 0;
        const uint32_t d = f.svc.CoreHooks()->statRange(ol_unit_ref{4, 41}, 0, 0, 1, 0, &mn, &mx, &f.svc);
        CHECK(d == OL_DECIDE_PASS || (d == OL_DECIDE_HANDLED && mn == 1 && mx == 2));
        ++rounds;
    }
    writer.join();
    CHECK(f.svc.HookCount() == 0u);
    CHECK(ol_fakegame_strings_ui_active_mask() == 0u);
}

/* ---- Wave 1 resolvers ---------------------------------------------------------- */

void test_wave1_resolvers() {
#if defined(OL_STRINGS_UI_HAVE_BRIDGE)
    namespace units = openloader::units;
    namespace data = openloader::gamedata::v1;
    units::register_unit_service(nullptr, nullptr, nullptr, nullptr);
    data::register_data_service(nullptr, nullptr);
    const Resolvers r = wave1_resolvers();
    CHECK(r.unitToRef != nullptr && r.refToUnit != nullptr && r.tableName != nullptr);
    const ol_unit item = r.refToUnit(r.context, ol_unit_ref{OL_UNIT_ITEM, 41});
    CHECK(item.value != 0u);
    ol_unit_ref back{};
    CHECK(r.unitToRef(r.context, item, &back) && back.type == OL_UNIT_ITEM && back.id == 41u);
    CHECK(!r.unitToRef(r.context, ol_unit{0x7FFFFFFFull}, &back));
    char name[64];
    CHECK(!r.tableName(r.context, ol_table{0x7FFFFFFFull}, name, sizeof(name)));

    /* End to end over the bridge. */
    StringsUiService svc;
    SetCurrentService(&svc);
    ol_fakegame_strings_ui_reset();
    svc.SetResolvers(r);
    CHECK(svc.SetBackend(&ol_fakegame_strings_ui_backend, nullptr));
    char buf[128];
    size_t len = 0;
    CHECK(svc.Table()->getItemArtPath(kPluginA, item, buf, sizeof(buf), &len) == OL_OK);
    CHECK(std::strcmp(buf, "data/hd/global/ui/items/armor/helmet/cap_unique") == 0);
    SetCurrentService(nullptr);
    ol_fakegame_strings_ui_reset();
    units::unregister_unit_service();
    data::unregister_data_service();
#else
    std::printf("(wave1 resolvers: bridge not built, skipped)\n");
#endif
}

void test_register_entry_points() {
    ol_fakegame_strings_ui_reset();
    const ol_strings_ui_api* t =
        register_strings_ui_service(&ol_fakegame_strings_ui_backend, nullptr, TestResolvers(), nullptr);
    CHECK(t != nullptr && t->structSize == OL_STRINGS_UI_API_V1_SIZE);
    CHECK(CurrentService() == &strings_ui_service_instance());
    CHECK(ol_fakegame_strings_ui_bound() == 1);
    int64_t gold = 0;
    CHECK(t->getItemPrice(kPluginA, H(4, 42), OL_PRICE_SELL, ol_unit{0}, &gold) == OL_OK && gold == 750);
    unregister_strings_ui_service();
    CHECK(CurrentService() == nullptr);
    CHECK(t->getItemPrice(kPluginA, H(4, 42), OL_PRICE_SELL, ol_unit{0}, &gold) == OL_ERR_UNAVAILABLE);
    /* A bad backend registers unbound. */
    ol_strings_ui_backend bad = ol_fakegame_strings_ui_backend;
    bad.reserved = 9;
    t = register_strings_ui_service(&bad, nullptr, TestResolvers(), nullptr);
    CHECK(!strings_ui_service_instance().Bound());
    CHECK(t->getItemPrice(kPluginA, H(4, 42), OL_PRICE_SELL, ol_unit{0}, &gold) == OL_ERR_UNSUPPORTED);
    unregister_strings_ui_service();
    ol_fakegame_strings_ui_reset();
}

struct Case {
    const char* name;
    void (*fn)();
};

const Case kCases[] = {
    {"table_layout", test_table_layout},
    {"unbound_degrades", test_unbound_degrades},
    {"backend_validation", test_backend_validation},
    {"tt01_stat_formatters", test_tt01_stat_formatters},
    {"tt02_skill_tooltip_chain", test_tt02_skill_tooltip_chain},
    {"tt03_ranges_and_votes", test_tt03_ranges_and_votes},
    {"tt04_game_wording", test_tt04_game_wording},
    {"tt05_text_sinks", test_tt05_text_sinks},
    {"tt08_missing_strings", test_tt08_missing_strings},
    {"tt11_loader_range_lines", test_tt11_loader_range_lines},
    {"tt12_tooltip_bounds_and_events", test_tt12_tooltip_bounds_and_events},
    {"ui02_sheet_rows", test_ui02_sheet_rows},
    {"ui12_ui13_dt06_assets", test_ui12_ui13_dt06_assets},
    {"wu09_skills", test_wu09_skills},
    {"it16_stat_sources", test_it16_stat_sources},
    {"it17_it24_prices_and_collection", test_it17_it24_prices_and_collection},
    {"handles_and_unload", test_handles_and_unload},
    {"reentrant_callbacks", test_reentrant_callbacks},
    {"threads", test_threads},
    {"wave1_resolvers", test_wave1_resolvers},
    {"register_entry_points", test_register_entry_points},
};

} // namespace

int main(int argc, char** argv) {
    int ran = 0;
    for (const Case& c : kCases) {
        if (argc > 1 && std::strcmp(argv[1], c.name) != 0) continue;
        const int failedBefore = g_failed;
        c.fn();
        ++ran;
        std::printf("%s %s\n", g_failed == failedBefore ? "PASS" : "FAIL", c.name);
    }
    if (ran == 0) {
        std::fprintf(stderr, "unknown case: %s\n", argc > 1 ? argv[1] : "");
        return 2;
    }
    std::printf("%d case(s), %d check(s), %d failure(s)\n", ran, g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
