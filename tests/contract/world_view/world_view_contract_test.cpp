/* SPDX-License-Identifier: MIT
 * Contract suite of the world view service (OL_SERVICE_WORLD_VIEW, 1600):
 * WU-10 projections, WU-11 line of sight, LG-03 level facts, TT-07 unit
 * display hooks, IT-11 ground labels and show-items votes, structSize
 * handling (output structs, struct arrays, a truncated backend), graceful
 * degradation while unbound, re-entrant plugin and host callbacks, thread
 * tags and plugin unload. Driven through the fakegame's
 * ol_world_view_backend (tests/fakegame/sites/automap).
 *
 * CHECK is always active; the suite runs the same under -O2 -DNDEBUG.
 */
#include "contract_support.h"

#include <openloader/world_view/text_sink.h>

#include <atomic>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

using openloader::world_view::HookKind;
using openloader::world_view::ScratchSink;
using openloader::world_view::WorldViewService;
using contract::kPluginA;
using contract::kPluginB;
using contract::kPluginC;

namespace {

int g_userDataTag = 0;

struct Fixture {
    contract::Recorder rec;
    WorldViewService svc;
    const ol_world_view_api* api = nullptr;

    explicit Fixture(bool bind = true) {
        fg_automap::reset();
        svc.SetEventSink(contract::Recorder::Event, &rec);
        svc.SetLogSink(contract::Recorder::Log, &rec);
        api = svc.Table();
        if (bind) CHECK(svc.SetBackend(fg_automap::backend(), &g_userDataTag) == OL_OK);
    }
};

ol_view_point pt(int32_t x, int32_t y) { return ol_view_point{x, y}; }

// ---- Plugin callbacks ------------------------------------------------------

std::vector<std::string> g_order;

uint32_t OL_CALL displayPassRed(const ol_unit_display_query*, ol_color* outColor, const ol_uix_text_sink* lines,
                                void*) OL_NOEXCEPT {
    g_order.push_back("A");
    *outColor = OL_COLOR_ARGB(255, 255, 0, 0);
    lines->append(lines->context, "ignored", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}

ol_unit_display_query g_lastQuery{};

uint32_t OL_CALL displayFirst(const ol_unit_display_query* q, ol_color*, const ol_uix_text_sink*, void*) OL_NOEXCEPT {
    g_order.push_back("B");
    g_lastQuery = *q;
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL displayHandledGold(const ol_unit_display_query*, ol_color* outColor, const ol_uix_text_sink* lines,
                                    void*) OL_NOEXCEPT {
    g_order.push_back("C");
    *outColor = OL_COLOR_ARGB(255, 199, 179, 119);
    lines->append(lines->context, "Line1\nLine2", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}

uint32_t OL_CALL displayNever(const ol_unit_display_query*, ol_color*, const ol_uix_text_sink*, void*) OL_NOEXCEPT {
    g_order.push_back("never");
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL displayConsume(const ol_unit_display_query*, ol_color* outColor, const ol_uix_text_sink*,
                                void*) OL_NOEXCEPT {
    g_order.push_back("consume");
    *outColor = 0x12345678u;
    return OL_DECIDE_CONSUME;
}

uint32_t OL_CALL displayCount(const ol_unit_display_query*, ol_color*, const ol_uix_text_sink*, void* ud) OL_NOEXCEPT {
    ++*static_cast<int*>(ud);
    return OL_DECIDE_PASS;
}

// ---- Fixture-free checks -----------------------------------------------------

static_assert(OL_WORLD_VIEW_API_V1_SIZE == 120u);
static_assert(OL_WORLD_VIEW_CORE_HOOKS_V1_SIZE == 64u);
static_assert(OL_WORLD_VIEW_BACKEND_V1_SIZE == 184u);
static_assert(sizeof(ol_cursor_info) == 32u && sizeof(ol_view_area) == 24u);
static_assert(sizeof(ol_level_exit) == 24u && sizeof(ol_level_preset) == 24u);
static_assert(sizeof(ol_ground_label) == 24u && sizeof(ol_ground_label_query) == 40u);
static_assert(sizeof(ol_unit_display_query) == 24u);

void test_table_layout() {
    Fixture f(false);
    CHECK(f.api->structSize == OL_WORLD_VIEW_API_V1_SIZE);
    CHECK(f.api->version == OL_WORLD_VIEW_VERSION);
    CHECK(f.api->version == OL_CLIENT_API_VERSION);
    CHECK(OL_STRUCT_HAS_FIELD(f.api, ol_world_view_api, removeHook));
    CHECK(f.api->project && f.api->getCursor && f.api->getVisibleArea && f.api->lineOfSight &&
          f.api->unitLineOfSight && f.api->enumExits && f.api->enumPresets && f.api->getMapSeed &&
          f.api->addUnitDisplayHook && f.api->addGroundLabelFilter && f.api->setShowItemsVote &&
          f.api->getShowItems && f.api->setShowHiddenItems && f.api->removeHook);
    const ol_world_view_core_hooks* hooks = f.svc.CoreHooks();
    CHECK(hooks->structSize == OL_WORLD_VIEW_CORE_HOOKS_V1_SIZE);
    CHECK(hooks->reserved == 0);
    CHECK(hooks->unitDisplay && hooks->groundLabel && hooks->automapHeader && hooks->terrorLabel &&
          hooks->automapChanged && hooks->terrorZonesChanged && hooks->showItemsChanged);
}

void test_unbound_degrades() {
    ol_world_view_api copy{};
    {
        Fixture f(false);
        const ol_world_view_api* api = f.api;
        ol_view_point out{};
        CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(1, 1), &out) == OL_ERR_UNAVAILABLE);
        ol_cursor_info cursor{};
        cursor.structSize = sizeof(cursor);
        CHECK(api->getCursor(kPluginA, &cursor) == OL_ERR_UNAVAILABLE);
        ol_view_area area{};
        area.structSize = sizeof(area);
        CHECK(api->getVisibleArea(kPluginA, &area) == OL_ERR_UNAVAILABLE);
        int32_t visible = -1;
        CHECK(api->lineOfSight(kPluginA, pt(0, 0), pt(1, 1), 0, &visible) == OL_ERR_UNAVAILABLE);
        const ol_unit p = contract::unitHandle(OL_UNIT_PLAYER, 1);
        CHECK(api->unitLineOfSight(kPluginA, p, p, 0, &visible) == OL_ERR_UNAVAILABLE);
        CHECK(visible == -1);
        uint32_t count = 7;
        CHECK(api->enumExits(kPluginA, 10, nullptr, 0, &count) == OL_ERR_UNAVAILABLE);
        CHECK(api->enumPresets(kPluginA, 10, nullptr, 0, &count) == OL_ERR_UNAVAILABLE);
        uint32_t seed = 0;
        CHECK(api->getMapSeed(kPluginA, &seed) == OL_ERR_UNAVAILABLE);
        int32_t shown = -1;
        CHECK(api->getShowItems(kPluginA, &shown) == OL_ERR_UNAVAILABLE);

        // Plugin records are kept while unbound.
        ol_view_hook hook{};
        CHECK(api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &hook) == OL_OK);
        CHECK(!OL_HANDLE_IS_NULL(hook));
        CHECK(api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_ON) == OL_OK);
        CHECK(fg_automap::state().bindCalls == 0);

        // Bind: the host learns both.
        CHECK(f.svc.SetBackend(fg_automap::backend(), &g_userDataTag) == OL_OK);
        CHECK(f.svc.Bound());
        CHECK(fg_automap::state().bindCalls == 1);
        CHECK(fg_automap::state().activeMask == 0x1u);
        CHECK(fg_automap::state().vote == OL_SHOW_ITEMS_VOTE_ON);
        CHECK(api->getMapSeed(kPluginA, &seed) == OL_OK && seed == fg_automap::kMapSeed);

        // Unbind: back to UNAVAILABLE, records still there.
        CHECK(f.svc.SetBackend(nullptr, nullptr) == OL_OK);
        CHECK(!f.svc.Bound());
        CHECK(api->getMapSeed(kPluginA, &seed) == OL_ERR_UNAVAILABLE);
        CHECK(f.svc.ActiveHookMask() == 0x1u);
        copy = *api;
    }
    // No live service at all: the table still answers, UNAVAILABLE.
    uint32_t seed = 0;
    CHECK(openloader::world_view::CurrentWorldViewService() == nullptr);
    CHECK(copy.getMapSeed(kPluginA, &seed) == OL_ERR_UNAVAILABLE);
    ol_view_hook hook{};
    CHECK(copy.addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &hook) == OL_ERR_UNAVAILABLE);
}

