/* SPDX-License-Identifier: MIT
 * Fakegame strings UI sites.
 *
 * The "game" half: exported, non-inlined routines (stat wording, item
 * tooltip lines, art paths, skill icons and levels, skill formulas, row HD
 * asset names, stat sources, affix rules, prices, collection state, tooltip
 * rectangles) that sites/strings_ui/sites.list names for the strings_ui
 * manifest section. The data is in-memory and deterministic; the half uses
 * no C runtime, so it links into a bare PE64 for the manifest generator.
 *
 * The "host" half: when the SDK headers are on the include path, an
 * ol_strings_ui_backend wired to those routines (ol_fakegame_strings_ui_backend)
 * and the drivers declared in strings_ui_site.h.
 */
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define FG_STRINGS_UI_SITE extern "C" __declspec(dllexport) __declspec(noinline)
#else
#define FG_STRINGS_UI_SITE extern "C" __attribute__((noinline, visibility("default")))
#endif

// The game's own records (not SDK types).
struct FgStatLine {
    uint32_t itemId;
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    int32_t rangeMin;
    int32_t rangeMax;
    uint32_t hasRange;
    uint32_t stockRangeLine; // the game prints its own base-roll line below
};

struct FgSkillIcon {
    uint32_t frame;
    uint32_t frameDisabled;
    char path[96];
};

struct FgSkillLevel {
    uint32_t base;
    uint32_t items;
    uint32_t other;
    uint32_t final;
};

struct FgSource {
    uint32_t statId;
    uint32_t layer;
    int32_t value;
    uint32_t source;
    uint32_t sourceId;
    uint32_t socketIndex;
};

struct FgCollection {
    uint32_t flags;
    uint32_t collectionId;
};

struct FgRect {
    int32_t x, y, w, h;
};

