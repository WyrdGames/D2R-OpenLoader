/*
 * saves_stats.cpp -- Character and pet stat sections ("gf") and the
 * Chronicle discovery block.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

/* ---- Stat sections (1227, 1228, 1230, 1231) --------------------------- */

namespace {

struct SpanWriter {
    BitSpan span;
    size_t bits = 0;
};

void span_put(void* w, uint32_t value, uint32_t bits) {
    auto* sw = static_cast<SpanWriter*>(w);
    sw->span.put(value, bits);
    sw->bits += bits;
}

void* unit_statlist(void* unit) {
    return unit ? fr<void*>(unit, g().f_unit_statlist) : nullptr;
}

int32_t read_unit_stats(void* unit, const uint8_t** cursor, const uint8_t* end, bool rawValues) {
    if (!unit || !cursor || !*cursor || !end || end < *cursor || !g().set_base_stat) {
        mark_item_failed();
        return kResultStatsFailed;
    }
    uint8_t dc = unit_data_ctx(unit);
    StatSink sink{&dc, &stat_columns, nullptr};
    std::vector<BaseStat> stats;
    size_t consumed = 0;
    if (!decode_unit_stats(*cursor, static_cast<size_t>(end - *cursor), sink, read_wide(), rawValues,
                           &stats, &consumed)) {
        mark_item_failed();
        return kResultStatsFailed;
    }
    for (const BaseStat& s : stats) g().set_base_stat(unit, s.stat, s.value, s.layer);
    *cursor += consumed;
    return 0;
}

} // namespace

/* 1227 */
static int32_t WritePlayerStats(void*, void* unit, uint8_t** cursor, uint8_t* end) {
    void* list = unit_statlist(unit);
    if (!list || !cursor || !*cursor || !end || end < *cursor || end - *cursor < 2) {
        mark_write_failed();
        return 1;
    }
    uint8_t* out = *cursor;
    uint8_t dc = unit_data_ctx(unit);
    StatSink sink{&dc, &stat_columns, &capture_player_stat_id};
    SpanWriter w{BitSpan(out + 2, static_cast<size_t>(end - out) - 2)};
    bool ok = encode_unit_stats(base_stats(list), sink, write_wide(), false, &span_put, &w);
    if (ok && w.bits % 8) w.span.put(0, static_cast<uint32_t>(8 - w.bits % 8));
    if (!ok || w.span.failed()) {
        mark_write_failed();
        return 1;
    }
    out[0] = 'g';
    out[1] = 'f';
    *cursor = out + 2 + w.span.bytes_used();
    return 0;
}

/* 1228 */
static int32_t ReadPlayerStats(void*, void* unit, const uint8_t** cursor, const uint8_t* end) {
    return read_unit_stats(unit, cursor, end, false);
}

/* 1230 */
static void WritePetFormatStats(void* unit, void* writer) {
    void* list = unit_statlist(unit);
    if (!list || !writer) {
        fail_stream(writer);
        mark_write_failed();
        return;
    }
    uint8_t dc = unit_data_ctx(unit);
    StatSink sink{&dc, &stat_columns, &capture_player_stat_id};
    bool ok = encode_unit_stats(base_stats(list), sink, write_wide(), true, &stream_put, writer);
    if (!ok || stream_failed(writer)) {
        fail_stream(writer);
        mark_write_failed();
    }
}

/* 1231 */
static int32_t ReadPetStats(void*, void* unit, const uint8_t** cursor, const uint8_t* end) {
    return read_unit_stats(unit, cursor, end, true);
}

/* ---- Chronicle block (1104, 1105) ------------------------------------- */

namespace {

void* chronicle_tables() {
    const Bindings& b = g();
    return b.data_tables ? b.data_tables(static_cast<uint8_t>(b.c_chronicle_edition)) : nullptr;
}

ChronicleLimits chronicle_limits(const void* tables) {
    const Bindings& b = g();
    ChronicleLimits lim;
    lim.runewordValid = b.runeword_valid;
    if (tables) {
        lim.setRows = fr<uint32_t>(tables, b.f_tables_set_count);
        lim.uniqueRows = fr<uint32_t>(tables, b.f_tables_unique_count);
    }
    return lim;
}

void collect_table(const void* table, std::vector<Discovery>* out) {
    const Bindings& b = g();
    auto* buckets = fr<void* const*>(table, b.f_ct_buckets);
    auto count = fr<size_t>(table, b.f_ct_bucket_count);
    if (!buckets) return;
    for (size_t i = 0; i < count; ++i) {
        for (void* n = buckets[i]; n; n = fr<void*>(n, b.f_cn_next)) {
            out->push_back({fr<uint8_t>(n, b.f_cn_category), fr<uint32_t>(n, b.f_cn_id),
                            fr<uint16_t>(n, b.f_cn_tag), fr<uint32_t>(n, b.f_cn_value)});
        }
    }
}

struct ChronicleEntry {
    uint32_t id;
    uint16_t category;
    uint16_t tag;
    uint32_t value;
};
static_assert(sizeof(ChronicleEntry) == 12);

int32_t cancel_chronicle(const std::string& reason) {
    log_line(kError, "Chronicle save refused: %s. The save batch was cancelled.", reason.c_str());
    mark_write_failed();
    tls().stashFailed = true;
    return 0;
}

void clear_list(void* out) {
    const Bindings& b = g();
    fw<void*>(out, b.f_cl_entries, nullptr);
    fw<uint64_t>(out, b.f_cl_count, 0);
    fw<uint64_t>(out, b.f_cl_capacity, 0);
    fw<uint8_t>(out, b.f_cl_valid, 0);
}

} // namespace