int32_t OL_CALL failingBind(const ol_world_view_core_hooks*, void*, void*) OL_NOEXCEPT { return OL_ERR_DENIED; }

void test_backend_validation() {
    Fixture f(false);
    ol_world_view_backend be = *fg_automap::backend();

    be.reserved = 1;
    CHECK(f.svc.SetBackend(&be, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(!f.svc.Bound());
    be.reserved = 0;

    be.structSize = 4;
    CHECK(f.svc.SetBackend(&be, nullptr) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(!f.svc.Bound());

    be.structSize = OL_WORLD_VIEW_BACKEND_V1_SIZE;
    be.bindCore = failingBind;
    CHECK(f.svc.SetBackend(&be, nullptr) == OL_ERR_DENIED);
    CHECK(!f.svc.Bound());
    be.bindCore = fg_automap::backend()->bindCore;

    // structSize is honoured: slots past it are unsupported, slots before
    // it work.
    be.structSize = static_cast<uint32_t>(offsetof(ol_world_view_backend, getVisibleArea));
    CHECK(f.svc.SetBackend(&be, &g_userDataTag) == OL_OK);
    ol_view_point out{};
    CHECK(f.api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(100, 200), &out) == OL_OK);
    CHECK(out.x == 400 && out.y == 300);
    ol_view_area area{};
    area.structSize = sizeof(area);
    CHECK(f.api->getVisibleArea(kPluginA, &area) == OL_ERR_UNSUPPORTED);
    uint32_t seed = 0;
    CHECK(f.api->getMapSeed(kPluginA, &seed) == OL_ERR_UNSUPPORTED);
    CHECK(fg_automap::state().lastUserData == &g_userDataTag);

    // A NULL slot is unsupported too.
    be.structSize = OL_WORLD_VIEW_BACKEND_V1_SIZE;
    be.lineOfSight = nullptr;
    be.setShowItems = nullptr;
    CHECK(f.svc.SetBackend(&be, nullptr) == OL_OK);
    int32_t visible = 0;
    CHECK(f.api->lineOfSight(kPluginA, pt(0, 0), pt(1, 1), 0, &visible) == OL_ERR_UNSUPPORTED);
    CHECK(f.api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_ON) == OL_ERR_UNSUPPORTED);
    CHECK(f.api->setShowHiddenItems(kPluginA, 1) == OL_ERR_UNSUPPORTED);

    // Without bindCore no decision point can reach the core: hooks are
    // unsupported.
    be.bindCore = nullptr;
    CHECK(f.svc.SetBackend(&be, nullptr) == OL_OK);
    ol_view_hook hook{};
    CHECK(f.api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &hook) == OL_ERR_UNSUPPORTED);
}

// ---- WU-10 ----------------------------------------------------------------

void test_project_world_screen() {
    Fixture f;
    const auto* api = f.api;
    ol_view_point out{};
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(100, 200), &out) == OL_OK);
    CHECK(out.x == 400 && out.y == 300); // the camera is the viewport centre

    const ol_view_point samples[] = {pt(100, 200), pt(101, 200), pt(100, 201), pt(120, 180), pt(80, 230),
                                     pt(-5, 7),    pt(250, 260), pt(99, 199)};
    for (const auto& w : samples) {
        ol_view_point s{};
        CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, w, &s) == OL_OK);
        const int32_t dx = w.x - fg_automap::kCameraX;
        const int32_t dy = w.y - fg_automap::kCameraY;
        CHECK(s.x == (dx - dy) * 16 + 400);
        CHECK(s.y == (dx + dy) * 8 + 300);
        ol_view_point back{};
        CHECK(api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_WORLD, s, &back) == OL_OK);
        CHECK(back.x == w.x && back.y == w.y);
        // The projected point is the tile's top vertex: pixels just below it
        // map to the same tile, the pixel just above to the tile north of it.
        CHECK(api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_WORLD, pt(s.x, s.y + 2), &back) == OL_OK);
        CHECK(back.x == w.x && back.y == w.y);
        CHECK(api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_WORLD, pt(s.x + 1, s.y + 3), &back) == OL_OK);
        CHECK(back.x == w.x && back.y == w.y);
        CHECK(api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_WORLD, pt(s.x, s.y - 1), &back) == OL_OK);
        CHECK(back.x == w.x - 1 && back.y == w.y - 1);
    }
    // One step east in the world is (+16, +8) on screen.
    ol_view_point a{};
    ol_view_point b{};
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(110, 200), &a) == OL_OK);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(111, 200), &b) == OL_OK);
    CHECK(b.x - a.x == 16 && b.y - a.y == 8);

    // Same space: identity without a host projection.
    int projectCalls = 0;
    static int* s_calls = nullptr;
    s_calls = &projectCalls;
    fg_automap::state().onBackendCall = [](const char* slot) {
        if (std::string(slot) == "project") ++*s_calls;
    };
    CHECK(api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_SCREEN, pt(-3, 9), &out) == OL_OK);
    CHECK(out.x == -3 && out.y == 9);
    CHECK(projectCalls == 0);
    fg_automap::state().onBackendCall = nullptr;

    CHECK(api->project(kPluginA, 0, OL_SPACE_SCREEN, pt(0, 0), &out) == OL_ERR_INVALID_ARG);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, 4, pt(0, 0), &out) == OL_ERR_INVALID_ARG);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(0, 0), nullptr) == OL_ERR_INVALID_ARG);
}