namespace {

// Same values as OL_OK / OL_ERR_INVALID_ARG / OL_ERR_NOT_FOUND / OL_ERR_BUFFER_TOO_SMALL.
constexpr int32_t kSiteOk = 0;
constexpr int32_t kSiteInvalid = -1;
constexpr int32_t kSiteNotFound = -7;
constexpr int32_t kSiteBufferTooSmall = -8;

const FgStatLine g_lines[] = {
    {40, 0, 0, 15, 10, 20, 1, 1},   // strength, stock base-roll line present
    {40, 7, 0, 30, 0, 0, 0, 0},     // life, no range data
    {41, 0, 0, 12, 10, 20, 1, 0},   // strength, no stock line
    {41, 31, 0, 100, 80, 120, 1, 0},// defense
    {42, 500, 0, 7, 0, 0, 0, 0},    // a plugin-described stat
};

struct FgStatDesc {
    uint32_t statId;
    uint32_t descId;
    const char* prefix;
    const char* suffix;
};

const FgStatDesc g_descs[] = {
    {0, 1, "+", " to Strength"},
    {7, 1, "+", " to Life"},
    {31, 2, "+", " Defense"},
    {500, 1000, "", ""},
};

struct FgArt {
    uint32_t itemId;
    const char* path;
};

const FgArt g_art[] = {
    {40, "data/hd/global/ui/items/weapon/axe/hax"},
    {41, "data/hd/global/ui/items/armor/helmet/cap_unique"},
    {42, "data/hd/global/ui/items/misc/ring/ring3"},
};

struct FgRowAsset {
    const char* table;
    uint32_t row;
    uint32_t kind;
    const char* name;
};

const FgRowAsset g_assets[] = {
    {"weapons", 0, 1, "hax"},
    {"weapons", 0, 2, "axe/hax"},
    {"skills", 36, 1, "firebolt"},
    {"skills", 36, 4, "missiles/firebolt"},
};

const FgSource g_sources[] = {
    {31, 0, 80, 1, 0, 0xFFFFFFFFu},     // base defense of the item type
    {31, 0, 20, 2, 113, 0xFFFFFFFFu},   // a prefix
    {0, 0, 12, 5, 610, 0},              // a socketed jewel
};

int32_t g_tooltipKind = 0;
FgRect g_tooltipRect = {0, 0, 0, 0};

size_t fgLen(const char* s) {
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

bool fgEqual(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// Text copy-out with the SDK's rule: text + NUL, or BUFFER_TOO_SMALL and the length.
int32_t fgCopyOut(const char* text, char* buffer, size_t capacity, size_t* outLength) {
    const size_t n = fgLen(text);
    *outLength = n;
    if (buffer == nullptr || capacity <= n) return kSiteBufferTooSmall;
    for (size_t i = 0; i < n; ++i) buffer[i] = text[i];
    buffer[n] = '\0';
    return kSiteOk;
}

size_t fgAppend(char* dst, size_t at, size_t capacity, const char* src) {
    while (*src != '\0' && at + 1 < capacity) dst[at++] = *src++;
    if (capacity > 0) dst[at < capacity ? at : capacity - 1] = '\0';
    return at;
}

size_t fgAppendInt(char* dst, size_t at, size_t capacity, int32_t value) {
    char digits[16];
    size_t n = 0;
    uint32_t v = value < 0 ? 0u - static_cast<uint32_t>(value) : static_cast<uint32_t>(value);
    do {
        digits[n++] = static_cast<char>('0' + v % 10u);
        v /= 10u;
    } while (v != 0 && n < sizeof(digits));
    if (value < 0) at = fgAppend(dst, at, capacity, "-");
    char one[2] = {0, 0};
    while (n > 0) {
        one[0] = digits[--n];
        at = fgAppend(dst, at, capacity, one);
    }
    return at;
}

} // namespace

FG_STRINGS_UI_SITE int32_t strings_ui_stat_desc(uint32_t statId, uint32_t* outDescId) {
    if (outDescId == nullptr) return kSiteInvalid;
    for (const auto& d : g_descs) {
        if (d.statId == statId) {
            *outDescId = d.descId;
            return kSiteOk;
        }
    }
    return kSiteNotFound;
}

// The game's own wording of one stat line. Unknown stats and plugin ids
// (the game has no function for them) read "stat <id>: <value>".
FG_STRINGS_UI_SITE int32_t strings_ui_stat_text(uint32_t statId, int32_t value, char* buffer, size_t capacity,
                                                size_t* outLength) {
    if (outLength == nullptr || (buffer == nullptr && capacity > 0)) return kSiteInvalid;
    char text[96];
    size_t at = 0;
    text[0] = '\0';
    const FgStatDesc* desc = nullptr;
    for (const auto& d : g_descs) {
        if (d.statId == statId && d.descId < 1000u) desc = &d;
    }
    if (desc != nullptr) {
        at = fgAppend(text, at, sizeof(text), desc->prefix);
        at = fgAppendInt(text, at, sizeof(text), value);
        at = fgAppend(text, at, sizeof(text), desc->suffix);
    } else {
        at = fgAppend(text, at, sizeof(text), "stat ");
        at = fgAppendInt(text, at, sizeof(text), static_cast<int32_t>(statId));
        at = fgAppend(text, at, sizeof(text), ": ");
        at = fgAppendInt(text, at, sizeof(text), value);
    }
    (void)at;
    return fgCopyOut(text, buffer, capacity, outLength);
}

// Copy the item's stat lines (array copy-out).
FG_STRINGS_UI_SITE int32_t strings_ui_item_lines(uint32_t itemId, FgStatLine* out, uint32_t capacity,
                                                 uint32_t* outCount) {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return kSiteInvalid;
    uint32_t total = 0;
    for (const auto& l : g_lines) {
        if (l.itemId != itemId) continue;
        if (total < capacity) out[total] = l;
        ++total;
    }
    if (total == 0) return kSiteNotFound;
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_STRINGS_UI_SITE int32_t strings_ui_item_art(uint32_t itemId, char* buffer, size_t capacity, size_t* outLength) {
    if (outLength == nullptr || (buffer == nullptr && capacity > 0)) return kSiteInvalid;
    for (const auto& a : g_art) {
        if (a.itemId == itemId) return fgCopyOut(a.path, buffer, capacity, outLength);
    }
    return kSiteNotFound;
}

FG_STRINGS_UI_SITE int32_t strings_ui_skill_icon(uint32_t skillId, FgSkillIcon* out) {
    if (out == nullptr) return kSiteInvalid;
    if (skillId != 36u) return kSiteNotFound;
    out->frame = 2;
    out->frameDisabled = 3;
    size_t len = 0;
    return fgCopyOut("data/hd/global/ui/spells/skillicon/sorceress", out->path, sizeof(out->path), &len);
}

FG_STRINGS_UI_SITE int32_t strings_ui_row_asset(const char* table, uint32_t row, uint32_t kind, char* buffer,
                                                size_t capacity, size_t* outLength) {
    if (table == nullptr || outLength == nullptr || (buffer == nullptr && capacity > 0)) return kSiteInvalid;
    for (const auto& a : g_assets) {
        if (a.row == row && a.kind == kind && fgEqual(a.table, table)) {
            return fgCopyOut(a.name, buffer, capacity, outLength);
        }
    }
    return kSiteNotFound;
}

FG_STRINGS_UI_SITE int32_t strings_ui_skill_level(uint32_t unitType, uint32_t unitId, uint32_t skillId,
                                                  FgSkillLevel* out) {
    if (out == nullptr) return kSiteInvalid;
    if (unitType != 0u || unitId != 1u || skillId != 36u) return kSiteNotFound;
    out->base = 5;
    out->items = 2;
    out->other = 1;
    out->final = 8;
    return kSiteOk;
}

// EDmgMin = 3 per level, EDmgMax = 6 per level, ToHit = 10 + 5 per level.
FG_STRINGS_UI_SITE int32_t strings_ui_skill_formula(uint32_t skillId, uint32_t level, const char* column,
                                                    int64_t* outValue) {
    if (column == nullptr || outValue == nullptr) return kSiteInvalid;
    if (skillId != 36u) return kSiteNotFound;
    const int64_t lv = static_cast<int64_t>(level);
    if (fgEqual(column, "EDmgMin")) {
        *outValue = 3 * lv;
    } else if (fgEqual(column, "EDmgMax")) {
        *outValue = 6 * lv;
    } else if (fgEqual(column, "ToHit")) {
        *outValue = 10 + 5 * lv;
    } else {
        return kSiteNotFound;
    }
    return kSiteOk;
}

FG_STRINGS_UI_SITE int32_t strings_ui_stat_sources(uint32_t itemId, FgSource* out, uint32_t capacity,
                                                   uint32_t* outCount) {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return kSiteInvalid;
    if (itemId != 41u) return kSiteNotFound;
    const uint32_t total = static_cast<uint32_t>(sizeof(g_sources) / sizeof(g_sources[0]));
    for (uint32_t i = 0; i < total && i < capacity; ++i) out[i] = g_sources[i];
    *outCount = total;
    return total > capacity ? kSiteBufferTooSmall : kSiteOk;
}

FG_STRINGS_UI_SITE int32_t strings_ui_affix_allowed(uint32_t itemId, uint32_t affixId, int32_t* outAllowed) {
    if (outAllowed == nullptr) return kSiteInvalid;
    if (itemId < 40u || itemId > 42u) return kSiteNotFound;
    *outAllowed = (affixId == 100u || (affixId == 113u && itemId == 41u)) ? 1 : 0;
    return kSiteOk;
}

// kind 1 sell, 2 buy, 3 repair; vendor 9 sells 5% cheaper.
FG_STRINGS_UI_SITE int32_t strings_ui_item_price(uint32_t itemId, uint32_t kind, uint32_t vendorId,
                                                 int64_t* outGold) {
    if (outGold == nullptr) return kSiteInvalid;
    if (itemId < 40u || itemId > 42u) return kSiteNotFound;
    const int64_t base = static_cast<int64_t>(itemId - 39u) * 1000;
    switch (kind) {
    case 1: *outGold = base / 4; break;
    case 2: *outGold = vendorId == 9u ? base * 95 / 100 : base; break;
    case 3: *outGold = base / 16; break;
    default: return kSiteInvalid;
    }
    return kSiteOk;
}

FG_STRINGS_UI_SITE int32_t strings_ui_item_collection(uint32_t itemId, FgCollection* out) {
    if (out == nullptr) return kSiteInvalid;
    if (itemId == 41u) {
        out->flags = 0x3u;
        out->collectionId = 7;
    } else if (itemId == 40u) {
        out->flags = 0x5u;
        out->collectionId = 3;
    } else if (itemId == 42u) {
        out->flags = 0;
        out->collectionId = 0;
    } else {
        return kSiteNotFound;
    }
    return kSiteOk;
}

// The visible tooltip's rectangle: kind 0 = any; NOT_FOUND when none shows.
FG_STRINGS_UI_SITE int32_t strings_ui_tooltip_rect(int32_t kind, int32_t set, FgRect* rect) {
    if (rect == nullptr) return kSiteInvalid;
    if (set != 0) {
        g_tooltipKind = kind;
        g_tooltipRect = *rect;
        return kSiteOk;
    }
    if (g_tooltipKind == 0 || (kind != 0 && kind != g_tooltipKind)) return kSiteNotFound;
    *rect = g_tooltipRect;
    return kSiteOk;
}

#if defined(__has_include)
#if __has_include(<openloader/host/backend/strings_ui.h>)
#include "strings_ui_site.h"

static_assert(kSiteOk == OL_OK && kSiteInvalid == OL_ERR_INVALID_ARG && kSiteNotFound == OL_ERR_NOT_FOUND &&
                  kSiteBufferTooSmall == OL_ERR_BUFFER_TOO_SMALL,
              "fakegame site codes follow the host-attach codes");

namespace {

constexpr uint32_t kMaxLines = 48;
constexpr size_t kLineText = 256;
constexpr size_t kSinkBytes = 65536;

struct HostLine {
    ol_tooltip_line info;
    char text[kLineText];
};

struct HostTooltip {
    HostLine lines[kMaxLines];
    uint32_t count;
};

struct HostSink {
    char text[kSinkBytes + 1];
    size_t length;
};

struct HostState {
    const ol_strings_ui_core_hooks* hooks;
    void* coreContext;
    uint32_t mask;
    uint32_t vote;
    int32_t modifier;
    uint64_t widget;
    int32_t widgetTooltip;
    size_t widgetLength;
    char widgetHead[64];
};

HostState g_host = {};
HostTooltip g_tooltip = {};
HostSink g_sink = {};

void copyText(char* dst, size_t capacity, const char* src) {
    size_t i = 0;
    if (src != nullptr) {
        for (; src[i] != '\0' && i + 1 < capacity; ++i) dst[i] = src[i];
    }
    dst[i] = '\0';
}

/* ---- a host-owned text sink (the game's tooltip text buffer) ---------- */

ol_result OL_CALL sinkAppend(void* context, const char* text, size_t length) noexcept {
    auto* s = static_cast<HostSink*>(context);
    if (s == nullptr || (text == nullptr && length != 0)) return OL_ERR_INVALID_ARG;
    if (text == nullptr) return OL_OK;
    if (length == OL_TEXT_NUL_TERMINATED) length = fgLen(text);
    size_t take = length;
    if (s->length + take > kSinkBytes) take = kSinkBytes - s->length;
    for (size_t i = 0; i < take; ++i) s->text[s->length + i] = text[i];
    s->length += take;
    s->text[s->length] = '\0';
    return take == length ? static_cast<ol_result>(OL_OK) : static_cast<ol_result>(OL_ERR_LIMIT);
}

ol_result OL_CALL sinkClear(void* context) noexcept {
    auto* s = static_cast<HostSink*>(context);
    if (s == nullptr) return OL_ERR_INVALID_ARG;
    s->length = 0;
    s->text[0] = '\0';
    return OL_OK;
}

size_t OL_CALL sinkLength(void* context) noexcept {
    auto* s = static_cast<HostSink*>(context);
    return s == nullptr ? 0 : s->length;
}

ol_result OL_CALL sinkRead(void* context, char* buffer, size_t capacity, size_t* outLength) noexcept {
    auto* s = static_cast<HostSink*>(context);
    if (s == nullptr || outLength == nullptr || (buffer == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    return fgCopyOut(s->text, buffer, capacity, outLength);
}

ol_uix_text_sink hostSink(HostSink* s) {
    s->length = 0;
    s->text[0] = '\0';
    ol_uix_text_sink sink = {};
    sink.structSize = static_cast<uint32_t>(sizeof(sink));
    sink.maxBytes = static_cast<uint32_t>(kSinkBytes);
    sink.context = s;
    sink.append = sinkAppend;
    sink.clear = sinkClear;
    sink.length = sinkLength;
    sink.read = sinkRead;
    return sink;
}

/* ---- the tooltip editor over g_tooltip ----------------------------------- */

uint32_t OL_CALL edCount(void* context) noexcept {
    return static_cast<HostTooltip*>(context)->count;
}

ol_result OL_CALL edGetLine(void* context, uint32_t index, ol_tooltip_line* outInfo,
                            const ol_uix_text_sink* outText) noexcept {
    auto* t = static_cast<HostTooltip*>(context);
    if (index >= t->count) return OL_ERR_NOT_FOUND;
    if (outInfo != nullptr) {
        if (outInfo->structSize < 4u) return OL_ERR_BAD_STRUCT_SIZE;
        const uint32_t fit = outInfo->structSize < sizeof(ol_tooltip_line) ? (outInfo->structSize & ~3u)
                                                                           : static_cast<uint32_t>(sizeof(ol_tooltip_line));
        const auto* src = reinterpret_cast<const unsigned char*>(&t->lines[index].info);
        auto* dst = reinterpret_cast<unsigned char*>(outInfo);
        for (uint32_t i = 4; i < fit; ++i) dst[i] = src[i];
        outInfo->structSize = fit;
    }
    if (outText != nullptr && outText->append != nullptr) {
        outText->append(outText->context, t->lines[index].text, OL_TEXT_NUL_TERMINATED);
    }
    return OL_OK;
}

ol_result OL_CALL edSetText(void* context, uint32_t index, const char* text) noexcept {
    auto* t = static_cast<HostTooltip*>(context);
    if (index >= t->count || text == nullptr) return OL_ERR_INVALID_ARG;
    copyText(t->lines[index].text, kLineText, text);
    return OL_OK;
}

ol_result OL_CALL edSetColor(void* context, uint32_t index, ol_color color) noexcept {
    auto* t = static_cast<HostTooltip*>(context);
    if (index >= t->count) return OL_ERR_INVALID_ARG;
    t->lines[index].info.color = color;
    return OL_OK;
}

ol_result OL_CALL edInsert(void* context, uint32_t index, const char* text, const ol_tooltip_line* info) noexcept {
    auto* t = static_cast<HostTooltip*>(context);
    if (index > t->count || text == nullptr) return OL_ERR_INVALID_ARG;
    if (t->count >= kMaxLines) return OL_ERR_LIMIT;
    for (uint32_t i = t->count; i > index; --i) t->lines[i] = t->lines[i - 1];
    HostLine& l = t->lines[index];
    l = HostLine{};
    l.info.structSize = static_cast<uint32_t>(sizeof(ol_tooltip_line));
    if (info != nullptr && info->structSize >= 8u) {
        const uint32_t fit = info->structSize < sizeof(ol_tooltip_line) ? (info->structSize & ~3u)
                                                                        : static_cast<uint32_t>(sizeof(ol_tooltip_line));
        const auto* src = reinterpret_cast<const unsigned char*>(info);
        auto* dst = reinterpret_cast<unsigned char*>(&l.info);
        for (uint32_t i = 4; i < fit; ++i) dst[i] = src[i];
    } else {
        l.info.flags = OL_LINE_FLAG_PLUGIN;
    }
    copyText(l.text, kLineText, text);
    ++t->count;
    return OL_OK;
}

ol_result OL_CALL edRemove(void* context, uint32_t index) noexcept {
    auto* t = static_cast<HostTooltip*>(context);
    if (index >= t->count) return OL_ERR_INVALID_ARG;
    for (uint32_t i = index; i + 1 < t->count; ++i) t->lines[i] = t->lines[i + 1];
    --t->count;
    return OL_OK;
}

const ol_tooltip_editor g_editor = {
    static_cast<uint32_t>(sizeof(ol_tooltip_editor)), 0, &g_tooltip, edCount, edGetLine, edSetText, edSetColor,
    edInsert, edRemove,
};

void pushLine(const char* text, const ol_tooltip_line& info) {
    if (g_tooltip.count >= kMaxLines) return;
    HostLine& l = g_tooltip.lines[g_tooltip.count++];
    l.info = info;
    l.info.structSize = static_cast<uint32_t>(sizeof(ol_tooltip_line));
    copyText(l.text, kLineText, text);
}

/* One stat line in the game's words, unless a formatter answers HANDLED. */
int32_t wordStat(uint32_t statId, uint32_t layer, int32_t value, uint32_t context, ol_unit_ref item,
                 const ol_uix_text_sink* text) {
    uint32_t descId = 0;
    const bool described = strings_ui_stat_desc(statId, &descId) == kSiteOk;
    if (described && g_host.hooks != nullptr && (g_host.mask & 0x1u) != 0 && g_host.hooks->formatStat != nullptr) {
        ol_result rc = OL_OK;
        HostSink staging = {};
        const ol_uix_text_sink stagingSink = hostSink(&staging);
        if (g_host.hooks->formatStat(descId, statId, layer, value, 0, context, item, &stagingSink,
                                     g_host.coreContext) == OL_DECIDE_HANDLED) {
            rc = text->append(text->context, staging.text, staging.length);
            return rc;
        }
    }
    char buf[96];
    size_t len = 0;
    const int32_t rc = strings_ui_stat_text(statId, value, buf, sizeof(buf), &len);
    if (rc != kSiteOk) return rc;
    return text->append(text->context, buf, len);
}

/* ---- backend ---------------------------------------------------------------- */

int32_t OL_CALL beBindCore(const ol_strings_ui_core_hooks* hooks, void* coreContext, void*) noexcept {
    if (hooks == nullptr || hooks->structSize < OL_STRINGS_UI_CORE_HOOKS_V1_SIZE) return OL_ERR_BAD_STRUCT_SIZE;
    g_host.hooks = hooks;
    g_host.coreContext = coreContext;
    return OL_OK;
}

int32_t OL_CALL beSetActiveHooks(uint32_t hookMask, uint32_t rangeVote, void*) noexcept {
    g_host.mask = hookMask;
    g_host.vote = rangeVote;
    return OL_OK;
}

int32_t OL_CALL beGetRangesShown(int32_t* outShown, void*) noexcept {
    if (outShown == nullptr) return OL_ERR_INVALID_ARG;
    if (g_host.vote == OL_RANGE_VOTE_HIDE) {
        *outShown = 0;
    } else if (g_host.vote == OL_RANGE_VOTE_SHOW) {
        *outShown = 1;
    } else {
        *outShown = g_host.modifier != 0 ? 1 : 0;
    }
    return OL_OK;
}

int32_t OL_CALL beFormatStatLine(uint32_t statId, uint32_t layer, int32_t value, ol_unit_ref item,
                                 const ol_uix_text_sink* text, void*) noexcept {
    if (text == nullptr || text->append == nullptr) return OL_ERR_INVALID_ARG;
    return wordStat(statId, layer, value, OL_STAT_CTX_PLUGIN, item, text);
}

int32_t OL_CALL beFormatItemProperties(ol_unit_ref item, const ol_uix_text_sink* text, void*) noexcept {
    if (text == nullptr || text->append == nullptr) return OL_ERR_INVALID_ARG;
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    FgStatLine lines[8];
    uint32_t n = 0;
    const int32_t rc = strings_ui_item_lines(item.id, lines, 8, &n);
    if (rc != kSiteOk) return rc;
    for (uint32_t i = 0; i < n; ++i) {
        if (i != 0) text->append(text->context, "\n", 1);
        const int32_t w = wordStat(lines[i].statId, lines[i].layer, lines[i].value, OL_STAT_CTX_ITEM_TOOLTIP, item, text);
        if (w != OL_OK) return w;
    }
    return OL_OK;
}

int32_t OL_CALL beFormatItemDescription(ol_unit_ref item, const ol_uix_text_sink* text, void* ud) noexcept {
    if (text == nullptr || text->append == nullptr) return OL_ERR_INVALID_ARG;
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    char head[32] = "Item ";
    fgAppendInt(head, fgLen(head), sizeof(head), static_cast<int32_t>(item.id));
    fgAppend(head, fgLen(head), sizeof(head), "\n");
    FgStatLine probe[1];
    uint32_t n = 0;
    if (strings_ui_item_lines(item.id, probe, 1, &n) == kSiteNotFound) return OL_ERR_NOT_FOUND;
    text->append(text->context, head, OL_TEXT_NUL_TERMINATED);
    return beFormatItemProperties(item, text, ud);
}

int32_t OL_CALL beFormatSkillDescription(uint32_t skillId, ol_unit_ref unit, const ol_uix_text_sink* text,
                                         void*) noexcept {
    if (text == nullptr || text->append == nullptr) return OL_ERR_INVALID_ARG;
    FgSkillLevel lv = {};
    if (strings_ui_skill_level(unit.type, unit.id, skillId, &lv) != kSiteOk) return OL_ERR_NOT_FOUND;
    int64_t mn = 0;
    int64_t mx = 0;
    strings_ui_skill_formula(skillId, lv.final, "EDmgMin", &mn);
    strings_ui_skill_formula(skillId, lv.final, "EDmgMax", &mx);
    char buf[96] = "Fire Bolt\nFire Damage: ";
    size_t at = fgLen(buf);
    at = fgAppendInt(buf, at, sizeof(buf), static_cast<int32_t>(mn));
    at = fgAppend(buf, at, sizeof(buf), "-");
    at = fgAppendInt(buf, at, sizeof(buf), static_cast<int32_t>(mx));
    return text->append(text->context, buf, at);
}

int32_t OL_CALL beSetWidgetLongText(uint64_t widget, int32_t tooltip, const char* text, size_t length,
                                    void*) noexcept {
    if (widget == 0 || (text == nullptr && length != 0)) return OL_ERR_INVALID_ARG;
    g_host.widget = widget;
    g_host.widgetTooltip = tooltip;
    g_host.widgetLength = length;
    size_t i = 0;
    for (; i < length && i + 1 < sizeof(g_host.widgetHead); ++i) g_host.widgetHead[i] = text[i];
    g_host.widgetHead[i] = '\0';
    return OL_OK;
}

int32_t OL_CALL beGetTooltipBounds(uint32_t kind, ol_rect* outBounds, void*) noexcept {
    if (outBounds == nullptr) return OL_ERR_INVALID_ARG;
    FgRect r = {};
    const int32_t rc = strings_ui_tooltip_rect(static_cast<int32_t>(kind), 0, &r);
    if (rc != kSiteOk) return rc;
    outBounds->x = r.x;
    outBounds->y = r.y;
    outBounds->width = r.w;
    outBounds->height = r.h;
    return OL_OK;
}

int32_t OL_CALL beGetItemArtPath(ol_unit_ref item, char* buffer, size_t capacity, size_t* outLength,
                                 void*) noexcept {
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    return strings_ui_item_art(item.id, buffer, capacity, outLength);
}

int32_t OL_CALL beGetSkillIcon(uint32_t skillId, ol_skill_icon* out, void*) noexcept {
    if (out == nullptr || out->structSize < sizeof(ol_skill_icon)) return OL_ERR_BAD_STRUCT_SIZE;
    FgSkillIcon icon = {};
    const int32_t rc = strings_ui_skill_icon(skillId, &icon);
    if (rc != kSiteOk) return rc;
    out->frame = icon.frame;
    out->frameDisabled = icon.frameDisabled;
    copyText(out->spritePath, sizeof(out->spritePath), icon.path);
    return OL_OK;
}

int32_t OL_CALL beGetRowAssetName(const char* table, uint32_t row, uint32_t assetKind, char* buffer,
                                  size_t capacity, size_t* outLength, void*) noexcept {
    return strings_ui_row_asset(table, row, assetKind, buffer, capacity, outLength);
}

int32_t OL_CALL beGetSkillLevel(ol_unit_ref unit, uint32_t skillId, ol_skill_level* out, void*) noexcept {
    if (out == nullptr || out->structSize < sizeof(ol_skill_level)) return OL_ERR_BAD_STRUCT_SIZE;
    FgSkillLevel lv = {};
    const int32_t rc = strings_ui_skill_level(unit.type, unit.id, skillId, &lv);
    if (rc != kSiteOk) return rc;
    out->skillId = skillId;
    out->baseLevel = lv.base;
    out->itemBonus = lv.items;
    out->otherBonus = lv.other;
    out->finalLevel = lv.final;
    return OL_OK;
}

int32_t OL_CALL beEvalSkillFormula(ol_unit_ref unit, uint32_t skillId, uint32_t level, const char* column,
                                   int64_t* outValue, void*) noexcept {
    if (level == 0) {
        FgSkillLevel lv = {};
        const int32_t rc = strings_ui_skill_level(unit.type, unit.id, skillId, &lv);
        if (rc != kSiteOk) return rc;
        level = lv.final;
    }
    return strings_ui_skill_formula(skillId, level, column, outValue);
}

int32_t OL_CALL beEnumItemStatSources(ol_unit_ref item, ol_item_stat_source* out, uint32_t capacity,
                                      uint32_t* outCount, void*) noexcept {
    if (outCount == nullptr || (out == nullptr && capacity > 0)) return OL_ERR_INVALID_ARG;
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    FgSource src[8];
    uint32_t total = 0;
    const int32_t rc = strings_ui_stat_sources(item.id, src, 8, &total);
    if (rc != kSiteOk) return rc;
    for (uint32_t i = 0; i < total && i < capacity; ++i) {
        ol_item_stat_source& e = out[i];
        e.structSize = static_cast<uint32_t>(sizeof(e));
        e.statId = src[i].statId;
        e.layer = src[i].layer;
        e.value = src[i].value;
        e.source = src[i].source;
        e.sourceId = src[i].sourceId;
        e.socketIndex = src[i].socketIndex;
        e.reserved = 0;
    }
    *outCount = total;
    return total > capacity ? OL_ERR_BUFFER_TOO_SMALL : OL_OK;
}

int32_t OL_CALL beCanAffixRoll(ol_unit_ref item, uint32_t affixId, int32_t* outAllowed, void*) noexcept {
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    return strings_ui_affix_allowed(item.id, affixId, outAllowed);
}

int32_t OL_CALL beGetItemPrice(ol_unit_ref item, uint32_t kind, ol_unit_ref vendor, int64_t* outGold,
                               void*) noexcept {
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    return strings_ui_item_price(item.id, kind, vendor.type == OL_UNIT_NONE ? 0u : vendor.id, outGold);
}

int32_t OL_CALL beGetItemCollection(ol_unit_ref item, ol_item_collection* out, void*) noexcept {
    if (out == nullptr || out->structSize < sizeof(ol_item_collection)) return OL_ERR_BAD_STRUCT_SIZE;
    if (item.type != OL_UNIT_ITEM) return OL_ERR_NOT_FOUND;
    FgCollection c = {};
    const int32_t rc = strings_ui_item_collection(item.id, &c);
    if (rc != kSiteOk) return rc;
    out->flags = c.flags;
    out->collectionId = c.collectionId;
    out->reserved = 0;
    return OL_OK;
}

} // namespace

extern "C" const ol_strings_ui_backend ol_fakegame_strings_ui_backend = {
    OL_STRINGS_UI_BACKEND_V1_SIZE,
    0,
    beBindCore,
    beSetActiveHooks,
    beGetRangesShown,
    beFormatStatLine,
    beFormatItemProperties,
    beFormatItemDescription,
    beFormatSkillDescription,
    beSetWidgetLongText,
    beGetTooltipBounds,
    beGetItemArtPath,
    beGetSkillIcon,
    beGetRowAssetName,
    beGetSkillLevel,
    beEvalSkillFormula,
    beEnumItemStatSources,
    beCanAffixRoll,
    beGetItemPrice,
    beGetItemCollection,
};

/* ---- drivers ------------------------------------------------------------------- */

extern "C" void ol_fakegame_strings_ui_reset(void) {
    g_host = HostState{};
    g_tooltip.count = 0;
    FgRect none = {};
    strings_ui_tooltip_rect(0, 1, &none);
}

extern "C" void ol_fakegame_strings_ui_set_modifier(int32_t down) { g_host.modifier = down; }
extern "C" uint32_t ol_fakegame_strings_ui_active_mask(void) { return g_host.mask; }
extern "C" uint32_t ol_fakegame_strings_ui_range_vote(void) { return g_host.vote; }
extern "C" int32_t ol_fakegame_strings_ui_bound(void) { return g_host.hooks != nullptr ? 1 : 0; }

extern "C" const ol_tooltip_editor* ol_fakegame_strings_ui_item_tooltip(uint32_t itemId) {
    FgStatLine lines[8];
    uint32_t n = 0;
    if (strings_ui_item_lines(itemId, lines, 8, &n) != kSiteOk) return nullptr;
    g_tooltip.count = 0;
    const ol_unit_ref ref = {OL_UNIT_ITEM, itemId};
    char head[32] = "Item ";
    fgAppendInt(head, fgLen(head), sizeof(head), static_cast<int32_t>(itemId));
    pushLine(head, ol_tooltip_line{});
    for (uint32_t i = 0; i < n; ++i) {
        const FgStatLine& s = lines[i];
        HostSink word = {};
        const ol_uix_text_sink wordSink = hostSink(&word);
        wordStat(s.statId, s.layer, s.value, OL_STAT_CTX_ITEM_TOOLTIP, ref, &wordSink);
        ol_tooltip_line info = {};
        info.flags = OL_LINE_FLAG_STAT | (s.hasRange != 0 ? OL_LINE_FLAG_RANGE : 0u);
        info.statId = s.statId;
        info.layer = s.layer;
        info.value = s.value;
        info.rangeMin = s.rangeMin;
        info.rangeMax = s.rangeMax;
        pushLine(word.text, info);
        if (s.stockRangeLine != 0) {
            char base[64] = "Base: ";
            size_t at = fgLen(base);
            at = fgAppendInt(base, at, sizeof(base), s.rangeMin);
            at = fgAppend(base, at, sizeof(base), "-");
            fgAppendInt(base, at, sizeof(base), s.rangeMax);
            ol_tooltip_line stock = {};
            stock.flags = OL_LINE_FLAG_RANGE;
            stock.statId = s.statId;
            stock.layer = s.layer;
            stock.rangeMin = s.rangeMin;
            stock.rangeMax = s.rangeMax;
            pushLine(base, stock);
        }
    }
    return &g_editor;
}

extern "C" const ol_tooltip_editor* ol_fakegame_strings_ui_skill_tooltip(uint32_t skillId, ol_unit_ref owner) {
    FgSkillLevel lv = {};
    if (strings_ui_skill_level(owner.type, owner.id, skillId, &lv) != kSiteOk) return nullptr;
    g_tooltip.count = 0;
    pushLine("Fire Bolt", ol_tooltip_line{});
    pushLine("Fire Damage", ol_tooltip_line{});
    if (g_host.hooks != nullptr && (g_host.mask & 0x2u) != 0 && g_host.hooks->skillTooltip != nullptr) {
        g_host.hooks->skillTooltip(skillId, lv.base, lv.final, 1u, owner, &g_editor, g_host.coreContext);
    }
    return &g_editor;
}

extern "C" const char* ol_fakegame_strings_ui_line_text(uint32_t index) {
    return index < g_tooltip.count ? g_tooltip.lines[index].text : "";
}

extern "C" uint32_t ol_fakegame_strings_ui_missing_string(uint32_t id, const char* key, const char* locale,
                                                          char* buffer, size_t capacity) {
    if (buffer != nullptr && capacity > 0) buffer[0] = '\0';
    if (g_host.hooks == nullptr || (g_host.mask & 0x8u) == 0 || g_host.hooks->missingString == nullptr) {
        return OL_DECIDE_PASS;
    }
    const ol_uix_text_sink sink = hostSink(&g_sink);
    const uint32_t d = g_host.hooks->missingString(id, key, locale, &sink, g_host.coreContext);
    if (buffer != nullptr && capacity > 0) copyText(buffer, capacity, g_sink.text);
    return d;
}

extern "C" int32_t ol_fakegame_strings_ui_sheet_rows(uint32_t section, ol_unit_ref unit, ol_sheet_row* rows,
                                                     uint32_t capacity, uint32_t* outCount) {
    if (outCount == nullptr) return OL_ERR_INVALID_ARG;
    if (g_host.hooks == nullptr || (g_host.mask & 0x10u) == 0 || g_host.hooks->sheetRows == nullptr) {
        *outCount = 0;
        return OL_OK;
    }
    return g_host.hooks->sheetRows(section, unit, rows, capacity, outCount, g_host.coreContext);
}

extern "C" void ol_fakegame_strings_ui_show_tooltip(uint32_t kind, uint32_t id, ol_unit_ref subject, ol_rect bounds,
                                                    int32_t shown) {
    FgRect r = {bounds.x, bounds.y, bounds.width, bounds.height};
    if (shown == 0) r = FgRect{};
    strings_ui_tooltip_rect(shown != 0 ? static_cast<int32_t>(kind) : 0, 1, &r);
    if (g_host.hooks != nullptr && g_host.hooks->tooltipShown != nullptr) {
        g_host.hooks->tooltipShown(kind, id, subject, bounds, shown, g_host.coreContext);
    }
}

extern "C" void ol_fakegame_strings_ui_last_widget(uint64_t* widget, int32_t* tooltip, size_t* length, char* head,
                                                   size_t headCapacity) {
    if (widget != nullptr) *widget = g_host.widget;
    if (tooltip != nullptr) *tooltip = g_host.widgetTooltip;
    if (length != nullptr) *length = g_host.widgetLength;
    if (head != nullptr && headCapacity > 0) copyText(head, headCapacity, g_host.widgetHead);
}

#endif
#endif
