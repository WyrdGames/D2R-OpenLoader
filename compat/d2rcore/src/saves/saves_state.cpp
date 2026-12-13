/*
 * saves_state.cpp -- Per-thread contexts, settings, bindings and the game
 * helpers shared by the saves exports.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"
#include "openloader/compat/d2rcore_compose.h"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <mutex>

namespace ol::cr::saves {

namespace {

constexpr const char* kExtraTabsField = "game.field.launch_params.extra_shared_tabs";

struct TabPages {
    std::mutex lock;
    std::map<const void*, uint32_t> byClient;
};

TabPages& tab_pages() {
    static TabPages p;
    return p;
}

struct PendingD2sWrites {
    std::mutex lock;
    std::map<const void*, PendingD2sWrite> byHolder;
    size_t activeCalls = 0;
};

PendingD2sWrites& pending_d2s_writes() {
    static PendingD2sWrites w;
    return w;
}

} // namespace

ThreadState& tls() {
    static thread_local ThreadState s;
    return s;
}

void note_tab_pages(const void* client, uint32_t pages) {
    if (!client) return;
    TabPages& p = tab_pages();
    std::lock_guard<std::mutex> guard(p.lock);
    p.byClient[client] = pages;
}

uint32_t known_tab_pages(const void* client) {
    TabPages& p = tab_pages();
    std::lock_guard<std::mutex> guard(p.lock);
    auto it = p.byClient.find(client);
    return it == p.byClient.end() ? 0 : it->second;
}

void note_d2s_write(const void* holder, const std::string& path, bool ok) {
    if (!holder) return;
    PendingD2sWrites& w = pending_d2s_writes();
    std::lock_guard<std::mutex> guard(w.lock);
    PendingD2sWrite& entry = w.byHolder[holder];
    if (!path.empty()) entry.path = path;
    if (ok) entry.succeeded = true;
    else entry.failed = true;
}

bool take_d2s_write(const void* holder, PendingD2sWrite* out) {
    if (!holder) return false;
    PendingD2sWrites& w = pending_d2s_writes();
    std::lock_guard<std::mutex> guard(w.lock);
    auto it = w.byHolder.find(holder);
    if (it == w.byHolder.end()) return false;
    if (out) *out = std::move(it->second);
    w.byHolder.erase(it);
    return true;
}

ScopedInflightSaveWrite::ScopedInflightSaveWrite() {
    PendingD2sWrites& w = pending_d2s_writes();
    std::lock_guard<std::mutex> guard(w.lock);
    ++w.activeCalls;
}

ScopedInflightSaveWrite::~ScopedInflightSaveWrite() {
    PendingD2sWrites& w = pending_d2s_writes();
    std::lock_guard<std::mutex> guard(w.lock);
    assert(w.activeCalls > 0);
    if (w.activeCalls > 0) --w.activeCalls;
}

bool write_wide() {
    SaveCtx* c = tls().write;
    return c ? c->wide : true;
}

void mark_write_failed() {
    if (SaveCtx* c = tls().write) c->failed = true;
}

// A game that was not given the configured extra tabs would write the shared stash without them.
const char* write_blocker() {
    if (settings().writeBlocker) return settings().writeBlocker;
    const Bindings& b = g();
    if (b.add_shared_tabs && b.add_shared_tabs() > 0 &&
        !ol_cr_bindings_is_bound(b.raw, kExtraTabsField, OL_CR_BIND_FIELD))
        return kExtraTabsField;
    return nullptr;
}

bool write_refused() {
    if (!write_blocker()) return false;
    mark_write_failed();
    return true;
}

bool read_wide() {
    return tl_read_context && tl_read_context->wide;
}

void mark_read_failed() {
    if (tl_read_context) tl_read_context->failed = true;
}

Settings& settings() {
    static Settings s;
    return s;
}

Bindings& g() {
    static Bindings b;
    return b;
}

/* ---- Binding resolution ------------------------------------------------ */