void test_project_automap() {
    Fixture f;
    const auto* api = f.api;
    int projectCalls = 0;
    static int* s_calls = nullptr;
    s_calls = &projectCalls;
    fg_automap::state().onBackendCall = [](const char* slot) {
        if (std::string(slot) == "project") ++*s_calls;
    };
    ol_view_point out{-1, -1};
    // Closed: UNAVAILABLE, decided by the core before the host projects.
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, pt(100, 200), &out) == OL_ERR_UNAVAILABLE);
    CHECK(api->project(kPluginA, OL_SPACE_AUTOMAP, OL_SPACE_SCREEN, pt(400, 300), &out) == OL_ERR_UNAVAILABLE);
    CHECK(api->project(kPluginA, OL_SPACE_AUTOMAP, OL_SPACE_AUTOMAP, pt(400, 300), &out) == OL_ERR_UNAVAILABLE);
    CHECK(projectCalls == 0);
    CHECK(out.x == -1 && out.y == -1);
    fg_automap::state().onBackendCall = nullptr;

    // Full screen at 100%: step 4 around (400, 300).
    fg_automap::setAutomap(1, OL_AUTOMAP_MODE_FULL, 100);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, pt(100, 200), &out) == OL_OK);
    CHECK(out.x == 400 && out.y == 300);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, pt(101, 200), &out) == OL_OK);
    CHECK(out.x == 404 && out.y == 302);
    const ol_view_point samples[] = {pt(90, 190), pt(130, 210), pt(100, 260), pt(60, 200)};
    for (const auto& w : samples) {
        ol_view_point m{};
        ol_view_point back{};
        CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, w, &m) == OL_OK);
        CHECK(api->project(kPluginA, OL_SPACE_AUTOMAP, OL_SPACE_WORLD, m, &back) == OL_OK);
        CHECK(back.x == w.x && back.y == w.y);
        // Screen -> automap is world -> automap of the screen point's tile.
        ol_view_point s{};
        ol_view_point viaScreen{};
        CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, w, &s) == OL_OK);
        CHECK(api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_AUTOMAP, s, &viaScreen) == OL_OK);
        CHECK(viaScreen.x == m.x && viaScreen.y == m.y);
    }

    // The minimap's clip centre and a doubled zoom.
    fg_automap::setAutomap(1, OL_AUTOMAP_MODE_MINIMAP, 200);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, pt(100, 200), &out) == OL_OK);
    CHECK(out.x == 700 && out.y == 75);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, pt(101, 200), &out) == OL_OK);
    CHECK(out.x == 708 && out.y == 79);
    CHECK(f.rec.count(OL_EVENT_AUTOMAP_STATE) == 2);

    fg_automap::setAutomap(0, OL_AUTOMAP_MODE_FULL, 100);
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_AUTOMAP, pt(100, 200), &out) == OL_ERR_UNAVAILABLE);
    CHECK(f.rec.count(OL_EVENT_AUTOMAP_STATE) == 3);
}

void test_cursor_structsize() {
    Fixture f;
    const auto* api = f.api;
    // Point at the monster at (95, 200).
    ol_view_point s{};
    CHECK(api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(95, 200), &s) == OL_OK);
    fg_automap::setCursor(s.x + 2, s.y + 1, 0);

    ol_cursor_info c{};
    c.structSize = sizeof(c);
    CHECK(api->getCursor(kPluginA, &c) == OL_OK);
    CHECK(c.structSize == sizeof(ol_cursor_info));
    CHECK(c.overUi == 0);
    CHECK(c.screen.x == s.x + 2 && c.screen.y == s.y + 1);
    CHECK(c.world.x == 95 && c.world.y == 200);
    CHECK(!OL_HANDLE_IS_NULL(c.hovered));
    CHECK(c.hovered.value == contract::unitHandle(OL_UNIT_MONSTER, 3).value);

    // A truncated (older) caller: only the bytes that fit are written.
    unsigned char raw[sizeof(ol_cursor_info)];
    std::memset(raw, 0xCD, sizeof(raw));
    const uint32_t small = 8;
    std::memcpy(raw, &small, sizeof(small));
    CHECK(api->getCursor(kPluginA, reinterpret_cast<ol_cursor_info*>(raw)) == OL_OK);
    uint32_t written = 0;
    uint32_t overUi = 0xFFFFFFFFu;
    std::memcpy(&written, raw, 4);
    std::memcpy(&overUi, raw + 4, 4);
    CHECK(written == 8);
    CHECK(overUi == 0);
    bool untouched = true;
    for (size_t i = 8; i < sizeof(raw); ++i) untouched = untouched && raw[i] == 0xCD;
    CHECK(untouched);

    // A newer caller with a bigger struct: the core writes what it knows.
    unsigned char big[sizeof(ol_cursor_info) + 16];
    std::memset(big, 0xEE, sizeof(big));
    const uint32_t bigSize = sizeof(big);
    std::memcpy(big, &bigSize, 4);
    CHECK(api->getCursor(kPluginA, reinterpret_cast<ol_cursor_info*>(big)) == OL_OK);
    std::memcpy(&written, big, 4);
    CHECK(written == sizeof(ol_cursor_info));
    CHECK(big[sizeof(ol_cursor_info)] == 0xEE);

    c = ol_cursor_info{};
    CHECK(api->getCursor(kPluginA, &c) == OL_ERR_BAD_STRUCT_SIZE); // structSize 0
    CHECK(api->getCursor(kPluginA, nullptr) == OL_ERR_INVALID_ARG);

    // Over a UI element: no hovered unit.
    fg_automap::setCursor(s.x, s.y, 1);
    c = ol_cursor_info{};
    c.structSize = sizeof(c);
    CHECK(api->getCursor(kPluginA, &c) == OL_OK);
    CHECK(c.overUi == 1);
    CHECK(OL_HANDLE_IS_NULL(c.hovered));
    // Over empty ground: none either.
    fg_automap::setCursor(400, 300 + 8 * 6, 0);
    CHECK(api->getCursor(kPluginA, &c) == OL_OK);
    CHECK(OL_HANDLE_IS_NULL(c.hovered));
}

void test_visible_area() {
    Fixture f;
    ol_view_area a{};
    a.structSize = sizeof(a);
    CHECK(f.api->getVisibleArea(kPluginA, &a) == OL_OK);
    CHECK(a.structSize == sizeof(ol_view_area));
    CHECK(a.areaId == 10);
    // min <= max even though the host reported the corners swapped.
    CHECK(a.worldMin.x <= a.worldMax.x && a.worldMin.y <= a.worldMax.y);
    CHECK(a.worldMin.x <= fg_automap::kCameraX && fg_automap::kCameraX <= a.worldMax.x);
    CHECK(a.worldMin.y <= fg_automap::kCameraY && fg_automap::kCameraY <= a.worldMax.y);
    // The rectangle is the bounding box of the four viewport corners.
    const ol_view_point corners[] = {pt(0, 0), pt(799, 0), pt(0, 599), pt(799, 599)};
    int32_t minX = INT32_MAX, minY = INT32_MAX, maxX = INT32_MIN, maxY = INT32_MIN;
    for (const auto& c : corners) {
        ol_view_point w{};
        CHECK(f.api->project(kPluginA, OL_SPACE_SCREEN, OL_SPACE_WORLD, c, &w) == OL_OK);
        minX = w.x < minX ? w.x : minX;
        minY = w.y < minY ? w.y : minY;
        maxX = w.x > maxX ? w.x : maxX;
        maxY = w.y > maxY ? w.y : maxY;
    }
    CHECK(a.worldMin.x == minX && a.worldMin.y == minY && a.worldMax.x == maxX && a.worldMax.y == maxY);

    ol_view_area tiny{};
    tiny.structSize = 4;
    CHECK(f.api->getVisibleArea(kPluginA, &tiny) == OL_OK);
    CHECK(tiny.structSize == 4 && tiny.areaId == 0);
}

// ---- WU-11 ----------------------------------------------------------------

int32_t los(const ol_world_view_api* api, ol_view_point a, ol_view_point b, uint32_t flags) {
    int32_t visible = -1;
    const ol_result rc = api->lineOfSight(kPluginA, a, b, flags, &visible);
    CHECK(rc == OL_OK);
    return visible;
}

