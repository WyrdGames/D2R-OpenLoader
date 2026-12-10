/*
 * widestats_render.cpp — Item stat line renderer behind export 1341.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "widestats_internal.hpp"

#include <cstdint>
#include <cstring>

namespace ws {
namespace {

constexpr size_t kLineBytes = 256;
constexpr size_t kMaxRangeTableBytes = 512;
constexpr size_t kMaxOutBytes = 32;
constexpr uint32_t kMaxPropertyId = 0x7fff;
constexpr uint32_t kLayerShiftMask = 0x1f;

/* Property function codes (the game's property table), as the renderer branches on them. */
constexpr int32_t kFuncRange = 1;
constexpr int32_t kFuncPairFirst = 2;
constexpr int32_t kFuncPairLast = 4;
constexpr int32_t kFuncDefault = 4;
constexpr int32_t kFuncExactLayer = 5;
constexpr int32_t kFuncShiftedLayer = 6;

/* Stat ids whose second damage figure is folded into the first when both exist. */
constexpr uint32_t kStatMinDamage = 21;
constexpr uint32_t kStatMaxDamage = 22;
constexpr uint32_t kStatSecondaryMinDamage = 23;
constexpr uint32_t kStatSecondaryMaxDamage = 24;

struct StatSpan {
    const WideEntry* data;
    int64_t          count;
};

struct PropertyHit {
    bool    found;
    int32_t func;
    int32_t a;
    int32_t b;
};

struct Tokens {
    const char* newline;
    const char* comma;
    const char* space;
    const char* bullet;
};

bool bindings_ready() {
    const WsBindings& g = g_ws;
    return g.fn_ItemStatCostRow && g.fn_DataTables && g.fn_StatRangeCollect &&
           g.fn_LookupString && g.fn_StringAppend && g.fn_PropertyAssignsStat &&
           g.fn_PropertyFunction && g.fn_FormatGroupedRange && g.fn_FormatStatPair &&
           g.fn_ScaleDisplayValue && g.fn_StatGroupCheck && g.fn_FormatStatLine &&
           g.c_StatPropertyRecordSize > 0 && g.c_StatRenderOutSize > 0 &&
           g.c_StatRenderOutSize <= static_cast<int32_t>(kMaxOutBytes) &&
           g.c_StatRangeTableSize > 0 &&
           g.c_StatRangeTableSize <= static_cast<int32_t>(kMaxRangeTableBytes);
}

template <size_t N>
const char* lookup_token(const char (&name)[N]) {
    const NameView view{name, N - 1};
    const char* text = g_ws.fn_LookupString(&view);
    return text ? text : "";
}

/* The span is the stat list's own sorted vector: the extended list keeps its wide entries in a second vector. */
StatSpan span_of(void* statList) {
    const intptr_t off = is_extended(statList) ? g_ws.f_sl_extendedStatVector
                                               : g_ws.f_sl_statVector;
    StatSpan s{};
    s.data = cfld<const WideEntry*>(statList, off);
    s.count = cfld<int64_t>(statList, off + static_cast<intptr_t>(sizeof(void*)));
    return s;
}

const WideEntry* first_entry_of(const StatSpan& span, uint32_t statId) {
    const uint64_t key = static_cast<uint64_t>(statId) << 32;
    int64_t lo = 0, hi = span.count;
    while (lo < hi) {
        const int64_t mid = lo + (hi - lo) / 2;
        if (span.data[mid].key < key) lo = mid + 1;
        else hi = mid;
    }
    return span.data + lo;
}

class Renderer {
public:
    Renderer(const StatRenderRequest& req, void* tables, const uint8_t* optCopy,
             bool hasProps, uint64_t propCount)
        : req_(req), tables_(tables), hasProps_(hasProps), propCount_(propCount) {
        std::memcpy(optCopy_, optCopy, static_cast<size_t>(g_ws.c_StatRenderOutSize));
        std::memset(rangeTable_, 0, sizeof(rangeTable_));
    }