/* Everything 1208, 1222, 1224, 1225, 1235, 1236, 1059, 1060, 1227 and 1230 read when writing. */
const ol_cr_required_binding_t kWriteBindings[] = {
    {"game.fn.bit_writer_write", OL_CR_BIND_FN},
    {"game.field.BitStream.error", OL_CR_BIND_FIELD},
    {"game.field.unit.kind", OL_CR_BIND_FIELD},
    {"game.field.unit.data", OL_CR_BIND_FIELD},
    {"game.const.unit_type_item", OL_CR_BIND_CONST},
    {"game.field.item_data.file_index", OL_CR_BIND_FIELD},
    {"game.field.item_data.flags", OL_CR_BIND_FIELD},
    {"game.const.item_flag_runeword", OL_CR_BIND_CONST},
    {"game.field.Unit.statList", OL_CR_BIND_FIELD},
    {"game.field.Unit.dataCtx", OL_CR_BIND_FIELD},
    {"game.fn.ItemStatCostRow", OL_CR_BIND_FN},
    {"game.field.ItemStatCost.saveBits", OL_CR_BIND_FIELD},
    {"game.field.ItemStatCost.saveAdd", OL_CR_BIND_FIELD},
    {"game.field.ItemStatCost.saveParamBits", OL_CR_BIND_FIELD},
    {"game.field.ItemStatCost.valShift", OL_CR_BIND_FIELD},
    {"game.field.ItemStatCost.csvBits", OL_CR_BIND_FIELD},
    {"game.field.ItemStatCost.csvParam", OL_CR_BIND_FIELD},
    {"game.field.ItemStatCost.flags", OL_CR_BIND_FIELD},
    {"game.const.isc_flag_csv_signed", OL_CR_BIND_CONST},
    // Without these the wide stats are disabled and 1272 answers an empty list, which would be saved as no stats.
    {"game.fn.default_allocator", OL_CR_BIND_FN},
    {"game.field.StatList.baseStats", OL_CR_BIND_FIELD},
    {"game.field.StatList.fullStats", OL_CR_BIND_FIELD},
    {"game.field.StatList.changedKeys", OL_CR_BIND_FIELD},
    {"game.field.StatList.poisonSources", OL_CR_BIND_FIELD},
    {"game.field.StatList.flags", OL_CR_BIND_FIELD},
    {"game.fn.save_batch_abort", OL_CR_BIND_FN},
    {nullptr, OL_CR_BIND_FN},
};

/* Everything 1104 reads to find and validate discoveries. */
static const ol_cr_required_binding_t kChronicleWriteBindings[] = {
    {"game.fn.get_data_tables", OL_CR_BIND_FN},
    {"game.fn.runeword_id_valid", OL_CR_BIND_FN},
    {"game.const.chronicle_data_edition", OL_CR_BIND_CONST},
    {"game.field.data_tables.setitems_count", OL_CR_BIND_FIELD},
    {"game.field.data_tables.uniqueitems_count", OL_CR_BIND_FIELD},
    {"game.field.chronicle_sets.sets", OL_CR_BIND_FIELD},
    {"game.field.chronicle_sets.uniques", OL_CR_BIND_FIELD},
    {"game.field.chronicle_sets.runewords", OL_CR_BIND_FIELD},
    {"game.field.chronicle_table.buckets", OL_CR_BIND_FIELD},
    {"game.field.chronicle_table.bucket_count", OL_CR_BIND_FIELD},
    {"game.field.chronicle_node.next", OL_CR_BIND_FIELD},
    {"game.field.chronicle_node.category", OL_CR_BIND_FIELD},
    {"game.field.chronicle_node.id", OL_CR_BIND_FIELD},
    {"game.field.chronicle_node.tag", OL_CR_BIND_FIELD},
    {"game.field.chronicle_node.value", OL_CR_BIND_FIELD},
    {nullptr, OL_CR_BIND_FN},
};

static const char* first_missing(const ol_cr_required_binding_t* list) {
    for (; list->name; ++list)
        if (!ol_cr_bindings_is_bound(g().raw, list->name, list->kind)) return list->name;
    return nullptr;
}

static const char* first_missing_write_binding() {
    if (const char* missing = first_missing(kWriteBindings)) return missing;
    return g().copy_base_stats ? nullptr : "export 1272";
}

template <typename Fn>
static void fn(Fn*& slot, const ol_cr_bindings_t* b, const char* name) {
    slot = reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(b, name));
}

