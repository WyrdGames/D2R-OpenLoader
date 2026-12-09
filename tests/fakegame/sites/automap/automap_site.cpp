/* SPDX-License-Identifier: MIT
 * Fakegame automap and world view sites.
 *
 * The "game" half: exported, non-inlined routines that sites/automap/
 * sites.list names for the automap manifest section. An isometric camera
 * over an 800x600 viewport, the automap's own surface, a procedural
 * collision grid (a wall, a grate and a strip of water), three areas with
 * exits and presets, terror zones and a waypoint table with more than nine
 * waypoints in act 0. Everything is in-memory and deterministic, and the
 * half needs no C runtime.
 *
 * The "host" half: when the SDK headers are on the include path (the
 * fakegame target itself does not add them), an ol_world_view_backend wired
 * to those routines plus the test controls declared in automap_site.h.
 *
 * Projection (world units -> viewport pixels), camera at (cx, cy):
 *   sx = ((wx - cx) - (wy - cy)) * 16 + 400
 *   sy = ((wx - cx) + (wy - cy)) * 8 + 300
 * and back with floor division, so a pixel inside a tile maps to the tile.
 * The automap uses the same shape scaled by an even step (4 at zoom 100%)
 * around the centre of its clip rectangle.
 */
#include <stdint.h>

#if defined(_WIN32)
#define FG_AUTOMAP_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_AUTOMAP_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own records (not SDK types).
struct FgExit {
    uint32_t kind; // 1 edge, 2 door, 3 portal, 4 waypoint
    uint32_t targetArea;
    int32_t x, y;
};

struct FgPreset {
    uint32_t unitType;
    uint32_t classId;
    int32_t x, y;
};

struct FgWaypoint {
    uint32_t areaId;
    uint32_t act;
    uint32_t index;
    uint32_t known;
};

struct FgAutomapState {
    uint32_t open;
    uint32_t mode; // 1 full, 2 minimap, 3 side
    uint32_t areaId;
    uint32_t zoomPercent;
    int32_t clipX, clipY, clipW, clipH;
};