/* 1104 */
static int32_t WriteSaveBlock(const void* sets, uint8_t** cursor, uint8_t* end) {
    if (!sets || !cursor || !*cursor || !end || end < *cursor) return 0;
    size_t room = static_cast<size_t>(end - *cursor);
    if (room < kChronicleHeaderBytes) return 0;
    if (const char* missing = settings().chronicleBlocker)
        return cancel_chronicle(std::string(missing) + " is not bound");
    const Bindings& b = g();
    const auto* base = static_cast<const char*>(sets);
    std::vector<Discovery> lists[3];
    collect_table(base + b.f_cs_sets, &lists[kChronicleSets]);
    collect_table(base + b.f_cs_uniques, &lists[kChronicleUniques]);
    collect_table(base + b.f_cs_runewords, &lists[kChronicleRunewords]);
    const void* tables = chronicle_tables();
    if (!tables && (!lists[kChronicleSets].empty() || !lists[kChronicleUniques].empty()))
        return cancel_chronicle("the data tables are not available");
    ChronicleWriteStats st = write_chronicle(lists, chronicle_limits(tables), *cursor, room);
    if (st.truncated)
        log_line(kWarn, "Chronicle save reached the existing-format capacity; excess discoveries were not written.");
    if (st.skipped) log_line(kWarn, "Chronicle save skipped an invalid discovery entry.");
    *cursor += kChronicleHeaderBytes + st.written * kChronicleRecordBytes;
    return 1;
}

/* 1105 */
static void* ReadSaveBlock(void* out, const uint8_t** cursor, const uint8_t* end) {
    if (!out) return nullptr;
    clear_list(out);
    if (!cursor || !*cursor || !end || end < *cursor) return out;
    std::vector<Discovery> list;
    size_t consumed = 0;
    if (!read_chronicle(*cursor, static_cast<size_t>(end - *cursor), chronicle_limits(chronicle_tables()), &list,
                        &consumed))
        return out;
    const Bindings& b = g();
    if (!list.empty()) {
        if (!b.mem_alloc) return out;
        auto* entries = static_cast<ChronicleEntry*>(
            b.mem_alloc(list.size() * sizeof(ChronicleEntry), alignof(ChronicleEntry)));
        if (!entries) return out;
        for (size_t i = 0; i < list.size(); ++i)
            entries[i] = {list[i].id, list[i].category, list[i].tag, list[i].value};
        fw<void*>(out, b.f_cl_entries, entries);
        fw<uint64_t>(out, b.f_cl_count, static_cast<uint64_t>(list.size()));
        fw<uint64_t>(out, b.f_cl_capacity, static_cast<uint64_t>(list.size()));  // bit 63 clear: owned
    }
    fw<uint8_t>(out, b.f_cl_valid, 1);
    *cursor += consumed;
    return out;
}

/* ---- Registration ------------------------------------------------------ */

void register_stat_exports(ol_cr_export_table_t* t) {
    struct {
        uint32_t ordinal;
        const char* name;
        void (*fn)(void);
    } const table[] = {
        {1104, "WriteSaveBlock", reinterpret_cast<void (*)(void)>(&WriteSaveBlock)},
        {1105, "ReadSaveBlock", reinterpret_cast<void (*)(void)>(&ReadSaveBlock)},
        {1227, "WritePlayerStats", reinterpret_cast<void (*)(void)>(&WritePlayerStats)},
        {1228, "ReadPlayerStats", reinterpret_cast<void (*)(void)>(&ReadPlayerStats)},
        {1230, "WritePetFormatStats", reinterpret_cast<void (*)(void)>(&WritePetFormatStats)},
        {1231, "ReadPetStats", reinterpret_cast<void (*)(void)>(&ReadPetStats)},
    };
    for (const auto& e : table) ol_cr_export_table_register(t, e.ordinal, e.name, e.fn);
}

} // namespace ol::cr::saves