template <typename Fn>
static void export_fn(Fn*& slot, const ol_cr_export_table_t* t, uint32_t ordinal) {
    slot = t ? reinterpret_cast<Fn*>(ol_cr_export_table_find_by_ordinal(t, ordinal)) : nullptr;
}

void resolve_bindings(const ol_cr_bindings_t* b, const ol_cr_export_table_t* exports) {
    Bindings& r = g();
    r = Bindings{};
    r.raw = b;
    auto fld = [b](const char* n) { return ol_cr_bindings_get_field(b, n); };
    auto cst = [b](const char* n) { return ol_cr_bindings_get_const(b, n); };

    fn(r.bit_read, b, "game.fn.bit_reader_read");
    fn(r.bit_write, b, "game.fn.bit_writer_write");
    r.f_stream_error = fld("game.field.BitStream.error");

    r.f_unit_kind = fld("game.field.unit.kind");
    r.f_unit_id = fld("game.field.unit.id");
    r.f_unit_class_id = fld("game.field.unit.class_id");
    r.f_unit_data = fld("game.field.unit.data");
    r.f_unit_statlist = fld("game.field.Unit.statList");
    r.f_unit_dc = fld("game.field.Unit.dataCtx");
    r.f_item_flags = fld("game.field.item_data.flags");
    r.f_item_page = fld("game.field.item_data.page");
    r.f_item_file_index = fld("game.field.item_data.file_index");
    r.f_item_stash_qty = fld("game.field.item_data.advanced_stash_quantity");
    r.f_player_name = fld("game.field.player_data.name");
    r.c_unit_player = cst("game.const.unit_type_player");
    r.c_unit_item = cst("game.const.unit_type_item");
    r.c_item_runeword = cst("game.const.item_flag_runeword");
    r.c_page_custom = cst("game.const.item_page_custom");
    r.c_stat_level = cst("game.const.stat_level");
    r.c_state_adv_stash = cst("game.const.state_advanced_stash");

    fn(r.isc_row, b, "game.fn.ItemStatCostRow");
    r.f_isc_saveBits = fld("game.field.ItemStatCost.saveBits");
    r.f_isc_saveAdd = fld("game.field.ItemStatCost.saveAdd");
    r.f_isc_saveParamBits = fld("game.field.ItemStatCost.saveParamBits");
    r.f_isc_valShift = fld("game.field.ItemStatCost.valShift");
    r.f_isc_csvBits = fld("game.field.ItemStatCost.csvBits");
    r.f_isc_csvParam = fld("game.field.ItemStatCost.csvParam");
    r.f_isc_flags = fld("game.field.ItemStatCost.flags");
    r.c_isc_csv_signed = cst("game.const.isc_flag_csv_signed");

    fn(r.unit_has_state, b, "game.fn.unit_has_state");
    fn(r.unit_room, b, "game.fn.unit_room");
    fn(r.room_remove_unit, b, "game.fn.end_death_room_cleanup");
    fn(r.free_unit, b, "game.fn.end_death_unit_cleanup");
    fn(r.find_client, b, "game.fn.find_client");
    fn(r.reset_client_saves, b, "game.fn.client_reset_save_streams");
    r.f_client_pages = fld("game.field.client.save_streams");
    r.f_client_page_count = fld("game.field.client.save_stream_count");
    r.f_page_data = fld("game.field.save_stream.data");
    r.f_page_size = fld("game.field.save_stream.size");
    r.c_page_stride = cst("game.const.save_stream_stride");

    fn(r.data_tables, b, "game.fn.get_data_tables");
    r.c_chronicle_edition = cst("game.const.chronicle_data_edition");
    r.f_tables_set_count = fld("game.field.data_tables.setitems_count");
    r.f_tables_unique_count = fld("game.field.data_tables.uniqueitems_count");
    fn(r.runeword_valid, b, "game.fn.runeword_id_valid");
    r.f_cs_sets = fld("game.field.chronicle_sets.sets");
    r.f_cs_uniques = fld("game.field.chronicle_sets.uniques");
    r.f_cs_runewords = fld("game.field.chronicle_sets.runewords");
    r.f_ct_buckets = fld("game.field.chronicle_table.buckets");
    r.f_ct_bucket_count = fld("game.field.chronicle_table.bucket_count");
    r.f_cn_next = fld("game.field.chronicle_node.next");
    r.f_cn_category = fld("game.field.chronicle_node.category");
    r.f_cn_id = fld("game.field.chronicle_node.id");
    r.f_cn_tag = fld("game.field.chronicle_node.tag");
    r.f_cn_value = fld("game.field.chronicle_node.value");
    r.f_cl_entries = fld("game.field.chronicle_list.entries");
    r.f_cl_count = fld("game.field.chronicle_list.count");
    r.f_cl_capacity = fld("game.field.chronicle_list.capacity");
    r.f_cl_valid = fld("game.field.chronicle_list.valid");
    fn(r.mem_alloc, b, "game.fn.mem_alloc");

    r.f_summary_level = fld("game.field.char_summary.level");
    r.f_cache_entries = fld("game.field.save_cache.entries");
    r.f_cache_count = fld("game.field.save_cache.count");
    r.f_cache_entry_path = fld("game.field.save_cache_entry.path");

    fn(r.stash_item_by_id, b, "game.fn.advanced_stash_item_by_id");
    fn(r.items_row, b, "game.fn.ItemsRow");
    r.f_items_adv_stackable = fld("game.field.ItemsRow.advancedStashStackable");
    fn(r.shared_tab_count, b, "game.fn.shared_stash_tab_count");
    fn(r.save_batch_abort, b, "game.fn.save_batch_abort");

    export_fn(r.base_stat, exports, 1242);
    export_fn(r.set_base_stat, exports, 1249);
    export_fn(r.copy_base_stats, exports, 1272);

    fn(r.page_load_begin, b, "svc.inventory.saved_page_load_begin");
    fn(r.page_place, b, "svc.inventory.saved_page_place");
    fn(r.page_load_end, b, "svc.inventory.saved_page_load_end");

    fn(r.log_info, b, "core.log.info");
    fn(r.log_warn, b, "core.log.warn");
    fn(r.log_error, b, "core.log.error");
    fn(r.devlog, b, "d2rloader.devlog");
    fn(r.mod_name, b, "core.mod.name");
    fn(r.china_region, b, "core.settings.china_region");
    fn(r.handle_path, b, "core.fs.handle_path");
    fn(r.active_save_directory, b, "core.fn.active_save_directory");
    fn(r.add_shared_tabs, b, "core.settings.add_shared_tabs");

    {
        TabPages& p = tab_pages();
        std::lock_guard<std::mutex> guard(p.lock);
        p.byClient.clear();
    }
    {
        PendingD2sWrites& w = pending_d2s_writes();
        std::lock_guard<std::mutex> guard(w.lock);
        w.byHolder.clear();
    }

    Settings& s = settings();
    s = Settings{};
    bool (*extended)() = nullptr;
    uint32_t (*materials)() = nullptr;
    fn(extended, b, "core.settings.save_format_extended");
    fn(materials, b, "core.settings.stash_set_materials_limit");
    s.extended = extended && extended();
    s.writeBlocker = first_missing_write_binding();
    s.chronicleBlocker = first_missing(kChronicleWriteBindings);
    if (const char* blocker = write_blocker())
        log_line(kError, "Saving is disabled: %s is not bound. Existing save files will be left "
                         "unchanged.", blocker);
    if (materials) {
        uint32_t m = materials();
        s.materialsLimit = m > 255 ? 255 : m;
    }
}