namespace {

// Same values as OL_OK, OL_ERR_INVALID_ARG, OL_ERR_NOT_FOUND,
// OL_ERR_BUFFER_TOO_SMALL and OL_ERR_UNAVAILABLE.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteInvalid = -1;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;
constexpr int32_t kSiteUnavailable = -9;

constexpr int32_t kCamX = 100;
constexpr int32_t kCamY = 200;
constexpr int32_t kHalfW = 400;
constexpr int32_t kHalfH = 300;

// Collision bits of a cell.
constexpr uint32_t kBlockVision = 0x1;
constexpr uint32_t kBlockMissile = 0x2;
constexpr uint32_t kBlockWalk = 0x4;

struct FgUnitPos {
    uint32_t type, id;
    int32_t x, y;
};

const FgUnitPos g_units[] = {
    {0, 1, 100, 200}, // the player
    {1, 2, 120, 200}, // a monster behind the wall
    {1, 3, 95, 200},  // a monster in the open
    {2, 7, 80, 200},  // a chest behind the grate
    {4, 9, 100, 220}, // an item across the water
};

const FgExit g_exits10[] = {
    {1, 11, 150, 200},
    {2, 12, 130, 180},
    {4, 10, 105, 195},
};
const FgExit g_exits11[] = {
    {1, 10, 50, 200},
};
const FgPreset g_presets10[] = {
    {2, 2, 96, 204},   // shrine
    {2, 30, 140, 190}, // chest
    {1, 250, 160, 210},
    {2, 119, 105, 195}, // the waypoint object
};

// More than nine waypoints in act 0 [UI-16], listed out of order on purpose.
const FgWaypoint g_waypoints[] = {
    {111, 1, 3, 0}, {1, 0, 0, 1},  {110, 1, 2, 1}, {3, 0, 2, 1},  {2, 0, 1, 1},  {10, 0, 9, 0},
    {4, 0, 3, 1},   {5, 0, 4, 0},  {6, 0, 5, 1},   {7, 0, 6, 0},  {8, 0, 7, 1},  {9, 0, 8, 1},
    {11, 0, 10, 1}, {108, 1, 0, 1}, {109, 1, 1, 0},
};

// The fakegame's level type table: one row per level type, sized from data
// (more rows than a fixed stock count) [LG-05].
const uint32_t g_levelTypes[] = {1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
                                 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37};

FgAutomapState g_automap = {0, 1, 10, 100, 0, 0, 800, 600};
uint32_t g_terror[8] = {17, 18, 0, 0, 0, 0, 0, 0};
uint32_t g_terrorCount = 2;
uint32_t g_revealed[16] = {};
uint32_t g_revealedCount = 0;
int32_t g_cursorX = 400;
int32_t g_cursorY = 300;
uint32_t g_cursorOverUi = 0;

int32_t floorDiv(int32_t a, int32_t b) {
    int32_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

uint32_t cellBits(int32_t x, int32_t y) {
    if (x == 110 && y >= 190 && y <= 210) return kBlockVision | kBlockMissile | kBlockWalk; // wall
    if (x == 90 && y >= 190 && y <= 210) return kBlockMissile | kBlockWalk;                // grate
    if (y == 215 && x >= 95 && x <= 105) return kBlockWalk;                                // water
    return 0;
}

int32_t abs32(int32_t v) { return v < 0 ? -v : v; }

int32_t mapStep() {
    int32_t step = static_cast<int32_t>((4u * g_automap.zoomPercent) / 100u) & ~1;
    return step < 2 ? 2 : step;
}

void setClipForMode(uint32_t mode) {
    if (mode == 2) {
        g_automap.clipX = 600; g_automap.clipY = 0; g_automap.clipW = 200; g_automap.clipH = 150;
    } else if (mode == 3) {
        g_automap.clipX = 400; g_automap.clipY = 0; g_automap.clipW = 400; g_automap.clipH = 600;
    } else {
        g_automap.clipX = 0; g_automap.clipY = 0; g_automap.clipW = 800; g_automap.clipH = 600;
    }
}

bool knownArea(uint32_t areaId) { return areaId == 10 || areaId == 11 || areaId == 12; }

} // namespace

FG_AUTOMAP_SITE int32_t automap_world_to_screen(int32_t wx, int32_t wy, int32_t* sx, int32_t* sy) {
    const int32_t dx = wx - kCamX;
    const int32_t dy = wy - kCamY;
    *sx = (dx - dy) * 16 + kHalfW;
    *sy = (dx + dy) * 8 + kHalfH;
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_screen_to_world(int32_t sx, int32_t sy, int32_t* wx, int32_t* wy) {
    const int32_t u = sx - kHalfW;
    const int32_t v = (sy - kHalfH) * 2;
    *wx = kCamX + floorDiv(u + v, 32);
    *wy = kCamY + floorDiv(v - u, 32);
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_world_to_map(int32_t wx, int32_t wy, int32_t* mx, int32_t* my) {
    if (g_automap.open == 0) return kSiteUnavailable;
    const int32_t step = mapStep();
    const int32_t dx = wx - kCamX;
    const int32_t dy = wy - kCamY;
    *mx = (dx - dy) * step + g_automap.clipX + g_automap.clipW / 2;
    *my = (dx + dy) * (step / 2) + g_automap.clipY + g_automap.clipH / 2;
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_map_to_world(int32_t mx, int32_t my, int32_t* wx, int32_t* wy) {
    if (g_automap.open == 0) return kSiteUnavailable;
    const int32_t step = mapStep();
    const int32_t u = mx - (g_automap.clipX + g_automap.clipW / 2);
    const int32_t v = (my - (g_automap.clipY + g_automap.clipH / 2)) * 2;
    *wx = kCamX + floorDiv(u + v, 2 * step);
    *wy = kCamY + floorDiv(v - u, 2 * step);
    return kSiteOk;
}

// Bresenham from (x0, y0) to (x1, y1); every cell after the start counts.
// flags: 0x1 missile rules instead of vision, 0x2 also walkable.
FG_AUTOMAP_SITE int32_t automap_line_of_sight(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t flags,
                                              int32_t* outVisible) {
    const uint32_t mask = ((flags & 0x1u) != 0 ? kBlockMissile : kBlockVision) | ((flags & 0x2u) != 0 ? kBlockWalk : 0u);
    const int32_t dx = abs32(x1 - x0);
    const int32_t dy = -abs32(y1 - y0);
    const int32_t stepX = x0 < x1 ? 1 : -1;
    const int32_t stepY = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy;
    int32_t x = x0;
    int32_t y = y0;
    *outVisible = 1;
    while (x != x1 || y != y1) {
        const int32_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x += stepX; }
        if (e2 <= dx) { err += dx; y += stepY; }
        if ((cellBits(x, y) & mask) != 0) {
            *outVisible = 0;
            break;
        }
    }
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_unit_position(uint32_t unitType, uint32_t unitId, int32_t* x, int32_t* y) {
    for (const auto& u : g_units) {
        if (u.type == unitType && u.id == unitId) {
            *x = u.x;
            *y = u.y;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_AUTOMAP_SITE int32_t automap_unit_at(int32_t x, int32_t y, uint32_t* unitType, uint32_t* unitId) {
    for (const auto& u : g_units) {
        if (u.x == x && u.y == y) {
            *unitType = u.type;
            *unitId = u.id;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

FG_AUTOMAP_SITE int32_t automap_enum_exits(uint32_t areaId, FgExit* out, uint32_t capacity, uint32_t* outCount) {
    const FgExit* rows = nullptr;
    uint32_t total = 0;
    if (areaId == 10) { rows = g_exits10; total = sizeof(g_exits10) / sizeof(g_exits10[0]); }
    else if (areaId == 11) { rows = g_exits11; total = sizeof(g_exits11) / sizeof(g_exits11[0]); }
    else if (areaId != 12) return kSiteNotFound;
    for (uint32_t i = 0; i < total && i < capacity; ++i) out[i] = rows[i];
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_enum_presets(uint32_t areaId, FgPreset* out, uint32_t capacity, uint32_t* outCount) {
    uint32_t total = 0;
    if (areaId == 10) total = sizeof(g_presets10) / sizeof(g_presets10[0]);
    else if (!knownArea(areaId)) return kSiteNotFound;
    for (uint32_t i = 0; i < total && i < capacity; ++i) out[i] = g_presets10[i];
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_AUTOMAP_SITE uint32_t automap_map_seed() { return 0x5EED1234u; }

FG_AUTOMAP_SITE int32_t automap_get_state(FgAutomapState* out) {
    *out = g_automap;
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_set_state(uint32_t open, uint32_t mode, uint32_t zoomPercent) {
    if (mode < 1 || mode > 3 || zoomPercent == 0) return kSiteInvalid;
    g_automap.open = open != 0 ? 1u : 0u;
    g_automap.mode = mode;
    g_automap.zoomPercent = zoomPercent;
    setClipForMode(mode);
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_reveal_area(uint32_t areaId) {
    if (!knownArea(areaId)) return kSiteNotFound;
    for (uint32_t i = 0; i < g_revealedCount; ++i) {
        if (g_revealed[i] == areaId) return kSiteOk;
    }
    if (g_revealedCount < sizeof(g_revealed) / sizeof(g_revealed[0])) g_revealed[g_revealedCount++] = areaId;
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_enum_revealed(uint32_t* out, uint32_t capacity, uint32_t* outCount) {
    for (uint32_t i = 0; i < g_revealedCount && i < capacity; ++i) out[i] = g_revealed[i];
    *outCount = g_revealedCount;
    return g_revealedCount > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_enum_terror_zones(uint32_t* out, uint32_t capacity, uint32_t* outCount) {
    for (uint32_t i = 0; i < g_terrorCount && i < capacity; ++i) out[i] = g_terror[i];
    *outCount = g_terrorCount;
    return g_terrorCount > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_set_terror_zones(const uint32_t* zones, uint32_t count) {
    if (count > sizeof(g_terror) / sizeof(g_terror[0])) return kSiteInvalid;
    for (uint32_t i = 0; i < count; ++i) g_terror[i] = zones[i];
    g_terrorCount = count;
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_enum_waypoints(FgWaypoint* out, uint32_t capacity, uint32_t* outCount) {
    const uint32_t total = sizeof(g_waypoints) / sizeof(g_waypoints[0]);
    for (uint32_t i = 0; i < total && i < capacity; ++i) out[i] = g_waypoints[i];
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

// Counts the rows of the level type table (a row with id 0 is unused).
FG_AUTOMAP_SITE uint32_t automap_level_type_count() {
    uint32_t rows = 0;
    for (uint32_t id : g_levelTypes) rows += id != 0 ? 1u : 0u;
    return rows;
}

FG_AUTOMAP_SITE int32_t automap_get_cursor(int32_t* sx, int32_t* sy, uint32_t* overUi) {
    *sx = g_cursorX;
    *sy = g_cursorY;
    *overUi = g_cursorOverUi;
    return kSiteOk;
}

FG_AUTOMAP_SITE int32_t automap_set_cursor(int32_t sx, int32_t sy, uint32_t overUi) {
    g_cursorX = sx;
    g_cursorY = sy;
    g_cursorOverUi = overUi;
    return kSiteOk;
}

FG_AUTOMAP_SITE void automap_reset() {
    g_automap.open = 0;
    g_automap.mode = 1;
    g_automap.areaId = 10;
    g_automap.zoomPercent = 100;
    setClipForMode(1);
    g_terror[0] = 17;
    g_terror[1] = 18;
    g_terrorCount = 2;
    g_revealedCount = 0;
    g_cursorX = 400;
    g_cursorY = 300;
    g_cursorOverUi = 0;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/world_view.h>)
#include "automap_site.h"

#include <cstring>
#include <string>
#include <vector>

static_assert(kSiteOk == OL_OK && kSiteInvalid == OL_ERR_INVALID_ARG && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL && kSiteUnavailable == OL_ERR_UNAVAILABLE,
              "fakegame site codes follow the host-attach codes");
static_assert(fg_automap::kCameraX == kCamX && fg_automap::kCameraY == kCamY, "camera constants agree");

namespace fg_automap {
namespace {

HostState g_host;

constexpr uint32_t kMaskUnitDisplay = 0x1;
constexpr uint32_t kMaskGroundLabel = 0x2;
constexpr uint32_t kMaskAutomapHeader = 0x4;
constexpr uint32_t kMaskTerrorLabel = 0x8;

void note(void* userData, const char* slot) {
    g_host.lastUserData = userData;
    if (g_host.onBackendCall != nullptr) g_host.onBackendCall(slot);
}

// ---- Host sink ---------------------------------------------------------

ol_result OL_CALL sinkAppend(void* context, const char* text, size_t length) OL_NOEXCEPT {
    auto* s = static_cast<HostSink*>(context);
    if (s == nullptr || text == nullptr) return OL_ERR_INVALID_ARG;
    if (length == OL_TEXT_NUL_TERMINATED) length = std::strlen(text);
    const size_t room = s->sink.maxBytes - s->text.size();
    if (length > room) {
        s->text.append(text, room);
        return OL_ERR_LIMIT;
    }
    s->text.append(text, length);
    return OL_OK;
}
ol_result OL_CALL sinkClear(void* context) OL_NOEXCEPT {
    static_cast<HostSink*>(context)->text.clear();
    return OL_OK;
}
size_t OL_CALL sinkLength(void* context) OL_NOEXCEPT { return static_cast<HostSink*>(context)->text.size(); }
ol_result OL_CALL sinkRead(void* context, char* buffer, size_t capacity, size_t* outLength) OL_NOEXCEPT {
    const std::string& t = static_cast<HostSink*>(context)->text;
    *outLength = t.size();
    if (buffer == nullptr) return OL_OK;
    if (capacity <= t.size()) return OL_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, t.c_str(), t.size() + 1);
    return OL_OK;
}

// ---- Backend -----------------------------------------------------------

int32_t OL_CALL beBindCore(const ol_world_view_core_hooks* hooks, void* coreContext, void* userData) OL_NOEXCEPT {
    note(userData, "bindCore");
    ++g_host.bindCalls;
    if (g_host.failBindCore != 0) return g_host.failBindCore;
    g_host.hooks = hooks;
    g_host.coreContext = coreContext;
    return OL_OK;
}

int32_t OL_CALL beSetActiveHooks(uint32_t hookMask, void* userData) OL_NOEXCEPT {
    note(userData, "setActiveHooks");
    ++g_host.activeHooksCalls;
    g_host.activeMask = hookMask;
    return OL_OK;
}

int32_t OL_CALL beProject(uint32_t from, uint32_t to, ol_view_point in, ol_view_point* out, void* userData) OL_NOEXCEPT {
    note(userData, "project");
    if (out == nullptr) return OL_ERR_INVALID_ARG;
    // Through the world space.
    ol_view_point world = in;
    int32_t rc = OL_OK;
    if (from == OL_SPACE_SCREEN) rc = automap_screen_to_world(in.x, in.y, &world.x, &world.y);
    else if (from == OL_SPACE_AUTOMAP) rc = automap_map_to_world(in.x, in.y, &world.x, &world.y);
    else if (from != OL_SPACE_WORLD) return OL_ERR_INVALID_ARG;
    if (rc != OL_OK) return rc;
    ol_view_point result = world;
    if (to == OL_SPACE_SCREEN) rc = automap_world_to_screen(world.x, world.y, &result.x, &result.y);
    else if (to == OL_SPACE_AUTOMAP) rc = automap_world_to_map(world.x, world.y, &result.x, &result.y);
    else if (to != OL_SPACE_WORLD) return OL_ERR_INVALID_ARG;
    if (rc != OL_OK) return rc;
    *out = result;
    return OL_OK;
}

int32_t OL_CALL beGetCursor(ol_world_view_be_cursor* out, void* userData) OL_NOEXCEPT {
    note(userData, "getCursor");
    if (out == nullptr || out->structSize < sizeof(*out)) return OL_ERR_BAD_STRUCT_SIZE;
    uint32_t overUi = 0;
    (void)automap_get_cursor(&out->screen.x, &out->screen.y, &overUi);
    out->overUi = overUi;
    (void)automap_screen_to_world(out->screen.x, out->screen.y, &out->world.x, &out->world.y);
    out->hovered = ol_unit_ref{0, 0};
    uint32_t type = 0;
    uint32_t id = 0;
    if (overUi == 0 && automap_unit_at(out->world.x, out->world.y, &type, &id) == kSiteOk) out->hovered = ol_unit_ref{type, id};
    out->structSize = sizeof(*out);
    return OL_OK;
}

int32_t OL_CALL beGetVisibleArea(ol_view_area* out, void* userData) OL_NOEXCEPT {
    note(userData, "getVisibleArea");
    if (out == nullptr || out->structSize < sizeof(*out)) return OL_ERR_BAD_STRUCT_SIZE;
    const int32_t corners[4][2] = {{0, 0}, {kViewWidth - 1, 0}, {0, kViewHeight - 1}, {kViewWidth - 1, kViewHeight - 1}};
    int32_t minX = INT32_MAX, minY = INT32_MAX, maxX = INT32_MIN, maxY = INT32_MIN;
    for (const auto& c : corners) {
        int32_t wx = 0;
        int32_t wy = 0;
        (void)automap_screen_to_world(c[0], c[1], &wx, &wy);
        if (wx < minX) minX = wx;
        if (wy < minY) minY = wy;
        if (wx > maxX) maxX = wx;
        if (wy > maxY) maxY = wy;
    }
    FgAutomapState s{};
    (void)automap_get_state(&s);
    out->areaId = s.areaId;
    // Reported max-first on purpose: the core orders the corners.
    out->worldMin = ol_view_point{maxX, maxY};
    out->worldMax = ol_view_point{minX, minY};
    out->structSize = sizeof(*out);
    return OL_OK;
}

int32_t OL_CALL beLineOfSight(ol_view_point from, ol_view_point to, uint32_t flags, int32_t* outVisible,
                              void* userData) OL_NOEXCEPT {
    note(userData, "lineOfSight");
    if (outVisible == nullptr) return OL_ERR_INVALID_ARG;
    return automap_line_of_sight(from.x, from.y, to.x, to.y, flags, outVisible);
}

int32_t OL_CALL beUnitLineOfSight(ol_unit_ref from, ol_unit_ref to, uint32_t flags, int32_t* outVisible,
                                  void* userData) OL_NOEXCEPT {
    note(userData, "unitLineOfSight");
    if (outVisible == nullptr) return OL_ERR_INVALID_ARG;
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    if (automap_unit_position(from.type, from.id, &x0, &y0) != kSiteOk) return OL_ERR_NOT_FOUND;
    if (automap_unit_position(to.type, to.id, &x1, &y1) != kSiteOk) return OL_ERR_NOT_FOUND;
    return automap_line_of_sight(x0, y0, x1, y1, flags, outVisible);
}

int32_t OL_CALL beEnumExits(uint32_t areaId, ol_level_exit* out, uint32_t capacity, uint32_t* outCount,
                            void* userData) OL_NOEXCEPT {
    note(userData, "enumExits");
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    FgExit rows[16] = {};
    uint32_t total = 0;
    const int32_t rc = automap_enum_exits(areaId, rows, 16, &total);
    if (rc != kSiteOk) return rc;
    for (uint32_t i = 0; i < total && i < capacity; ++i) {
        out[i] = ol_level_exit{};
        out[i].structSize = sizeof(ol_level_exit);
        out[i].kind = rows[i].kind;
        out[i].targetArea = rows[i].targetArea;
        out[i].world = ol_view_point{rows[i].x, rows[i].y};
    }
    *outCount = total;
    return total > capacity ? static_cast<ol_result>(OL_ERR_BUFFER_TOO_SMALL) : static_cast<ol_result>(OL_OK);
}

int32_t OL_CALL beEnumPresets(uint32_t areaId, ol_level_preset* out, uint32_t capacity, uint32_t* outCount,
                              void* userData) OL_NOEXCEPT {
    note(userData, "enumPresets");
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    FgPreset rows[16] = {};
    uint32_t total = 0;
    const int32_t rc = automap_enum_presets(areaId, rows, 16, &total);
    if (rc != kSiteOk) return rc;
    for (uint32_t i = 0; i < total && i < capacity; ++i) {
        out[i] = ol_level_preset{};
        out[i].structSize = sizeof(ol_level_preset);
        out[i].presetType = rows[i].unitType;
        out[i].classId = rows[i].classId;
        out[i].world = ol_view_point{rows[i].x, rows[i].y};
    }
    *outCount = total;
    return total > capacity ? static_cast<ol_result>(OL_ERR_BUFFER_TOO_SMALL) : static_cast<ol_result>(OL_OK);
}

int32_t OL_CALL beGetMapSeed(uint32_t* outSeed, void* userData) OL_NOEXCEPT {
    note(userData, "getMapSeed");
    if (outSeed == nullptr) return OL_ERR_INVALID_ARG;
    *outSeed = automap_map_seed();
    return OL_OK;
}

int32_t shownNow() {
    if (g_host.vote == OL_SHOW_ITEMS_VOTE_OFF) return 0;
    if (g_host.vote == OL_SHOW_ITEMS_VOTE_ON) return 1;
    return g_host.userShowItems;
}

int32_t OL_CALL beSetShowItems(uint32_t vote, int32_t showHidden, void* userData) OL_NOEXCEPT {
    note(userData, "setShowItems");
    ++g_host.showItemsCalls;
    const int32_t before = shownNow();
    g_host.vote = vote;
    g_host.showHidden = showHidden;
    const int32_t after = shownNow();
    if (before != after && g_host.hooks != nullptr) g_host.hooks->showItemsChanged(after, g_host.coreContext);
    return OL_OK;
}

int32_t OL_CALL beGetShowItems(int32_t* outShown, void* userData) OL_NOEXCEPT {
    note(userData, "getShowItems");
    if (outShown == nullptr) return OL_ERR_INVALID_ARG;
    *outShown = shownNow();
    return OL_OK;
}

int32_t OL_CALL beGetAutomapState(ol_automap_state* out, void* userData) OL_NOEXCEPT {
    note(userData, "getAutomapState");
    if (out == nullptr || out->structSize < sizeof(*out)) return OL_ERR_BAD_STRUCT_SIZE;
    FgAutomapState s{};
    (void)automap_get_state(&s);
    *out = ol_automap_state{};
    out->structSize = sizeof(*out);
    out->open = s.open;
    out->mode = s.mode;
    out->areaId = s.areaId;
    out->zoom = static_cast<float>(s.zoomPercent) / 100.0f;
    out->clip = ol_rect{s.clipX, s.clipY, s.clipW, s.clipH};
    return OL_OK;
}

int32_t OL_CALL beGetLimits(ol_automap_limits* out, void* userData) OL_NOEXCEPT {
    note(userData, "getLimits");
    if (out == nullptr || out->structSize < sizeof(*out)) return OL_ERR_BAD_STRUCT_SIZE;
    *out = ol_automap_limits{};
    out->structSize = sizeof(*out);
    out->levelTypeCapacity = automap_level_type_count();
    out->layerCapacity = kHostBuiltinLayers + static_cast<uint32_t>(g_host.layers.size());
    out->pluginLayersFree = kHostPluginLayers - static_cast<uint32_t>(g_host.layers.size());
    out->markerCapacity = kHostMarkerCapacity;
    return OL_OK;
}

int32_t OL_CALL beRevealArea(uint32_t areaId, void* userData) OL_NOEXCEPT {
    note(userData, "revealArea");
    ++g_host.revealCalls;
    return automap_reveal_area(areaId);
}

void storeMarker(HostMarker& m, const ol_world_view_be_marker* desc) {
    m.desc = *desc;
    m.hasLabel = desc->label != nullptr;
    m.label = desc->label != nullptr ? desc->label : "";
    m.desc.label = nullptr; // the core's string is valid only during the call
}

int32_t OL_CALL beAddMarker(const ol_world_view_be_marker* desc, uint64_t* outMarker, void* userData) OL_NOEXCEPT {
    note(userData, "addMarker");
    if (desc == nullptr || outMarker == nullptr || desc->structSize < sizeof(*desc)) return OL_ERR_INVALID_ARG;
    if (g_host.failAddMarker != 0) return g_host.failAddMarker;
    HostMarker m;
    m.id = g_host.nextHostId++;
    storeMarker(m, desc);
    g_host.markers.push_back(m);
    *outMarker = m.id;
    return OL_OK;
}

int32_t OL_CALL beUpdateMarker(uint64_t marker, const ol_world_view_be_marker* desc, void* userData) OL_NOEXCEPT {
    note(userData, "updateMarker");
    if (desc == nullptr) return OL_ERR_INVALID_ARG;
    for (auto& m : g_host.markers) {
        if (m.id == marker) {
            storeMarker(m, desc);
            ++m.updates;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL beRemoveMarker(uint64_t marker, void* userData) OL_NOEXCEPT {
    note(userData, "removeMarker");
    for (auto it = g_host.markers.begin(); it != g_host.markers.end(); ++it) {
        if (it->id == marker) {
            g_host.markers.erase(it);
            g_host.removedMarkers.push_back(marker);
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL beRegisterLayer(const ol_automap_layer_desc* desc, uint64_t* outLayer, void* userData) OL_NOEXCEPT {
    note(userData, "registerLayer");
    if (desc == nullptr || outLayer == nullptr || desc->name == nullptr) return OL_ERR_INVALID_ARG;
    if (g_host.layers.size() >= kHostPluginLayers) return OL_ERR_LIMIT;
    for (const auto& l : g_host.layers) {
        if (l.name == desc->name) return OL_ERR_CONFLICT;
    }
    HostLayer l;
    l.id = g_host.nextHostId++;
    l.flags = desc->flags;
    l.name = desc->name;
    l.hasLabel = desc->label != nullptr;
    l.label = desc->label != nullptr ? desc->label : "";
    g_host.layers.push_back(l);
    *outLayer = l.id;
    return OL_OK;
}

int32_t OL_CALL beSetLayerVisible(uint64_t layer, int32_t visible, void* userData) OL_NOEXCEPT {
    note(userData, "setLayerVisible");
    for (auto& l : g_host.layers) {
        if (l.id == layer) {
            l.visible = visible;
            return OL_OK;
        }
    }
    return OL_ERR_NOT_FOUND;
}

int32_t OL_CALL beEnumTerrorZones(uint32_t* out, uint32_t capacity, uint32_t* outCount, void* userData) OL_NOEXCEPT {
    note(userData, "enumTerrorZones");
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    return automap_enum_terror_zones(out, capacity, outCount);
}

int32_t OL_CALL beEnumWaypoints(ol_waypoint_entry* out, uint32_t capacity, uint32_t* outCount,
                                void* userData) OL_NOEXCEPT {
    note(userData, "enumWaypoints");
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    FgWaypoint rows[64] = {};
    uint32_t total = 0;
    const int32_t rc = automap_enum_waypoints(rows, 64, &total);
    if (rc != kSiteOk) return rc;
    for (uint32_t i = 0; i < total && i < capacity; ++i) {
        out[i] = ol_waypoint_entry{};
        out[i].structSize = sizeof(ol_waypoint_entry);
        out[i].areaId = rows[i].areaId;
        out[i].act = rows[i].act;
        out[i].index = rows[i].index;
        out[i].known = rows[i].known;
    }
    *outCount = total;
    return total > capacity ? static_cast<ol_result>(OL_ERR_BUFFER_TOO_SMALL) : static_cast<ol_result>(OL_OK);
}

const ol_world_view_backend g_backend = {
    OL_WORLD_VIEW_BACKEND_V1_SIZE,
    0,
    beBindCore,
    beSetActiveHooks,
    beProject,
    beGetCursor,
    beGetVisibleArea,
    beLineOfSight,
    beUnitLineOfSight,
    beEnumExits,
    beEnumPresets,
    beGetMapSeed,
    beSetShowItems,
    beGetShowItems,
    beGetAutomapState,
    beGetLimits,
    beRevealArea,
    beAddMarker,
    beUpdateMarker,
    beRemoveMarker,
    beRegisterLayer,
    beSetLayerVisible,
    beEnumTerrorZones,
    beEnumWaypoints,
};

} // namespace

HostSink::HostSink(std::string initial) : text(std::move(initial)) {
    sink.structSize = sizeof(ol_uix_text_sink);
    sink.maxBytes = 65536u;
    sink.context = this;
    sink.append = sinkAppend;
    sink.clear = sinkClear;
    sink.length = sinkLength;
    sink.read = sinkRead;
}

void reset() {
    automap_reset();
    g_host = HostState{};
}

HostState& state() { return g_host; }

const ol_world_view_backend* backend() { return &g_backend; }

uint32_t drawUnitName(ol_unit_ref unit, ol_color* ioColor, std::string* lines) {
    HostSink sink;
    uint32_t decision = OL_DECIDE_PASS;
    if (g_host.hooks != nullptr && (g_host.activeMask & kMaskUnitDisplay) != 0)
        decision = g_host.hooks->unitDisplay(unit, ioColor, &sink.sink, g_host.coreContext);
    if (lines != nullptr) *lines = sink.text;
    return decision;
}

uint32_t drawGroundLabel(ol_unit_ref item, int32_t classicMode, ol_ground_label* ioLabel, std::string* text) {
    HostSink sink(text != nullptr ? *text : std::string{});
    uint32_t decision = OL_DECIDE_PASS;
    if (g_host.hooks != nullptr && (g_host.activeMask & kMaskGroundLabel) != 0)
        decision = g_host.hooks->groundLabel(item, classicMode, ioLabel, &sink.sink, g_host.coreContext);
    if (text != nullptr) *text = sink.text;
    return decision;
}

void drawAutomapHeader(uint32_t areaId, std::string* lines) {
    HostSink sink;
    if (g_host.hooks != nullptr && (g_host.activeMask & kMaskAutomapHeader) != 0)
        g_host.hooks->automapHeader(areaId, &sink.sink, g_host.coreContext);
    if (lines != nullptr) *lines = sink.text;
}

uint32_t drawTerrorLabel(uint32_t areaId, std::string* label) {
    HostSink sink(label != nullptr ? *label : std::string{});
    uint32_t decision = OL_DECIDE_PASS;
    if (g_host.hooks != nullptr && (g_host.activeMask & kMaskTerrorLabel) != 0)
        decision = g_host.hooks->terrorLabel(areaId, &sink.sink, g_host.coreContext);
    if (label != nullptr) *label = sink.text;
    return decision;
}

void setAutomap(uint32_t open, uint32_t mode, uint32_t zoomPercent) {
    (void)automap_set_state(open, mode, zoomPercent);
    if (g_host.hooks != nullptr) g_host.hooks->automapChanged(g_host.coreContext);
}

void setTerrorZones(const std::vector<uint32_t>& zones) {
    (void)automap_set_terror_zones(zones.data(), static_cast<uint32_t>(zones.size()));
    if (g_host.hooks != nullptr) g_host.hooks->terrorZonesChanged(g_host.coreContext);
}

void userToggleShowItems() {
    const int32_t before = shownNow();
    g_host.userShowItems = g_host.userShowItems != 0 ? 0 : 1;
    const int32_t after = shownNow();
    if (before != after && g_host.hooks != nullptr) g_host.hooks->showItemsChanged(after, g_host.coreContext);
}

void setCursor(int32_t screenX, int32_t screenY, uint32_t overUi) { (void)automap_set_cursor(screenX, screenY, overUi); }

bool unitPosition(ol_unit_ref unit, int32_t* x, int32_t* y) {
    return automap_unit_position(unit.type, unit.id, x, y) == kSiteOk;
}

std::vector<uint32_t> revealedAreas() {
    uint32_t buf[16] = {};
    uint32_t count = 0;
    (void)automap_enum_revealed(buf, 16, &count);
    return std::vector<uint32_t>(buf, buf + (count < 16 ? count : 16));
}

} // namespace fg_automap

#endif
#endif