void test_line_of_sight() {
    Fixture f;
    const auto* api = f.api;
    const ol_view_point player = pt(100, 200);
    // The wall at x = 110 blocks everything.
    CHECK(los(api, player, pt(120, 200), 0) == 0);
    CHECK(los(api, player, pt(120, 200), OL_LOS_MISSILE) == 0);
    CHECK(los(api, player, pt(120, 200), OL_LOS_WALK) == 0);
    // The grate at x = 90: seen through, not shot or walked through.
    CHECK(los(api, player, pt(80, 200), 0) == 1);
    CHECK(los(api, player, pt(80, 200), OL_LOS_MISSILE) == 0);
    CHECK(los(api, player, pt(80, 200), OL_LOS_WALK) == 0);
    // The water at y = 215: seen and shot across, not walked.
    CHECK(los(api, player, pt(100, 220), 0) == 1);
    CHECK(los(api, player, pt(100, 220), OL_LOS_MISSILE) == 1);
    CHECK(los(api, player, pt(100, 220), OL_LOS_WALK) == 0);
    CHECK(los(api, player, pt(100, 220), OL_LOS_MISSILE | OL_LOS_WALK) == 0);
    // Open ground, diagonals included; symmetric for the open case.
    CHECK(los(api, player, pt(95, 200), OL_LOS_MISSILE | OL_LOS_WALK) == 1);
    CHECK(los(api, pt(95, 200), player, OL_LOS_MISSILE | OL_LOS_WALK) == 1);
    CHECK(los(api, player, pt(108, 192), 0) == 1);
    // A line that only grazes past the wall's end is clear.
    CHECK(los(api, player, pt(120, 230), 0) == 1);
    // The same point.
    CHECK(los(api, player, player, OL_LOS_WALK) == 1);

    int32_t visible = 5;
    CHECK(api->lineOfSight(kPluginA, player, pt(1, 1), 0x4u, &visible) == OL_ERR_INVALID_ARG);
    CHECK(visible == 5);
    CHECK(api->lineOfSight(kPluginA, player, pt(1, 1), 0, nullptr) == OL_ERR_INVALID_ARG);
}

void test_unit_line_of_sight() {
    Fixture f;
    const auto* api = f.api;
    const ol_unit player = contract::unitHandle(OL_UNIT_PLAYER, 1);
    const ol_unit behindWall = contract::unitHandle(OL_UNIT_MONSTER, 2);
    const ol_unit open = contract::unitHandle(OL_UNIT_MONSTER, 3);
    const ol_unit chest = contract::unitHandle(OL_UNIT_OBJECT, 7);
    const ol_unit item = contract::unitHandle(OL_UNIT_ITEM, 9);
    int32_t v = -1;
    CHECK(api->unitLineOfSight(kPluginA, player, behindWall, 0, &v) == OL_OK && v == 0);
    CHECK(api->unitLineOfSight(kPluginA, player, open, 0, &v) == OL_OK && v == 1);
    CHECK(api->unitLineOfSight(kPluginA, player, chest, 0, &v) == OL_OK && v == 1);
    CHECK(api->unitLineOfSight(kPluginA, player, chest, OL_LOS_MISSILE, &v) == OL_OK && v == 0);
    CHECK(api->unitLineOfSight(kPluginA, player, item, OL_LOS_MISSILE, &v) == OL_OK && v == 1);
    CHECK(api->unitLineOfSight(kPluginA, player, item, OL_LOS_WALK, &v) == OL_OK && v == 0);

    // A handle the registry never issued is stale; a null one is invalid.
    v = -1;
    CHECK(api->unitLineOfSight(kPluginA, player, ol_unit{0x7FFFFFFFull}, 0, &v) == OL_ERR_STALE_HANDLE);
    CHECK(api->unitLineOfSight(kPluginA, ol_unit{0}, player, 0, &v) == OL_ERR_INVALID_ARG);
    CHECK(v == -1);
    // A live handle the game does not know: the host's answer passes through.
    const ol_unit ghost = contract::unitHandle(OL_UNIT_MONSTER, 99);
    CHECK(api->unitLineOfSight(kPluginA, player, ghost, 0, &v) == OL_ERR_NOT_FOUND);
    CHECK(api->unitLineOfSight(kPluginA, player, open, 0x10u, &v) == OL_ERR_INVALID_ARG);
}

// ---- LG-03 ----------------------------------------------------------------

void test_level_facts() {
    Fixture f;
    const auto* api = f.api;
    uint32_t count = 0;
    CHECK(api->enumExits(kPluginA, 10, nullptr, 0, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3);

    ol_level_exit exits[3] = {};
    exits[0].structSize = sizeof(ol_level_exit);
    CHECK(api->enumExits(kPluginA, 10, exits, 3, &count) == OL_OK);
    CHECK(count == 3);
    for (const auto& e : exits) CHECK(e.structSize == sizeof(ol_level_exit) && e.reserved == 0);
    CHECK(exits[0].kind == OL_EXIT_EDGE && exits[0].targetArea == 11 && exits[0].world.x == 150);
    CHECK(exits[1].kind == OL_EXIT_DOOR && exits[1].targetArea == 12);
    CHECK(exits[2].kind == OL_EXIT_WAYPOINT && exits[2].world.x == 105 && exits[2].world.y == 195);

    // Short buffer: the first entries, the total, BUFFER_TOO_SMALL.
    ol_level_exit two[3] = {};
    two[0].structSize = sizeof(ol_level_exit);
    two[2].kind = 0xABCDu;
    CHECK(api->enumExits(kPluginA, 10, two, 2, &count) == OL_ERR_BUFFER_TOO_SMALL);
    CHECK(count == 3);
    CHECK(two[1].kind == OL_EXIT_DOOR);
    CHECK(two[2].kind == 0xABCDu);

    // An older caller's 16-byte elements: element 0's structSize is the stride.
    unsigned char raw[3 * 16 + 4];
    std::memset(raw, 0x5A, sizeof(raw));
    const uint32_t stride = 16;
    std::memcpy(raw, &stride, 4);
    CHECK(api->enumExits(kPluginA, 10, reinterpret_cast<ol_level_exit*>(raw), 3, &count) == OL_OK);
    for (uint32_t i = 0; i < 3; ++i) {
        uint32_t size = 0, kind = 0, target = 0, reserved = 1;
        std::memcpy(&size, raw + i * 16, 4);
        std::memcpy(&kind, raw + i * 16 + 4, 4);
        std::memcpy(&target, raw + i * 16 + 8, 4);
        std::memcpy(&reserved, raw + i * 16 + 12, 4);
        CHECK(size == 16 && kind == exits[i].kind && target == exits[i].targetArea && reserved == 0);
    }
    CHECK(raw[48] == 0x5A); // nothing past the caller's array

    ol_level_exit bad[1] = {};
    bad[0].structSize = 2;
    CHECK(api->enumExits(kPluginA, 10, bad, 1, &count) == OL_ERR_BAD_STRUCT_SIZE);
    CHECK(api->enumExits(kPluginA, 10, nullptr, 2, &count) == OL_ERR_INVALID_ARG);
    CHECK(api->enumExits(kPluginA, 10, exits, 3, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(api->enumExits(kPluginA, 12, nullptr, 0, &count) == OL_OK && count == 0);
    CHECK(api->enumExits(kPluginA, 99, nullptr, 0, &count) == OL_ERR_NOT_FOUND);

    ol_level_preset presets[8] = {};
    presets[0].structSize = sizeof(ol_level_preset);
    CHECK(api->enumPresets(kPluginA, 10, presets, 8, &count) == OL_OK);
    CHECK(count == 4);
    CHECK(presets[0].presetType == OL_UNIT_OBJECT && presets[0].classId == 2 && presets[0].world.x == 96);
    CHECK(presets[2].presetType == OL_UNIT_MONSTER && presets[2].classId == 250);
    CHECK(presets[3].structSize == sizeof(ol_level_preset));
    CHECK(api->enumPresets(kPluginA, 11, presets, 8, &count) == OL_OK && count == 0);
    CHECK(api->enumPresets(kPluginA, 77, presets, 8, &count) == OL_ERR_NOT_FOUND);

    uint32_t seed = 0;
    CHECK(api->getMapSeed(kPluginA, &seed) == OL_OK && seed == fg_automap::kMapSeed);
    CHECK(api->getMapSeed(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

// ---- TT-07 ----------------------------------------------------------------

void test_unit_display_chain() {
    Fixture f;
    const auto* api = f.api;
    // No hook: the host is told not to call and the name is untouched.
    CHECK(fg_automap::state().activeMask == 0);
    ol_color color = 0xFFFFFFFFu;
    std::string lines;
    CHECK(fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_MONSTER, 2}, &color, &lines) == OL_DECIDE_PASS);
    CHECK(color == 0xFFFFFFFFu && lines.empty());

    ol_view_hook a{}, b{}, c{}, d{};
    CHECK(api->addUnitDisplayHook(kPluginA, 10, displayPassRed, nullptr, &a) == OL_OK);
    CHECK(api->addUnitDisplayHook(kPluginB, -5, displayFirst, nullptr, &b) == OL_OK);
    CHECK(api->addUnitDisplayHook(kPluginC, 10, displayHandledGold, nullptr, &c) == OL_OK);
    CHECK(api->addUnitDisplayHook(kPluginA, 20, displayNever, nullptr, &d) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0x1u);

    g_order.clear();
    color = 0xFFFFFFFFu;
    CHECK(fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_MONSTER, 2}, &color, &lines) == OL_DECIDE_HANDLED);
    // Lower priority first, ties in registration order; HANDLED stops.
    CHECK(g_order.size() == 3);
    CHECK(g_order.size() == 3 && g_order[0] == "B" && g_order[1] == "A" && g_order[2] == "C");
    CHECK(color == OL_COLOR_ARGB(255, 199, 179, 119));
    CHECK(lines == "Line1\nLine2"); // the PASS link's line is dropped
    CHECK(g_lastQuery.structSize == sizeof(ol_unit_display_query));
    CHECK(g_lastQuery.unitType == OL_UNIT_MONSTER);
    CHECK(g_lastQuery.defaultColor == 0xFFFFFFFFu);
    CHECK(g_lastQuery.unit.value == contract::unitHandle(OL_UNIT_MONSTER, 2).value);

    // Without the HANDLED link every link passes and nothing changes.
    CHECK(api->removeHook(kPluginC, c) == OL_OK);
    g_order.clear();
    color = 0xFF00FF00u;
    CHECK(fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_PLAYER, 1}, &color, &lines) == OL_DECIDE_PASS);
    CHECK(g_order.size() == 3 && g_order[2] == "never");
    CHECK(color == 0xFF00FF00u && lines.empty());

    CHECK(api->removeHook(kPluginA, a) == OL_OK);
    CHECK(api->removeHook(kPluginB, b) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0x1u);
    CHECK(api->removeHook(kPluginA, d) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0);
}