    void run();

private:
    PropertyHit match_property(uint32_t statId, uint32_t layer) const;
    bool format_line(uint32_t statId, uint32_t layer, int32_t value, const PropertyHit& hit,
                     char* line) const;
    bool format_plain(uint32_t statId, uint32_t layer, int32_t value, int32_t func,
                      char* line) const;
    bool folded_into_primary(uint32_t statId) const;
    void emit(char* line) const;
    void append(char* dst, uint64_t cap, const char* src) const {
        g_ws.fn_StringAppend(dst, cap, src);
    }

    const StatRenderRequest& req_;
    void*    tables_;
    bool     hasProps_;
    uint64_t propCount_;
    Tokens   tokens_{};
    alignas(8) uint8_t optCopy_[kMaxOutBytes] = {};
    alignas(8) uint8_t rangeTable_[kMaxRangeTableBytes];
};

PropertyHit Renderer::match_property(uint32_t statId, uint32_t layer) const {
    if (!hasProps_) return {true, kFuncDefault, 0, 0};
    if (propCount_ == 0) return {false, kFuncDefault, 0, 0};

    const int32_t shift = static_cast<int32_t>(
        cfld<uint32_t>(tables_, g_ws.f_dt_layerShiftWord) & kLayerShiftMask);
    const int32_t shiftedLayer = static_cast<int32_t>(layer) >> shift;
    const char* rec = static_cast<const char*>(req_.props);
    for (uint64_t i = 0; i < propCount_; ++i, rec += g_ws.c_StatPropertyRecordSize) {
        const uint32_t id = cfld<uint32_t>(rec, g_ws.f_propertyrec_id);
        if (id > kMaxPropertyId) continue;
        if (!g_ws.fn_PropertyAssignsStat(req_.dataCtx, id, statId)) continue;
        const int32_t func = g_ws.fn_PropertyFunction(req_.dataCtx, id);
        if (func < 0) continue;

        const int32_t match = cfld<int32_t>(rec, g_ws.f_propertyrec_match);
        const int32_t lo = cfld<int32_t>(rec, g_ws.f_propertyrec_min);
        const int32_t hi = cfld<int32_t>(rec, g_ws.f_propertyrec_max);
        if (func == kFuncShiftedLayer) {
            if (match != shiftedLayer) continue;
            return hi != 0 ? PropertyHit{true, func, 0, 0} : PropertyHit{true, func, lo, hi};
        }
        if (func == kFuncExactLayer) {
            if (match != static_cast<int32_t>(layer)) continue;
            return {true, func, lo, hi};
        }
        if (func >= kFuncPairFirst && func <= kFuncPairLast) return {true, func, 0, 0};
        return {true, func, lo, hi};
    }
    return {false, kFuncDefault, 0, 0};
}

bool Renderer::format_plain(uint32_t statId, uint32_t layer, int32_t value, int32_t func,
                            char* line) const {
    void* row = g_ws.fn_ItemStatCostRow(req_.dataCtx, statId);
    if (!row) return false;
    uint64_t shiftState = 0;
    const int32_t scaled =
        g_ws.fn_ScaleDisplayValue(req_.unit, statId, value, row, &shiftState, 0);
    int32_t isLast = 1;
    const int32_t grouped =
        g_ws.fn_StatGroupCheck(req_.unit, req_.statList, statId, scaled, row, &isLast);
    if (grouped != 0 && isLast == 0) return false;
    return g_ws.fn_FormatStatLine(req_.unit, row, scaled, layer, grouped != 0 ? 1 : 0, line,
                                  func) != 0;
}

bool Renderer::format_line(uint32_t statId, uint32_t layer, int32_t value,
                           const PropertyHit& hit, char* line) const {
    bool formatted = false;
    if (hit.a != hit.b)
        formatted = g_ws.fn_FormatStatPair(req_.unit, req_.statList, statId, layer, hit.a, hit.b,
                                           line, hit.func) != 0;
    if (!formatted && hit.func == kFuncRange)
        formatted = g_ws.fn_FormatStatPair(req_.unit, req_.statList, statId, layer, value, value,
                                           line, kFuncRange) != 0;
    if (formatted) return true;
    if (hit.a != hit.b) return false;
    return format_plain(statId, layer, value, hit.func, line);
}