/* ---- Logging ----------------------------------------------------------- */

void log_line(int level, const char* fmt, ...) {
    void (*sink)(const char*) = level == kError ? g().log_error
                                : level == kWarn ? g().log_warn
                                                 : g().log_info;
    if (!sink) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    sink(buf);
}

/* ---- Game helpers ------------------------------------------------------ */

bool stream_failed(void* stream) {
    return !stream || fr<int32_t>(stream, g().f_stream_error) != 0;
}

void fail_stream(void* stream) {
    if (stream) fw<int32_t>(stream, g().f_stream_error, 1);
}

void stream_put(void* stream, uint32_t value, uint32_t bits) {
    if (g().bit_write) g().bit_write(stream, value, bits);
    else fail_stream(stream);
}

void* item_data(void* unit) {
    const Bindings& b = g();
    if (!unit || fr<int32_t>(unit, b.f_unit_kind) != static_cast<int32_t>(b.c_unit_item)) return nullptr;
    return fr<void*>(unit, b.f_unit_data);
}

bool is_runeword_item(void* unit) {
    void* data = item_data(unit);
    return data && (fr<uint32_t>(data, g().f_item_flags) & static_cast<uint32_t>(g().c_item_runeword)) != 0;
}

std::string unit_name(void* unit) {
    const Bindings& b = g();
    if (!unit || fr<int32_t>(unit, b.f_unit_kind) != static_cast<int32_t>(b.c_unit_player))
        return "<unknown>";
    void* data = fr<void*>(unit, b.f_unit_data);
    if (!data) return "<unknown>";
    const char* p = static_cast<const char*>(data) + b.f_player_name;
    size_t n = 0;
    while (n < 64 && p[n]) ++n;
    return std::string(p, n);
}