void test_consume_as_pass() {
    Fixture f;
    ol_view_hook a{}, b{};
    int counted = 0;
    CHECK(f.api->addUnitDisplayHook(kPluginA, 0, displayConsume, nullptr, &a) == OL_OK);
    CHECK(f.api->addUnitDisplayHook(kPluginB, 1, displayCount, &counted, &b) == OL_OK);
    for (int i = 0; i < 2; ++i) {
        ol_color color = 0xFFFFFFFFu;
        std::string lines;
        CHECK(fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_PLAYER, 1}, &color, &lines) == OL_DECIDE_PASS);
        CHECK(color == 0xFFFFFFFFu); // CONSUME is not allowed here: PASS, colour discarded
    }
    CHECK(counted == 2);
    CHECK(f.rec.logs.size() == 1); // one line per hook
}

// ---- IT-11 ----------------------------------------------------------------

ol_ground_label g_seenStock{};
std::string g_seenText;

uint32_t OL_CALL labelPassChanges(const ol_ground_label_query* q, ol_ground_label* outLabel,
                                  const ol_uix_text_sink* text, void*) OL_NOEXCEPT {
    g_seenStock = *outLabel;
    char buf[128] = {};
    size_t len = 0;
    text->read(text->context, buf, sizeof(buf), &len);
    g_seenText.assign(buf, len);
    (void)q;
    outLabel->textColor = 0x11111111u;
    text->append(text->context, " junk", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL labelHandled(const ol_ground_label_query* q, ol_ground_label* outLabel, const ol_uix_text_sink* text,
                              void*) OL_NOEXCEPT {
    if (outLabel->textColor != q->stock.textColor) return OL_DECIDE_PASS; // starts as stock
    outLabel->textColor = 0xFFFF8000u;
    outLabel->borderColor = 0xFFFFFFFFu;
    outLabel->flags = OL_GROUND_LABEL_NO_PICKUP_CLICK | OL_GROUND_LABEL_ALWAYS;
    text->clear(text->context);
    text->append(text->context, "Short Sword [2]", OL_TEXT_NUL_TERMINATED);
    return OL_DECIDE_HANDLED;
}

uint32_t OL_CALL labelHideClassic(const ol_ground_label_query* q, ol_ground_label*, const ol_uix_text_sink*,
                                  void*) OL_NOEXCEPT {
    return q->classicMode != 0 ? OL_DECIDE_CONSUME : OL_DECIDE_PASS;
}

ol_unit g_seenItem{};
uint32_t OL_CALL labelRecordItem(const ol_ground_label_query* q, ol_ground_label*, const ol_uix_text_sink*,
                                 void*) OL_NOEXCEPT {
    g_seenItem = q->item;
    return OL_DECIDE_PASS;
}

void test_ground_label() {
    Fixture f;
    const auto* api = f.api;
    ol_view_hook hide{}, rec{}, pass{}, handled{};
    CHECK(api->addGroundLabelFilter(kPluginA, -10, labelHideClassic, nullptr, &hide) == OL_OK);
    CHECK(api->addGroundLabelFilter(kPluginA, -5, labelRecordItem, nullptr, &rec) == OL_OK);
    CHECK(api->addGroundLabelFilter(kPluginB, 0, labelPassChanges, nullptr, &pass) == OL_OK);
    CHECK(api->addGroundLabelFilter(kPluginC, 5, labelHandled, nullptr, &handled) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0x2u);

    ol_ground_label label{};
    label.structSize = sizeof(label);
    label.textColor = 0xFFC0C0C0u;
    std::string text = "Short Sword";
    CHECK(fg_automap::drawGroundLabel(ol_unit_ref{OL_UNIT_ITEM, 9}, 0, &label, &text) == OL_DECIDE_HANDLED);
    CHECK(g_seenStock.textColor == 0xFFC0C0C0u && g_seenStock.structSize == sizeof(ol_ground_label));
    CHECK(g_seenText == "Short Sword"); // the text sink starts as the stock text
    CHECK(g_seenItem.value == contract::unitHandle(OL_UNIT_ITEM, 9).value);
    CHECK(label.textColor == 0xFFFF8000u && label.borderColor == 0xFFFFFFFFu);
    CHECK(label.flags == (OL_GROUND_LABEL_NO_PICKUP_CLICK | OL_GROUND_LABEL_ALWAYS));
    CHECK(label.structSize == sizeof(ol_ground_label));
    CHECK(text == "Short Sword [2]"); // " junk" from the PASS link is not kept

    // CONSUME hides the label and leaves the stock values alone.
    ol_ground_label classic{};
    classic.structSize = sizeof(classic);
    classic.textColor = 0xFF0000FFu;
    std::string classicText = "Gold";
    CHECK(fg_automap::drawGroundLabel(ol_unit_ref{OL_UNIT_ITEM, 9}, 1, &classic, &classicText) == OL_DECIDE_CONSUME);
    CHECK(classic.textColor == 0xFF0000FFu && classicText == "Gold");

    // A host with a shorter ol_ground_label: bytes past its structSize stay.
    unsigned char raw[sizeof(ol_ground_label)];
    std::memset(raw, 0x77, sizeof(raw));
    const uint32_t hostSize = static_cast<uint32_t>(offsetof(ol_ground_label, backColor));
    std::memcpy(raw, &hostSize, 4);
    const uint32_t zero = 0;
    std::memcpy(raw + 4, &zero, 4);
    const ol_color grey = 0xFFC0C0C0u;
    std::memcpy(raw + offsetof(ol_ground_label, textColor), &grey, 4);
    std::memcpy(raw + offsetof(ol_ground_label, borderColor), &zero, 4);
    text = "Short Sword";
    CHECK(fg_automap::drawGroundLabel(ol_unit_ref{OL_UNIT_ITEM, 9}, 0, reinterpret_cast<ol_ground_label*>(raw), &text) ==
          OL_DECIDE_HANDLED);
    uint32_t size = 0;
    ol_color tc = 0;
    std::memcpy(&size, raw, 4);
    std::memcpy(&tc, raw + offsetof(ol_ground_label, textColor), 4);
    CHECK(size == hostSize && tc == 0xFFFF8000u);
    bool tail = true;
    for (size_t i = hostSize; i < sizeof(raw); ++i) tail = tail && raw[i] == 0x77;
    CHECK(tail);
}

// ---- IT-11 votes -----------------------------------------------------------

void test_show_items_votes() {
    Fixture f;
    const auto* api = f.api;
    auto& host = fg_automap::state();
    int32_t shown = -1;
    CHECK(api->getShowItems(kPluginA, &shown) == OL_OK && shown == 0);

    CHECK(api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_ON) == OL_OK);
    CHECK(host.vote == OL_SHOW_ITEMS_VOTE_ON);
    CHECK(api->getShowItems(kPluginA, &shown) == OL_OK && shown == 1);
    CHECK(f.rec.count(OL_EVENT_SHOW_ITEMS) == 1);

    // OFF beats ON.
    CHECK(api->setShowItemsVote(kPluginB, OL_SHOW_ITEMS_VOTE_OFF) == OL_OK);
    CHECK(host.vote == OL_SHOW_ITEMS_VOTE_OFF);
    CHECK(f.svc.MergedVote() == OL_SHOW_ITEMS_VOTE_OFF);
    CHECK(api->getShowItems(kPluginA, &shown) == OL_OK && shown == 0);
    CHECK(f.rec.count(OL_EVENT_SHOW_ITEMS) == 2);

    // The same vote again sends nothing.
    const uint32_t calls = host.showItemsCalls;
    CHECK(api->setShowItemsVote(kPluginB, OL_SHOW_ITEMS_VOTE_OFF) == OL_OK);
    CHECK(api->setShowItemsVote(kPluginC, OL_SHOW_ITEMS_VOTE_ON) == OL_OK); // still OFF overall
    CHECK(host.showItemsCalls == calls);

    // Withdrawing the OFF vote restores ON.
    CHECK(api->setShowItemsVote(kPluginB, OL_SHOW_ITEMS_VOTE_NONE) == OL_OK);
    CHECK(host.vote == OL_SHOW_ITEMS_VOTE_ON);

    // Unloading the ON voters restores the user's own setting.
    f.svc.OnPluginUnload(kPluginA);
    f.svc.OnPluginUnload(kPluginC);
    CHECK(host.vote == OL_SHOW_ITEMS_VOTE_NONE);
    CHECK(api->getShowItems(kPluginA, &shown) == OL_OK && shown == 0);
    fg_automap::userToggleShowItems(); // the user's key still toggles
    CHECK(api->getShowItems(kPluginA, &shown) == OL_OK && shown == 1);
    CHECK(f.rec.count(OL_EVENT_SHOW_ITEMS) == 5);

    // Hidden items: on while any plugin asks.
    CHECK(api->setShowHiddenItems(kPluginA, 1) == OL_OK && host.showHidden == 1);
    CHECK(api->setShowHiddenItems(kPluginB, 7) == OL_OK && host.showHidden == 1);
    CHECK(api->setShowHiddenItems(kPluginA, 0) == OL_OK && host.showHidden == 1);
    CHECK(api->setShowHiddenItems(kPluginB, 0) == OL_OK && host.showHidden == 0);
    CHECK(f.svc.MergedShowHidden() == 0);

    CHECK(api->setShowItemsVote(kPluginA, 3) == OL_ERR_INVALID_ARG);
    CHECK(api->setShowItemsVote(ol_plugin{0}, OL_SHOW_ITEMS_VOTE_ON) == OL_ERR_INVALID_ARG);
    CHECK(api->getShowItems(kPluginA, nullptr) == OL_ERR_INVALID_ARG);
}

void test_deferred_replay() {
    Fixture f(false);
    const auto* api = f.api;
    ol_view_hook hook{};
    CHECK(api->addGroundLabelFilter(kPluginA, 0, labelHideClassic, nullptr, &hook) == OL_OK);
    CHECK(api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_OFF) == OL_OK);
    CHECK(api->setShowHiddenItems(kPluginB, 1) == OL_OK);
    auto& host = fg_automap::state();
    CHECK(host.activeHooksCalls == 0 && host.showItemsCalls == 0);

    CHECK(f.svc.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
    CHECK(host.activeMask == 0x2u);
    CHECK(host.vote == OL_SHOW_ITEMS_VOTE_OFF && host.showHidden == 1);

    // A host that binds again (a new session) is told again.
    host.activeMask = 0;
    host.vote = OL_SHOW_ITEMS_VOTE_NONE;
    CHECK(f.svc.SetBackend(fg_automap::backend(), nullptr) == OL_OK);
    CHECK(host.bindCalls == 2);
    CHECK(host.activeMask == 0x2u && host.vote == OL_SHOW_ITEMS_VOTE_OFF);
}

// ---- Hook handles ------------------------------------------------------------

uint32_t OL_CALL headerNoop(uint32_t, const ol_uix_text_sink*, void*) OL_NOEXCEPT { return OL_DECIDE_PASS; }

void test_remove_hook_rules() {
    Fixture f;
    const auto* api = f.api;
    ol_view_hook a{};
    CHECK(api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &a) == OL_OK);
    CHECK(api->removeHook(kPluginB, a) == OL_ERR_DENIED);
    CHECK(api->removeHook(kPluginA, ol_view_hook{0}) == OL_ERR_INVALID_ARG);
    CHECK(api->removeHook(ol_plugin{0}, a) == OL_ERR_INVALID_ARG);
    CHECK(api->removeHook(kPluginA, ol_view_hook{0xDEAD}) == OL_ERR_STALE_HANDLE);
    CHECK(api->removeHook(kPluginA, a) == OL_OK);
    CHECK(api->removeHook(kPluginA, a) == OL_ERR_STALE_HANDLE);

    // An automap hook is not this table's to remove.
    ol_view_hook header{};
    CHECK(f.svc.AddHook(kPluginA, HookKind::AutomapHeader, 0, reinterpret_cast<void (*)(void)>(headerNoop), nullptr,
                        &header) == OL_OK);
    CHECK(api->removeHook(kPluginA, header) == OL_ERR_INVALID_ARG);
    CHECK(f.svc.RemoveHook(kPluginA, header, openloader::world_view::kAutomapHookKinds) == OL_OK);

    // Handles are never reused.
    ol_view_hook again{};
    CHECK(api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &again) == OL_OK);
    CHECK(again.value != a.value && again.value != header.value);
}