bool Renderer::folded_into_primary(uint32_t statId) const {
    uint32_t primary;
    if (statId == kStatSecondaryMaxDamage) primary = kStatMaxDamage;
    else if (statId == kStatSecondaryMinDamage) primary = kStatMinDamage;
    else return false;
    return read_with_fmin(req_.statList, primary, 0, req_.dataCtx, false) != 0;
}

void Renderer::emit(char* line) const {
    const uint64_t cap = static_cast<uint64_t>(static_cast<uint32_t>(req_.capacity));
    if (req_.lineMode) {
        append(line, kLineBytes, tokens_.newline);
    } else if (*req_.emitted != 0) {
        append(req_.text, cap, tokens_.comma);
        append(req_.text, cap, tokens_.space);
    }
    if (req_.bullet) append(req_.text, cap, tokens_.bullet);
    *req_.emitted = 1;
    append(req_.text, cap, line);
}

void Renderer::run() {
    g_ws.fn_StatRangeCollect(req_.unit, req_.statList, rangeTable_, req_.props, optCopy_);

    tokens_.newline = lookup_token("newline");
    tokens_.comma = lookup_token("KeyComma");
    tokens_.space = lookup_token("space");
    tokens_.bullet = req_.bullet ? lookup_token("ChroniclePropertyGroupListBullet") : "";

    const uint64_t orderCount = cfld<uint64_t>(tables_, g_ws.f_dt_statOrderCount);
    if (orderCount == 0) return;
    const auto* order = cfld<const int16_t*>(tables_, g_ws.f_dt_statOrder);
    const uint64_t statCount = cfld<uint64_t>(tables_, g_ws.f_dt_itemStatCostCount);
    const StatSpan span = span_of(req_.statList);
    const uint64_t cap = static_cast<uint64_t>(static_cast<uint32_t>(req_.capacity));

    for (uint64_t n = 0; n < orderCount; ++n) {
        const int32_t signedId = order[n];
        if (signedId < 0) continue;
        const uint32_t statId = static_cast<uint32_t>(signedId);
        if (statId >= statCount) continue;

        const WideEntry* end = span.data + (span.count > 0 ? span.count : 0);
        for (const WideEntry* e = first_entry_of(span, statId); e != end; ++e) {
            if (static_cast<uint16_t>(stat_of(e->key)) != static_cast<uint16_t>(statId)) break;
            if (e->value == 0) continue;
            const uint32_t layer = layer_of(e->key);

            const PropertyHit hit = match_property(statId, layer);
            const int32_t handled =
                g_ws.fn_FormatGroupedRange(rangeTable_, statId, req_.text, cap, req_.bullet ? 1 : 0);
            if (!hit.found || handled != 0) continue;

            char line[kLineBytes] = {};
            if (!format_line(statId, layer, e->value, hit, line)) continue;
            if (folded_into_primary(statId)) continue;
            emit(line);
        }
    }
}

} // namespace

void render_item_stat_list(const StatRenderRequest& req) {
    if (!req.out || !bindings_ready()) return;

    uint8_t optCopy[kMaxOutBytes] = {};
    std::memcpy(optCopy, req.out, static_cast<size_t>(g_ws.c_StatRenderOutSize));
    const bool present = cfld<uint8_t>(req.out, g_ws.f_statrenderout_done) != 0;
    const uint64_t propCount = cfld<uint64_t>(req.out, g_ws.f_statrenderout_count);
    fld<uint8_t>(req.out, g_ws.f_statrenderout_done) = 0;

    if (!req.unit || !req.statList || !req.text || !req.emitted || req.capacity <= 0) return;
    void* tables = g_ws.fn_DataTables(req.dataCtx);
    if (!tables) return;
    Renderer(req, tables, optCopy, req.props != nullptr && present, propCount).run();
}

} // namespace ws