std::string mod_name() {
    const char* m = g().mod_name ? g().mod_name() : nullptr;
    return (m && *m) ? m : "<none>";
}

uint8_t unit_data_ctx(void* unit) {
    return unit ? fr<uint8_t>(unit, g().f_unit_dc) : 0;
}

StatColumns stat_columns(void* dcPtr, uint32_t stat) {
    const Bindings& b = g();
    StatColumns c{};
    if (!b.isc_row) return c;
    void* row = b.isc_row(*static_cast<uint8_t*>(dcPtr), stat);
    if (!row) return c;
    c.present = true;
    // The game image stores these four columns as single bytes and "CSvSigned" as a flags bit; the spec names neither.
    c.saveBits = fr<uint8_t>(row, b.f_isc_saveBits);
    c.saveAdd = fr<int32_t>(row, b.f_isc_saveAdd);
    c.saveParamBits = fr<int32_t>(row, b.f_isc_saveParamBits);
    c.valShift = fr<uint8_t>(row, b.f_isc_valShift);
    c.csvBits = fr<uint8_t>(row, b.f_isc_csvBits);
    c.csvParam = fr<uint8_t>(row, b.f_isc_csvParam);
    c.csvSigned = (fr<uint32_t>(row, b.f_isc_flags) & static_cast<uint32_t>(b.c_isc_csv_signed)) != 0;
    return c;
}

struct WideEntry {
    uint64_t key;
    int32_t value;
    int32_t reserved;
};
static_assert(sizeof(WideEntry) == 16);

std::vector<BaseStat> base_stats(void* statList) {
    std::vector<BaseStat> out;
    if (!statList || !g().copy_base_stats) return out;
    std::vector<WideEntry> buf(256);
    for (;;) {
        int32_t n = g().copy_base_stats(statList, buf.data(), static_cast<int32_t>(buf.size()));
        if (n < static_cast<int32_t>(buf.size())) {
            buf.resize(n > 0 ? static_cast<size_t>(n) : 0);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    out.reserve(buf.size());
    for (const WideEntry& e : buf)
        out.push_back({static_cast<uint32_t>(e.key >> 32), static_cast<uint32_t>(e.key), e.value});
    return out;
}

void capture_item_stat_id(uint32_t stat) {
    if (StatIdCapture* c = tls().capture; c && stat < kStatIdCaptureLimit) c->item[stat] = true;
}

void capture_player_stat_id(uint32_t stat) {
    if (StatIdCapture* c = tls().capture; c && stat < kStatIdCaptureLimit) c->player[stat] = true;
}

bool client_streams(void* client, std::vector<SaveStream>* out) {
    const Bindings& b = g();
    out->clear();
    int32_t count = fr<int32_t>(client, b.f_client_page_count);
    if (count <= 0) return true;
    auto* pages = fr<const uint8_t*>(client, b.f_client_pages);
    if (!pages) return false;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* page = pages + static_cast<size_t>(i) * static_cast<size_t>(b.c_page_stride);
        out->push_back({fr<const uint8_t*>(page, b.f_page_data), fr<uint32_t>(page, b.f_page_size)});
    }
    return true;
}

} // namespace ol::cr::saves

extern "C" bool ol_cr_saves_has_inflight_writes(void) {
    auto& w = ol::cr::saves::pending_d2s_writes();
    std::lock_guard<std::mutex> guard(w.lock);
    return w.activeCalls > 0 || !w.byHolder.empty();
}