void test_hook_limits_and_args() {
    Fixture f;
    const auto* api = f.api;
    ol_view_hook h{};
    CHECK(api->addUnitDisplayHook(kPluginA, 0, nullptr, nullptr, &h) == OL_ERR_INVALID_ARG);
    CHECK(api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, nullptr) == OL_ERR_INVALID_ARG);
    CHECK(api->addUnitDisplayHook(ol_plugin{0}, 0, displayFirst, nullptr, &h) == OL_ERR_INVALID_ARG);
    CHECK(api->addGroundLabelFilter(kPluginA, 0, nullptr, nullptr, &h) == OL_ERR_INVALID_ARG);
    for (size_t i = 0; i < openloader::world_view::kMaxHooksPerPluginKind; ++i) {
        CHECK(api->addUnitDisplayHook(kPluginA, static_cast<int32_t>(i), displayFirst, nullptr, &h) == OL_OK);
    }
    CHECK(api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &h) == OL_ERR_LIMIT);
    CHECK(api->addGroundLabelFilter(kPluginA, 0, labelHideClassic, nullptr, &h) == OL_OK); // another point
    CHECK(api->addUnitDisplayHook(kPluginB, 0, displayFirst, nullptr, &h) == OL_OK);       // another plugin
}

// ---- Re-entrancy -------------------------------------------------------------

struct Reentry {
    const ol_world_view_api* api = nullptr;
    ol_view_hook victim{};
    ol_view_hook self{};
    ol_view_hook added{};
    ol_result projectRc = 1;
    ol_result showRc = 1;
    ol_result removeRc = 1;
    ol_result selfRemoveRc = 1;
    ol_result addRc = 1;
    int victimCalls = 0;
    int addedCalls = 0;
};
Reentry g_re;

uint32_t OL_CALL reAdded(const ol_unit_display_query*, ol_color*, const ol_uix_text_sink*, void*) OL_NOEXCEPT {
    ++g_re.addedCalls;
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL reVictim(const ol_unit_display_query*, ol_color*, const ol_uix_text_sink*, void*) OL_NOEXCEPT {
    ++g_re.victimCalls;
    return OL_DECIDE_PASS;
}

uint32_t OL_CALL reFirst(const ol_unit_display_query*, ol_color*, const ol_uix_text_sink*, void*) OL_NOEXCEPT {
    ol_view_point out{};
    g_re.projectRc = g_re.api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, ol_view_point{100, 200}, &out);
    int32_t shown = 0;
    g_re.showRc = g_re.api->getShowItems(kPluginA, &shown);
    if (!OL_HANDLE_IS_NULL(g_re.victim)) {
        g_re.removeRc = g_re.api->removeHook(kPluginB, g_re.victim);
        g_re.victim = ol_view_hook{0};
        g_re.addRc = g_re.api->addUnitDisplayHook(kPluginB, 1, reAdded, nullptr, &g_re.added);
    }
    // A link may also remove itself while it runs.
    g_re.selfRemoveRc = g_re.api->removeHook(kPluginA, g_re.self);
    return OL_DECIDE_PASS;
}

void test_reentrant_dispatch() {
    Fixture f;
    g_re = Reentry{};
    g_re.api = f.api;
    CHECK(f.api->addUnitDisplayHook(kPluginA, 0, reFirst, nullptr, &g_re.self) == OL_OK);
    CHECK(f.api->addUnitDisplayHook(kPluginB, 1, reVictim, nullptr, &g_re.victim) == OL_OK);
    ol_color color = 0;
    std::string lines;
    CHECK(fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_PLAYER, 1}, &color, &lines) == OL_DECIDE_PASS);
    CHECK(g_re.projectRc == OL_OK && g_re.showRc == OL_OK);
    CHECK(g_re.removeRc == OL_OK && g_re.addRc == OL_OK && g_re.selfRemoveRc == OL_OK);
    CHECK(g_re.victimCalls == 0);  // removed by an earlier link: not called
    CHECK(g_re.addedCalls == 0);   // added during the dispatch: from the next one
    CHECK(fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_PLAYER, 1}, &color, &lines) == OL_DECIDE_PASS);
    CHECK(g_re.addedCalls == 1);
    CHECK(f.svc.ActiveHookMask() == 0x1u);
}

struct HostReentry {
    const ol_world_view_api* api = nullptr;
    int eventCalls = 0;
    ol_result seedRc = 1;
    ol_result shownRc = 1;
    int32_t shown = -1;
    ol_result hookRc = 1;
    ol_result voteRc = 1;
};
HostReentry g_host;

void test_reentrant_backend() {
    Fixture f;
    g_host = HostReentry{};
    g_host.api = f.api;
    // The host re-enters the service from inside its own backend call...
    fg_automap::state().onBackendCall = [](const char* slot) {
        if (std::string(slot) == "setShowItems") {
            uint32_t seed = 0;
            g_host.seedRc = g_host.api->getMapSeed(kPluginA, &seed);
        }
    };
    // ...and a plugin's event handler re-enters it from the event the host
    // raised inside that call.
    f.rec.onEvent = [](uint32_t eventId) {
        if (eventId != OL_EVENT_SHOW_ITEMS) return;
        ++g_host.eventCalls;
        g_host.shownRc = g_host.api->getShowItems(kPluginB, &g_host.shown);
        ol_view_hook h{};
        g_host.hookRc = g_host.api->addUnitDisplayHook(kPluginB, 0, displayFirst, nullptr, &h);
        g_host.voteRc = g_host.api->setShowHiddenItems(kPluginB, 1);
    };
    CHECK(f.api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_ON) == OL_OK);
    CHECK(g_host.seedRc == OL_OK);
    CHECK(g_host.eventCalls == 1);
    CHECK(g_host.shownRc == OL_OK && g_host.shown == 1);
    CHECK(g_host.hookRc == OL_OK && g_host.voteRc == OL_OK);
    CHECK(fg_automap::state().showHidden == 1);
    CHECK(fg_automap::state().activeMask == 0x1u);
    fg_automap::state().onBackendCall = nullptr;
    f.rec.onEvent = nullptr;
}

// ---- Threads -------------------------------------------------------------------

void test_wrong_thread() {
    Fixture f;
    f.svc.SetUiThread(std::this_thread::get_id());
    const auto* api = f.api;
    std::atomic<int> ok{0};
    ol_result projectRc = 1, hookRc = 1, voteRc = 1, losRc = 1, cursorRc = 1, exitsRc = 1, presetsRc = 1, seedRc = 1;
    std::thread worker([&] {
        ol_view_point out{};
        projectRc = api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, ol_view_point{1, 1}, &out);
        ol_view_hook h{};
        hookRc = api->addUnitDisplayHook(kPluginA, 0, displayFirst, nullptr, &h);
        voteRc = api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_ON);
        int32_t v = 0;
        losRc = api->lineOfSight(kPluginA, ol_view_point{0, 0}, ol_view_point{1, 1}, 0, &v);
        ol_cursor_info c{};
        c.structSize = sizeof(c);
        cursorRc = api->getCursor(kPluginA, &c);
        // ANY: level facts and the map seed.
        uint32_t count = 0;
        exitsRc = api->enumExits(kPluginA, 10, nullptr, 0, &count);
        presetsRc = api->enumPresets(kPluginA, 11, nullptr, 0, &count);
        uint32_t seed = 0;
        seedRc = api->getMapSeed(kPluginA, &seed);
        ok = 1;
    });
    worker.join();
    CHECK(ok == 1);
    CHECK(projectRc == OL_ERR_WRONG_THREAD && hookRc == OL_ERR_WRONG_THREAD && voteRc == OL_ERR_WRONG_THREAD);
    CHECK(losRc == OL_ERR_WRONG_THREAD && cursorRc == OL_ERR_WRONG_THREAD);
    CHECK(exitsRc == OL_ERR_BUFFER_TOO_SMALL && presetsRc == OL_OK && seedRc == OL_OK);
    CHECK(f.svc.ActiveHookMask() == 0); // nothing changed
    CHECK(fg_automap::state().vote == OL_SHOW_ITEMS_VOTE_NONE);
}

// ---- Unload ----------------------------------------------------------------------

void test_plugin_unload() {
    Fixture f;
    const auto* api = f.api;
    int aCalls = 0, bCalls = 0;
    ol_view_hook h{};
    CHECK(api->addUnitDisplayHook(kPluginA, 0, displayCount, &aCalls, &h) == OL_OK);
    CHECK(api->addUnitDisplayHook(kPluginA, 1, displayCount, &aCalls, &h) == OL_OK);
    CHECK(api->addGroundLabelFilter(kPluginA, 0, labelHideClassic, nullptr, &h) == OL_OK);
    CHECK(f.svc.AddHook(kPluginA, HookKind::TerrorLabel, 0, reinterpret_cast<void (*)(void)>(headerNoop), nullptr,
                        &h) == OL_OK);
    CHECK(api->addUnitDisplayHook(kPluginB, 0, displayCount, &bCalls, &h) == OL_OK);
    CHECK(api->setShowItemsVote(kPluginA, OL_SHOW_ITEMS_VOTE_OFF) == OL_OK);
    CHECK(fg_automap::state().activeMask == 0xBu);

    f.svc.OnPluginUnload(kPluginA);
    CHECK(fg_automap::state().activeMask == 0x1u);
    CHECK(fg_automap::state().vote == OL_SHOW_ITEMS_VOTE_NONE);
    ol_color color = 0;
    std::string lines;
    (void)fg_automap::drawUnitName(ol_unit_ref{OL_UNIT_PLAYER, 1}, &color, &lines);
    CHECK(aCalls == 0 && bCalls == 1);
    f.svc.OnPluginUnload(ol_plugin{0}); // a null plugin is ignored
    CHECK(fg_automap::state().activeMask == 0x1u);
}

// ---- Text sinks [TT-05] -------------------------------------------------------------

void test_text_sink_limit() {
    ScratchSink sink;
    const ol_uix_text_sink* s = sink.Sink();
    CHECK(s->structSize == sizeof(ol_uix_text_sink));
    CHECK(s->maxBytes >= 65536u);
    std::string big(70000, 'x');
    CHECK(s->append(s->context, big.data(), big.size()) == OL_ERR_LIMIT);
    CHECK(s->length(s->context) == s->maxBytes);
    CHECK(s->clear(s->context) == OL_OK && s->length(s->context) == 0);

    // A cut never splits a UTF-8 sequence.
    std::string fill(s->maxBytes - 1, 'a');
    CHECK(s->append(s->context, fill.data(), fill.size()) == OL_OK);
    CHECK(s->append(s->context, "\xC3\xA9", 2) == OL_ERR_LIMIT);
    CHECK(s->length(s->context) == s->maxBytes - 1);

    CHECK(s->clear(s->context) == OL_OK);
    CHECK(s->append(s->context, "abc", OL_TEXT_NUL_TERMINATED) == OL_OK);
    size_t len = 0;
    CHECK(s->read(s->context, nullptr, 0, &len) == OL_OK && len == 3);
    char small[3] = {};
    CHECK(s->read(s->context, small, sizeof(small), &len) == OL_ERR_BUFFER_TOO_SMALL && len == 3);
    char buf[4] = {};
    CHECK(s->read(s->context, buf, sizeof(buf), &len) == OL_OK && std::string(buf) == "abc");
    CHECK(s->append(s->context, nullptr, 0) == OL_OK);
    CHECK(s->append(s->context, nullptr, 1) == OL_ERR_INVALID_ARG);
    CHECK(openloader::world_view::Utf8Clip("a\xE2\x82\xAC", 3) == 1);
}

// ---- Events --------------------------------------------------------------------------

void test_events_from_host() {
    Fixture f;
    fg_automap::setAutomap(1, OL_AUTOMAP_MODE_SIDE, 100);
    fg_automap::setTerrorZones({4u, 5u, 6u});
    fg_automap::userToggleShowItems();
    CHECK(f.rec.count(OL_EVENT_AUTOMAP_STATE) == 1);
    CHECK(f.rec.count(OL_EVENT_TERROR_ZONES) == 1);
    CHECK(f.rec.count(OL_EVENT_SHOW_ITEMS) == 1);
    CHECK(f.rec.events.size() == 3);
}

// ---- Custom resolvers ----------------------------------------------------------------

bool packedToRef(void*, ol_unit unit, ol_unit_ref* out) noexcept {
    if ((unit.value >> 63) == 0) return false;
    out->type = static_cast<uint32_t>((unit.value >> 32) & 0xFFFFu);
    out->id = static_cast<uint32_t>(unit.value & 0xFFFFFFFFu);
    return true;
}
ol_unit packedToHandle(void*, ol_unit_ref ref) noexcept {
    return ol_unit{(1ull << 63) | (static_cast<uint64_t>(ref.type) << 32) | ref.id};
}

void test_custom_resolvers() {
    Fixture f;
    openloader::world_view::UnitResolver r{};
    r.toRef = packedToRef;
    r.toHandle = packedToHandle;
    f.svc.SetUnitResolver(&r);
    const ol_unit player = packedToHandle(nullptr, ol_unit_ref{OL_UNIT_PLAYER, 1});
    const ol_unit wall = packedToHandle(nullptr, ol_unit_ref{OL_UNIT_MONSTER, 2});
    int32_t v = -1;
    CHECK(f.api->unitLineOfSight(kPluginA, player, wall, 0, &v) == OL_OK && v == 0);
    CHECK(f.api->unitLineOfSight(kPluginA, player, ol_unit{5}, 0, &v) == OL_ERR_STALE_HANDLE);

    ol_view_point s{};
    CHECK(f.api->project(kPluginA, OL_SPACE_WORLD, OL_SPACE_SCREEN, pt(80, 200), &s) == OL_OK);
    fg_automap::setCursor(s.x, s.y, 0);
    ol_cursor_info c{};
    c.structSize = sizeof(c);
    CHECK(f.api->getCursor(kPluginA, &c) == OL_OK);
    CHECK(c.hovered.value == packedToHandle(nullptr, ol_unit_ref{OL_UNIT_OBJECT, 7}).value);

    // Back to the default (units service) resolver.
    f.svc.SetUnitResolver(nullptr);
    CHECK(f.api->getCursor(kPluginA, &c) == OL_OK);
    CHECK(c.hovered.value == contract::unitHandle(OL_UNIT_OBJECT, 7).value);
}

const contract::Case kCases[] = {
    {"table_layout", test_table_layout},
    {"unbound_degrades", test_unbound_degrades},
    {"backend_validation", test_backend_validation},
    {"project_world_screen", test_project_world_screen},
    {"project_automap", test_project_automap},
    {"cursor_structsize", test_cursor_structsize},
    {"visible_area", test_visible_area},
    {"line_of_sight", test_line_of_sight},
    {"unit_line_of_sight", test_unit_line_of_sight},
    {"level_facts", test_level_facts},
    {"unit_display_chain", test_unit_display_chain},
    {"consume_as_pass", test_consume_as_pass},
    {"ground_label", test_ground_label},
    {"show_items_votes", test_show_items_votes},
    {"deferred_replay", test_deferred_replay},
    {"remove_hook_rules", test_remove_hook_rules},
    {"hook_limits_and_args", test_hook_limits_and_args},
    {"reentrant_dispatch", test_reentrant_dispatch},
    {"reentrant_backend", test_reentrant_backend},
    {"wrong_thread", test_wrong_thread},
    {"plugin_unload", test_plugin_unload},
    {"text_sink_limit", test_text_sink_limit},
    {"events_from_host", test_events_from_host},
    {"custom_resolvers", test_custom_resolvers},
};

} // namespace

int main(int argc, char** argv) {
    return contract::run("world_view", kCases, sizeof(kCases) / sizeof(kCases[0]), argc, argv);
}
