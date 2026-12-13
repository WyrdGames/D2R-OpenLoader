/*
 * test_saves.cpp -- Synthetic test vectors for the saves group (V150-V199, V255-V270).
 *
 * Vectors come from the released saves spec and the owner decisions. Pure
 * format rules are called directly; exports are called through the export
 * table after registration over a synthetic binding registry. Every field
 * offset, constant and flag below is a synthetic test value.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "other.hpp"
#include "saves_internal.hpp"
#include "openloader/compat/d2rcore_bindings.hpp"
#include "openloader/compat/d2rcore_compose.h"
#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

using namespace ol::cr::saves;
using ol::cr::ItemReadState;
using ol::cr::mark_item_failed;
using ol::cr::tl_item_read;
using ol::cr::tl_read_context;

namespace {

/* ---- Synthetic game constants ------------------------------------------ */

constexpr int32_t kKindPlayer = 0;
constexpr int32_t kKindItem = 4;
constexpr uint32_t kRunewordFlag = 0x04000000u;
constexpr uint8_t kPageCustom = 6;
constexpr uint32_t kStatLevel = 12;
constexpr int32_t kStateAdvStash = 209;

/* ---- Fake game objects -------------------------------------------------- */

struct FakeStream {
    uint64_t tag = 0x5354524Du;
    int32_t error = 0;
    uint32_t pad = 0;
    uint8_t bytes[256] = {};
    size_t pos = 0;
    size_t limit = sizeof(bytes) * 8;

    void put(uint32_t v, uint32_t bits) {
        for (uint32_t i = 0; i < bits; ++i, ++pos)
            if ((v >> i) & 1u) bytes[pos / 8] = static_cast<uint8_t>(bytes[pos / 8] | (1u << (pos % 8)));
    }
    uint32_t get(uint32_t bits) {
        uint32_t v = 0;
        for (uint32_t i = 0; i < bits; ++i, ++pos)
            if (bytes[pos / 8] & (1u << (pos % 8))) v |= 1u << i;
        return v;
    }
};

struct WideEntryT {
    uint64_t key;
    int32_t value;
    int32_t reserved;
};

struct FakeStatList {
    uint64_t pad = 0;
    std::vector<WideEntryT> entries;
    void set(uint32_t stat, uint32_t layer, int32_t value) {
        uint64_t key = (uint64_t{stat} << 32) | layer;
        for (WideEntryT& e : entries)
            if (e.key == key) { e.value = value; return; }
        entries.push_back({key, value, 0});
    }
    bool get(uint32_t stat, uint32_t layer, int32_t* out) const {
        uint64_t key = (uint64_t{stat} << 32) | layer;
        for (const WideEntryT& e : entries)
            if (e.key == key) { *out = e.value; return true; }
        return false;
    }
};

struct FakeItemData {
    uint32_t pad0 = 0;
    uint32_t flags = 0;
    uint8_t page = 0;
    uint8_t pad1[3] = {};
    int32_t fileIndex = 0;
    uint32_t stashQty = 0;
};

struct FakePlayerData {
    uint64_t pad = 0;
    char name[64] = {};
};

struct FakeUnit {
    uint64_t pad = 0;
    int32_t kind = kKindPlayer;
    uint32_t id = 0;
    void* data = nullptr;
    FakeStatList* statList = nullptr;
    uint8_t dc = 0;
    int32_t classId = 0;
};

constexpr uint32_t kIscCsvSigned = 1u << 12;

/* The one-byte columns sit between other bytes, as in the game's row. */
struct FakeIsc {
    int32_t pad = 0;
    uint32_t flags = 0;
    int32_t saveAdd = 0;
    int32_t saveParamBits = 0;
    uint8_t before = 0;
    uint8_t saveBits = 0;
    uint8_t valShift = 0;
    uint8_t between = 0;
    uint8_t csvBits = 0;
    uint8_t csvParam = 0;
    uint8_t after[2] = {};
};

/* ---- Global fake state -------------------------------------------------- */

std::map<uint32_t, FakeIsc> g_isc;
std::vector<std::string> g_log;
bool g_ext = false;
ol_cr_export_table_t* g_exports = nullptr;
ol::cr::Bindings* g_bindings = nullptr;

int g_orig_calls = 0;
uint32_t g_orig_version = 0;
bool g_orig_saw_item_wide = false;
bool g_orig_saw_read_wide = false;
bool g_orig_saw_write_wide = false;
int32_t g_orig_ret = 0;
void (*g_orig_body)() = nullptr;

void* g_page_token = reinterpret_cast<void*>(0x600D);
int g_page_begin_calls = 0;
int32_t g_page_place_ret = 1;
bool g_page_end_ok = true;

void reset_fakes() {
    tls() = ThreadState{};
    tl_read_context = nullptr;
    tl_item_read = {};
    g_log.clear();
    g_orig_calls = 0;
    g_orig_version = 0;
    g_orig_saw_item_wide = false;
    g_orig_saw_read_wide = false;
    g_orig_saw_write_wide = false;
    g_orig_ret = 0;
    g_orig_body = nullptr;
    g_page_begin_calls = 0;
    g_page_place_ret = 1;
    g_page_end_ok = true;
}

bool log_has(char level, const char* text) {
    for (const std::string& l : g_log)
        if (l[0] == level && l.find(text) != std::string::npos) return true;
    return false;
}

void isc(uint32_t stat, FakeIsc row) { g_isc[stat] = row; }

/* ---- Fake bindings -------------------------------------------------------- */

uint32_t fake_bit_read(void* s, uint32_t bits) {
    auto* st = static_cast<FakeStream*>(s);
    if (st->pos + bits > st->limit) {
        st->error = 1;
        return 0;
    }
    return st->get(bits);
}

uint32_t fake_bit_read_4(void* s, uint32_t bits, uint64_t, uint64_t) {
    return fake_bit_read(s, bits);
}

void fake_bit_write(void* s, uint32_t value, uint32_t bits) {
    auto* st = static_cast<FakeStream*>(s);
    if (st->pos + bits > st->limit) {
        st->error = 1;
        return;
    }
    st->put(value, bits);
}

void* fake_isc_row(uint8_t, uint32_t stat) {
    auto it = g_isc.find(stat);
    return it == g_isc.end() ? nullptr : &it->second;
}

void log_info(const char* m) { g_log.push_back(std::string("I") + m); }
void log_warn(const char* m) { g_log.push_back(std::string("W") + m); }
void log_error(const char* m) { g_log.push_back(std::string("E") + m); }
bool fake_extended() { return g_ext; }
const char* fake_mod_name() { return "TestMod"; }

void observe_orig() {
    ++g_orig_calls;
    g_orig_saw_item_wide = tl_item_read.wide;
    g_orig_saw_read_wide = read_wide();
    g_orig_saw_write_wide = write_wide();
    if (g_orig_body) g_orig_body();
}

uint32_t orig_decode_item(void*, const uint8_t*, int64_t, int32_t, int32_t* out, uint32_t version, int32_t*) {
    g_orig_version = version;
    observe_orig();
    if (out) *out = 0x17E;
    return static_cast<uint32_t>(g_orig_ret);
}

int32_t orig_read_item_header(void*, const uint8_t*, int64_t, int32_t, void*, uint32_t version) {
    g_orig_version = version;
    observe_orig();
    return g_orig_ret;
}

uintptr_t g_serialize_args[7] = {};
int32_t orig_serialize_item(void* item, void* buffer, int64_t capacity, int32_t forSave, intptr_t a5, intptr_t a6,
                            void* a7) {
    observe_orig();
    const uintptr_t args[7] = {reinterpret_cast<uintptr_t>(item), reinterpret_cast<uintptr_t>(buffer),
                               static_cast<uintptr_t>(capacity),
                               static_cast<uintptr_t>(forSave), static_cast<uintptr_t>(a5),
                               static_cast<uintptr_t>(a6), reinterpret_cast<uintptr_t>(a7)};
    std::copy(std::begin(args), std::end(args), g_serialize_args);
    return g_orig_ret;
}

int32_t orig_read_items(void*, void*, void*, uint32_t version, uint32_t, uint32_t, uint32_t* outCount) {
    g_orig_version = version;
    observe_orig();
    if (outCount) *outCount = 3;
    return g_orig_ret;
}

int32_t orig_place_item(void*, void*, void**, void**) {
    ++g_orig_calls;
    return 77;
}

void* fake_page_begin(void*, void*) {
    ++g_page_begin_calls;
    return g_page_token;
}
int32_t fake_page_place(void* token, void*, void*, void**, void**) {
    return token == g_page_token ? g_page_place_ret : 0;
}
bool fake_page_end(void*, bool) { return g_page_end_ok; }

/* Stand-ins for the widestats exports the saves group consumes. */
int32_t fake_1242_base_stat(void* unit, uint32_t stat, uint32_t layer) {
    auto* u = static_cast<FakeUnit*>(unit);
    int32_t v = 0;
    if (u && u->statList) u->statList->get(stat, layer, &v);
    return v;
}
bool fake_1249_set_base_stat(void* unit, uint32_t stat, int32_t value, uint32_t layer) {
    auto* u = static_cast<FakeUnit*>(unit);
    if (!u || !u->statList) return false;
    u->statList->set(stat, layer, value);
    return true;
}
int32_t fake_1272_copy_base_stats(void* list, void* buf, int32_t cap) {
    auto* l = static_cast<FakeStatList*>(list);
    int32_t n = static_cast<int32_t>(l->entries.size());
    int32_t k = n < cap ? n : cap;
    std::memcpy(buf, l->entries.data(), static_cast<size_t>(k) * sizeof(WideEntryT));
    return k;
}

/* ---- Fakes for the file, stash and Chronicle exports -------------------- */

struct FakeSaveStream {
    const uint8_t* data;
    uint32_t size;
    uint32_t pad;
};

struct FakeClient {
    uint64_t pad = 0;
    FakeSaveStream* streams = nullptr;
    int32_t count = 0;
};

struct FakeSummary {
    uint8_t pad[0x19] = {};
    uint8_t level = 0;
};

struct FakeCacheEntry {
    uint64_t pad[4] = {};
    const char* path = nullptr;
};

struct FakeCache {
    uint64_t pad = 0;
    FakeCacheEntry** entries = nullptr;
    int32_t count = 0;
};

struct FakeItemsRow {
    uint32_t pad = 0;
    uint8_t stackable = 0;
};

struct FakeChronicleNode {
    FakeChronicleNode* next = nullptr;
    uint8_t category = 0;
    uint32_t id = 0;
    uint16_t tag = 0;
    uint32_t value = 0;
};

struct FakeChronicleTable {
    FakeChronicleNode** buckets = nullptr;
    size_t bucketCount = 0;
};

struct FakeChronicleSets {
    uint64_t pad = 0;
    FakeChronicleTable sets;
    FakeChronicleTable uniques;
    FakeChronicleTable runewords;
};

struct FakeDataTables {
    uint32_t pad = 0;
    uint32_t setCount = 10;
    uint32_t uniqueCount = 20;
};

struct FakeChronicleList {
    void* entries = nullptr;
    uint64_t count = 0;
    uint64_t capacity = 0;
    uint8_t valid = 0;
};

struct ChronicleEntryT {
    uint32_t id;
    uint16_t category;
    uint16_t tag;
    uint32_t value;
};

FakeClient* g_client = nullptr;
uint32_t g_client_id = 7;
uint64_t g_append_ret = 0;
int g_append_calls = 0;
bool g_china = false;
bool g_devlog = false;
uint32_t g_materials = 99;
uint32_t g_tab_count = 0;
int32_t g_has_state = 1;
void* g_stash_item = nullptr;
FakeItemsRow g_items_row;
FakeDataTables g_tables;
bool g_tables_bound = true;
int g_commit_calls = 0;
int g_abort_calls = 0;
int g_room_remove_calls = 0;
int g_free_unit_calls = 0;
int g_reset_client_calls = 0;
void* g_room = reinterpret_cast<void*>(0x2007);
std::string g_orig_name;
const void* g_orig_ptr = nullptr;
int32_t g_orig_cap = 0;
uint32_t g_written = 0;
bool g_write_d2s_saw_inflight = false;
bool g_close_d2s_saw_inflight = false;
void* g_cache_hit = nullptr;
std::vector<uint8_t> g_save_image;

alignas(16) uint8_t g_pool[4096];
size_t g_pool_used = 0;

void reset_file_fakes() {
    reset_fakes();
    g_client = nullptr;
    g_append_ret = 0;
    g_append_calls = 0;
    g_china = false;
    g_devlog = false;
    g_has_state = 1;
    g_stash_item = nullptr;
    g_commit_calls = 0;
    g_abort_calls = 0;
    g_room_remove_calls = 0;
    g_free_unit_calls = 0;
    g_reset_client_calls = 0;
    g_orig_name.clear();
    g_orig_ptr = nullptr;
    g_orig_cap = 0;
    g_write_d2s_saw_inflight = false;
    g_close_d2s_saw_inflight = false;
    g_cache_hit = nullptr;
    g_save_image.clear();
}

void* fake_mem_alloc(size_t size, size_t align) {
    size_t at = (g_pool_used + align - 1) & ~(align - 1);
    if (at + size > sizeof(g_pool)) return nullptr;
    g_pool_used = at + size;
    return g_pool + at;
}

void* fake_find_client(uint32_t id) { return id == g_client_id ? g_client : nullptr; }
void* fake_unit_room(void*) { return g_room; }
void fake_room_remove(void* room, int32_t, uint32_t) { g_room_remove_calls += room == g_room; }
std::vector<uint8_t>* g_cleanup_releases = nullptr;
void release_upload() {
    if (g_cleanup_releases) std::fill(g_cleanup_releases->begin(), g_cleanup_releases->end(), uint8_t{0});
}
void fake_free_unit(void*, void*) {
    ++g_free_unit_calls;
    release_upload();
}
void fake_reset_client(void*, void*) {
    ++g_reset_client_calls;
    release_upload();
}
bool fake_china() { return g_china; }
bool fake_devlog(const char* category) { return g_devlog && std::strcmp(category, "character_environment") == 0; }
uint32_t fake_materials() { return g_materials; }
uint32_t fake_tab_count() { return g_tab_count; }
void* fake_default_allocator() { return nullptr; }
int32_t g_extra_tabs = 0;
int32_t fake_extra_tabs() { return g_extra_tabs; }
int32_t fake_has_state(void*, int32_t state) { return state == kStateAdvStash ? g_has_state : 0; }
void* fake_stash_item(void*, uint32_t id) { return id == 42 ? g_stash_item : nullptr; }
int32_t g_items_row_id = -1;
void* fake_items_row(uint8_t, int32_t id) {
    g_items_row_id = id;
    return &g_items_row;
}
void* fake_data_tables(uint8_t) { return g_tables_bound ? &g_tables : nullptr; }
int32_t fake_runeword_valid(uint32_t id) { return id == 3 || id == 7 ? 1 : 0; }
void* g_batch_client = nullptr;
void fake_commit(void* client) {
    ++g_commit_calls;
    g_batch_client = client;
}
void fake_abort(void* client) {
    ++g_abort_calls;
    g_batch_client = client;
}

uint8_t orig_summary(void*, void*, void*, void*, void*) {
    observe_orig();
    return static_cast<uint8_t>(g_orig_ret);
}
intptr_t g_find_flag = -1;
void* orig_find_cached(void*, const char*, intptr_t flag) {
    ++g_orig_calls;
    g_find_flag = flag;
    return g_cache_hit;
}
void orig_set_dir(const char* name) {
    ++g_orig_calls;
    g_orig_name = name ? name : "";
}
void orig_delete(const char* path) {
    ++g_orig_calls;
    g_orig_name = path ? path : "";
}
uint32_t orig_preview(void*, const uint8_t*, void*, int64_t) {
    ++g_orig_calls;
    return static_cast<uint32_t>(g_orig_ret);
}
FakeUnit g_loaded_player;
int32_t orig_process_save(void*, void*, const uint8_t*, uint32_t, void** out, void*, uint32_t, uint32_t,
                          uint32_t version) {
    g_orig_version = version;
    observe_orig();
    if (out) *out = &g_loaded_player;
    return g_orig_ret;
}
void* g_read_stash_player = nullptr;
int32_t orig_read_stash(void*, void*, void* player) {
    g_read_stash_player = player;
    observe_orig();
    return g_orig_ret;
}
int32_t orig_write_player_save(void*, void*, uint8_t* buffer, int32_t* outSize, int32_t cap, uint32_t) {
    g_orig_cap = cap;
    observe_orig();
    if (!g_save_image.empty() && buffer) std::memcpy(buffer, g_save_image.data(), g_save_image.size());
    if (outSize) *outSize = static_cast<int32_t>(g_save_image.size());
    return g_orig_ret;
}
uintptr_t g_intro_args[5] = {};
int32_t orig_intro(void* a1, void* player, void* a3, uint8_t** cursor, uint8_t* end) {
    observe_orig();
    const uintptr_t args[5] = {reinterpret_cast<uintptr_t>(a1), reinterpret_cast<uintptr_t>(player),
                               reinterpret_cast<uintptr_t>(a3), reinterpret_cast<uintptr_t>(cursor),
                               reinterpret_cast<uintptr_t>(end)};
    std::copy(std::begin(args), std::end(args), g_intro_args);
    return g_orig_ret;
}
uintptr_t g_list_args[6] = {};
int32_t orig_stash_list(void* game, void* body, uint8_t* buffer, uint32_t capacity, int32_t flag,
                        intptr_t reserved) {
    observe_orig();
    const uintptr_t args[6] = {reinterpret_cast<uintptr_t>(game), reinterpret_cast<uintptr_t>(body),
                               reinterpret_cast<uintptr_t>(buffer), capacity,
                               static_cast<uintptr_t>(flag), static_cast<uintptr_t>(reserved)};
    std::memcpy(g_list_args, args, sizeof(args));
    return g_orig_ret;
}
const uint8_t* g_write_d2s_data = nullptr;
int32_t orig_write_d2s(void*, const uint8_t* data, uint32_t, uint32_t* written) {
    ++g_orig_calls;
    g_write_d2s_data = data;
    g_write_d2s_saw_inflight = ol_cr_saves_has_inflight_writes();
    if (written) *written = g_written;
    return g_orig_ret;
}
void orig_close_d2s(void*) {
    ++g_orig_calls;
    g_close_d2s_saw_inflight = ol_cr_saves_has_inflight_writes();
}
uint8_t* g_section_page = nullptr;
uint32_t g_section_gold = 0;
uint8_t g_section_kind = 0;
uint8_t* g_section_seen_header = nullptr;
intptr_t g_section_seen_a4 = -1;
void* g_section_seen_a1 = nullptr;
void* g_section_seen_owner = nullptr;
int32_t orig_stash_section(void*, void*) {
    observe_orig();
    if (g_section_page) {
        std::memset(g_section_page, 0, kStashPageHeaderBytes);
        wr32(g_section_page, kSaveSignature);
        wr32(g_section_page + 4, 2);
        wr32(g_section_page + 0x0C, g_section_gold);
        wr16(g_section_page + 0x10, 68);
        g_section_page[0x14] = g_section_kind;
        g_section_page[64] = 'J';
        g_section_page[65] = 'M';
        g_section_page[66] = 0;
        g_section_page[67] = 0;
    }
    return g_orig_ret;
}
int32_t orig_adv_section(void* a1, void* owner, uint8_t* header, intptr_t a4) {
    g_section_seen_header = header;
    g_section_seen_a4 = a4;
    return orig_stash_section(a1, owner);
}
int32_t orig_exp_section(void* a1, void* owner, uint8_t* header) {
    g_section_seen_a1 = a1;
    g_section_seen_owner = owner;
    g_section_seen_header = header;
    return orig_stash_section(a1, owner);
}
uint64_t orig_append(uint32_t, const uint8_t*, int64_t count, bool) {
    ++g_append_calls;
    return static_cast<uint64_t>(count) + g_append_ret;
}

/* Binds into a registry, leaving out one name so a test can see that binding missing. */
struct Binder {
    ol::cr::Bindings& b;
    const char* omit = nullptr;
    bool keep(const char* name) const { return !omit || std::strcmp(name, omit) != 0; }
    void set_fn(const char* name, void (*f)(void)) {
        if (keep(name)) b.set_fn(name, f);
    }
    void set_field(const char* name, intptr_t v) {
        if (keep(name)) b.set_field(name, v);
    }
    void set_const(const char* name, intptr_t v) {
        if (keep(name)) b.set_const(name, v);
    }
};

template <typename F>
void bind_fn(Binder& b, const char* name, F* f) {
    b.set_fn(name, reinterpret_cast<void (*)(void)>(f));
}

void bind_logs(Binder& b) {
    bind_fn(b, "core.log.info", &log_info);
    bind_fn(b, "core.log.warn", &log_warn);
    bind_fn(b, "core.log.error", &log_error);
}

void bind_layout(Binder& b) {
    b.set_field("game.field.BitStream.error", offsetof(FakeStream, error));
    b.set_field("game.field.unit.kind", offsetof(FakeUnit, kind));
    b.set_field("game.field.unit.id", offsetof(FakeUnit, id));
    b.set_field("game.field.unit.data", offsetof(FakeUnit, data));
    b.set_field("game.field.unit.class_id", offsetof(FakeUnit, classId));
    b.set_field("game.field.Unit.statList", offsetof(FakeUnit, statList));
    b.set_field("game.field.Unit.dataCtx", offsetof(FakeUnit, dc));
    b.set_field("game.field.item_data.flags", offsetof(FakeItemData, flags));
    b.set_field("game.field.item_data.page", offsetof(FakeItemData, page));
    b.set_field("game.field.item_data.file_index", offsetof(FakeItemData, fileIndex));
    b.set_field("game.field.item_data.advanced_stash_quantity", offsetof(FakeItemData, stashQty));
    b.set_field("game.field.player_data.name", offsetof(FakePlayerData, name));
    b.set_const("game.const.unit_type_player", kKindPlayer);
    b.set_const("game.const.unit_type_item", kKindItem);
    b.set_const("game.const.item_flag_runeword", kRunewordFlag);
    b.set_const("game.const.item_page_custom", kPageCustom);
    b.set_const("game.const.stat_level", kStatLevel);
    b.set_const("game.const.state_advanced_stash", kStateAdvStash);
}

void setup_bindings(ol::cr::Bindings& reg, const char* omit = nullptr) {
    Binder b{reg, omit};
    bind_logs(b);
    bind_layout(b);
    bind_fn(b, "game.fn.bit_reader_read", &fake_bit_read);
    bind_fn(b, "game.fn.bit_writer_write", &fake_bit_write);
    bind_fn(b, "game.fn.ItemStatCostRow", &fake_isc_row);
    b.set_field("game.field.ItemStatCost.saveBits", offsetof(FakeIsc, saveBits));
    b.set_field("game.field.ItemStatCost.saveAdd", offsetof(FakeIsc, saveAdd));
    b.set_field("game.field.ItemStatCost.saveParamBits", offsetof(FakeIsc, saveParamBits));
    b.set_field("game.field.ItemStatCost.valShift", offsetof(FakeIsc, valShift));
    b.set_field("game.field.ItemStatCost.csvBits", offsetof(FakeIsc, csvBits));
    b.set_field("game.field.ItemStatCost.csvParam", offsetof(FakeIsc, csvParam));
    b.set_field("game.field.ItemStatCost.flags", offsetof(FakeIsc, flags));
    b.set_const("game.const.isc_flag_csv_signed", kIscCsvSigned);
    bind_fn(b, "game.fn.DecodeItem.original", &orig_decode_item);
    bind_fn(b, "game.fn.ReadItemHeader.original", &orig_read_item_header);
    bind_fn(b, "game.fn.SerializeItem.original", &orig_serialize_item);
    bind_fn(b, "game.fn.ReadItemsByVersion.original", &orig_read_items);
    bind_fn(b, "game.fn.PlaceDecodedSaveItem.original", &orig_place_item);
    bind_fn(b, "svc.inventory.saved_page_load_begin", &fake_page_begin);
    bind_fn(b, "svc.inventory.saved_page_place", &fake_page_place);
    bind_fn(b, "svc.inventory.saved_page_load_end", &fake_page_end);
    bind_fn(b, "core.settings.save_format_extended", &fake_extended);
    bind_fn(b, "core.settings.stash_set_materials_limit", &fake_materials);
    bind_fn(b, "core.settings.china_region", &fake_china);
    bind_fn(b, "core.mod.name", &fake_mod_name);
    bind_fn(b, "d2rloader.devlog", &fake_devlog);

    bind_fn(b, "game.fn.ReadOfflineCharacterSummaryWithEnvironment.original", &orig_summary);
    bind_fn(b, "game.fn.FindFrontendLaunchCachedSaveFile.original", &orig_find_cached);
    bind_fn(b, "game.fn.SetSavedGameDirectoryName.original", &orig_set_dir);
    bind_fn(b, "game.fn.DeleteCharacterSaveFile.original", &orig_delete);
    bind_fn(b, "game.fn.ReadSavePreviewBytes.original", &orig_preview);
    bind_fn(b, "game.fn.ProcessSaveFile.original", &orig_process_save);
    bind_fn(b, "game.fn.ReadSharedStashStreams.original", &orig_read_stash);
    bind_fn(b, "game.fn.WritePlayerSaveWithEnvironmentCapture.original", &orig_write_player_save);
    bind_fn(b, "game.fn.WritePlayerSaveIntro.original", &orig_intro);
    bind_fn(b, "game.fn.WriteStashItemList.original", &orig_stash_list);
    bind_fn(b, "game.fn.WriteD2sFileWithEnvironment.original", &orig_write_d2s);
    bind_fn(b, "game.fn.CloseD2sFileWithEnvironment.original", &orig_close_d2s);
    bind_fn(b, "game.fn.WriteAdvancedStashProxySaveToBuffer.original", &orig_adv_section);
    bind_fn(b, "game.fn.WriteExpansionPlayerDataSaveToBuffer.original", &orig_exp_section);
    bind_fn(b, "game.fn.FinishSaveBatch.original", &fake_commit);
    bind_fn(b, "game.fn.save_batch_abort", &fake_abort);
    bind_fn(b, "game.fn.AppendSaveInputBytes.original", &orig_append);

    bind_fn(b, "game.fn.find_client", &fake_find_client);
    bind_fn(b, "game.fn.unit_room", &fake_unit_room);
    bind_fn(b, "game.fn.end_death_room_cleanup", &fake_room_remove);
    bind_fn(b, "game.fn.end_death_unit_cleanup", &fake_free_unit);
    bind_fn(b, "game.fn.client_reset_save_streams", &fake_reset_client);
    b.set_field("game.field.client.save_streams", offsetof(FakeClient, streams));
    b.set_field("game.field.client.save_stream_count", offsetof(FakeClient, count));
    b.set_field("game.field.save_stream.data", offsetof(FakeSaveStream, data));
    b.set_field("game.field.save_stream.size", offsetof(FakeSaveStream, size));
    b.set_const("game.const.save_stream_stride", sizeof(FakeSaveStream));

    b.set_field("game.field.char_summary.level", offsetof(FakeSummary, level));
    b.set_field("game.field.save_cache.entries", offsetof(FakeCache, entries));
    b.set_field("game.field.save_cache.count", offsetof(FakeCache, count));
    b.set_field("game.field.save_cache_entry.path", offsetof(FakeCacheEntry, path));

    bind_fn(b, "game.fn.unit_has_state", &fake_has_state);
    bind_fn(b, "game.fn.advanced_stash_item_by_id", &fake_stash_item);
    bind_fn(b, "game.fn.ItemsRow", &fake_items_row);
    b.set_field("game.field.ItemsRow.advancedStashStackable", offsetof(FakeItemsRow, stackable));
    bind_fn(b, "game.fn.shared_stash_tab_count", &fake_tab_count);

    bind_fn(b, "game.fn.get_data_tables", &fake_data_tables);
    b.set_const("game.const.chronicle_data_edition", 1);
    b.set_field("game.field.data_tables.setitems_count", offsetof(FakeDataTables, setCount));
    b.set_field("game.field.data_tables.uniqueitems_count", offsetof(FakeDataTables, uniqueCount));
    bind_fn(b, "game.fn.runeword_id_valid", &fake_runeword_valid);
    b.set_field("game.field.chronicle_sets.sets", offsetof(FakeChronicleSets, sets));
    b.set_field("game.field.chronicle_sets.uniques", offsetof(FakeChronicleSets, uniques));
    b.set_field("game.field.chronicle_sets.runewords", offsetof(FakeChronicleSets, runewords));
    b.set_field("game.field.chronicle_table.buckets", offsetof(FakeChronicleTable, buckets));
    b.set_field("game.field.chronicle_table.bucket_count", offsetof(FakeChronicleTable, bucketCount));
    b.set_field("game.field.chronicle_node.next", offsetof(FakeChronicleNode, next));
    b.set_field("game.field.chronicle_node.category", offsetof(FakeChronicleNode, category));
    b.set_field("game.field.chronicle_node.id", offsetof(FakeChronicleNode, id));
    b.set_field("game.field.chronicle_node.tag", offsetof(FakeChronicleNode, tag));
    b.set_field("game.field.chronicle_node.value", offsetof(FakeChronicleNode, value));
    b.set_field("game.field.chronicle_list.entries", offsetof(FakeChronicleList, entries));
    b.set_field("game.field.chronicle_list.count", offsetof(FakeChronicleList, count));
    b.set_field("game.field.chronicle_list.capacity", offsetof(FakeChronicleList, capacity));
    b.set_field("game.field.chronicle_list.valid", offsetof(FakeChronicleList, valid));
    bind_fn(b, "game.fn.mem_alloc", &fake_mem_alloc);
    bind_fn(b, "game.fn.default_allocator", &fake_default_allocator);
    b.set_field("game.field.StatList.baseStats", 0);
    b.set_field("game.field.StatList.fullStats", 16);
    b.set_field("game.field.StatList.changedKeys", 32);
    b.set_field("game.field.StatList.poisonSources", 48);
    b.set_field("game.field.StatList.flags", 64);
}

/* Re-reads the settings, as a restart with a different save format would. */
void set_extended(bool on) {
    g_ext = on;
    resolve_bindings(g_bindings->get(), g_exports);
}

/* Extended writing on for one test, so writes with no context open are wide. */
struct ExtendedOn {
    ExtendedOn() { set_extended(true); }
    ~ExtendedOn() { set_extended(false); }
    ExtendedOn(const ExtendedOn&) = delete;
    ExtendedOn& operator=(const ExtendedOn&) = delete;
};

template <typename F>
F* ex(uint32_t ordinal) {
    return reinterpret_cast<F*>(ol_cr_export_table_find_by_ordinal(g_exports, ordinal));
}

#define REQUIRE_EXPORT(var, sig, ord)                                          \
    auto* var = ex<sig>(ord);                                                  \
    CR_CHECK(var != nullptr);                                                  \
    if (!var) return

/* Column sets used across the stat vectors. */
FakeIsc csv(uint8_t bits, uint8_t param = 0, bool isSigned = false) {
    FakeIsc r;
    r.csvBits = bits;
    r.csvParam = param;
    r.flags = isSigned ? kIscCsvSigned : 0;
    return r;
}
FakeIsc save(uint8_t bits, int32_t add = 0, int32_t paramBits = 0, uint8_t shift = 0) {
    FakeIsc r;
    r.saveBits = bits;
    r.saveAdd = add;
    r.saveParamBits = paramBits;
    r.valShift = shift;
    return r;
}

/* StatSink over the fake ItemStatCost table, for the pure-rule tests. */
StatColumns sink_columns(void*, uint32_t stat) {
    uint8_t dc = 0;
    return stat_columns(&dc, stat);
}
std::vector<uint32_t> g_recorded;
void sink_record(uint32_t stat) { g_recorded.push_back(stat); }
StatSink test_sink() { return StatSink{nullptr, &sink_columns, &sink_record}; }

void stream_put_cb(void* w, uint32_t v, uint32_t bits) {
    fake_bit_write(w, v, bits);
}

/* Bytes of a "gf" section built by the pure encoder. */
std::vector<uint8_t> gf_bytes(const std::vector<BaseStat>& stats, bool wide, bool raw, bool* ok) {
    FakeStream s;
    *ok = encode_unit_stats(stats, test_sink(), wide, raw, &stream_put_cb, &s);
    std::vector<uint8_t> out{'g', 'f'};
    out.insert(out.end(), s.bytes, s.bytes + (s.pos + 7) / 8);
    return out;
}

/* ===================================================================== */
/* Pure rules (saves_format.cpp)                                          */
/* ===================================================================== */

/* V150: version acceptance rule, spec §0.2. */
void test_V150_version_accepted() {
    CR_CHECK(version_accepted(0x47, false));
    CR_CHECK(version_accepted(0x60, false));
    CR_CHECK(version_accepted(0x69, false));
    CR_CHECK(!version_accepted(0x46, true));
    CR_CHECK(!version_accepted(0x6A, true));
    CR_CHECK(!version_accepted(0x44520005, false));
    CR_CHECK(version_accepted(0x44520005, true));
    CR_CHECK(!version_accepted(0x44520069, true));
}

/* V150: size caps; the extended cap is only reachable when extended is enabled. */
void test_V150_size_cap() {
    CR_CHECK_EQ(size_cap(0x69), 0xFFFFu);
    CR_CHECK_EQ(size_cap(0x47), 0xFFFFu);
    CR_CHECK_EQ(size_cap(0x44520005), 0x100000u);
}

std::vector<uint8_t> stash_page(uint32_t version, uint32_t len, uint8_t kind) {
    std::vector<uint8_t> p(len, 0);
    wr32(p.data(), kSaveSignature);
    wr32(p.data() + 4, 2);
    wr32(p.data() + 8, version);
    wr16(p.data() + 0x10, static_cast<uint16_t>(len));
    wr16(p.data() + 0x12, 1);
    p[0x14] = kind;
    return p;
}

/* V152: shared-stash page stream validation, spec §0.5. */
void test_V152_stash_stream_valid() {
    CR_CHECK(stash_stream_valid(nullptr, 0, false));
    const uint8_t two[2] = {1, 2};
    CR_CHECK(!stash_stream_valid(two, 2, false));
    CR_CHECK(!stash_stream_valid(nullptr, 5, false));
    const uint8_t other[4] = {1, 2, 3, 4};
    CR_CHECK(stash_stream_valid(other, 4, false));
    auto good = stash_page(0x69, 0x80, 1);
    CR_CHECK(stash_stream_valid(good.data(), 0x80, false));
    CR_CHECK(!stash_stream_valid(good.data(), 0x3F, false));
    auto kind2 = stash_page(0x69, 0x40, 2);
    CR_CHECK(stash_stream_valid(kind2.data(), 0x40, false));
    auto kind3 = stash_page(0x69, 0x40, 3);
    CR_CHECK(!stash_stream_valid(kind3.data(), 0x40, false));
    auto badLen = stash_page(0x69, 0x80, 0);
    wr16(badLen.data() + 0x10, 0x7F);
    CR_CHECK(!stash_stream_valid(badLen.data(), 0x80, false));
    auto oldVer = stash_page(0x46, 0x40, 0);
    CR_CHECK(!stash_stream_valid(oldVer.data(), 0x40, true));
    auto ext = stash_page(0x44520005, 0x40, 0);
    CR_CHECK(!stash_stream_valid(ext.data(), 0x40, false));
    CR_CHECK(stash_stream_valid(ext.data(), 0x40, true));

    auto kind1 = stash_page(0x69, 0x44, 1);
    CR_CHECK(stash_stream_valid(kind1.data(), 0x44, false));
    auto fmt = stash_page(0x69, 0x44, 0);
    wr32(fmt.data() + 4, 3);
    CR_CHECK(!stash_stream_valid(fmt.data(), 0x44, true));
    wr32(fmt.data() + 4, 0);
    CR_CHECK(stash_stream_valid(fmt.data(), 0x44, true));
    auto gold = stash_page(0x69, 0x44, 0);
    wr32(gold.data() + 0x0C, 0x7FFFFFFFu);
    CR_CHECK(stash_stream_valid(gold.data(), 0x44, true));
    wr32(gold.data() + 0x0C, 0x80000000u);
    CR_CHECK(!stash_stream_valid(gold.data(), 0x44, true));
}

uint32_t reference_checksum(const std::vector<uint8_t>& d) {
    uint32_t c = 0;
    for (size_t i = 0; i < d.size(); ++i) {
        uint32_t b = (i >= 0x0C && i < 0x10) ? 0u : d[i];
        c = ((c << 1) | (c >> 31)) + b;
    }
    return c;
}

/* A synthetic 403-byte .d2s header (the smallest well-formed size). */
std::vector<uint8_t> d2s_header(uint32_t version, const char* name, uint8_t level, size_t size = 403) {
    std::vector<uint8_t> d(size, 0);
    wr32(d.data(), kSaveSignature);
    wr32(d.data() + 4, version);
    wr32(d.data() + 8, static_cast<uint32_t>(size));
    d[kD2sLevelOffset] = level;
    std::memcpy(d.data() + kD2sNameOffset, name, std::strlen(name));
    for (size_t i = 0x200 < size ? 0x200 : size; i < size; ++i) d[i] = static_cast<uint8_t>(i * 7);
    wr32(d.data() + 0x0C, reference_checksum(d));
    return d;
}

/* V153: .d2s checksum and header well-formedness, spec 1058 step 4. */
void test_V153_d2s_checksum_header() {
    const uint8_t abc[3] = {1, 2, 3};
    CR_CHECK_EQ(d2s_checksum(abc, 3), 11u);
    uint8_t hi[5] = {0x80, 0, 0, 0, 0};
    hi[0] = 0xFF;
    CR_CHECK_EQ(d2s_checksum(hi, 1), 0xFFu);
    std::vector<uint8_t> big(40, 0xFF);
    uint32_t base = d2s_checksum(big.data(), big.size());
    big[0x0C] = 0;
    big[0x0F] = 0x12;
    CR_CHECK_EQ(d2s_checksum(big.data(), big.size()), base);
    big[0x10] = 0;
    CR_CHECK(d2s_checksum(big.data(), big.size()) != base);

    auto h = d2s_header(0x69, "Rogue", 99);
    CR_CHECK_EQ(h.size(), size_t{kD2sHeaderBytes});
    CR_CHECK_EQ(d2s_checksum(h.data(), h.size()), reference_checksum(h));
    CR_CHECK(d2s_header_well_formed(h.data(), h.size()));
    CR_CHECK_EQ(d2s_name(h.data(), h.size()), std::string("Rogue"));
    auto e = d2s_header(0x44520005, "Wide", 1);
    CR_CHECK(d2s_header_well_formed(e.data(), e.size()));
    auto v60 = d2s_header(0x60, "Old", 1);
    CR_CHECK(!d2s_header_well_formed(v60.data(), v60.size()));
    auto shortHdr = d2s_header(0x69, "Short", 1, 402);
    CR_CHECK(!d2s_header_well_formed(shortHdr.data(), shortHdr.size()));
    auto badSum = h;
    badSum[0x100] ^= 1;
    CR_CHECK(!d2s_header_well_formed(badSum.data(), badSum.size()));
    auto badSize = h;
    wr32(badSize.data() + 8, 404);
    CR_CHECK(!d2s_header_well_formed(badSize.data(), badSize.size()));
    auto badSig = h;
    badSig[0] = 0x12;
    CR_CHECK(!d2s_header_well_formed(badSig.data(), badSig.size()));
    std::vector<uint8_t> longName(kD2sNameOffset + 80, 'A');
    CR_CHECK_EQ(d2s_name(longName.data(), longName.size()).size(), kD2sNameMax);
}

/* V153: case-insensitive .d2s suffix. */
void test_V153_ends_with_d2s() {
    CR_CHECK(ends_with_d2s("Rogue.d2s"));
    CR_CHECK(ends_with_d2s("Foo.D2S"));
    CR_CHECK(ends_with_d2s(".d2s"));
    CR_CHECK(!ends_with_d2s("Foo"));
    CR_CHECK(!ends_with_d2s("Foo.d2sx"));
    CR_CHECK(!ends_with_d2s("Foo.d3s"));
    CR_CHECK(!ends_with_d2s(nullptr));
}

/* V155: BitSpan packs LSB first and flags overflow. */
void test_V155_bitspan() {
    uint8_t buf[3] = {};
    BitSpan w(buf, sizeof(buf));
    w.put(0x1FF, 9);
    w.put(30, 10);
    CR_CHECK(!w.failed());
    CR_CHECK_EQ(w.bytes_used(), size_t{3});
    CR_CHECK_EQ(buf[0], 0xFF);
    CR_CHECK_EQ(buf[1], 0x3D);
    BitSpan r(static_cast<const uint8_t*>(buf), sizeof(buf));
    CR_CHECK_EQ(r.get(9), 0x1FFu);
    CR_CHECK_EQ(r.get(10), 30u);
    r.get(6);
    CR_CHECK(r.failed());
    BitSpan wide(buf, sizeof(buf));
    wide.put(0, 33);
    CR_CHECK(wide.failed());
}

/* V156: 1227 saturation vectors: 2327 in 11 bits -> 2047; signed -5 in 8 bits -> 0xFB. */
void test_V156_gf_saturation() {
    g_isc.clear();
    isc(4, csv(11));
    isc(9, csv(8, 0, true));
    bool ok = false;
    auto b = gf_bytes({{4, 0, 2327}}, false, false, &ok);
    CR_CHECK(ok);
    BitSpan r(static_cast<const uint8_t*>(b.data() + 2), b.size() - 2);
    CR_CHECK_EQ(r.get(9), 4u);
    CR_CHECK_EQ(r.get(11), 2047u);
    CR_CHECK_EQ(r.get(9), 0x1FFu);

    b = gf_bytes({{9, 0, -5}}, false, false, &ok);
    CR_CHECK(ok);
    BitSpan s(static_cast<const uint8_t*>(b.data() + 2), b.size() - 2);
    CR_CHECK_EQ(s.get(9), 9u);
    CR_CHECK_EQ(s.get(8), 0xFBu);
    CR_CHECK_EQ(s.get(9), 0x1FFu);

    b = gf_bytes({{9, 0, -500}, {4, 0, -3}}, false, false, &ok);
    std::vector<BaseStat> back;
    size_t used = 0;
    CR_CHECK(decode_unit_stats(b.data(), b.size(), test_sink(), false, false, &back, &used));
    CR_CHECK_EQ(back.size(), size_t{2});
    if (back.size() == 2) {
        CR_CHECK_EQ(back[0].value, -128);
        CR_CHECK_EQ(back[1].value, 0);
    }
}

/* V157: 1228 retail bit vector: "gf", stat 0 = 30 in 10 bits, 0x1FF; cursor 2 + 4. */
void test_V157_gf_retail_vector() {
    g_isc.clear();
    isc(0, csv(10));
    const uint8_t vec[] = {0x67, 0x66, 0x00, 0x3C, 0xF8, 0x0F};
    std::vector<BaseStat> out;
    size_t used = 0;
    CR_CHECK(decode_unit_stats(vec, sizeof(vec), test_sink(), false, false, &out, &used));
    CR_CHECK_EQ(used, size_t{6});
    CR_CHECK_EQ(out.size(), size_t{1});
    if (!out.empty()) {
        CR_CHECK_EQ(out[0].stat, 0u);
        CR_CHECK_EQ(out[0].layer, 0u);
        CR_CHECK_EQ(out[0].value, 30);
    }
    bool ok = false;
    auto b = gf_bytes({{0, 0, 30}}, false, false, &ok);
    CR_CHECK(ok);
    CR_CHECK(b == std::vector<uint8_t>(vec, vec + sizeof(vec)));
}

/* V158: retail gf round trip and the retail entry rules of 1227. */
void test_V158_gf_retail_round_trip() {
    g_isc.clear();
    isc(0, csv(10));
    isc(7, csv(21));
    isc(20, csv(7, 4));
    isc(30, csv(0));
    isc(31, csv(33));
    isc(32, csv(8, 33));
    isc(510, csv(8));
    isc(511, csv(8));
    std::vector<BaseStat> in = {{0, 0, 30}, {7, 0, 1500000}, {20, 3, 100}, {20, 0xFFFF, 5}, {30, 0, 99}};
    bool ok = false;
    g_recorded.clear();
    auto b = gf_bytes(in, false, false, &ok);
    CR_CHECK(ok);
    CR_CHECK((g_recorded == std::vector<uint32_t>{0, 7, 20, 20}));
    std::vector<BaseStat> out;
    size_t used = 0;
    CR_CHECK(decode_unit_stats(b.data(), b.size(), test_sink(), false, false, &out, &used));
    CR_CHECK_EQ(used, b.size());
    CR_CHECK_EQ(out.size(), size_t{4});
    if (out.size() == 4) {
        CR_CHECK_EQ(out[1].value, 1500000);
        CR_CHECK_EQ(out[2].layer, 3u);
        CR_CHECK_EQ(out[2].value, 100);
        CR_CHECK_EQ(out[3].layer, 0xFFFFu);
        CR_CHECK_EQ(out[3].value, 5);
    }
    gf_bytes({{510, 0, 1}}, false, false, &ok);
    CR_CHECK(ok);
    gf_bytes({{511, 0, 1}}, false, false, &ok);
    CR_CHECK(!ok);
    gf_bytes({{20, 9, 1}}, false, false, &ok);
    CR_CHECK(!ok);
    gf_bytes({{0, 1, 1}}, false, false, &ok);
    CR_CHECK(!ok);
    gf_bytes({{31, 0, 1}}, false, false, &ok);
    CR_CHECK(!ok);
    gf_bytes({{32, 0, 1}}, false, false, &ok);
    CR_CHECK(!ok);
    gf_bytes({{40, 0, 1}}, false, false, &ok);
    CR_CHECK(!ok);
}

/* V159: extended gf round trip: 16-bit ids, 32-bit parameters, 0xFFFF end. */
void test_V159_gf_extended_round_trip() {
    g_isc.clear();
    isc(0, csv(10));
    isc(600, csv(12, 4));
    isc(20, csv(7, 4));
    std::vector<BaseStat> in = {{0, 0, 30}, {600, 0x12345, 4000}, {20, 9, 3}};
    bool ok = false;
    auto b = gf_bytes(in, true, false, &ok);
    CR_CHECK(ok);
    BitSpan r(static_cast<const uint8_t*>(b.data() + 2), b.size() - 2);
    CR_CHECK_EQ(r.get(16), 0u);
    CR_CHECK_EQ(r.get(10), 30u);
    CR_CHECK_EQ(r.get(16), 600u);
    CR_CHECK_EQ(r.get(32), 0x12345u);
    CR_CHECK_EQ(r.get(12), 4000u);
    CR_CHECK_EQ(r.get(16), 20u);
    CR_CHECK_EQ(r.get(32), 9u);
    CR_CHECK_EQ(r.get(7), 3u);
    CR_CHECK_EQ(r.get(16), 0xFFFFu);
    std::vector<BaseStat> out;
    size_t used = 0;
    CR_CHECK(decode_unit_stats(b.data(), b.size(), test_sink(), true, false, &out, &used));
    CR_CHECK_EQ(used, b.size());
    CR_CHECK_EQ(out.size(), size_t{3});
    if (out.size() == 3) {
        CR_CHECK_EQ(out[1].stat, 600u);
        CR_CHECK_EQ(out[1].layer, 0x12345u);
        CR_CHECK_EQ(out[2].layer, 9u);
    }
    CR_CHECK(!decode_unit_stats(b.data(), b.size(), test_sink(), false, false, &out, &used));

    const uint8_t tv2[] = {0x67, 0x66, 0x00, 0x00, 0x1E, 0xFC, 0xFF, 0x03};
    b = gf_bytes({{0, 0, 30}}, true, false, &ok);
    CR_CHECK(ok);
    CR_CHECK(b == std::vector<uint8_t>(tv2, tv2 + sizeof(tv2)));
    CR_CHECK(decode_unit_stats(tv2, sizeof(tv2), test_sink(), true, false, &out, &used));
    CR_CHECK_EQ(used, size_t{8});
    CR_CHECK(out.size() == 1 && out[0].stat == 0 && out[0].value == 30);
}

/* V160: pet format writes raw 32-bit values with no saturation (1230/1231). */
void test_V160_gf_pet_raw() {
    g_isc.clear();
    isc(4, csv(11));
    isc(9, csv(8, 0, true));
    bool ok = false;
    auto b = gf_bytes({{4, 0, 70000}, {9, 0, -5}}, false, true, &ok);
    CR_CHECK(ok);
    std::vector<BaseStat> out;
    size_t used = 0;
    CR_CHECK(decode_unit_stats(b.data(), b.size(), test_sink(), false, true, &out, &used));
    CR_CHECK_EQ(out.size(), size_t{2});
    if (out.size() == 2) {
        CR_CHECK_EQ(out[0].value, 70000);
        CR_CHECK_EQ(out[1].value, -5);
    }
}

/* V161: gf decode failures: no "gf", unknown id, bad columns, truncation, id >= 32768. */
void test_V161_gf_decode_failures() {
    g_isc.clear();
    isc(0, csv(10));
    isc(1, csv(0));
    isc(2, csv(8, 33));
    std::vector<BaseStat> out;
    size_t used = 0;
    const uint8_t noGf[] = {0x67, 0x67, 0xFF, 0xFF};
    CR_CHECK(!decode_unit_stats(noGf, sizeof(noGf), test_sink(), false, false, &out, &used));
    const uint8_t tooShort[] = {0x67};
    CR_CHECK(!decode_unit_stats(tooShort, 1, test_sink(), false, false, &out, &used));
    const uint8_t trunc[] = {0x67, 0x66, 0x00, 0x3C};
    CR_CHECK(!decode_unit_stats(trunc, sizeof(trunc), test_sink(), false, false, &out, &used));
    for (uint32_t id : {1u, 2u, 3u}) {
        FakeStream s;
        s.put(id, 9);
        s.put(0, 32);
        s.put(0x1FF, 9);
        std::vector<uint8_t> b{'g', 'f'};
        b.insert(b.end(), s.bytes, s.bytes + 8);
        CR_CHECK(!decode_unit_stats(b.data(), b.size(), test_sink(), false, false, &out, &used));
        CR_CHECK(out.empty());
    }
    isc(40000, csv(8));
    FakeStream s;
    s.put(40000, 16);
    s.put(1, 8);
    s.put(0xFFFF, 16);
    std::vector<uint8_t> b{'g', 'f'};
    b.insert(b.end(), s.bytes, s.bytes + 5);
    CR_CHECK(!decode_unit_stats(b.data(), b.size(), test_sink(), true, false, &out, &used));
}

/* V162: item stat list body (1224): shift, add, saturation, groups, 326, params. */
void test_V162_item_stats_encode() {
    g_isc.clear();
    isc(7, save(8, 32, 0, 8));
    isc(17, save(9));
    isc(18, save(9));
    isc(54, save(8));
    isc(55, save(8));
    isc(56, save(8));
    isc(97, save(6, 0, 9));
    isc(326, save(1));
    isc(40, save(4));
    isc(511, save(4));
    isc(600, save(5, 0, 3));
    isc(50, save(3));

    FakeStream s;
    std::vector<BaseStat> in = {{7, 0, 10 << 8}, {17, 0, 50}, {18, 0, 60}, {54, 0, 1},
                                {55, 0, 2}, {56, 0, 3}, {97, 300, 5}, {326, 0, 1}, {40, 0, 100}};
    CR_CHECK(encode_item_stats(in, test_sink(), false, &stream_put_cb, &s));
    s.pos = 0;
    CR_CHECK_EQ(s.get(9), 7u);
    CR_CHECK_EQ(s.get(8), 42u);
    CR_CHECK_EQ(s.get(9), 17u);
    CR_CHECK_EQ(s.get(9), 50u);
    CR_CHECK_EQ(s.get(9), 60u);
    CR_CHECK_EQ(s.get(9), 54u);
    CR_CHECK_EQ(s.get(8), 1u);
    CR_CHECK_EQ(s.get(8), 2u);
    CR_CHECK_EQ(s.get(8), 3u);
    CR_CHECK_EQ(s.get(9), 97u);
    CR_CHECK_EQ(s.get(9), 300u);
    CR_CHECK_EQ(s.get(6), 5u);
    CR_CHECK_EQ(s.get(9), 326u);
    CR_CHECK_EQ(s.get(9), 40u);
    CR_CHECK_EQ(s.get(4), 15u);
    CR_CHECK_EQ(s.get(9), 0u);

    FakeStream w;
    CR_CHECK(encode_item_stats({{600, 6, 9}}, test_sink(), true, &stream_put_cb, &w));
    w.pos = 0;
    CR_CHECK_EQ(w.get(16), 600u);
    CR_CHECK_EQ(w.get(32), 6u);
    CR_CHECK_EQ(w.get(5), 9u);

    FakeStream f;
    CR_CHECK(!encode_item_stats({{511, 0, 1}}, test_sink(), false, &stream_put_cb, &f));
    CR_CHECK(encode_item_stats({{511, 0, 1}}, test_sink(), true, &stream_put_cb, &f));
    CR_CHECK(!encode_item_stats({{50, 2, 1}}, test_sink(), false, &stream_put_cb, &f));
    CR_CHECK(!encode_item_stats({{41, 0, 1}}, test_sink(), false, &stream_put_cb, &f));
    isc(42, save(33));
    CR_CHECK(!encode_item_stats({{42, 0, 1}}, test_sink(), false, &stream_put_cb, &f));

    isc(600, save(5));
    CR_CHECK(!encode_item_stats({{600, 0, 1}}, test_sink(), false, &stream_put_cb, &f));
    FakeStream tv8;
    CR_CHECK(encode_item_stats({{600, 0, 1}}, test_sink(), true, &stream_put_cb, &tv8));
    CR_CHECK_EQ(tv8.bytes[0], 0x58);
    CR_CHECK_EQ(tv8.bytes[1], 0x02);
}

std::vector<Discovery> g_lists[3];
int32_t rw_valid(uint32_t id) { return id == 3 || id == 7 ? 1 : 0; }
ChronicleLimits limits() {
    ChronicleLimits l;
    l.setRows = 10;
    l.uniqueRows = 20;
    l.runewordValid = &rw_valid;
    return l;
}
void clear_lists() {
    for (auto& l : g_lists) l.clear();
}

/* V163: the Chronicle 30-byte vector (1104). */
void test_V163_chronicle_vector() {
    clear_lists();
    g_lists[0].push_back({kChronicleSets, 4, 0, 0x6A000000u});
    uint8_t out[64];
    std::memset(out, 0xEE, sizeof(out));
    ChronicleWriteStats st = write_chronicle(g_lists, limits(), out, sizeof(out));
    CR_CHECK_EQ(st.written, size_t{1});
    CR_CHECK(!st.truncated);
    CR_CHECK(!st.skipped);
    const uint8_t expect[30] = {0xC0, 0xED, 0xEA, 0xC0, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                0x04, 0x00, 0x00, 0x00, 0x5D, 0x6A, 0x00, 0x00, 0x00, 0x6A};
    CR_CHECK(std::memcmp(out, expect, sizeof(expect)) == 0);
    CR_CHECK_EQ(out[30], 0xEE);
}

/* V164: Chronicle round trip; set/unique u16 0 comes back as 27229, runewords as 0. */
void test_V164_chronicle_round_trip() {
    clear_lists();
    g_lists[0] = {{0, 4, 0, 1}, {0, 9, 0x1234, 2}};
    g_lists[1] = {{1, 19, 0, 3}};
    g_lists[2] = {{2, 3, 0, 4}, {2, 7, 0, 5}};
    uint8_t out[128] = {};
    ChronicleWriteStats st = write_chronicle(g_lists, limits(), out, sizeof(out));
    CR_CHECK_EQ(st.written, size_t{5});
    CR_CHECK_EQ(rd16(out + 6), 2);
    CR_CHECK_EQ(rd16(out + 8), 1);
    CR_CHECK_EQ(rd16(out + 10), 2);
    CR_CHECK_EQ(rd16(out + 20 + 40 + 4), 0);
    std::vector<Discovery> back;
    size_t used = 0;
    CR_CHECK(read_chronicle(out, sizeof(out), limits(), &back, &used));
    CR_CHECK_EQ(used, size_t{70});
    CR_CHECK_EQ(back.size(), size_t{5});
    if (back.size() == 5) {
        CR_CHECK_EQ(back[0].tag, kChronicleZeroTag);
        CR_CHECK_EQ(back[0].id, 4u);
        CR_CHECK_EQ(back[1].tag, 0x1234);
        CR_CHECK_EQ(back[2].category, kChronicleUniques);
        CR_CHECK_EQ(back[2].tag, kChronicleZeroTag);
        CR_CHECK_EQ(back[3].category, kChronicleRunewords);
        CR_CHECK_EQ(back[3].tag, 0);
        CR_CHECK_EQ(back[4].value, 5u);
    }
    wr16(out + 20 + 40 + 4, kChronicleZeroTag);
    CR_CHECK(read_chronicle(out, sizeof(out), limits(), &back, &used));
    if (back.size() == 5) CR_CHECK_EQ(back[3].tag, 0);
}

/* V165: Chronicle invalid entries are skipped on write and refuse the whole block on read. */
void test_V165_chronicle_invalid() {
    clear_lists();
    g_lists[0] = {{0, 10, 0, 1}, {1, 2, 0, 1}, {0, 2, 0, 1}};
    g_lists[1] = {{1, 20, 0, 1}};
    g_lists[2] = {{2, 4, 0, 1}, {2, 3, 5, 1}};
    uint8_t out[128] = {};
    ChronicleWriteStats st = write_chronicle(g_lists, limits(), out, sizeof(out));
    CR_CHECK(st.skipped);
    CR_CHECK_EQ(st.written, size_t{1});

    clear_lists();
    g_lists[0] = {{0, 4, 0, 1}};
    g_lists[1] = {{1, 5, 0, 1}};
    g_lists[2] = {{2, 3, 0, 1}};
    st = write_chronicle(g_lists, limits(), out, sizeof(out));
    CR_CHECK_EQ(st.written, size_t{3});
    std::vector<Discovery> back;
    size_t used = 0;
    CR_CHECK(read_chronicle(out, 50, limits(), &back, &used));
    CR_CHECK(!read_chronicle(out, 49, limits(), &back, &used));
    CR_CHECK(back.empty());
    uint8_t bad[128];
    std::memcpy(bad, out, sizeof(bad));
    bad[0] ^= 1;
    CR_CHECK(!read_chronicle(bad, 50, limits(), &back, &used));
    std::memcpy(bad, out, sizeof(bad));
    wr16(bad + 4, 2);
    CR_CHECK(!read_chronicle(bad, 50, limits(), &back, &used));
    std::memcpy(bad, out, sizeof(bad));
    wr32(bad + 30, 20);
    CR_CHECK(!read_chronicle(bad, 50, limits(), &back, &used));
    std::memcpy(bad, out, sizeof(bad));
    wr32(bad + 40, 4);
    CR_CHECK(!read_chronicle(bad, 50, limits(), &back, &used));
    std::memcpy(bad, out, sizeof(bad));
    wr16(bad + 44, 0x1234);
    CR_CHECK(!read_chronicle(bad, 50, limits(), &back, &used));
    ChronicleLimits none = limits();
    none.setRows = -1;
    CR_CHECK(!read_chronicle(out, 50, none, &back, &used));
}

/* V166: Chronicle capacity: only what fits is written, and truncation is reported. */
void test_V166_chronicle_capacity() {
    clear_lists();
    g_lists[0] = {{0, 1, 0, 1}, {0, 2, 0, 1}};
    uint8_t out[40] = {};
    ChronicleWriteStats st = write_chronicle(g_lists, limits(), out, 30);
    CR_CHECK_EQ(st.written, size_t{1});
    CR_CHECK(st.truncated);
    CR_CHECK_EQ(rd16(out + 6), 1);
}

/* ===================================================================== */
/* Item exports (saves_items.cpp)                                         */
/* ===================================================================== */

using ReadFieldFn = uint32_t(void*, uint32_t);
using WriteFieldFn = int32_t(void*, uint32_t, uint32_t);

/* V170: 1207 ReadItemFormatFlags spec vectors. */
void test_V170_read_item_format_flags() {
    REQUIRE_EXPORT(f, ReadFieldFn, 1207);
    reset_fakes();
    CtxScope rc(tl_read_context, true);
    FakeStream s;
    s.put(0x00800010u, 32);
    s.pos = 0;
    CR_CHECK_EQ(f(&s, 32), 0x00800010u);
    CR_CHECK_EQ(s.pos, size_t{32});
    CR_CHECK(!tl_item_read.failed);

    FakeStream w;
    w.put(0x00880010u, 32);
    w.put(5, 8);
    w.pos = 0;
    CR_CHECK_EQ(f(&w, 32), 0x00800010u);
    CR_CHECK_EQ(w.pos, size_t{40});
    CR_CHECK(!tl_item_read.failed);
    CR_CHECK(!rc.ctx().failed);

    FakeStream b;
    b.put(0x00880010u, 32);
    b.put(3, 8);
    b.pos = 0;
    CR_CHECK_EQ(f(&b, 32), 0x00800010u);
    CR_CHECK(tl_item_read.failed);
    CR_CHECK(rc.ctx().failed);

    tl_item_read.failed = false;
    rc.ctx().failed = false;
    FakeStream o;
    o.put(0x00880010u, 32);
    o.limit = 36;
    o.pos = 0;
    f(&o, 32);
    CR_CHECK(tl_item_read.failed);
    CR_CHECK(rc.ctx().failed);
}

/* V171: 1209 set/unique id: 12 bits retail, 16 wide, "none" sentinels, invalid wide range. */
void test_V171_read_item_identity() {
    REQUIRE_EXPORT(f, ReadFieldFn, 1209);
    reset_fakes();
    FakeStream s;
    s.put(0xFFF, 12);
    s.put(0x123, 12);
    s.pos = 0;
    CR_CHECK_EQ(f(&s, 12), 0xFFFFFFFFu);
    CR_CHECK_EQ(f(&s, 12), 0x123u);
    CR_CHECK_EQ(s.pos, size_t{24});

    tl_item_read.wide = true;
    FakeStream w;
    w.put(0xFFFF, 16);
    w.put(0x7FFF, 16);
    w.put(0x8000, 16);
    w.pos = 0;
    CR_CHECK_EQ(f(&w, 12), 0xFFFFFFFFu);
    CR_CHECK_EQ(f(&w, 12), 0x7FFFu);
    CR_CHECK(!tl_item_read.failed);
    CR_CHECK_EQ(f(&w, 12), 0x8000u);
    CR_CHECK(tl_item_read.failed);
    CR_CHECK_EQ(w.pos, size_t{48});
}

/* V172: 1237 magic affix: game width retail, 16 wide, runeword escape, failure. */
void test_V172_read_magic_affix() {
    REQUIRE_EXPORT(f, ReadFieldFn, 1237);
    REQUIRE_EXPORT(flags, ReadFieldFn, 1207);
    reset_fakes();
    FakeStream s;
    s.put(0x7FF, 11);
    s.pos = 0;
    CR_CHECK_EQ(f(&s, 11), 0x7FFu);
    CR_CHECK_EQ(s.pos, size_t{11});

    tl_item_read.wide = true;
    FakeStream w;
    w.put(0x8000, 16);
    w.put(0x8001, 16);
    w.pos = 0;
    CR_CHECK_EQ(f(&w, 11), 0x8000u);
    CR_CHECK(!tl_item_read.failed);
    CR_CHECK_EQ(f(&w, 11), 0u);
    CR_CHECK(tl_item_read.failed);
    CR_CHECK(w.error != 0);

    reset_fakes();
    tl_item_read.wide = true;
    FakeStream r;
    r.put(kRunewordFlag | kItemFormatBit, 32);
    r.put(5, 8);
    r.put(0x9000, 16);
    r.pos = 0;
    flags(&r, 32);
    CR_CHECK_EQ(f(&r, 11), 0u);
    CR_CHECK(!tl_item_read.failed);
    CR_CHECK_EQ(r.error, 0);
}

/* V173: 1238 rare name: 8 bits retail, 17 wide, max 0x10000. */
void test_V173_read_rare_name() {
    REQUIRE_EXPORT(f, ReadFieldFn, 1238);
    reset_fakes();
    FakeStream s;
    s.put(0xFF, 8);
    s.pos = 0;
    CR_CHECK_EQ(f(&s, 8), 0xFFu);
    tl_item_read.wide = true;
    FakeStream w;
    w.put(0x10000, 17);
    w.put(0x10001, 17);
    w.pos = 0;
    CR_CHECK_EQ(f(&w, 8), 0x10000u);
    CR_CHECK_EQ(w.pos, size_t{17});
    CR_CHECK(!tl_item_read.failed);
    CR_CHECK_EQ(f(&w, 8), 0u);
    CR_CHECK(tl_item_read.failed);
    CR_CHECK(w.error != 0);
}

/* V174: 1222 vector: 0x00800010 wide -> 0x00880010 then 05; retail clears bit 19. */
void test_V174_write_item_format_flags() {
    REQUIRE_EXPORT(f, WriteFieldFn, 1222);
    reset_fakes();
    ExtendedOn extendedOn;
    FakeStream s;
    f(&s, 0x00800010u, 32);
    CR_CHECK_EQ(s.pos, size_t{40});
    s.pos = 0;
    CR_CHECK_EQ(s.get(32), 0x00880010u);
    CR_CHECK_EQ(s.get(8), 5u);
    {
        CtxScope wc(tls().write, false);
        FakeStream r;
        CR_CHECK_EQ(f(&r, 0x00880010u, 32), 1);
        CR_CHECK_EQ(r.pos, size_t{32});
        r.pos = 0;
        CR_CHECK_EQ(r.get(32), 0x00800010u);
    }
    {
        CtxScope wc(tls().write, true);
        FakeStream w;
        f(&w, 0x00800010u, 32);
        CR_CHECK_EQ(w.pos, size_t{40});
    }
}

/* V175: 1225 stat terminator: 0x1FF/9 retail, 0xFFFF/16 wide or no context. */
void test_V175_write_stat_end() {
    REQUIRE_EXPORT(f, void(void*), 1225);
    reset_fakes();
    ExtendedOn extendedOn;
    FakeStream s;
    f(&s);
    CR_CHECK_EQ(s.pos, size_t{16});
    s.pos = 0;
    CR_CHECK_EQ(s.get(16), 0xFFFFu);
    CtxScope wc(tls().write, false);
    FakeStream r;
    f(&r);
    CR_CHECK_EQ(r.pos, size_t{9});
    r.pos = 0;
    CR_CHECK_EQ(r.get(9), 0x1FFu);
}

/* V176: 1235 magic affix writer: has-affix bit, retail max 0x7FF, wide 0x8000, runeword 0. */
void test_V176_write_magic_affix() {
    REQUIRE_EXPORT(f, WriteFieldFn, 1235);
    reset_fakes();
    {
        CtxScope wc(tls().write, false);
        FakeStream s;
        CR_CHECK_EQ(f(&s, 1, 1), 1);
        CR_CHECK_EQ(s.pos, size_t{1});
        CR_CHECK_EQ(f(&s, 2, 1), 0);
        CR_CHECK(s.error != 0);
        CR_CHECK(wc.ctx().failed);
        FakeStream r;
        wc.ctx().failed = false;
        f(&r, 0x7FF, 11);
        CR_CHECK_EQ(r.pos, size_t{11});
        CR_CHECK_EQ(f(&r, 0x800, 11), 0);
        CR_CHECK(wc.ctx().failed);
    }
    {
        CtxScope wc(tls().write, true);
        FakeStream w;
        f(&w, 0x8000, 11);
        CR_CHECK_EQ(w.pos, size_t{16});
        CR_CHECK(!wc.ctx().failed);
        CR_CHECK_EQ(f(&w, 0x8001, 11), 0);
        CR_CHECK(wc.ctx().failed);

        wc.ctx().failed = false;
        FakeItemData data;
        data.flags = kRunewordFlag;
        FakeUnit item;
        item.kind = kKindItem;
        item.data = &data;
        tls().writeItem = &item;
        FakeStream rw;
        rw.put(0xFFFF, 16);
        rw.pos = 0;
        f(&rw, 0x9000, 11);
        CR_CHECK_EQ(rw.pos, size_t{16});
        CR_CHECK(!wc.ctx().failed);
        rw.pos = 0;
        CR_CHECK_EQ(rw.get(16), 0xFFFFu);
        tls().writeItem = nullptr;
    }
}

/* V177: 1236 rare name writer: retail 0xFF at game width, wide (or no context) 0x10000 in 17. */
void test_V177_write_rare_name() {
    REQUIRE_EXPORT(f, WriteFieldFn, 1236);
    reset_fakes();
    ExtendedOn extendedOn;
    FakeStream n;
    f(&n, 0x10000, 8);
    CR_CHECK_EQ(n.pos, size_t{17});
    n.pos = 0;
    CR_CHECK_EQ(n.get(17), 0x10000u);
    CR_CHECK_EQ(f(&n, 0x10001, 8), 0);
    CR_CHECK(n.error != 0);
    CtxScope wc(tls().write, false);
    FakeStream r;
    f(&r, 0xFF, 8);
    CR_CHECK_EQ(r.pos, size_t{8});
    CR_CHECK_EQ(f(&r, 0x100, 8), 0);
    CR_CHECK(wc.ctx().failed);
}

/* V178: 1059/1060 stat-id capture: id 31 recorded, id 40000 not recorded but still written. */
void test_V178_stat_id_capture() {
    REQUIRE_EXPORT(item, WriteFieldFn, 1059);
    REQUIRE_EXPORT(player, WriteFieldFn, 1060);
    reset_fakes();
    FakeStream s;
    item(&s, 31, 9);
    CR_CHECK_EQ(s.pos, size_t{9});
    StatIdCapture cap;
    tls().capture = &cap;
    item(&s, 31, 9);
    item(&s, 40000, 16);
    player(&s, 12, 9);
    CR_CHECK(cap.item[31]);
    CR_CHECK(!cap.player[31]);
    CR_CHECK(cap.player[12]);
    CR_CHECK(!cap.item[12]);
    CR_CHECK_EQ(s.pos, size_t{9 + 9 + 16 + 9});
    s.pos = 18;
    CR_CHECK_EQ(s.get(16), 40000u);
    tls().capture = nullptr;
}

/* V179: 1224 through the export: stats come from 1272; retail id > 0x1FE fails. */
void test_V179_write_item_stat_list() {
    REQUIRE_EXPORT(f, void(void*, void*, void*), 1224);
    reset_fakes();
    g_isc.clear();
    isc(7, save(8, 32, 0, 8));
    isc(511, save(4));
    FakeStatList list;
    list.set(7, 0, 10 << 8);
    FakeItemData data;
    FakeUnit unit;
    unit.kind = kKindItem;
    unit.data = &data;
    StatIdCapture cap;
    tls().capture = &cap;
    {
        CtxScope wc(tls().write, false);
        FakeStream s;
        f(&unit, &s, &list);
        CR_CHECK(!wc.ctx().failed);
        CR_CHECK_EQ(s.pos, size_t{17});
        s.pos = 0;
        CR_CHECK_EQ(s.get(9), 7u);
        CR_CHECK_EQ(s.get(8), 42u);
        CR_CHECK(cap.item[7]);

        list.set(511, 0, 1);
        FakeStream b;
        f(&unit, &b, &list);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(b.error != 0);
    }
    {
        CtxScope wc(tls().write, true);
        FakeStream w;
        f(&unit, &w, &list);
        CR_CHECK(!wc.ctx().failed);
        w.pos = 0;
        CR_CHECK_EQ(w.get(16), 7u);
        CR_CHECK_EQ(w.get(8), 42u);
        CR_CHECK_EQ(w.get(16), 511u);
        FakeStream n;
        f(nullptr, &n, &list);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(n.error != 0);
    }
    tls().capture = nullptr;
}

using SerializeFn = int32_t(void*, void*, int64_t, int32_t, intptr_t, intptr_t, void*);

void body_mark_write_failed() { mark_write_failed(); }

void body_write_runeword_affix() {
    auto* f = ex<WriteFieldFn>(1235);
    FakeStream s;
    f(&s, 0x9000, 11);
    g_orig_ret = s.pos == 16 && !tls().write->failed ? 21 : -1;
}

/* V180: 1218 nested write context, failure propagation and the item hand-off to 1235. */
void test_V180_serialize_item() {
    REQUIRE_EXPORT(f, SerializeFn, 1218);
    FakeStream s;
    reset_fakes();
    ExtendedOn extendedOn;
    g_orig_ret = 40;
    CR_CHECK_EQ(f(nullptr, &s, 0, 1, 0, 0, nullptr), 40);
    CR_CHECK(g_orig_saw_write_wide);
    {
        CtxScope outer(tls().write, false);
        CR_CHECK_EQ(f(nullptr, &s, 0, 1, 0, 0, nullptr), 40);
        CR_CHECK(!g_orig_saw_write_wide);
        CR_CHECK_EQ(f(nullptr, &s, 0, 0, 0, 0, nullptr), 40);
        CR_CHECK(g_orig_saw_write_wide);
        CR_CHECK(!outer.ctx().failed);

        g_orig_ret = 0;
        CR_CHECK_EQ(f(nullptr, &s, 0, 0, 0, 0, nullptr), 0);
        CR_CHECK(outer.ctx().failed);
    }
    {
        CtxScope outer(tls().write, true);
        g_orig_ret = 40;
        g_orig_body = &body_mark_write_failed;
        CR_CHECK_EQ(f(nullptr, &s, 0, 0, 0, 0, nullptr), 0);
        CR_CHECK(!outer.ctx().failed);
        CR_CHECK_EQ(f(nullptr, &s, 0, 1, 0, 0, nullptr), 0);
        CR_CHECK(outer.ctx().failed);
        CR_CHECK(tls().write == &outer.ctx());
    }
    {
        CtxScope outer(tls().write, true);
        FakeItemData data;
        data.flags = kRunewordFlag;
        FakeUnit item;
        item.kind = kKindItem;
        item.data = &data;
        g_orig_body = &body_write_runeword_affix;
        CR_CHECK_EQ(f(&item, &s, 0, 1, 0, 0, nullptr), 21);
        CR_CHECK(tls().writeItem == nullptr);
    }
}

using DecodeFn = uint32_t(void*, const uint8_t*, int64_t, int32_t, int32_t*, uint32_t, int32_t*);

std::vector<uint8_t> item_bytes(uint32_t flags, int marker, bool jm = false) {
    std::vector<uint8_t> d;
    if (jm) d = {'J', 'M'};
    uint8_t f[4];
    wr32(f, flags);
    d.insert(d.end(), f, f + 4);
    if (marker >= 0) d.push_back(static_cast<uint8_t>(marker));
    d.resize(d.size() + 8, 0);
    return d;
}

void body_fail_item() { mark_item_failed(); }

/* V181: 1211 DecodeItem probe vectors. */
void test_V181_decode_item() {
    REQUIRE_EXPORT(f, DecodeFn, 1211);
    int32_t unit = 0;
    int32_t err = 0;
    reset_fakes();
    g_orig_ret = 27;
    auto retail = item_bytes(0x00800010u, -1);
    CR_CHECK_EQ(f(nullptr, retail.data(), 12, 1, &unit, 0x69, &err), 27u);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(!g_orig_saw_item_wide);
    CR_CHECK_EQ(err, 0);

    auto wide = item_bytes(0x00880010u, 5);
    {
        CtxScope rc(tl_read_context, true);
        CR_CHECK_EQ(f(nullptr, wide.data(), 13, 1, &unit, 0x69, &err), 27u);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK(!rc.ctx().failed);
    }
    CR_CHECK(!tl_item_read.wide);

    reset_fakes();
    g_orig_ret = 27;
    CR_CHECK_EQ(f(nullptr, wide.data(), 13, 0, &unit, 0x69, &err), 27u);
    CR_CHECK(g_orig_saw_item_wide);

    reset_fakes();
    {
        CtxScope rc(tl_read_context, false);
        unit = 1;
        err = 0;
        CR_CHECK_EQ(f(nullptr, wide.data(), 13, 1, &unit, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(unit, 0);
        CR_CHECK_EQ(g_orig_calls, 0);
    }

    reset_fakes();
    auto bad = item_bytes(0x00880010u, 4);
    {
        CtxScope rc(tl_read_context, true);
        unit = 1;
        err = 0;
        CR_CHECK_EQ(f(nullptr, bad.data(), 13, 1, &unit, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(unit, 0);
        CR_CHECK(tl_item_read.failed);
        CR_CHECK_EQ(g_orig_calls, 0);

        err = 0;
        CR_CHECK_EQ(f(nullptr, wide.data(), 13, 0, &unit, 0x60, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(g_orig_calls, 0);
    }

    reset_fakes();
    g_orig_ret = 30;
    auto jm = item_bytes(0x00800010u, -1, true);
    err = 0;
    CR_CHECK_EQ(f(nullptr, jm.data(), 14, 1, &unit, 0x60, &err), 30u);
    CR_CHECK_EQ(g_orig_version, 0x60u);

    reset_fakes();
    {
        CtxScope rc(tl_read_context, true);
        g_orig_ret = 0;
        err = 0;
        f(nullptr, wide.data(), 13, 1, &unit, 0x69, &err);
        CR_CHECK(rc.ctx().failed);
    }
    reset_fakes();
    {
        CtxScope rc(tl_read_context, false);
        g_orig_ret = 27;
        g_orig_body = &body_fail_item;
        err = 0;
        CR_CHECK_EQ(f(nullptr, retail.data(), 12, 1, &unit, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK(!tl_item_read.failed);
    }
    reset_fakes();
    tl_item_read = ItemReadState{true, false, 0x1234};
    g_orig_ret = 27;
    f(nullptr, retail.data(), 12, 1, &unit, 0x69, &err);
    CR_CHECK(tl_item_read.wide);
    CR_CHECK_EQ(tl_item_read.flags, 0x1234u);
}

using HeaderFn = int32_t(void*, const uint8_t*, int64_t, int32_t, void*, uint32_t);

/* V182: 1212 ReadItemHeader: same probe; failures give 0 and mark the read context. */
void test_V182_read_item_header() {
    REQUIRE_EXPORT(f, HeaderFn, 1212);
    reset_fakes();
    g_orig_ret = 9;
    auto retail = item_bytes(0x00800010u, -1);
    CR_CHECK_EQ(f(nullptr, retail.data(), 12, 1, nullptr, 0x69), 9);
    auto wide = item_bytes(0x00880010u, 5);
    auto bad = item_bytes(0x00880010u, 4);
    {
        CtxScope rc(tl_read_context, true);
        CR_CHECK_EQ(f(nullptr, wide.data(), 13, 1, nullptr, 0x69), 9);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK(!rc.ctx().failed);
        CR_CHECK_EQ(f(nullptr, bad.data(), 13, 1, nullptr, 0x69), 0);
        CR_CHECK(rc.ctx().failed);
    }
    reset_fakes();
    {
        CtxScope rc(tl_read_context, true);
        g_orig_ret = 9;
        g_orig_body = &body_fail_item;
        CR_CHECK_EQ(f(nullptr, retail.data(), 12, 1, nullptr, 0x69), 0);
        CR_CHECK(rc.ctx().failed);
    }
}

using ReadItemsFn = int32_t(void*, void*, void*, uint32_t, uint32_t, uint32_t, uint32_t*);
using PlaceFn = int32_t(void*, void*, void**, void**);

FakeItemData g_custom_data;
FakeUnit g_custom_item;
int32_t g_place_result = -1;

void body_place_custom() {
    void* it = &g_custom_item;
    g_place_result = ex<PlaceFn>(1044)(nullptr, nullptr, &it, nullptr);
}

/* V183: 1043 ReadItemsByVersion: acceptance, version swap, failure, page-6 veto. */
void test_V183_read_items_by_version() {
    REQUIRE_EXPORT(f, ReadItemsFn, 1043);
    uint32_t count = 99;
    reset_fakes();
    CR_CHECK_EQ(f(nullptr, nullptr, nullptr, 0x46, 0, 0, &count), 1);
    CR_CHECK_EQ(count, 0u);
    CR_CHECK_EQ(g_orig_calls, 0);
    set_extended(false);
    count = 99;
    CR_CHECK_EQ(f(nullptr, nullptr, nullptr, 0x44520005, 0, 0, &count), 1);
    CR_CHECK_EQ(count, 0u);

    set_extended(true);
    reset_fakes();
    CR_CHECK_EQ(f(nullptr, nullptr, nullptr, 0x44520005, 0, 0, &count), 0);
    CR_CHECK_EQ(g_orig_version, 0x69u);
    CR_CHECK(g_orig_saw_read_wide);
    CR_CHECK_EQ(g_page_begin_calls, 1);
    CR_CHECK_EQ(count, 3u);
    {
        CtxScope rc(tl_read_context, true);
        f(nullptr, nullptr, nullptr, 0x69, 0, 0, &count);
        CR_CHECK(g_orig_saw_read_wide);
        CR_CHECK_EQ(g_orig_version, 0x69u);
    }
    {
        CtxScope rc(tl_read_context, false);
        f(nullptr, nullptr, nullptr, 0x69, 0, 0, &count);
        CR_CHECK(!g_orig_saw_read_wide);
        f(nullptr, nullptr, nullptr, 0x60, 0, 0, &count);
        CR_CHECK_EQ(g_orig_version, 0x60u);
        CR_CHECK(!g_orig_saw_read_wide);
    }
    reset_fakes();
    g_orig_body = &body_fail_item;
    CR_CHECK_EQ(f(nullptr, nullptr, nullptr, 0x69, 0, 0, &count), 1);
    reset_fakes();
    g_page_end_ok = false;
    CR_CHECK_EQ(f(nullptr, nullptr, nullptr, 0x69, 0, 0, &count), 1);
    set_extended(false);
}

/* V184: 1044 PlaceDecodedSaveItem: forward, page-6 handled, rejected (12). */
void test_V184_place_decoded_item() {
    REQUIRE_EXPORT(f, PlaceFn, 1044);
    REQUIRE_EXPORT(items, ReadItemsFn, 1043);
    reset_fakes();
    FakeItemData data;
    data.page = 0;
    FakeUnit item;
    item.kind = kKindItem;
    item.data = &data;
    void* it = &item;
    CR_CHECK_EQ(f(nullptr, nullptr, &it, nullptr), 77);
    CR_CHECK_EQ(g_orig_calls, 1);

    g_custom_data.page = kPageCustom;
    g_custom_item.kind = kKindItem;
    g_custom_item.data = &g_custom_data;
    it = &g_custom_item;
    CR_CHECK_EQ(f(nullptr, nullptr, &it, nullptr), kResultItemRejected);
    CR_CHECK(log_has('E', "outside a guarded"));

    uint32_t count = 0;
    reset_fakes();
    g_orig_body = &body_place_custom;
    g_page_place_ret = 1;
    CR_CHECK_EQ(items(nullptr, nullptr, nullptr, 0x69, 0, 0, &count), 0);
    CR_CHECK_EQ(g_place_result, 0);
    g_page_place_ret = 2;
    items(nullptr, nullptr, nullptr, 0x69, 0, 0, &count);
    CR_CHECK_EQ(g_place_result, kResultItemRejected);
    CR_CHECK(!tls().pageScopeOpen);
}

/* ===================================================================== */
/* File, stash and stat exports (saves_files.cpp, saves_stats.cpp)        */
/* ===================================================================== */

using PreviewFn = uint32_t(void*, const uint8_t*, void*, int64_t);

std::vector<uint8_t> preview_header(uint32_t sig, uint32_t version) {
    std::vector<uint8_t> h(0x200, 0);
    wr32(h.data(), sig);
    wr32(h.data() + 4, version);
    return h;
}

/* V185: the 1219 ReadSavePreviewBytes table. */
void test_V185_read_save_preview() {
    REQUIRE_EXPORT(f, PreviewFn, 1219);
    struct Row {
        uint32_t sig, version, size;
        bool ext;
        uint32_t expect;
        bool wide;
    };
    const Row rows[] = {
        {kSaveSignature, 0x69, 3000, false, 3000, false},
        {kSaveSignature, 0x69, 3000, true, 3000, false},
        {kSaveSignature, 0x44520005, 3000, false, 0, false},
        {kSaveSignature, 0x44520005, 70000, true, 70000, true},
        {kSaveSignature, 0x69, 70000, false, 0, false},
        {kSaveSignature, 0x69, 70000, true, 0, false},
        {kSaveSignature, 0x60, 2000, false, 2000, false},
        {kSaveSignature, 0x60, 2000, true, 2000, false},
        {kSaveSignature, 0x46, 2000, false, 0, false},
        {kSaveSignature, 0x46, 2000, true, 0, false},
        {0x12345678, 0x69, 8, false, 0, false},
        {0x12345678, 0x69, 3000, true, 0, false},
    };
    for (const Row& r : rows) {
        set_extended(r.ext);
        reset_file_fakes();
        auto h = preview_header(r.sig, r.version);
        g_orig_ret = static_cast<int32_t>(r.size);
        CtxScope rc(tl_read_context, !r.wide);
        CR_CHECK_EQ(f(nullptr, h.data(), nullptr, 0), r.expect);
        if (r.expect) CR_CHECK_EQ(rc.ctx().wide, r.wide);
    }
    auto bad = preview_header(0x12345678, 0x46);
    g_orig_ret = 7;
    CR_CHECK_EQ(f(nullptr, bad.data(), nullptr, 0), 7u);
    g_orig_ret = 3000;
    CR_CHECK_EQ(f(nullptr, bad.data(), nullptr, 1), 3000u);
    set_extended(false);
}

using ProcessFn = int32_t(void*, void*, const uint8_t*, uint32_t, void**, void*, uint32_t, uint32_t, uint32_t);

void body_fail_read() { mark_read_failed(); }

/* V186: 1215 ProcessSaveFile vectors. */
void test_V186_process_save_file() {
    REQUIRE_EXPORT(f, ProcessFn, 1215);
    void* out = reinterpret_cast<void*>(1);
    auto retail = d2s_header(0x69, "Rogue", 10);
    auto ext = d2s_header(0x44520005, "Rogue", 10);
    auto v60 = d2s_header(0x60, "Rogue", 10);

    set_extended(false);
    reset_file_fakes();
    g_orig_ret = 0;
    CR_CHECK_EQ(f(nullptr, nullptr, retail.data(), 403, &out, nullptr, 0, 0, 0x69), 0);
    CR_CHECK_EQ(g_orig_version, 0x69u);
    CR_CHECK(!g_orig_saw_read_wide);
    g_orig_ret = 4;
    CR_CHECK_EQ(f(nullptr, nullptr, retail.data(), 403, &out, nullptr, 0, 0, 0x69), 4);

    reset_file_fakes();
    out = reinterpret_cast<void*>(1);
    CR_CHECK_EQ(f(nullptr, nullptr, ext.data(), 403, &out, nullptr, 0, 0, 0x44520005), kResultBadSave);
    CR_CHECK(out == nullptr);
    CR_CHECK(log_has('E', "Character save rejected: its save format is unsupported or disabled"));
    CR_CHECK_EQ(g_orig_calls, 0);

    reset_file_fakes();
    CR_CHECK_EQ(f(nullptr, nullptr, v60.data(), 403, &out, nullptr, 0, 0, 0x69), kResultBadSave);
    CR_CHECK_EQ(g_orig_calls, 0);

    std::vector<uint8_t> huge(70000, 0);
    std::memcpy(huge.data(), retail.data(), 16);
    wr32(huge.data() + 8, 70000);
    CR_CHECK_EQ(f(nullptr, nullptr, huge.data(), 70000, &out, nullptr, 0, 0, 0x69), kResultBadSave);

    reset_file_fakes();
    out = reinterpret_cast<void*>(1);
    CR_CHECK_EQ(f(nullptr, nullptr, retail.data(), 7, &out, nullptr, 0, 0, 0x69), kResultBadSave);
    CR_CHECK(out == reinterpret_cast<void*>(1));
    CR_CHECK(g_log.empty());

    reset_file_fakes();
    const uint8_t two[2] = {1, 2};
    FakeSaveStream streams[2] = {{retail.data(), 403, 0}, {two, 2, 0}};
    FakeClient client;
    client.streams = streams;
    client.count = 2;
    CR_CHECK_EQ(f(nullptr, &client, retail.data(), 403, &out, nullptr, 0, 0, 0x69), kResultBadSave);
    CR_CHECK(out == nullptr);
    CR_CHECK(log_has('E', "Shared stash rejected: a page is damaged"));
    CR_CHECK_EQ(g_orig_calls, 0);

    set_extended(true);
    reset_file_fakes();
    CR_CHECK_EQ(f(nullptr, nullptr, ext.data(), 403, &out, nullptr, 0, 0, 0x44520005), 0);
    CR_CHECK_EQ(g_orig_version, 0x69u);
    CR_CHECK(g_orig_saw_read_wide);

    reset_file_fakes();
    auto page = stash_page(0x44520005, 0x44, 0);
    FakeSaveStream good[2] = {{ext.data(), 403, 0}, {page.data(), 0x44, 0}};
    client.streams = good;
    g_orig_body = &body_fail_read;
    CR_CHECK_EQ(f(nullptr, &client, ext.data(), 403, &out, nullptr, 0, 0, 0x44520005), kResultBadSave);
    CR_CHECK(out == nullptr);
    CR_CHECK_EQ(g_room_remove_calls, 1);
    CR_CHECK_EQ(g_free_unit_calls, 1);
    CR_CHECK_EQ(g_reset_client_calls, 1);
    CR_CHECK(log_has('E', "an extended item record is damaged or unsupported"));
    {
        CtxScope outer(tl_read_context, false);
        f(nullptr, nullptr, ext.data(), 403, &out, nullptr, 0, 0, 0x44520005);
        CR_CHECK(outer.ctx().failed);
    }
    set_extended(false);
}

/* The 68-byte empty stash tab of TV5: header, then "JM" with count 0. */
std::vector<uint8_t> empty_tab(uint32_t version, uint8_t kind) {
    auto p = stash_page(version, 68, kind);
    wr16(p.data() + 0x12, 0);
    p[64] = 'J';
    p[65] = 'M';
    return p;
}

using StashFn = int32_t(void*, void*, void*);
using SectionFn = int32_t(void*, void*, uint8_t*);
using AdvSectionFn = int32_t(void*, void*, uint8_t*, intptr_t);

int32_t run_stash(StashFn* f, const std::vector<std::vector<uint8_t>>& pages) {
    std::vector<FakeSaveStream> s;
    auto ch = d2s_header(0x69, "Rogue", 1);
    s.push_back({ch.data(), 403, 0});
    for (const auto& p : pages) s.push_back({p.data(), static_cast<uint32_t>(p.size()), 0});
    FakeClient c;
    c.streams = s.data();
    c.count = static_cast<int32_t>(s.size());
    static FakeUnit player;
    return f(nullptr, &c, &player);
}

/* V187: 1214 ReadSharedStashStreams, with the TV5 and TV6 stash layouts. */
void test_V187_read_shared_stash() {
    REQUIRE_EXPORT(f, StashFn, 1214);
    set_extended(false);
    reset_file_fakes();
    g_orig_ret = 0;
    CR_CHECK_EQ(f(nullptr, nullptr, nullptr), kResultStashFailed);
    CR_CHECK_EQ(g_orig_calls, 0);
    g_read_stash_player = nullptr;
    CR_CHECK_EQ(run_stash(f, {empty_tab(0x69, 0), empty_tab(0x69, 0)}), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_read_stash_player != nullptr);  // the player argument reaches the game
    CR_CHECK(!g_orig_saw_read_wide);
    CR_CHECK_EQ(run_stash(f, {empty_tab(0x69, 0), {1, 2}}), kResultStashFailed);
    FakeClient broken;
    broken.count = 2;
    CR_CHECK_EQ(f(nullptr, &broken, nullptr), kResultStashFailed);
    g_orig_body = &body_fail_read;
    CR_CHECK_EQ(run_stash(f, {empty_tab(0x69, 0)}), kResultStashFailed);
    g_orig_body = nullptr;

    const uint8_t tv5[68] = {0x55, 0xAA, 0x55, 0xAA, 0x02, 0, 0, 0, 0x05, 0x00, 0x52, 0x44, 0, 0, 0, 0,
                             0x44, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                             0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                             0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                             0x4A, 0x4D, 0, 0};
    auto page = empty_tab(0x44520005, 0);
    CR_CHECK(std::memcmp(page.data(), tv5, sizeof(tv5)) == 0);
    std::vector<std::vector<uint8_t>> classic(5, std::vector<uint8_t>(tv5, tv5 + 68));
    size_t total = 0;
    for (const auto& p : classic) total += p.size();
    CR_CHECK_EQ(total, size_t{340});
    CR_CHECK_EQ(run_stash(f, classic), kResultStashFailed);
    set_extended(true);
    reset_file_fakes();
    CR_CHECK_EQ(run_stash(f, classic), 0);
    CR_CHECK_EQ(g_orig_calls, 1);

    std::vector<std::vector<uint8_t>> rotw(7, empty_tab(0x44520005, 0));
    rotw.push_back(empty_tab(0x44520005, 1));
    auto chron = stash_page(0x44520005, 148, 2);
    const uint8_t head[] = {0xC0, 0xED, 0xEA, 0xC0, 0x01, 0x00};
    std::memcpy(chron.data() + 64, head, sizeof(head));
    rotw.push_back(chron);
    total = 0;
    for (const auto& p : rotw) total += p.size();
    CR_CHECK_EQ(total, size_t{692});
    CR_CHECK_EQ(run_stash(f, rotw), 0);

    std::vector<std::vector<uint8_t>> mixed = {empty_tab(0x69, 0), empty_tab(0x44520005, 0),
                                               empty_tab(0x69, 1)};
    CR_CHECK_EQ(run_stash(f, mixed), 0);
    set_extended(false);
    reset_file_fakes();
    CR_CHECK_EQ(run_stash(f, mixed), kResultStashFailed);
    CR_CHECK_EQ(run_stash(f, {empty_tab(0x69, 1)}), 0);

    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    for (bool ext : {false, true}) {
        set_extended(ext);
        for (uint8_t kind : {uint8_t{0}, uint8_t{1}}) {
            reset_file_fakes();
            std::vector<uint8_t> written(68, 0xEE);
            g_section_page = written.data();
            g_section_kind = kind;
            g_section_gold = kind == 0 ? 123456u : 0u;
            g_orig_ret = 68;
            CR_CHECK_EQ(adv(nullptr, nullptr, written.data(), 0), 68);
            CR_CHECK_EQ(rd32(written.data() + 8), ext ? kExtendedVersion : kRetailVersion);
            CR_CHECK_EQ(rd32(written.data() + 0x0C), g_section_gold);
            CR_CHECK_EQ(written[0x14], kind);
            g_orig_ret = 0;
            CR_CHECK_EQ(run_stash(f, {written}), 0);
            wr32(written.data() + 0x0C, 0x80000000u);
            CR_CHECK_EQ(run_stash(f, {written}), kResultStashFailed);
        }
    }
    g_section_page = nullptr;
    set_extended(false);
}

using WriteSaveFn = int32_t(void*, void*, uint8_t*, int32_t*, int32_t, uint32_t);
using FinishFn = void(void*);

FakeStatList g_player_stats;
FakePlayerData g_player_data;
FakeUnit g_player;

void make_player(int32_t level) {
    g_player_stats.entries.clear();
    g_player_stats.set(kStatLevel, 0, level);
    std::memset(g_player_data.name, 0, sizeof(g_player_data.name));
    std::strcpy(g_player_data.name, "Rogue");
    g_player.kind = kKindPlayer;
    g_player.data = &g_player_data;
    g_player.statList = &g_player_stats;
}

FakeStream g_body_stream;
void body_item_stat_600() {
    g_isc[600] = save(5);
    FakeStatList list;
    list.set(600, 0, 1);
    FakeItemData data;
    FakeUnit item;
    item.kind = kKindItem;
    item.data = &data;
    g_body_stream = FakeStream{};
    ex<void(void*, void*, void*)>(1224)(&item, &g_body_stream, &list);
}
void body_capture_31() {
    FakeStream s;
    ex<WriteFieldFn>(1059)(&s, 31, 9);
    ex<WriteFieldFn>(1060)(&s, 12, 9);
}

/* V188: 1058 save assembly: capacity, level saturation (TV7), failure and the 1221 batch (TV8). */
void test_V188_write_player_save() {
    REQUIRE_EXPORT(f, WriteSaveFn, 1058);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    int client = 0;
    std::vector<uint8_t> buf(0x200, 0);
    int32_t n = 0;

    set_extended(false);
    reset_file_fakes();
    make_player(99);
    g_save_image = d2s_header(0x69, "Rogue", 99);
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 100000, 0), 0);
    CR_CHECK_EQ(n, 403);
    CR_CHECK_EQ(g_orig_cap, 0xFFFF);
    CR_CHECK(!g_orig_saw_write_wide);
    CR_CHECK(std::memcmp(buf.data(), g_save_image.data(), 403) == 0);
    CR_CHECK(tls().capture == nullptr);
    finish(&client);
    CR_CHECK_EQ(g_commit_calls, 1);
    CR_CHECK_EQ(g_abort_calls, 0);
    CR_CHECK(g_batch_client == &client);

    reset_file_fakes();
    make_player(300);
    g_save_image = d2s_header(0x69, "Rogue", 300 & 0xFF);
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 0x800, 0), 0);
    CR_CHECK_EQ(g_orig_cap, 0x800);
    CR_CHECK_EQ(buf[kD2sLevelOffset], 0xFF);
    CR_CHECK_EQ(rd32(buf.data() + 0x0C), reference_checksum(std::vector<uint8_t>(buf.begin(), buf.begin() + 403)));
    CR_CHECK(d2s_header_well_formed(buf.data(), 403));

    reset_file_fakes();
    g_save_image = d2s_header(0x69, "Rogue", 44);
    g_save_image[0x150] ^= 0xFF;
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 0x800, 0), 0);
    CR_CHECK_EQ(buf[kD2sLevelOffset], 44);
    CR_CHECK(log_has('W', "Unable to saturate the character save's front-end level byte."));

    reset_file_fakes();
    make_player(10);
    g_save_image = d2s_header(0x69, "Rogue", 10);
    g_orig_body = &body_item_stat_600;
    n = 5;
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 0x800, 0), 1);
    CR_CHECK_EQ(n, 0);
    CR_CHECK(log_has('E', "Character save failed before the disk write: character=\"Rogue\" mod=\"TestMod\" "
                          "format=retail native-result=0 encoding-error=yes"));
    CR_CHECK(tls().characterFailed);
    g_batch_client = nullptr;
    finish(&client);
    CR_CHECK_EQ(g_abort_calls, 1);
    CR_CHECK_EQ(g_commit_calls, 0);
    CR_CHECK(g_batch_client == &client);
    CR_CHECK(log_has('E', "Save batch cancelled. Existing files were not replaced."));

    reset_file_fakes();
    g_save_image = d2s_header(0x69, "Rogue", 10);
    g_orig_ret = 6;
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 0x800, 0), 6);
    CR_CHECK(log_has('E', "native-result=6"));
    g_orig_ret = 0;
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), nullptr, 0x800, 0), 1);
    g_save_image.clear();
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 0x800, 0), 1);

    set_extended(true);
    reset_file_fakes();
    g_save_image = d2s_header(0x44520005, "Rogue", 10);
    g_orig_body = &body_item_stat_600;
    tls().characterFailed = true;
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 2000000, 0), 0);
    CR_CHECK_EQ(g_orig_cap, 0x100000);
    CR_CHECK(g_orig_saw_write_wide);
    CR_CHECK(!tls().characterFailed);
    CR_CHECK_EQ(g_body_stream.bytes[0], 0x58);
    CR_CHECK_EQ(g_body_stream.bytes[1], 0x02);
    finish(&client);
    CR_CHECK_EQ(g_commit_calls, 1);

    reset_file_fakes();
    g_save_image = d2s_header(0x44520005, "Rogue", 10);
    g_devlog = true;
    g_orig_body = &body_capture_31;
    CR_CHECK_EQ(f(nullptr, &g_player, buf.data(), &n, 0x800, 0), 0);
    CR_CHECK(log_has('I', "Character save environment: name=\"Rogue\" size=403"));
    CR_CHECK(log_has('I', "item stat ids: 31"));
    CR_CHECK(log_has('I', "player stat ids: 12"));
    set_extended(false);
}

using IntroFn = int32_t(void*, void*, void*, uint8_t**, uint8_t*);
using StashListFn = int32_t(void*, void*, uint8_t*, uint32_t, int32_t, intptr_t);

/* V189: 1213 header version, 1216/1217 page versions and failures, 1220. */
void test_V189_write_versions_and_sections() {
    REQUIRE_EXPORT(intro, IntroFn, 1213);
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(exp, SectionFn, 1217);
    REQUIRE_EXPORT(list, StashListFn, 1220);
    reset_file_fakes();
    ExtendedOn extendedOn;
    uint8_t hdr[16] = {};
    uint8_t* cur = hdr;
    g_orig_ret = 0;
    intro(nullptr, nullptr, nullptr, &cur, hdr + sizeof(hdr));
    CR_CHECK_EQ(rd32(hdr + 4), kExtendedVersion);
    {
        CtxScope wc(tls().write, false);
        intro(nullptr, nullptr, nullptr, &cur, hdr + sizeof(hdr));
        CR_CHECK_EQ(rd32(hdr + 4), kRetailVersion);
    }
    wr32(hdr + 4, 0x1234);
    g_orig_ret = 1;
    intro(nullptr, nullptr, nullptr, &cur, hdr + sizeof(hdr));
    CR_CHECK_EQ(rd32(hdr + 4), 0x1234u);

    for (bool ext : {false, true}) {
        set_extended(ext);
        for (bool isAdv : {true, false}) {
            reset_file_fakes();
            auto page = stash_page(0, 68, 0);
            g_orig_ret = 68;
            CR_CHECK_EQ(isAdv ? adv(nullptr, &g_player, page.data(), 0) : exp(nullptr, &g_player, page.data()),
                        68);
            CR_CHECK_EQ(rd32(page.data() + 8), ext ? kExtendedVersion : kRetailVersion);
            CR_CHECK_EQ(g_orig_saw_write_wide, ext);
            CR_CHECK(!tls().stashFailed);
        }
    }
    set_extended(false);
    reset_file_fakes();
    make_player(1);
    auto page = stash_page(0, 68, 1);
    g_orig_ret = 0;
    CR_CHECK_EQ(adv(nullptr, &g_player, page.data(), 0), 0);
    CR_CHECK_EQ(rd32(page.data() + 8), 0u);
    CR_CHECK(tls().stashFailed);
    CR_CHECK(log_has('E', "Shared stash save failed: section=advanced stash character=\"Rogue\" format=retail "
                          "native-result=0 encoding-error=no"));
    reset_file_fakes();
    g_orig_ret = 68;
    g_orig_body = &body_mark_write_failed;
    CR_CHECK_EQ(exp(nullptr, &g_player, page.data()), 0);
    CR_CHECK(tls().stashFailed);
    CR_CHECK(log_has('E', "section=expansion player data"));
    CR_CHECK(log_has('E', "encoding-error=yes"));

    reset_file_fakes();
    CtxScope wc(tls().write, true);
    g_orig_ret = 5;
    CR_CHECK_EQ(list(nullptr, nullptr, nullptr, 0, 0, 0), 5);
    CR_CHECK(!wc.ctx().failed);
    g_orig_ret = -1;
    CR_CHECK_EQ(list(nullptr, nullptr, nullptr, 0, 0, 0), 0);
    CR_CHECK(wc.ctx().failed);
}

using WriteStatsFn = int32_t(void*, void*, uint8_t**, uint8_t*);
using ReadStatsFn = int32_t(void*, void*, const uint8_t**, const uint8_t*);

std::vector<uint8_t> write_stats_export(WriteStatsFn* f, FakeUnit* unit, int32_t* rc) {
    std::vector<uint8_t> out(64, 0xEE);
    uint8_t* cur = out.data();
    *rc = f(nullptr, unit, &cur, out.data() + out.size());
    out.resize(static_cast<size_t>(cur - out.data()));
    return out;
}

/* V190: 1227/1228 through the exports: saturation, TV2 retail and extended, round trips. */
void test_V190_player_stats_exports() {
    REQUIRE_EXPORT(wr, WriteStatsFn, 1227);
    REQUIRE_EXPORT(rd, ReadStatsFn, 1228);
    reset_file_fakes();
    g_isc.clear();
    isc(0, csv(10));
    isc(4, csv(11));
    isc(7, csv(21));
    isc(9, csv(8, 0, true));
    isc(20, csv(7, 4));
    isc(511, csv(8));
    FakeStatList stats;
    FakeUnit unit;
    unit.statList = &stats;
    int32_t rc = -1;

    CtxScope wc(tls().write, false);
    stats.set(4, 0, 2327);
    auto b = write_stats_export(wr, &unit, &rc);
    CR_CHECK_EQ(rc, 0);
    CR_CHECK_EQ(b.size(), size_t{6});
    BitSpan s1(static_cast<const uint8_t*>(b.data() + 2), b.size() - 2);
    s1.get(9);
    CR_CHECK_EQ(s1.get(11), 2047u);
    stats.entries.clear();
    stats.set(9, 0, -5);
    b = write_stats_export(wr, &unit, &rc);
    BitSpan s2(static_cast<const uint8_t*>(b.data() + 2), b.size() - 2);
    s2.get(9);
    CR_CHECK_EQ(s2.get(8), 0xFBu);

    stats.entries.clear();
    stats.set(0, 0, 30);
    StatIdCapture cap;
    tls().capture = &cap;
    b = write_stats_export(wr, &unit, &rc);
    CR_CHECK((b == std::vector<uint8_t>{0x67, 0x66, 0x00, 0x3C, 0xF8, 0x0F}));
    CR_CHECK(cap.player[0]);
    tls().capture = nullptr;
    {
        CtxScope wide(tls().write, true);
        b = write_stats_export(wr, &unit, &rc);
        CR_CHECK_EQ(rc, 0);
        CR_CHECK((b == std::vector<uint8_t>{0x67, 0x66, 0x00, 0x00, 0x1E, 0xFC, 0xFF, 0x03}));
    }

    uint8_t tiny[1];
    uint8_t* cur = tiny;
    CR_CHECK_EQ(wr(nullptr, &unit, &cur, tiny + 1), 1);
    CR_CHECK(cur == tiny);
    CR_CHECK(wc.ctx().failed);
    wc.ctx().failed = false;
    stats.set(511, 0, 1);
    b = write_stats_export(wr, &unit, &rc);
    CR_CHECK_EQ(rc, 1);
    CR_CHECK(b.empty());
    CR_CHECK(wc.ctx().failed);
    wc.ctx().failed = false;

    const uint8_t tv2r[] = {0x67, 0x66, 0x00, 0x3C, 0xF8, 0x0F, 0xAB};
    const uint8_t tv2e[] = {0x67, 0x66, 0x00, 0x00, 0x1E, 0xFC, 0xFF, 0x03};
    FakeStatList got;
    FakeUnit target;
    target.statList = &got;
    int32_t v = 0;
    {
        CtxScope rcx(tl_read_context, false);
        const uint8_t* c = tv2r;
        CR_CHECK_EQ(rd(nullptr, &target, &c, tv2r + sizeof(tv2r)), 0);
        CR_CHECK(c == tv2r + 6);
        CR_CHECK(got.get(0, 0, &v) && v == 30);
    }
    got.entries.clear();
    {
        CtxScope rcx(tl_read_context, true);
        const uint8_t* c = tv2e;
        CR_CHECK_EQ(rd(nullptr, &target, &c, tv2e + sizeof(tv2e)), 0);
        CR_CHECK(c == tv2e + 8);
        CR_CHECK(got.get(0, 0, &v) && v == 30);
    }

    got.entries.clear();
    {
        CtxScope rcx(tl_read_context, false);
        FakeStream bad;
        bad.put(0, 9);
        bad.put(30, 10);
        bad.put(77, 9);
        bad.put(0, 16);
        std::vector<uint8_t> bb{'g', 'f'};
        bb.insert(bb.end(), bad.bytes, bad.bytes + 8);
        const uint8_t* c = bb.data();
        CR_CHECK_EQ(rd(nullptr, &target, &c, bb.data() + bb.size()), kResultStatsFailed);
        CR_CHECK(c == bb.data());
        CR_CHECK(got.entries.empty());
        CR_CHECK(tl_item_read.failed);
        CR_CHECK(rcx.ctx().failed);
        tl_item_read.failed = false;
        c = tv2r;
        CR_CHECK_EQ(rd(nullptr, &target, &c, tv2r + 1), kResultStatsFailed);
    }

    for (bool wide : {false, true}) {
        stats.entries.clear();
        stats.set(0, 0, 30);
        stats.set(7, 0, 1500000);
        stats.set(20, 3, 100);
        stats.set(9, 0, -77);
        std::vector<uint8_t> bytes;
        {
            CtxScope w(tls().write, wide);
            bytes = write_stats_export(wr, &unit, &rc);
            CR_CHECK_EQ(rc, 0);
        }
        got.entries.clear();
        CtxScope r(tl_read_context, wide);
        const uint8_t* c = bytes.data();
        CR_CHECK_EQ(rd(nullptr, &target, &c, bytes.data() + bytes.size()), 0);
        CR_CHECK(c == bytes.data() + bytes.size());
        CR_CHECK_EQ(got.entries.size(), stats.entries.size());
        for (const WideEntryT& e : stats.entries) {
            CR_CHECK(got.get(static_cast<uint32_t>(e.key >> 32), static_cast<uint32_t>(e.key), &v));
            CR_CHECK_EQ(v, e.value);
        }
    }
    g_isc.clear();
}

/* V191: 1230/1231 pet stats: raw 32-bit values, 16-bit ids and 32-bit parameters when wide. */
void test_V191_pet_stats_exports() {
    REQUIRE_EXPORT(wr, void(void*, void*), 1230);
    REQUIRE_EXPORT(rd, ReadStatsFn, 1231);
    reset_file_fakes();
    g_isc.clear();
    isc(4, csv(11));
    isc(20, csv(7, 4));
    FakeStatList stats;
    stats.set(4, 0, 70000);
    stats.set(20, 3, -3);
    FakeUnit unit;
    unit.statList = &stats;
    for (bool wide : {false, true}) {
        FakeStream s;
        {
            CtxScope w(tls().write, wide);
            wr(&unit, &s);
            CR_CHECK(!w.ctx().failed);
        }
        uint32_t idBits = wide ? 16 : 9;
        CR_CHECK_EQ(s.pos, size_t{idBits + 32 + idBits + (wide ? 32u : 4u) + 32 + idBits});
        s.pos = 0;
        CR_CHECK_EQ(s.get(idBits), 4u);
        CR_CHECK_EQ(s.get(32), 70000u);
        CR_CHECK_EQ(s.get(idBits), 20u);
        CR_CHECK_EQ(s.get(wide ? 32 : 4), 3u);
        CR_CHECK_EQ(s.get(32), static_cast<uint32_t>(-3));
        CR_CHECK_EQ(s.get(idBits), wide ? 0xFFFFu : 0x1FFu);

        std::vector<uint8_t> b{'g', 'f'};
        b.insert(b.end(), s.bytes, s.bytes + 32);
        FakeStatList got;
        FakeUnit target;
        target.statList = &got;
        CtxScope r(tl_read_context, wide);
        const uint8_t* c = b.data();
        CR_CHECK_EQ(rd(nullptr, &target, &c, b.data() + b.size()), 0);
        int32_t v = 0;
        CR_CHECK(got.get(4, 0, &v) && v == 70000);
        CR_CHECK(got.get(20, 3, &v) && v == -3);
    }
    CtxScope w(tls().write, false);
    FakeStream s;
    wr(nullptr, &s);
    CR_CHECK(s.error != 0);
    CR_CHECK(w.ctx().failed);
    g_isc.clear();
}

using WriteBlockFn = int32_t(const void*, uint8_t**, uint8_t*);
using ReadBlockFn = void*(void*, const uint8_t**, const uint8_t*);

/* V192: 1104/1105 Chronicle exports: the 30-byte vector, read back, invalid input, logs. */
void test_V192_chronicle_exports() {
    REQUIRE_EXPORT(wr, WriteBlockFn, 1104);
    REQUIRE_EXPORT(rd, ReadBlockFn, 1105);
    reset_file_fakes();
    g_pool_used = 0;
    FakeChronicleNode set4;
    set4.category = kChronicleSets;
    set4.id = 4;
    set4.value = 0x6A000000u;
    FakeChronicleNode* bucket[2] = {nullptr, &set4};
    FakeChronicleSets sets;
    sets.sets.buckets = bucket;
    sets.sets.bucketCount = 2;

    uint8_t out[64];
    std::memset(out, 0xEE, sizeof(out));
    uint8_t* cur = out;
    CR_CHECK_EQ(wr(&sets, &cur, out + sizeof(out)), 1);
    CR_CHECK(cur == out + 30);
    const uint8_t expect[30] = {0xC0, 0xED, 0xEA, 0xC0, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00,
                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                0x04, 0x00, 0x00, 0x00, 0x5D, 0x6A, 0x00, 0x00, 0x00, 0x6A};
    CR_CHECK(std::memcmp(out, expect, sizeof(expect)) == 0);
    CR_CHECK(g_log.empty());

    FakeChronicleList list;
    const uint8_t* rc = out;
    CR_CHECK(rd(&list, &rc, out + 30) == &list);
    CR_CHECK(rc == out + 30);
    CR_CHECK_EQ(list.valid, 1);
    CR_CHECK_EQ(list.count, 1u);
    if (list.entries && list.count == 1) {
        auto* e = static_cast<ChronicleEntryT*>(list.entries);
        CR_CHECK_EQ(e->id, 4u);
        CR_CHECK_EQ(e->category, 0);
        CR_CHECK_EQ(e->tag, kChronicleZeroTag);
        CR_CHECK_EQ(e->value, 0x6A000000u);
    }

    uint8_t small[19];
    cur = small;
    CR_CHECK_EQ(wr(&sets, &cur, small + sizeof(small)), 0);
    CR_CHECK(cur == small);
    CR_CHECK_EQ(wr(nullptr, &cur, small + sizeof(small)), 0);
    cur = small + 1;
    CR_CHECK_EQ(wr(&sets, &cur, small), 0);

    FakeChronicleNode bad;
    bad.category = kChronicleSets;
    bad.id = 10;
    set4.next = &bad;
    FakeChronicleNode rw1;
    rw1.category = kChronicleRunewords;
    rw1.id = 3;
    FakeChronicleNode rw2 = rw1;
    rw2.id = 7;
    rw1.next = &rw2;
    FakeChronicleNode* rwBucket[1] = {&rw1};
    sets.runewords.buckets = rwBucket;
    sets.runewords.bucketCount = 1;
    cur = out;
    CR_CHECK_EQ(wr(&sets, &cur, out + 40), 1);
    CR_CHECK(cur == out + 40);
    CR_CHECK(log_has('W', "Chronicle save skipped an invalid discovery entry."));
    CR_CHECK(log_has('W', "Chronicle save reached the existing-format capacity; excess discoveries were not written."));

    FakeChronicleList none;
    none.valid = 1;
    uint8_t junk[30];
    std::memcpy(junk, expect, sizeof(junk));
    junk[0] = 0;
    rc = junk;
    CR_CHECK(rd(&none, &rc, junk + 30) == &none);
    CR_CHECK_EQ(none.valid, 0);
    CR_CHECK(none.entries == nullptr);
    CR_CHECK(rc == junk);
    CR_CHECK(rd(nullptr, &rc, junk + 30) == nullptr);
    rc = expect;
    CR_CHECK(rd(&none, &rc, expect + 29) == &none);
    CR_CHECK_EQ(none.valid, 0);
    g_tables_bound = false;
    rc = expect;
    rd(&none, &rc, expect + 30);
    CR_CHECK_EQ(none.valid, 0);
    g_tables_bound = true;
}

/* V193: 1125 gold limit vectors. */
void test_V193_gold_limit() {
    REQUIRE_EXPORT(f, int32_t(), 1125);
    const std::pair<uint32_t, int32_t> rows[] = {
        {0, 0}, {3, 7500000}, {5, 12500000}, {858, 2145000000}, {859, 2147483647}, {1000, 2147483647}};
    for (const auto& [n, expect] : rows) {
        g_tab_count = n;
        CR_CHECK_EQ(f(), expect);
    }
    g_tab_count = 0;
}

using FindCachedFn = void*(void*, const char*, intptr_t);

/* V194: 1141 cached save lookup: original first, then name match, never a single-entry fallback. */
void test_V194_find_cached_save() {
    REQUIRE_EXPORT(f, FindCachedFn, 1141);
    reset_file_fakes();
    FakeCacheEntry other;
    other.path = "C:\\Saves\\Other.d2s";
    FakeCacheEntry foo;
    foo.path = "C:/Saves/foo.d2s";
    FakeCacheEntry* one[1] = {&other};
    FakeCache cache;
    cache.entries = one;
    cache.count = 1;

    FakeCacheEntry hit;
    g_cache_hit = &hit;
    CR_CHECK(f(&cache, "Foo.d2s", 0) == &hit);
    g_cache_hit = nullptr;
    CR_CHECK(f(&cache, "Foo.d2s", 0) == nullptr);
    CR_CHECK(f(&cache, "Foo.D2S", 0) == nullptr);

    FakeCacheEntry* two[2] = {&other, &foo};
    cache.entries = two;
    cache.count = 2;
    CR_CHECK(f(&cache, "Foo.D2S", 0) == &foo);
    CR_CHECK(f(&cache, "FOO", 0) == &foo);
    CR_CHECK(f(&cache, "other.d2s", 0) == &other);
    CR_CHECK(f(&cache, "Fo.d2s", 0) == nullptr);

    /* Two saves under one basename: no guess. A non-.d2s entry is not a candidate. */
    FakeCacheEntry twin;
    twin.path = "C:/Backup/FOO.d2s";
    FakeCacheEntry bare;
    bare.path = "C:/Saves/foo";
    FakeCacheEntry* three[3] = {&other, &foo, &twin};
    cache.entries = three;
    cache.count = 3;
    CR_CHECK(f(&cache, "Foo.d2s", 0) == nullptr);
    CR_CHECK(f(&cache, "Foo", 0) == nullptr);
    CR_CHECK(f(&cache, "other.d2s", 0) == &other);
    three[2] = &bare;
    CR_CHECK(f(&cache, "Foo.d2s", 0) == &foo);

    g_orig_calls = 0;
    CR_CHECK(f(&cache, "", 0) == nullptr);
    CR_CHECK(f(&cache, nullptr, 0) == nullptr);
    CR_CHECK(f(nullptr, "Foo.d2s", 0) == nullptr);
    CR_CHECK_EQ(g_orig_calls, 0);
}

using SummaryFn = uint8_t(void*, void*, void*, void*, void*);

uint32_t g_summary_version = 0x69;

/* The game's summary reader checks the header through 1219, as inside 1063. */
void body_preview_header() {
    auto header = d2s_header(g_summary_version, "Rogue", 0);
    int32_t result = g_orig_ret;
    g_orig_ret = static_cast<int32_t>(header.size());
    ex<PreviewFn>(1219)(nullptr, header.data(), nullptr, 0);
    g_orig_ret = result;
}

/* V195: 1063 return and level fix-up, 1142 China folder name, 1360 forward returning 0. */
void test_V195_summary_dir_delete() {
    REQUIRE_EXPORT(summary, SummaryFn, 1063);
    REQUIRE_EXPORT(dir, void(const char*), 1142);
    REQUIRE_EXPORT(del, int32_t(const char*), 1360);
    reset_file_fakes();
    FakeSummary s;
    g_orig_ret = 1;
    g_orig_body = &body_preview_header;
    set_extended(true);
    for (uint32_t v : {0x69u, kExtendedVersion, 0x68u, 0x60u, 0x47u}) {
        g_summary_version = v;
        s.level = 0;
        CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 1);
        CR_CHECK_EQ(s.level, v == 0x69u || v == kExtendedVersion ? 255 : 0);
    }
    set_extended(false);
    g_summary_version = 0x69;
    g_orig_body = nullptr;
    s.level = 50;
    CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 1);
    CR_CHECK_EQ(s.level, 50);
    CR_CHECK(!g_orig_saw_read_wide);
    CR_CHECK_EQ(summary(nullptr, nullptr, nullptr, nullptr, nullptr), 1);
    g_orig_ret = 0;
    s.level = 0;
    CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 0);
    CR_CHECK_EQ(s.level, 0);
    g_orig_ret = 1;
    g_orig_body = &body_fail_read;
    {
        CtxScope outer(tl_read_context, true);
        CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 0);
        CR_CHECK(outer.ctx().failed);
        CR_CHECK(outer.ctx().wide);
    }

    reset_file_fakes();
    dir("Diablo II Resurrected");
    CR_CHECK_EQ(g_orig_name, std::string("Diablo II Resurrected"));
    g_china = true;
    set_extended(false);
    dir("Diablo II Resurrected");
    CR_CHECK_EQ(g_orig_name, std::string("Diablo II Resurrected (CN)"));
    g_china = false;
    CR_CHECK_EQ(g_orig_calls, 2);

    reset_file_fakes();
    g_orig_ret = 5;
    CR_CHECK_EQ(del("C:/Saves/Rogue.d2s"), 0);
    CR_CHECK_EQ(g_orig_name, std::string("C:/Saves/Rogue.d2s"));
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_log.empty());
}

using AppendFn = uint64_t(uint32_t, const uint8_t*, int64_t, bool);

/* V196: 1343 save upload size rules. */
void test_V196_append_save_input() {
    REQUIRE_EXPORT(f, AppendFn, 1343);
    reset_file_fakes();
    FakeClient client;
    g_client = &client;
    std::vector<uint8_t> big(0x100001, 0);
    const uint8_t extHead[8] = {0x55, 0xAA, 0x55, 0xAA, 0x05, 0x00, 0x52, 0x44};
    const uint8_t retHead[8] = {0x55, 0xAA, 0x55, 0xAA, 0x69, 0x00, 0x00, 0x00};

    set_extended(false);
    CR_CHECK_EQ(f(g_client_id, big.data(), 100, true), 100u);
    CR_CHECK_EQ(f(g_client_id, big.data(), -1, true), 0u);
    CR_CHECK_EQ(f(g_client_id, nullptr, 5, true), 0u);
    CR_CHECK_EQ(f(99, big.data(), 5, true), 0u);
    CR_CHECK_EQ(f(g_client_id, big.data(), 5, false), 0u);
    std::memcpy(big.data(), extHead, 8);
    CR_CHECK_EQ(f(g_client_id, big.data(), 70000, true), 0u);
    set_extended(true);
    CR_CHECK_EQ(f(g_client_id, big.data(), 70000, true), 70000u);
    CR_CHECK_EQ(f(g_client_id, big.data(), 0x100000, true), 0x100000u);
    CR_CHECK_EQ(f(g_client_id, big.data(), 0x100001, true), 0u);
    std::memcpy(big.data(), retHead, 8);
    CR_CHECK_EQ(f(g_client_id, big.data(), 70000, true), 0u);

    std::vector<uint8_t> first(60000, 0);
    std::memcpy(first.data(), extHead, 8);
    FakeSaveStream s1[1] = {{first.data(), 60000, 0}};
    client.streams = s1;
    client.count = 1;
    CR_CHECK_EQ(f(g_client_id, big.data(), 10000, false), 10000u);
    set_extended(false);
    CR_CHECK_EQ(f(g_client_id, big.data(), 10000, false), 0u);
    CR_CHECK_EQ(f(g_client_id, big.data(), 5000, false), 5000u);

    std::vector<uint8_t> page(70000, 0);
    CR_CHECK_EQ(f(g_client_id, page.data(), 70000, true), 70000u);
    std::memcpy(page.data(), retHead, 8);
    CR_CHECK_EQ(f(g_client_id, page.data(), 70000, true), 0u);
    CR_CHECK_EQ(f(g_client_id, page.data(), 1000, true), 1000u);
    g_client = nullptr;
}

/* V197: 1000 advanced-stash quantity vectors. */
void test_V197_increment_stash_quantity() {
    REQUIRE_EXPORT(f, void*(void*, uint32_t), 1000);
    reset_file_fakes();
    FakeUnit owner;
    FakeItemData data;
    FakeUnit item;
    item.kind = kKindItem;
    item.data = &data;
    g_stash_item = &item;
    g_items_row.stackable = 1;
    g_materials = 99;
    set_extended(false);
    data.stashQty = 98;
    data.fileIndex = 7;
    item.classId = 512;
    CR_CHECK(f(&owner, 42) == &item);
    CR_CHECK_EQ(g_items_row_id, 512);
    CR_CHECK_EQ(data.stashQty, 99u);
    CR_CHECK(f(&owner, 42) == nullptr);
    CR_CHECK_EQ(data.stashQty, 99u);
    g_has_state = 0;
    data.stashQty = 1;
    CR_CHECK(f(&owner, 42) == nullptr);
    CR_CHECK_EQ(data.stashQty, 1u);
    g_has_state = 1;
    g_items_row.stackable = 0;
    CR_CHECK(f(&owner, 42) == nullptr);
    g_items_row.stackable = 1;
    CR_CHECK(f(&owner, 43) == nullptr);
    g_materials = 300;
    set_extended(false);
    data.stashQty = 254;
    CR_CHECK(f(&owner, 42) == &item);
    CR_CHECK(f(&owner, 42) == nullptr);
    CR_CHECK_EQ(data.stashQty, 255u);
    g_materials = 99;
    set_extended(false);
    // Values whose low byte alone would be below the limit.
    for (uint32_t qty : {0x100u, 0x80000000u}) {
        data.stashQty = qty;
        CR_CHECK(f(&owner, 42) == nullptr);
        CR_CHECK_EQ(data.stashQty, qty);
    }
    g_stash_item = nullptr;
}

using WriteD2sFn = int32_t(void*, const uint8_t*, uint32_t, uint32_t*);

/* V198: 1061 returns the original's result and logs failed writes; 1062 returns 0 after the close. */
void test_V198_write_close_d2s() {
    REQUIRE_EXPORT(wr, WriteD2sFn, 1061);
    REQUIRE_EXPORT(cl, int32_t(void*), 1062);
    reset_file_fakes();
    auto img = d2s_header(0x69, "Rogue", 1);
    const uint8_t* p = img.data();
    uint32_t written = 0;
    CR_CHECK_EQ(wr(nullptr, nullptr, 0, &written), 0);
    CR_CHECK(g_log.empty());
    int holder = 0;
    g_orig_ret = 0;
    g_written = 403;
    CR_CHECK_EQ(wr(&holder, p, 403, &written), 0);
    CR_CHECK(g_write_d2s_data == p);
    CR_CHECK_EQ(cl(&holder), 0);
    CR_CHECK(g_log.empty());
    g_written = 100;
    CR_CHECK_EQ(wr(&holder, p, 403, &written), 0);
    CR_CHECK(log_has('E', "Character save write failed:"));
    CR_CHECK(log_has('E', "reason=\"The write reported fewer bytes than requested.\" requested-bytes=403 "
                          "written-bytes=100 character=\"Rogue\" mod=\"TestMod\""));
    g_log.clear();
    g_orig_ret = 112;
    CR_CHECK_EQ(wr(&holder, p, 403, &written), 112);
    CR_CHECK(log_has('E', "Windows-error=112"));
    g_log.clear();
    CR_CHECK_EQ(cl(&holder), 0);
    CR_CHECK(g_log.empty());
}

/* ===================================================================== */
/* B.4 vectors at the format level                                        */
/* ===================================================================== */

/* V167: TV3/TV4 bytes: wide item head "10 00 88 00 05", retail "10 00 80 00", wide list end FF FF. */
void test_V167_item_head_bytes() {
    REQUIRE_EXPORT(flags, WriteFieldFn, 1222);
    REQUIRE_EXPORT(end, void(void*), 1225);
    reset_fakes();
    {
        CtxScope wc(tls().write, true);
        FakeStream s;
        flags(&s, 0x00800010u, 32);
        const uint8_t head[5] = {0x10, 0x00, 0x88, 0x00, 0x05};
        CR_CHECK(std::memcmp(s.bytes, head, 5) == 0);
        FakeStream e;
        end(&e);
        CR_CHECK_EQ(e.bytes[0], 0xFF);
        CR_CHECK_EQ(e.bytes[1], 0xFF);
        CR_CHECK_EQ(e.pos, size_t{16});
    }
    CtxScope wc(tls().write, false);
    FakeStream r;
    flags(&r, 0x00800010u, 32);
    const uint8_t head[4] = {0x10, 0x00, 0x80, 0x00};
    CR_CHECK(std::memcmp(r.bytes, head, 4) == 0);
    CR_CHECK_EQ(r.pos, size_t{32});

    REQUIRE_EXPORT(read, ReadFieldFn, 1207);
    FakeStream w;
    const uint8_t wideHead[5] = {0x10, 0x00, 0x88, 0x00, 0x05};
    std::memcpy(w.bytes, wideHead, 5);
    CR_CHECK_EQ(read(&w, 32), 0x00800010u);
    CR_CHECK_EQ(w.pos, size_t{40});
    r.pos = 0;
    CR_CHECK_EQ(read(&r, 32), 0x00800010u);
    CR_CHECK_EQ(r.pos, size_t{32});
    CR_CHECK(!tl_item_read.failed);
}

/* V168: TV8 limits: rare name 70000 fails in both modes; wide unique id 0x9000 is refused on read. */
void test_V168_tv8_limits() {
    REQUIRE_EXPORT(rare, WriteFieldFn, 1236);
    REQUIRE_EXPORT(ident, ReadFieldFn, 1209);
    reset_fakes();
    for (bool wide : {false, true}) {
        CtxScope wc(tls().write, wide);
        FakeStream s;
        CR_CHECK_EQ(rare(&s, 70000, 8), 0);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(s.error != 0);
    }
    tl_item_read.wide = true;
    FakeStream s;
    s.put(0x9000, 16);
    s.pos = 0;
    ident(&s, 12);
    CR_CHECK(tl_item_read.failed);
}

/* V169: TV1 header delta: a retail and an extended header differ only in version and checksum. */
void test_V169_tv1_header_delta() {
    auto r = d2s_header(0x69, "Rogue", 40);
    auto e = d2s_header(0x44520005, "Rogue", 40);
    CR_CHECK(d2s_header_well_formed(r.data(), r.size()));
    CR_CHECK(d2s_header_well_formed(e.data(), e.size()));
    const uint8_t ver[4] = {0x05, 0x00, 0x52, 0x44};
    CR_CHECK(std::memcmp(e.data() + 4, ver, 4) == 0);
    for (size_t i = 0; i < r.size(); ++i)
        if ((i < 4 || i >= 8) && (i < 0x0C || i >= 0x10)) CR_CHECK_EQ(r[i], e[i]);
    CR_CHECK(rd32(r.data() + 0x0C) != rd32(e.data() + 0x0C));
}

/* ===================================================================== */
/* Extended write needs every wide-write binding                          */
/* ===================================================================== */

void register_fake_widestats(ol::cr::ExportTable& t) {
    t.register_export(1242, "GetUnitBaseStat", reinterpret_cast<void (*)(void)>(&fake_1242_base_stat));
    t.register_export(1249, "SetUnitBaseStat", reinterpret_cast<void (*)(void)>(&fake_1249_set_base_stat));
    t.register_export(1272, "CopyBaseStats", reinterpret_cast<void (*)(void)>(&fake_1272_copy_base_stats));
}

size_t log_count(char level, const char* text) {
    size_t n = 0;
    for (const std::string& l : g_log)
        if (l[0] == level && l.find(text) != std::string::npos) ++n;
    return n;
}


std::string saving_disabled(const char* binding) {
    return std::string("Saving is disabled: ") + binding + " is not bound.";
}

std::vector<uint8_t> read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_file(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/* The game's load, then one save session that rewrites the file; a refused load never saves. */
bool play_session(const std::filesystem::path& file, uint32_t version) {
    std::vector<uint8_t> bytes = read_file(file);
    uint32_t size = static_cast<uint32_t>(bytes.size());
    g_orig_ret = static_cast<int32_t>(size);
    uint32_t previewed = ex<PreviewFn>(1219)(nullptr, bytes.data(), nullptr, 0);
    reset_file_fakes();
    void* player = nullptr;
    int32_t loaded = ex<ProcessFn>(1215)(nullptr, nullptr, bytes.data(), size, &player, nullptr, 0, 0, version);
    if (previewed == 0 || loaded != 0) return false;
    reset_file_fakes();
    make_player(10);
    g_save_image = d2s_header(settings().extended ? kExtendedVersion : kRetailVersion, "Rogue", 11);
    std::vector<uint8_t> buf(0x200, 0);
    int32_t n = 0;
    if (ex<WriteSaveFn>(1058)(nullptr, &g_player, buf.data(), &n, 2000000, 0) != 0) return false;
    ex<FinishFn>(1221)(nullptr);
    if (g_commit_calls != 1) return false;
    buf.resize(static_cast<size_t>(n));
    write_file(file, buf);
    return true;
}

/* V151: without the setting an extended save is refused and stays byte-identical; retail stays retail. */
void test_V151_extended_needs_setting() {
    g_log.clear();
    set_extended(false);
    CR_CHECK(!settings().extended);
    CR_CHECK(!settings().writeBlocker);

    auto dir = std::filesystem::current_path();
    auto ext = dir / "ol_gate_extended.d2s";
    auto retail = dir / "ol_gate_retail.d2s";
    auto extBytes = d2s_header(kExtendedVersion, "Sorceress", 10);
    write_file(ext, extBytes);
    write_file(retail, d2s_header(kRetailVersion, "Rogue", 10));

    CR_CHECK(!play_session(ext, kExtendedVersion));
    CR_CHECK(log_has('E', "File \"Sorceress.d2s\" was left unchanged"));
    CR_CHECK(play_session(retail, kRetailVersion));
    CR_CHECK(read_file(ext) == extBytes);
    CR_CHECK_EQ(rd32(read_file(retail).data() + 4), kRetailVersion);

    reset_file_fakes();
    uint8_t hdr[16] = {};
    uint8_t* cur = hdr;
    ex<IntroFn>(1213)(nullptr, nullptr, nullptr, &cur, hdr + sizeof(hdr));
    CR_CHECK_EQ(rd32(hdr + 4), kRetailVersion);
    auto page = stash_page(0, 68, 0);
    g_orig_ret = 68;
    CR_CHECK_EQ(ex<AdvSectionFn>(1216)(nullptr, nullptr, page.data(), 0), 68);
    CR_CHECK_EQ(rd32(page.data() + 8), kRetailVersion);

    /* The same harness does rewrite the extended file once the setting asks for it. */
    set_extended(true);
    CR_CHECK(play_session(ext, kExtendedVersion));
    CR_CHECK(read_file(ext) != extBytes);

    std::error_code ec;
    std::filesystem::remove(ext, ec);
    std::filesystem::remove(retail, ec);
    set_extended(false);
    reset_file_fakes();
}

/* V154: with the setting on and every write binding present, extended writes are wide. */
void test_V154_extended_write_bound() {
    g_log.clear();
    set_extended(true);
    CR_CHECK(settings().extended);
    REQUIRE_EXPORT(writeSave, WriteSaveFn, 1058);
    REQUIRE_EXPORT(intro, IntroFn, 1213);
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(flags, WriteFieldFn, 1222);
    REQUIRE_EXPORT(ser, SerializeFn, 1218);

    std::vector<uint8_t> buf(0x200, 0);
    int32_t n = 0;
    reset_file_fakes();
    make_player(10);
    g_save_image = d2s_header(0x44520005, "Rogue", 10);
    CR_CHECK_EQ(writeSave(nullptr, &g_player, buf.data(), &n, 2000000, 0), 0);
    CR_CHECK_EQ(g_orig_cap, 0x100000);
    CR_CHECK(g_orig_saw_write_wide);

    uint8_t hdr[16] = {};
    uint8_t* cur = hdr;
    g_orig_ret = 0;
    intro(nullptr, nullptr, nullptr, &cur, hdr + sizeof(hdr));
    CR_CHECK_EQ(rd32(hdr + 4), kExtendedVersion);

    auto page = stash_page(0, 68, 1);
    g_orig_ret = 68;
    CR_CHECK_EQ(adv(nullptr, nullptr, page.data(), 0), 68);
    CR_CHECK_EQ(rd32(page.data() + 8), kExtendedVersion);

    FakeStream s;
    flags(&s, 0x00800010u, 32);
    CR_CHECK_EQ(s.pos, size_t{40});

    reset_file_fakes();
    g_orig_ret = 7;
    CR_CHECK_EQ(ser(nullptr, &s, 0, 0, 0, 0, nullptr), 7);
    CR_CHECK(g_orig_saw_write_wide);
    set_extended(false);
    CR_CHECK(!settings().extended);
}

/* ===================================================================== */
/* Set/unique id writer (1208) and the write gate                         */
/* ===================================================================== */

using SetUniqueFn = void(void*, void*, void*, void*, void*, void*);

FakeItemData g_id_data;
FakeUnit g_id_item;

FakeUnit* id_item(int32_t fileIndex) {
    g_id_data = FakeItemData{};
    g_id_data.fileIndex = fileIndex;
    g_id_item = FakeUnit{};
    g_id_item.kind = kKindItem;
    g_id_item.data = &g_id_data;
    return &g_id_item;
}

#if defined(_MSC_VER)
extern "C" uintptr_t ol_cr_saves_call_1208(void (*entry)(void), void* item, void* writer,
                                           uintptr_t seedR14);

void call_1208(SetUniqueFn* f, void* item, void* writer, uintptr_t seedR14 = 0x3bf) {
    uintptr_t gotR14 = ol_cr_saves_call_1208(reinterpret_cast<void (*)(void)>(f), item, writer, seedR14);
    CR_CHECK_EQ(gotR14, reinterpret_cast<uintptr_t>(writer));
}
#else
void call_1208(SetUniqueFn* f, void* item, void* writer, uintptr_t = 0x3bf) {
    f(item, nullptr, nullptr, nullptr, nullptr, writer);
}
#endif

/* Runs 1208 the way the game's patch site does: item first, bit writer in the sixth slot. */
void write_id(SetUniqueFn* f, int32_t fileIndex, FakeStream* s) {
    call_1208(f, id_item(fileIndex), s);
}

/* V255: 1208 widths and the "none" values: 16 bits wide, 12 retail; with no context, 16. */
void test_V255_set_unique_widths() {
    REQUIRE_EXPORT(f, SetUniqueFn, 1208);
    reset_fakes();
    struct Row {
        bool wide;
        int32_t id;
        size_t bits;
        uint32_t expect;
    } const rows[] = {
        {true, 300, 16, 0x012C}, {true, -1, 16, 0xFFFF}, {true, 0, 16, 0},
        {false, 300, 12, 0x12C}, {false, -1, 12, 0xFFF}, {false, 0, 12, 0},
    };
    for (const Row& r : rows) {
        CtxScope wc(tls().write, r.wide);
        FakeStream s;
        write_id(f, r.id, &s);
        CR_CHECK_EQ(s.pos, r.bits);
        CR_CHECK(!wc.ctx().failed);
        CR_CHECK_EQ(s.error, 0);
        s.pos = 0;
        CR_CHECK_EQ(s.get(static_cast<uint32_t>(r.bits)), r.expect);
    }
    for (bool ext : {false, true}) {
        set_extended(ext);
        FakeStream s;
        write_id(f, 300, &s);
        CR_CHECK_EQ(s.pos, size_t{16});
    }
    set_extended(false);
    FakeStream s;
    {
        CtxScope wc(tls().write, true);
        call_1208(f, nullptr, &s);
        CR_CHECK(wc.ctx().failed);
    }
    CR_CHECK(s.error != 0);
    CR_CHECK_EQ(s.pos, size_t{0});
}

/* V256: 1208 bounds: the wide and retail maximums are written; anything above fails and writes nothing. */
void test_V256_set_unique_bounds() {
    REQUIRE_EXPORT(f, SetUniqueFn, 1208);
    reset_fakes();
    struct Row {
        bool wide;
        int32_t id;
        bool ok;
    } const rows[] = {
        {true, 0x7FFF, true},   {true, 0x8000, false}, {true, 0x9000, false},
        {true, 0xFFFE, false},  {true, 0xFFFF, false}, {false, 0xFFE, true},
        {false, 0xFFF, false},  {false, 0x1000, false}, {false, 0x7FFF, false},
    };
    for (const Row& r : rows) {
        CtxScope wc(tls().write, r.wide);
        FakeStream s;
        write_id(f, r.id, &s);
        CR_CHECK_EQ(!wc.ctx().failed, r.ok);
        CR_CHECK_EQ(s.error == 0, r.ok);
        CR_CHECK_EQ(s.pos, r.ok ? size_t{r.wide ? 16u : 12u} : size_t{0});
        if (r.ok) {
            s.pos = 0;
            CR_CHECK_EQ(s.get(r.wide ? 16 : 12), static_cast<uint32_t>(r.id));
        }
    }
}

FakeStream g_id_stream;
void body_write_unique_9000() {
    g_id_stream = FakeStream{};
    write_id(ex<SetUniqueFn>(1208), 0x9000, &g_id_stream);
}

/* V257: a rejected id fails the item (0 bytes), the character save and the batch; old files are kept. */
void test_V257_set_unique_fails_save() {
    REQUIRE_EXPORT(ser, SerializeFn, 1218);
    REQUIRE_EXPORT(writeSave, WriteSaveFn, 1058);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    int client = 0;
    set_extended(true);
    reset_fakes();
    FakeStream s;
    {
        CtxScope outer(tls().write, true);
        g_orig_ret = 50;
        g_orig_body = &body_write_unique_9000;
        CR_CHECK_EQ(ser(id_item(0x9000), &s, 0, 1, 0, 0, nullptr), 0);
        CR_CHECK(outer.ctx().failed);
        CR_CHECK_EQ(g_id_stream.pos, size_t{0});
        CR_CHECK(g_id_stream.error != 0);
    }
    {
        CtxScope outer(tls().write, true);
        CR_CHECK_EQ(ser(id_item(0x9000), &s, 0, 0, 0, 0, nullptr), 0);
        CR_CHECK(!outer.ctx().failed);
    }

    std::vector<uint8_t> buf(0x200, 0);
    int32_t n = 5;
    reset_file_fakes();
    make_player(10);
    g_save_image = d2s_header(0x44520005, "Rogue", 10);
    g_orig_body = &body_write_unique_9000;
    CR_CHECK_EQ(writeSave(nullptr, &g_player, buf.data(), &n, 0x800, 0), 1);
    CR_CHECK_EQ(n, 0);
    CR_CHECK(tls().characterFailed);
    CR_CHECK(log_has('E', "format=extended native-result=0 encoding-error=yes"));
    g_batch_client = nullptr;
    finish(&client);
    CR_CHECK_EQ(g_abort_calls, 1);
    CR_CHECK_EQ(g_commit_calls, 0);
    CR_CHECK(g_batch_client == &client);
    CR_CHECK(log_has('E', "Save batch cancelled. Existing files were not replaced."));
    set_extended(false);
}

/* V258: TV8 as corrected: id 0x9000, like any id above the wide maximum, fails the wide write; the reader rejects it too. */
void test_V258_tv8_corrected() {
    REQUIRE_EXPORT(write, SetUniqueFn, 1208);
    REQUIRE_EXPORT(read, ReadFieldFn, 1209);
    reset_fakes();
    for (int32_t id : {0x7FFF, 0x8000, 0x9000, 0xFFFE}) {
        bool valid = id <= 0x7FFF;
        CtxScope wc(tls().write, true);
        FakeStream w;
        write_id(write, id, &w);
        CR_CHECK_EQ(!wc.ctx().failed, valid);

        tl_item_read = ItemReadState{true, false, 0};
        FakeStream r;
        r.put(static_cast<uint32_t>(id), 16);
        r.pos = 0;
        read(&r, 12);
        CR_CHECK_EQ(!tl_item_read.failed, valid);
    }
    tl_item_read = ItemReadState{true, false, 0};
    FakeStream r;
    r.put(0xFFFF, 16);
    r.pos = 0;
    CR_CHECK_EQ(read(&r, 12), 0xFFFFFFFFu);
    CR_CHECK(!tl_item_read.failed);
    tl_item_read = ItemReadState{};
}

/* The write bindings, listed here independently of the implementation. */
const std::pair<const char*, ol_cr_binding_kind_t> kExpectedWrite[] = {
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
    {"game.fn.default_allocator", OL_CR_BIND_FN},
    {"game.field.StatList.baseStats", OL_CR_BIND_FIELD},
    {"game.field.StatList.fullStats", OL_CR_BIND_FIELD},
    {"game.field.StatList.changedKeys", OL_CR_BIND_FIELD},
    {"game.field.StatList.poisonSources", OL_CR_BIND_FIELD},
    {"game.field.StatList.flags", OL_CR_BIND_FIELD},
    {"game.fn.save_batch_abort", OL_CR_BIND_FN},
};

/* V260: the write bindings, and packet items staying wide whatever the file format. */
void test_V260_write_bindings_and_packets() {
    size_t n = 0;
    for (const ol_cr_required_binding_t* r = kWriteBindings; r->name; ++r, ++n) {
        CR_CHECK(n < std::size(kExpectedWrite));
        if (n >= std::size(kExpectedWrite)) break;
        CR_CHECK(std::strcmp(r->name, kExpectedWrite[n].first) == 0);
        CR_CHECK_EQ(r->kind, kExpectedWrite[n].second);
    }
    CR_CHECK_EQ(n, std::size(kExpectedWrite));

    for (bool ext : {false, true}) {
        set_extended(ext);
        CR_CHECK(!settings().writeBlocker);
        reset_fakes();
        g_orig_ret = 7;
        FakeStream s;
        CR_CHECK_EQ(ex<SerializeFn>(1218)(nullptr, &s, 0, 0, 0, 0, nullptr), 7);
        CR_CHECK(g_orig_saw_write_wide);
        CtxScope outer(tls().write, false);
        CR_CHECK_EQ(ex<SerializeFn>(1218)(nullptr, &s, 0, 0, 0, 0, nullptr), 7);
        CR_CHECK(g_orig_saw_write_wide);
        CR_CHECK_EQ(ex<SerializeFn>(1218)(nullptr, &s, 0, 1, 0, 0, nullptr), 7);
        CR_CHECK(!g_orig_saw_write_wide);
    }
    set_extended(false);
}

/* Registered over `nb`: every writer refuses, nothing is called or stamped, and the batch aborts if it can. */
void expect_saving_refused(const char* missing) {
    CR_CHECK(settings().writeBlocker && std::strcmp(settings().writeBlocker, missing) == 0);
    CR_CHECK_EQ(log_count('E', saving_disabled(missing).c_str()), size_t{1});
    reset_file_fakes();
    make_player(10);
    g_orig_ret = 68;
    std::vector<uint8_t> buf(0x200, 0);
    int32_t size = 403;
    CR_CHECK_EQ(ex<WriteSaveFn>(1058)(nullptr, &g_player, buf.data(), &size, 2000000, 0), 1);
    CR_CHECK_EQ(size, 0);
    auto page = stash_page(kExtendedVersion, 68, 0);
    auto before = page;
    CR_CHECK_EQ(ex<AdvSectionFn>(1216)(nullptr, &g_player, page.data(), 0), 0);
    CR_CHECK_EQ(ex<SectionFn>(1217)(nullptr, &g_player, page.data()), 0);
    CR_CHECK(page == before);
    FakeStream s;
    CR_CHECK_EQ(ex<SerializeFn>(1218)(nullptr, &s, 0, 1, 0, 0, nullptr), 0);
    {
        CtxScope wc(tls().write, true);
        write_id(ex<SetUniqueFn>(1208), 300, &s);
        CR_CHECK(wc.ctx().failed);
    }
    CR_CHECK_EQ(s.pos, size_t{0});
    CR_CHECK_EQ(g_orig_calls, 0);
    tls().characterFailed = tls().stashFailed = false;
    ex<FinishFn>(1221)(nullptr);
    const bool canAbort = std::strcmp(missing, "game.fn.save_batch_abort") != 0;
    CR_CHECK_EQ(g_commit_calls, 0);
    CR_CHECK_EQ(g_abort_calls, canAbort ? 1 : 0);
    CR_CHECK_EQ(log_has('E', "Existing files were not replaced."), canAbort);
    CR_CHECK_EQ(log_has('E', "Save batch could not be cancelled: game.fn.save_batch_abort is not bound."), !canAbort);
}

/* V261: each write binding left out on its own, in both formats: the save is refused, never rewritten. */
void test_V261_missing_binding_refused() {
    for (bool ext : {false, true}) {
        for (const auto& need : kExpectedWrite) {
            g_ext = ext;
            g_log.clear();
            ol::cr::Bindings nb;
            setup_bindings(nb, need.first);
            ol::cr::ExportTable et;
            register_fake_widestats(et);
            ol_cr_register_saves(et.get(), nb.get());
            CR_CHECK_EQ(settings().extended, ext);
            expect_saving_refused(need.first);
        }
    }
    g_ext = false;
    g_log.clear();
    ol::cr::Bindings all;
    setup_bindings(all);
    resolve_bindings(all.get(), nullptr);
    expect_saving_refused("export 1272");
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

/* V262: one-byte ItemStatCost columns read right with garbage in the bytes around them. */
void test_V262_isc_byte_columns() {
    reset_fakes();
    g_isc.clear();
    FakeIsc r = save(7, 1, 0, 2);
    r.csvBits = 9;
    r.csvParam = 3;
    r.before = 0xFF;
    r.between = 0xFF;
    r.after[0] = 0xFF;
    r.after[1] = 0xFF;
    r.flags = ~kIscCsvSigned;
    g_isc[5] = r;
    StatColumns c = sink_columns(nullptr, 5);
    CR_CHECK(c.present);
    CR_CHECK_EQ(c.saveBits, 7);
    CR_CHECK_EQ(c.saveAdd, 1);
    CR_CHECK_EQ(c.valShift, 2);
    CR_CHECK_EQ(c.csvBits, 9);
    CR_CHECK_EQ(c.csvParam, 3);
    CR_CHECK(!c.csvSigned);

    FakeStream s;
    CR_CHECK(encode_item_stats({{5, 0, 40}}, test_sink(), false, &stream_put_cb, &s));
    CR_CHECK_EQ(s.pos, size_t{9 + 7});
    BitSpan in(s.bytes, sizeof(s.bytes));
    CR_CHECK_EQ(in.get(9), 5u);
    CR_CHECK_EQ(in.get(7), 11u);
    g_isc.clear();
}

/* V263: CSvSigned is bit 12 of the row flags; other flag bits leave values unsigned. */
void test_V263_isc_csv_signed_flag() {
    reset_fakes();
    g_isc.clear();
    g_isc[4] = csv(4, 0, true);
    CR_CHECK(sink_columns(nullptr, 4).csvSigned);
    bool ok = false;
    auto b = gf_bytes({{4, 0, -3}}, false, false, &ok);
    CR_CHECK(ok);
    std::vector<BaseStat> back;
    size_t used = 0;
    CR_CHECK(decode_unit_stats(b.data(), b.size(), test_sink(), false, false, &back, &used));
    CR_CHECK_EQ(back.size(), size_t{1});
    if (back.size() == 1) CR_CHECK_EQ(back[0].value, -3);

    g_isc[4].flags = ~kIscCsvSigned;
    CR_CHECK(!sink_columns(nullptr, 4).csvSigned);
    CR_CHECK(decode_unit_stats(b.data(), b.size(), test_sink(), false, false, &back, &used));
    CR_CHECK_EQ(back.size(), size_t{1});
    if (back.size() == 1) CR_CHECK_EQ(back[0].value, 13);
    b = gf_bytes({{4, 0, -3}}, false, false, &ok);
    CR_CHECK(ok);
    BitSpan in(b.data() + 2, b.size() - 2);
    CR_CHECK_EQ(in.get(9), 4u);
    CR_CHECK_EQ(in.get(4), 0u);
    g_isc.clear();
}

/* V264: 1220, 1216, 1217 and 1221 forward every argument the game passes; 1061/1062/1360 unbound
   return 1. */
void test_V264_game_arity() {
    REQUIRE_EXPORT(list, StashListFn, 1220);
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(exp, SectionFn, 1217);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    set_extended(false);
    reset_file_fakes();
    int game = 0, body = 0;
    uint8_t buffer[8] = {};
    g_orig_ret = 9;
    CR_CHECK_EQ(list(&game, &body, buffer, 0x1234, 1, 0), 9);
    CR_CHECK_EQ(g_list_args[0], reinterpret_cast<uintptr_t>(&game));
    CR_CHECK_EQ(g_list_args[1], reinterpret_cast<uintptr_t>(&body));
    CR_CHECK_EQ(g_list_args[2], reinterpret_cast<uintptr_t>(buffer));
    CR_CHECK_EQ(g_list_args[3], uintptr_t{0x1234});
    CR_CHECK_EQ(g_list_args[4], uintptr_t{1});
    CR_CHECK_EQ(g_list_args[5], uintptr_t{0});

    reset_file_fakes();
    make_player(1);
    auto page = stash_page(0, 68, 0);
    g_orig_ret = 68;
    g_section_seen_header = nullptr;
    g_section_seen_a4 = -1;
    CR_CHECK_EQ(adv(nullptr, &g_player, page.data(), 0), 68);
    CR_CHECK(g_section_seen_header == page.data());
    CR_CHECK_EQ(g_section_seen_a4, intptr_t{0});
    CR_CHECK_EQ(adv(nullptr, &g_player, page.data(), 77), 68);
    CR_CHECK_EQ(g_section_seen_a4, intptr_t{77});

    // The original writes the expansion page (and its Chronicle block) behind the header it is given.
    reset_file_fakes();
    make_player(1);
    auto expPage = stash_page(0, 68, 2);
    int context = 0;
    g_orig_ret = 68;
    g_section_seen_a1 = g_section_seen_owner = nullptr;
    g_section_seen_header = nullptr;
    CR_CHECK_EQ(exp(&context, &g_player, expPage.data()), 68);
    CR_CHECK(g_section_seen_a1 == &context);
    CR_CHECK(g_section_seen_owner == &g_player);
    CR_CHECK(g_section_seen_header == expPage.data());

    reset_file_fakes();
    int client = 0;
    g_batch_client = nullptr;
    finish(&client);
    CR_CHECK_EQ(g_commit_calls, 1);
    CR_CHECK(g_batch_client == &client);
    tls().stashFailed = true;
    g_batch_client = nullptr;
    finish(&client);
    CR_CHECK_EQ(g_abort_calls, 1);
    CR_CHECK(g_batch_client == &client);

    ol::cr::Bindings sparse;
    Binder sb{sparse};
    bind_logs(sb);
    bind_layout(sb);
    resolve_bindings(sparse.get(), nullptr);
    reset_file_fakes();
    uint32_t written = 0;
    if (auto* wr = ex<WriteD2sFn>(1061)) {
        CR_CHECK_EQ(wr(nullptr, nullptr, 0, &written), 1);
        CR_CHECK(log_has('E', "Character save write failed: Windows-error=1"));
    }
    if (auto* cl = ex<int32_t(void*)>(1062)) {
        CR_CHECK_EQ(cl(nullptr), 1);
        CR_CHECK(log_has('E', "Character save close failed: Windows-error=1"));
    }
    if (auto* del = ex<int32_t(const char*)>(1360)) CR_CHECK_EQ(del("C:/Saves/Rogue.d2s"), 1);
    CR_CHECK_EQ(g_orig_calls, 0);
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

/* V265: a stash section the u16 page length cannot hold is refused and the batch aborts. */
void test_V265_oversized_stash_section() {
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(exp, SectionFn, 1217);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    for (bool ext : {false, true}) {
        set_extended(ext);
        for (bool isAdv : {true, false}) {
            for (int32_t len : {65535, 65536, 0x100000}) {
                reset_file_fakes();
                make_player(1);
                auto page = stash_page(0, 68, 0);
                const auto before = page;
                g_orig_ret = len;
                const bool fits = len <= 0xFFFF;
                CR_CHECK_EQ(isAdv ? adv(nullptr, &g_player, page.data(), 0) : exp(nullptr, &g_player, page.data()),
                            fits ? len : 0);
                CR_CHECK_EQ(tls().stashFailed, !fits);
                CR_CHECK_EQ(page == before, !fits);
                CR_CHECK_EQ(log_has('E', "a stash page header can record"), !fits);
                finish(nullptr);
                CR_CHECK_EQ(g_commit_calls, fits ? 1 : 0);
                CR_CHECK_EQ(g_abort_calls, fits ? 0 : 1);
            }
        }
    }
    set_extended(false);
}

/* V266: 1214 and 1215 refuse without calling the game when a binding their checks need is missing. */
void test_V266_load_bindings_required() {
    const char* const streamNames[] = {
        "game.field.client.save_streams", "game.field.client.save_stream_count",
        "game.field.save_stream.data",    "game.field.save_stream.size",
        "game.const.save_stream_stride",
    };
    const char* const loadNames[] = {
        "game.fn.unit_room",
        "game.fn.end_death_room_cleanup",
        "game.fn.end_death_unit_cleanup",
        "game.fn.client_reset_save_streams",
        "game.field.unit.kind",
        "game.field.unit.id",
    };
    auto retail = d2s_header(0x69, "Rogue", 10);
    auto tab = empty_tab(0x69, 0);
    FakeSaveStream streams[2] = {{retail.data(), 403, 0}, {tab.data(), 68, 0}};
    FakeClient client;
    client.streams = streams;
    client.count = 2;

    auto run = [&](const char* omit, bool stashRefused) {
        g_ext = false;
        ol::cr::Bindings nb;
        setup_bindings(nb, omit);
        ol::cr::ExportTable et;
        register_fake_widestats(et);
        ol_cr_register_saves(et.get(), nb.get());
        auto find = [&](uint32_t ordinal) { return ol_cr_export_table_find_by_ordinal(et.get(), ordinal); };
        auto* process = reinterpret_cast<ProcessFn*>(find(1215));
        auto* stash = reinterpret_cast<StashFn*>(find(1214));

        for (FakeClient* c : {&client, static_cast<FakeClient*>(nullptr)}) {
            reset_file_fakes();
            void* out = &client;
            CR_CHECK_EQ(process(nullptr, c, retail.data(), 403, &out, nullptr, 0, 0, 0x69), kResultBadSave);
            CR_CHECK(out == nullptr);
            CR_CHECK_EQ(g_orig_calls, 0);
            CR_CHECK(log_has('E', "so the load cannot be checked"));
            CR_CHECK(log_has('E', omit));
        }
        reset_file_fakes();
        CR_CHECK_EQ(stash(nullptr, &client, &g_player), stashRefused ? kResultStashFailed : 0);
        CR_CHECK_EQ(g_orig_calls, stashRefused ? 0 : 1);
        CR_CHECK_EQ(log_has('E', "so its pages cannot be checked"), stashRefused);
    };
    for (const char* name : streamNames) run(name, true);
    for (const char* name : loadNames) run(name, false);
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

#if defined(_MSC_VER)
struct Probe1210 {
    uint64_t gpr[6];
    uint8_t xmm[6][16];
    uint64_t rax;
    uint64_t rbp;
};
static_assert(offsetof(Probe1210, xmm) == 0x30 && offsetof(Probe1210, rax) == 0x90 &&
              offsetof(Probe1210, rbp) == 0x98);
extern "C" void ol_cr_saves_call_1210(void (*entry)(void), Probe1210* probe, const void* callerRbp,
                                      uint64_t misalign);

/* Enters 1210 as the game does and checks that only eax changed, at both stack alignments. */
int32_t call_1210(uint32_t version) {
    auto* entry = reinterpret_cast<void (*)(void)>(ol_cr_export_table_find_by_ordinal(g_exports, 1210));
    alignas(16) uint8_t frame[0x100] = {};
    uint8_t* callerRbp = frame + 0x80;
    wr32(callerRbp - 0x5C, version);
    uint32_t result = 0;
    for (uint64_t misalign : {uint64_t{0}, uint64_t{8}}) {
        Probe1210 probe{};
        for (size_t i = 0; i < 6; ++i) {
            probe.gpr[i] = 0x1122334455667700u + i;
            std::memset(probe.xmm[i], static_cast<int>(0xA0 + i), 16);
        }
        const Probe1210 before = probe;
        ol_cr_saves_call_1210(entry, &probe, callerRbp, misalign);
        CR_CHECK(std::memcmp(probe.gpr, before.gpr, sizeof(probe.gpr)) == 0);
        CR_CHECK(std::memcmp(probe.xmm, before.xmm, sizeof(probe.xmm)) == 0);
        CR_CHECK_EQ(probe.rbp, reinterpret_cast<uint64_t>(callerRbp));
        CR_CHECK_EQ(probe.rax >> 32, uint64_t{0});
        result = static_cast<uint32_t>(probe.rax);
    }
    return static_cast<int32_t>(result);
}
#else
int32_t call_1210(uint32_t version) { return ex<int32_t(uint32_t)>(1210)(version); }
#endif

/* V267: 1210 return codes with the setting off and on. */
void test_V267_version_gate() {
    CR_CHECK(ol_cr_export_table_find_by_ordinal(g_exports, 1210) != nullptr);
    const std::pair<uint32_t, int32_t> retail[] = {
        {0x47, -33}, {0x60, -8}, {0x67, -1}, {0x68, 0}, {0x69, 1},
        {0x46, -1},  {0x6A, -1}, {0, -1},    {0xFFFFFFFFu, -1},
    };
    for (bool setting : {false, true}) {
        set_extended(setting);
        for (const auto& [version, code] : retail) CR_CHECK_EQ(call_1210(version), code);
        CR_CHECK_EQ(call_1210(kExtendedVersion), setting ? 1 : -1);
    }
    set_extended(false);
}

/* V268: 1343 refuses without calling the game when a binding its checks need is missing. */
void test_V268_upload_bindings_required() {
    const char* const names[] = {
        "game.field.client.save_streams", "game.field.client.save_stream_count",
        "game.field.save_stream.data",    "game.field.save_stream.size",
        "game.const.save_stream_stride",  "game.fn.find_client",
    };
    FakeClient client;
    const uint8_t chunk[16] = {};
    for (const char* name : names) {
        g_ext = false;
        ol::cr::Bindings nb;
        setup_bindings(nb, name);
        ol::cr::ExportTable et;
        register_fake_widestats(et);
        ol_cr_register_saves(et.get(), nb.get());
        auto* append = reinterpret_cast<AppendFn*>(ol_cr_export_table_find_by_ordinal(et.get(), 1343));
        reset_file_fakes();
        g_client = &client;
        CR_CHECK_EQ(append(g_client_id, chunk, 16, true), 0u);
        CR_CHECK_EQ(g_append_calls, 0);
        CR_CHECK(log_has('E', "so the upload cannot be checked"));
        CR_CHECK(log_has('E', name));
        const size_t logged = g_log.size();
        CR_CHECK_EQ(append(g_client_id, chunk, 16, true), 0u);
        CR_CHECK_EQ(g_append_calls, 0);
        CR_CHECK_EQ(g_log.size(), logged);
    }
    g_client = nullptr;
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

/* V278: 1104 refuses and cancels the batch when it cannot read or validate every discovery. */
void test_V278_chronicle_bindings_required() {
    const char* const names[] = {
        "game.fn.get_data_tables",
        "game.fn.runeword_id_valid",
        "game.const.chronicle_data_edition",
        "game.field.data_tables.setitems_count",
        "game.field.data_tables.uniqueitems_count",
        "game.field.chronicle_sets.sets",
        "game.field.chronicle_sets.uniques",
        "game.field.chronicle_sets.runewords",
        "game.field.chronicle_table.buckets",
        "game.field.chronicle_table.bucket_count",
        "game.field.chronicle_node.next",
        "game.field.chronicle_node.category",
        "game.field.chronicle_node.id",
        "game.field.chronicle_node.tag",
        "game.field.chronicle_node.value",
    };
    FakeChronicleNode set4;
    set4.category = kChronicleSets;
    set4.id = 4;
    FakeChronicleNode* bucket[1] = {&set4};
    FakeChronicleSets sets;
    sets.sets.buckets = bucket;
    sets.sets.bucketCount = 1;
    int client = 0;

    auto run = [&](const char* omit, bool tables) {
        g_ext = false;
        ol::cr::Bindings nb;
        setup_bindings(nb, omit);
        ol::cr::ExportTable et;
        register_fake_widestats(et);
        ol_cr_register_saves(et.get(), nb.get());
        auto find = [&](uint32_t ordinal) { return ol_cr_export_table_find_by_ordinal(et.get(), ordinal); };
        auto* write = reinterpret_cast<WriteBlockFn*>(find(1104));
        auto* finish = reinterpret_cast<FinishFn*>(find(1221));
        reset_file_fakes();
        g_tables_bound = tables;
        uint8_t out[64];
        std::memset(out, 0xEE, sizeof(out));
        uint8_t* cur = out;
        {
            CtxScope wc(tls().write, false);
            CR_CHECK_EQ(write(&sets, &cur, out + sizeof(out)), 0);
            CR_CHECK(wc.ctx().failed);
        }
        CR_CHECK(cur == out);
        CR_CHECK_EQ(out[0], 0xEE);
        CR_CHECK(tls().stashFailed);
        CR_CHECK(log_has('E', "Chronicle save refused"));
        finish(&client);
        CR_CHECK_EQ(g_abort_calls, 1);
        CR_CHECK_EQ(g_commit_calls, 0);
        g_tables_bound = true;
    };
    for (const char* name : names) run(name, true);
    run(nullptr, false);
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

int32_t g_short_id = 0;
void body_write_unique_short() {
    g_id_stream = FakeStream{};
    g_id_stream.limit = write_wide() ? 15 : 11;
    write_id(ex<SetUniqueFn>(1208), g_short_id, &g_id_stream);
}

/* V279: a field that does not fit the stream fails the save, though the game's writer reports nothing. */
void test_V279_overflow_fails_save() {
    REQUIRE_EXPORT(ser, SerializeFn, 1218);
    REQUIRE_EXPORT(writeSave, WriteSaveFn, 1058);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    int client = 0;
    for (bool ext : {false, true}) {
        for (int32_t id : {300, -1}) {
            set_extended(ext);
            reset_file_fakes();
            g_short_id = id;
            {
                CtxScope outer(tls().write, ext);
                g_orig_ret = 50;
                g_orig_body = &body_write_unique_short;
                FakeStream s;
                CR_CHECK_EQ(ser(nullptr, &s, 0, 1, 0, 0, nullptr), 0);
                CR_CHECK(outer.ctx().failed);
                CR_CHECK_EQ(g_id_stream.pos, size_t{0});
                CR_CHECK(g_id_stream.error != 0);
            }
            std::vector<uint8_t> buf(0x200, 0);
            int32_t n = 5;
            reset_file_fakes();
            make_player(10);
            g_save_image = d2s_header(ext ? 0x44520005 : 0x69, "Rogue", 10);
            g_orig_body = &body_write_unique_short;
            CR_CHECK_EQ(writeSave(nullptr, &g_player, buf.data(), &n, 0x800, 0), 1);
            CR_CHECK_EQ(n, 0);
            finish(&client);
            CR_CHECK_EQ(g_abort_calls, 1);
            CR_CHECK_EQ(g_commit_calls, 0);
        }
    }
    set_extended(false);
    reset_fakes();

    auto fails = [](auto&& write) {
        CtxScope wc(tls().write, false);
        FakeStream s;
        s.limit = 0;
        write(&s);
        CR_CHECK(wc.ctx().failed);
    };
    fails([](FakeStream* s) { ex<WriteFieldFn>(1222)(s, 0, 32); });
    fails([](FakeStream* s) { ex<void(void*)>(1225)(s); });
    fails([](FakeStream* s) { ex<WriteFieldFn>(1235)(s, 1, 11); });
    fails([](FakeStream* s) { ex<WriteFieldFn>(1236)(s, 1, 8); });
    fails([](FakeStream* s) { ex<WriteFieldFn>(1059)(s, 1, 9); });
    fails([](FakeStream* s) { ex<WriteFieldFn>(1060)(s, 1, 9); });
}

/* V280: 1058 refuses a byte count larger than the capacity it gave the game. */
void test_V280_oversized_save_count() {
    REQUIRE_EXPORT(writeSave, WriteSaveFn, 1058);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    int client = 0;
    set_extended(false);
    std::vector<uint8_t> buf(0x20000, 0);
    for (int32_t capacity : {0x800, 0x20000}) {
        reset_file_fakes();
        make_player(300);
        const int32_t cap = capacity < 0xFFFF ? capacity : 0xFFFF;
        g_save_image = d2s_header(0x69, "Rogue", 10, static_cast<size_t>(cap) + 1);
        int32_t n = 5;
        CR_CHECK_EQ(writeSave(nullptr, &g_player, buf.data(), &n, capacity, 0), 1);
        CR_CHECK_EQ(n, 0);
        CR_CHECK_EQ(buf[0x1B], 10);
        CR_CHECK(log_has('E', "Character save failed before the disk write"));
        finish(&client);
        CR_CHECK_EQ(g_abort_calls, 1);
        CR_CHECK_EQ(g_commit_calls, 0);

        reset_file_fakes();
        make_player(10);
        g_save_image = d2s_header(0x69, "Rogue", 10, static_cast<size_t>(cap));
        CR_CHECK_EQ(writeSave(nullptr, &g_player, buf.data(), &n, capacity, 0), 0);
        CR_CHECK_EQ(n, cap);
    }
}

/* V281: 1215 names the rejected file even though its cleanup releases the client stream that holds it. */
void test_V281_rejected_save_is_named() {
    REQUIRE_EXPORT(process, ProcessFn, 1215);
    set_extended(false);
    reset_file_fakes();
    auto upload = d2s_header(0x69, "Rogue", 10);
    FakeSaveStream streams[1] = {{upload.data(), 403, 0}};
    FakeClient client;
    client.streams = streams;
    client.count = 1;
    g_cleanup_releases = &upload;
    g_orig_body = &body_fail_read;
    void* out = nullptr;
    CR_CHECK_EQ(process(nullptr, &client, upload.data(), 403, &out, nullptr, 0, 0, 0x69), kResultBadSave);
    CR_CHECK_EQ(g_free_unit_calls, 1);
    CR_CHECK_EQ(g_reset_client_calls, 1);
    CR_CHECK(log_has('E', "File \"Rogue.d2s\" was left unchanged."));
    g_cleanup_releases = nullptr;
}

/* V282: without the abort function saving is refused up front, and 1221 does not claim it cancelled. */
void test_V282_abort_binding_required() {
    g_ext = false;
    g_log.clear();
    ol::cr::Bindings nb;
    setup_bindings(nb, "game.fn.save_batch_abort");
    ol::cr::ExportTable et;
    register_fake_widestats(et);
    ol_cr_register_saves(et.get(), nb.get());
    expect_saving_refused("game.fn.save_batch_abort");
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

/* V283: a failure holds until 1221 reads it, whatever order the batch's writes come in. */
void test_V283_failed_batch_holds_until_finished() {
    REQUIRE_EXPORT(writeSave, WriteSaveFn, 1058);
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(exp, SectionFn, 1217);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    set_extended(false);
    reset_file_fakes();
    make_player(10);
    std::vector<uint8_t> buf(0x200, 0);
    auto page = stash_page(0, 68, 0);
    int client = 0;
    auto character = [&](bool ok) {
        g_save_image = d2s_header(0x69, "Rogue", 10);
        g_orig_ret = ok ? 0 : 6;
        int32_t n = 0;
        CR_CHECK_EQ(writeSave(nullptr, &g_player, buf.data(), &n, 0x800, 0), ok ? 0 : 6);
    };
    auto section = [&](bool isAdv, bool ok) {
        g_orig_ret = ok ? 68 : 0;
        CR_CHECK_EQ(isAdv ? adv(nullptr, &g_player, page.data(), 0) : exp(nullptr, &g_player, page.data()),
                    ok ? 68 : 0);
    };
    auto finishes = [&](bool commits) {
        g_commit_calls = g_abort_calls = 0;
        finish(&client);
        CR_CHECK_EQ(g_commit_calls, commits ? 1 : 0);
        CR_CHECK_EQ(g_abort_calls, commits ? 0 : 1);
    };
    for (bool isAdv : {true, false}) {
        section(isAdv, false);
        character(true);
        finishes(false);
        section(isAdv, true);
        finishes(true);
    }
    character(false);
    finishes(false);
    finishes(true);

    section(true, false);
    character(true);
    section(true, true);
    finishes(false);
    character(true);
    section(true, true);
    finishes(true);
}

/* V284: 1227 and 1230 fail the write for a unit without a stat list instead of writing an empty section. */
void test_V284_missing_stat_list_fails_write() {
    REQUIRE_EXPORT(player, WriteStatsFn, 1227);
    REQUIRE_EXPORT(pet, void(void*, void*), 1230);
    set_extended(false);
    reset_file_fakes();
    FakeUnit unit;
    {
        CtxScope wc(tls().write, false);
        std::vector<uint8_t> out(64, 0xEE);
        uint8_t* cur = out.data();
        CR_CHECK_EQ(player(nullptr, &unit, &cur, out.data() + out.size()), 1);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(cur == out.data());
        CR_CHECK_EQ(out[0], 0xEE);
    }
    {
        CtxScope wc(tls().write, false);
        FakeStream s;
        pet(&unit, &s);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(s.error != 0);
        CR_CHECK_EQ(s.pos, size_t{0});
    }
}

/* V285: 1213 and 1218 forward every argument the game passes; 1213 returns the original's result. */
void test_V285_stack_arguments() {
    REQUIRE_EXPORT(intro, IntroFn, 1213);
    REQUIRE_EXPORT(ser, SerializeFn, 1218);
    set_extended(false);
    reset_file_fakes();
    int a1 = 0, player = 0, a3 = 0, item = 0, object = 0;
    uint8_t buffer[16] = {};
    uint8_t* cur = buffer;

    for (int32_t result : {3, 1, 0}) {
        std::fill(std::begin(g_intro_args), std::end(g_intro_args), uintptr_t{0});
        g_orig_ret = result;
        CR_CHECK_EQ(intro(&a1, &player, &a3, &cur, buffer + sizeof(buffer)), result);
        const uintptr_t want[5] = {reinterpret_cast<uintptr_t>(&a1), reinterpret_cast<uintptr_t>(&player),
                                   reinterpret_cast<uintptr_t>(&a3), reinterpret_cast<uintptr_t>(&cur),
                                   reinterpret_cast<uintptr_t>(buffer + sizeof(buffer))};
        for (size_t i = 0; i < 5; ++i) CR_CHECK_EQ(g_intro_args[i], want[i]);
    }

    for (int32_t forSave : {0, 1}) {
        std::fill(std::begin(g_serialize_args), std::end(g_serialize_args), uintptr_t{0});
        g_orig_ret = 40;
        // Values above 32 bits show the whole register or slot is forwarded.
        CR_CHECK_EQ(ser(&item, buffer, int64_t{0x100004000}, forSave, intptr_t{0x100000051}, intptr_t{0x100000062},
                        &object),
                    40);
        const uintptr_t want[7] = {reinterpret_cast<uintptr_t>(&item), reinterpret_cast<uintptr_t>(buffer),
                                   uintptr_t{0x100004000},
                                   static_cast<uintptr_t>(forSave), 0x100000051, 0x100000062,
                                   reinterpret_cast<uintptr_t>(&object)};
        for (size_t i = 0; i < 7; ++i) CR_CHECK_EQ(g_serialize_args[i], want[i]);
    }

    ol::cr::Bindings sparse;
    Binder sb{sparse};
    bind_logs(sb);
    bind_layout(sb);
    resolve_bindings(sparse.get(), nullptr);
    reset_file_fakes();
    {
        CtxScope wc(tls().write, false);
        CR_CHECK_EQ(intro(nullptr, nullptr, nullptr, &cur, buffer), 1);
        CR_CHECK(wc.ctx().failed);
    }
    resolve_bindings(g_bindings->get(), g_exports);
    reset_file_fakes();
}

/* V288: 1213 stamps only a header version that ends inside the write buffer. */
void test_V288_intro_header_bounds() {
    REQUIRE_EXPORT(intro, IntroFn, 1213);
    set_extended(false);
    reset_file_fakes();
    uint8_t hdr[16] = {};
    uint8_t* cur = hdr;
    for (size_t room : {size_t{7}, size_t{8}}) {
        wr32(hdr + 4, 0x1234);
        g_orig_ret = 0;
        CtxScope wc(tls().write, false);
        CR_CHECK_EQ(intro(nullptr, nullptr, nullptr, &cur, hdr + room), room < 8 ? 1 : 0);
        CR_CHECK_EQ(rd32(hdr + 4), room < 8 ? 0x1234u : kRetailVersion);
        CR_CHECK_EQ(wc.ctx().failed, room < 8);
    }
    reset_file_fakes();
}

/* V286: 1141 forwards the flag the game passes with the name. */
void test_V286_cached_save_flag() {
    REQUIRE_EXPORT(f, FindCachedFn, 1141);
    reset_file_fakes();
    FakeCache cache;
    FakeCacheEntry hit;
    g_cache_hit = &hit;
    for (intptr_t flag : {intptr_t{1}, intptr_t{0}, intptr_t{0x10000005A}}) {
        g_find_flag = -1;
        CR_CHECK(f(&cache, "Foo.d2s", flag) == &hit);
        CR_CHECK_EQ(g_find_flag, flag);
    }
    g_cache_hit = nullptr;
    reset_file_fakes();
}

/* V287: a refused item zeroes the 32-bit out value and nothing next to it. */
void test_V287_decode_refusal_width() {
    REQUIRE_EXPORT(f, DecodeFn, 1211);
    reset_fakes();
    auto wide = item_bytes(0x00880010u, 5);
    int32_t slot[2] = {7, 0x5A5A5A5A};
    int32_t err = 0;
    CtxScope rc(tl_read_context, false);
    CR_CHECK_EQ(f(nullptr, wide.data(), 13, 1, &slot[0], 0x69, &err), 0u);
    CR_CHECK_EQ(g_orig_calls, 0);
    CR_CHECK_EQ(slot[0], 0);
    CR_CHECK_EQ(slot[1], 0x5A5A5A5A);
    CR_CHECK_EQ(f(nullptr, wide.data(), 13, 1, nullptr, 0x69, nullptr), 0u);
    reset_fakes();
}

/* ===================================================================== */
/* Unbound bindings                                                       */
/* ===================================================================== */

/* V199: with only logs and layout bound, the exports log or fail cleanly and never crash. */
void test_V199_unbound_bindings() {
    ol::cr::Bindings sparse;
    Binder sb{sparse};
    bind_logs(sb);
    bind_layout(sb);
    resolve_bindings(sparse.get(), nullptr);
    reset_fakes();

    void* it = &g_custom_item;
    uint32_t count = 5;
    auto* items = ex<ReadItemsFn>(1043);
    auto* place = ex<PlaceFn>(1044);
    if (items && place) {
        g_orig_body = &body_place_custom;
        CR_CHECK_EQ(items(nullptr, nullptr, nullptr, 0x69, 0, 0, &count), 1);
        CR_CHECK_EQ(g_orig_calls, 0);
        tls().pageScopeOpen = true;
        CR_CHECK_EQ(place(nullptr, nullptr, &it, nullptr), kResultItemRejected);
        CR_CHECK(log_has('E', "no custom player inventory provider"));
        tls().pageScopeOpen = false;
    }
    if (auto* rd = ex<ReadFieldFn>(1207)) {
        CtxScope rc(tl_read_context, true);
        FakeStream s;
        rd(&s, 32);
        CR_CHECK(s.error != 0);
    }
    if (auto* wr = ex<WriteFieldFn>(1222)) {
        FakeStream s;
        wr(&s, 0, 32);
        CR_CHECK(s.error != 0);
    }
    if (auto* dec = ex<DecodeFn>(1211)) {
        auto retail = item_bytes(0x00800010u, -1);
        int32_t err = 0;
        int32_t value = 0;
        CR_CHECK_EQ(dec(nullptr, retail.data(), 12, 1, &value, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
    }
    if (auto* stats = ex<void(void*, void*, void*)>(1224)) {
        CtxScope wc(tls().write, true);
        FakeStatList list;
        list.set(7, 0, 1);
        FakeUnit unit;
        FakeStream s;
        stats(&unit, &s, &list);
        CR_CHECK(!wc.ctx().failed);
        CR_CHECK_EQ(s.pos, size_t{0});
    }
    if (auto* ser = ex<SerializeFn>(1218)) {
        CtxScope wc(tls().write, true);
        CR_CHECK_EQ(ser(nullptr, nullptr, 0, 1, 0, 0, nullptr), 0);
        CR_CHECK(wc.ctx().failed);
    }
    if (auto* id = ex<SetUniqueFn>(1208)) {
        CtxScope wc(tls().write, true);
        FakeStream s;
        write_id(id, 300, &s);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK_EQ(s.pos, size_t{0});
    }
    resolve_bindings(g_bindings->get(), g_exports);
}

/* V289: a configured add_shared_tabs the game cannot be given refuses every save. */
void test_V289_unapplied_shared_tabs_refuse_saving() {
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    constexpr const char* kField = "game.field.launch_params.extra_shared_tabs";
    set_extended(false);
    finish(nullptr);
    for (bool bound : {false, true}) {
        for (int32_t tabs : {0, 2}) {
            ol::cr::Bindings nb;
            setup_bindings(nb);
            nb.set_fn("core.settings.add_shared_tabs", reinterpret_cast<void (*)(void)>(&fake_extra_tabs));
            if (bound) nb.set_field("game.field.launch_params.extra_shared_tabs", 8);
            g_extra_tabs = tabs;
            g_log.clear();
            resolve_bindings(nb.get(), g_exports);
            const bool refused = !bound && tabs > 0;
            CR_CHECK_EQ(log_has('E', saving_disabled(kField).c_str()), refused);
            reset_file_fakes();
            auto page = stash_page(0, 68, 0);
            g_orig_ret = 68;
            CR_CHECK_EQ(adv(nullptr, nullptr, page.data(), 0), refused ? 0 : 68);
            finish(nullptr);
            CR_CHECK_EQ(g_commit_calls, refused ? 0 : 1);
            CR_CHECK_EQ(g_abort_calls, refused ? 1 : 0);
        }
    }
    g_extra_tabs = 0;
    resolve_bindings(g_bindings->get(), g_exports);
}

/* V290: a save that writes fewer tab pages than the loaded stash holds is cancelled. */
void test_V290_truncated_stash_refused() {
    REQUIRE_EXPORT(load, StashFn, 1214);
    REQUIRE_EXPORT(adv, AdvSectionFn, 1216);
    REQUIRE_EXPORT(chronicle, SectionFn, 1217);
    REQUIRE_EXPORT(finish, FinishFn, 1221);
    set_extended(false);
    finish(nullptr);

    std::vector<std::vector<uint8_t>> pages(7, empty_tab(0x69, 0));
    pages.push_back(empty_tab(0x69, 1));
    pages.push_back(stash_page(0x69, 148, 2));
    auto ch = d2s_header(0x69, "Rogue", 1);
    std::vector<FakeSaveStream> s{{ch.data(), 403, 0}};
    for (const auto& p : pages) s.push_back({p.data(), static_cast<uint32_t>(p.size()), 0});
    FakeClient client;
    client.streams = s.data();
    client.count = static_cast<int32_t>(s.size());
    static FakeUnit player;
    reset_file_fakes();
    CR_CHECK_EQ(load(nullptr, &client, &player), 0);

    auto save = [&](int tabPages) {
        reset_file_fakes();
        g_log.clear();
        g_orig_ret = 68;
        for (int i = 0; i < tabPages; ++i) {
            auto page = stash_page(0, 68, 0);
            CR_CHECK_EQ(adv(nullptr, nullptr, page.data(), 0), 68);
        }
        auto page = stash_page(0, 68, 2);
        CR_CHECK_EQ(chronicle(nullptr, nullptr, page.data()), 68);
        finish(&client);
    };
    for (int tabPages : {1, 7}) {
        save(tabPages);
        CR_CHECK_EQ(g_commit_calls, 0);
        CR_CHECK_EQ(g_abort_calls, 1);
        CR_CHECK(log_has('E', "of the 8 tab pages the stash holds"));
    }
    save(8);
    CR_CHECK_EQ(g_commit_calls, 1);
    save(10);
    CR_CHECK_EQ(g_commit_calls, 1);
    save(8);
    CR_CHECK_EQ(g_commit_calls, 0);

    reset_file_fakes();
    finish(&client);
    CR_CHECK_EQ(g_commit_calls, 1);
    resolve_bindings(g_bindings->get(), g_exports);
}

using ReadPlayerStatIdFn = uint32_t(void*, uint32_t, uint64_t, uint64_t);

struct CharSelectTestState {
    ReadPlayerStatIdFn* readStatId = nullptr;
    std::vector<uint8_t> file;
    size_t headerLen = 0;
    size_t skillBytes = 30;
    bool truncated = false;
    bool alignedIf = false;
    bool alignedJm = false;
    std::vector<std::pair<uint32_t, uint32_t>> decodedStats;
};

CharSelectTestState* g_charselect = nullptr;

void body_charselect_extended_summary() {
    auto* cs = g_charselect;
    CR_CHECK(cs != nullptr);
    if (!cs) return;

    int32_t savedRet = g_orig_ret;
    g_orig_ret = static_cast<int32_t>(cs->file.size());
    uint32_t previewed = ex<PreviewFn>(1219)(nullptr, cs->file.data(), nullptr, 0);
    g_orig_ret = savedRet;
    CR_CHECK_EQ(previewed, static_cast<uint32_t>(cs->file.size()));

    size_t off = cs->headerLen;
    CR_CHECK(off + 2 <= cs->file.size());
    CR_CHECK_EQ(cs->file[off], static_cast<uint8_t>('g'));
    CR_CHECK_EQ(cs->file[off + 1], static_cast<uint8_t>('f'));
    off += 2;

    FakeStream st;
    size_t rem = cs->file.size() - off;
    CR_CHECK(rem <= sizeof(st.bytes));
    std::memcpy(st.bytes, cs->file.data() + off, rem);
    st.limit = rem * 8;
    st.pos = 0;

    cs->decodedStats.clear();
    for (;;) {
        uint32_t stat = cs->readStatId(&st, 9, 0, 0);
        if (stat == 65535u) break;
        auto it = g_isc.find(stat);
        CR_CHECK(it != g_isc.end());
        if (it == g_isc.end()) break;
        if (it->second.csvParam > 0) fake_bit_read(&st, it->second.csvParam);
        uint32_t val = fake_bit_read(&st, it->second.csvBits);
        cs->decodedStats.push_back({stat, val});
    }

    if (cs->truncated) return;

    size_t bytePos = (st.pos + 7) / 8;
    cs->alignedIf = (bytePos + 2 <= rem && st.bytes[bytePos] == 'i' && st.bytes[bytePos + 1] == 'f');
    size_t jmPos = bytePos + 2 + cs->skillBytes;
    cs->alignedJm = (jmPos + 2 <= rem && st.bytes[jmPos] == 'J' && st.bytes[jmPos + 1] == 'M');
}

void test_V291_charselect_extended_gf_alignment() {
    REQUIRE_EXPORT(summary, SummaryFn, 1063);

    ol::cr::Bindings otherBindings;
    otherBindings.set_fn("game.fn.bit_reader_read", reinterpret_cast<void (*)(void)>(&fake_bit_read_4));
    otherBindings.set_field("game.field.bit_reader.overflow", static_cast<intptr_t>(offsetof(FakeStream, error)));
    otherBindings.set_const("game.const.player_stat_id_terminator", 0x1FF);
    ol::cr::ExportTable otherExports;
    ol_cr_register_other(otherExports.get(), otherBindings.get());
    auto* readStatId = otherExports.find_by_ordinal<ReadPlayerStatIdFn>(1229);
    CR_CHECK(readStatId != nullptr);
    if (!readStatId) return;

    reset_fakes();
    set_extended(true);
    isc(0, csv(10));
    isc(1, csv(10));
    isc(2, csv(10));
    isc(3, csv(10));
    isc(6, csv(21));
    isc(7, csv(21));
    isc(12, csv(7));
    isc(13, csv(32));
    isc(600, csv(12));

    auto build_file = [&](const std::vector<BaseStat>& stats, bool truncate) {
        auto file = d2s_header(kExtendedVersion, "Hero", 85);
        bool ok = false;
        auto gf = gf_bytes(stats, true, false, &ok);
        CR_CHECK(ok);
        if (truncate) {
            // Strip the 16-bit 0xFFFF terminator so #1229 hits stream overflow.
            CR_CHECK(gf.size() >= 4);
            gf.resize(gf.size() - 2);
            file.insert(file.end(), gf.begin(), gf.end());
        } else {
            file.insert(file.end(), gf.begin(), gf.end());
            file.push_back('i');
            file.push_back('f');
            file.insert(file.end(), 30, 0x01);
            file.push_back('J');
            file.push_back('M');
            file.push_back(0x00);
            file.push_back(0x00);
        }
        wr32(file.data() + 8, static_cast<uint32_t>(file.size()));
        return file;
    };

    // Case 1: populated hero stat list (strength/energy/dex/vit/HP/level/XP + wide stat >= 512).
    {
        ol_cr_other_set_player_format(nullptr);
        ol_cr_other_set_player_stats_read_failed(false);
        reset_file_fakes();
        std::vector<BaseStat> heroStats{
            {0, 0, 120}, {1, 0, 45}, {2, 0, 95}, {3, 0, 210},
            {6, 0, 1450}, {7, 0, 1500}, {12, 0, 85}, {13, 0, 123456789}, {600, 0, 777},
        };
        CharSelectTestState cs;
        cs.readStatId = readStatId;
        cs.headerLen = 403;
        cs.file = build_file(heroStats, false);
        g_charselect = &cs;
        g_orig_ret = 1;
        g_orig_body = &body_charselect_extended_summary;

        FakeSummary s;
        s.level = 0;
        CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 1);
        CR_CHECK_EQ(s.level, 255);
        CR_CHECK(cs.alignedIf);
        CR_CHECK(cs.alignedJm);
        CR_CHECK(!ol_cr_other_get_player_stats_read_failed());
        CR_CHECK_EQ(cs.decodedStats.size(), heroStats.size());
        for (size_t i = 0; i < heroStats.size(); ++i) {
            CR_CHECK_EQ(cs.decodedStats[i].first, heroStats[i].stat);
            CR_CHECK_EQ(cs.decodedStats[i].second, static_cast<uint32_t>(heroStats[i].value));
        }
        g_charselect = nullptr;
    }

    // Case 2: minimal stat list (empty gf section with 0xFFFF terminator only).
    {
        ol_cr_other_set_player_format(nullptr);
        ol_cr_other_set_player_stats_read_failed(false);
        reset_file_fakes();
        CharSelectTestState cs;
        cs.readStatId = readStatId;
        cs.headerLen = 403;
        cs.file = build_file({}, false);
        g_charselect = &cs;
        g_orig_ret = 1;
        g_orig_body = &body_charselect_extended_summary;

        FakeSummary s;
        s.level = 1;
        CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 1);
        CR_CHECK_EQ(s.level, 1);
        CR_CHECK(cs.alignedIf);
        CR_CHECK(cs.alignedJm);
        CR_CHECK(!ol_cr_other_get_player_stats_read_failed());
        CR_CHECK_EQ(cs.decodedStats.size(), size_t{0});
        g_charselect = nullptr;
    }

    // Case 3: truncated gf stream causes #1229 overflow -> tl_read_context->failed -> #1063 returns 0.
    {
        ol_cr_other_set_player_format(nullptr);
        ol_cr_other_set_player_stats_read_failed(false);
        reset_file_fakes();
        CharSelectTestState cs;
        cs.readStatId = readStatId;
        cs.headerLen = 403;
        cs.truncated = true;
        cs.file = build_file({{0, 0, 30}, {6, 0, 500}}, true);
        g_charselect = &cs;
        g_orig_ret = 1;
        g_orig_body = &body_charselect_extended_summary;

        FakeSummary s;
        s.level = 0;
        CR_CHECK_EQ(summary(nullptr, &s, nullptr, nullptr, nullptr), 0);
        CR_CHECK_EQ(s.level, 0);
        CR_CHECK(ol_cr_other_get_player_stats_read_failed());
        g_charselect = nullptr;
    }

    set_extended(false);
    g_orig_body = nullptr;
}

/* V292: 1208 returns with r14 == writer across normal writes and every early-return path. */
void test_V292_set_unique_r14_contract() {
    REQUIRE_EXPORT(f, SetUniqueFn, 1208);
    reset_fakes();
    for (bool wide : {false, true}) {
        CtxScope wc(tls().write, wide);
        FakeStream s;
        call_1208(f, id_item(300), &s, 0x3bf);
        CR_CHECK(!wc.ctx().failed);
        CR_CHECK_EQ(s.error, 0);
        CR_CHECK_EQ(s.pos, wide ? size_t{16} : size_t{12});
    }
    {
        CtxScope wc(tls().write, true);
        FakeStream s;
        call_1208(f, id_item(-1), &s, 0x3bf);
        CR_CHECK(!wc.ctx().failed);
        CR_CHECK_EQ(s.error, 0);
        CR_CHECK_EQ(s.pos, size_t{16});
    }
    for (bool wide : {false, true}) {
        CtxScope wc(tls().write, wide);
        FakeStream s;
        call_1208(f, id_item(wide ? 0x8000 : 0xFFF), &s, 0x3bf);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(s.error != 0);
        CR_CHECK_EQ(s.pos, size_t{0});
    }
    {
        CtxScope wc(tls().write, true);
        FakeStream s;
        call_1208(f, nullptr, &s, 0x3bf);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(s.error != 0);
        CR_CHECK_EQ(s.pos, size_t{0});
    }
    {
        CtxScope wc(tls().write, true);
        FakeUnit noData{};
        noData.kind = kKindItem;
        noData.data = nullptr;
        FakeStream s;
        call_1208(f, &noData, &s, 0x3bf);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK(s.error != 0);
        CR_CHECK_EQ(s.pos, size_t{0});
    }
    {
        ol::cr::Bindings nb;
        setup_bindings(nb, "game.fn.bit_writer_write");
        resolve_bindings(nb.get(), g_exports);
        CtxScope wc(tls().write, true);
        FakeStream s;
        call_1208(f, id_item(300), &s, 0x3bf);
        CR_CHECK(wc.ctx().failed);
        CR_CHECK_EQ(s.pos, size_t{0});
        resolve_bindings(g_bindings->get(), g_exports);
    }
}

std::string g_fake_handle_path;
void* g_fake_handle_holder = nullptr;
bool fake_handle_path(void* holder, char* buf, size_t cap) {
    if (!holder || holder != g_fake_handle_holder || g_fake_handle_path.empty() || !buf || cap == 0)
        return false;
    if (g_fake_handle_path.size() + 1 > cap) return false;
    std::memcpy(buf, g_fake_handle_path.c_str(), g_fake_handle_path.size() + 1);
    return true;
}

std::string g_fake_save_dir;
const char* fake_active_save_dir() {
    return g_fake_save_dir.empty() ? nullptr : g_fake_save_dir.c_str();
}

void write_bytes_file(const std::filesystem::path& p, const std::string& content) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string read_bytes_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// V293: stale .d2rl sidecar cleanup on 1061+1062 rewrite and 1360 delete.
void test_V293_sidecar_cleanup() {
    REQUIRE_EXPORT(wr, WriteD2sFn, 1061);
    REQUIRE_EXPORT(cl, int32_t(void*), 1062);
    REQUIRE_EXPORT(del, int32_t(const char*), 1360);

    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "ol_saves_sidecar_cleanup_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    CR_CHECK(!ec);

    struct DirGuard {
        fs::path p;
        ~DirGuard() {
            std::error_code e;
            fs::remove_all(p, e);
            g_fake_handle_path.clear();
            g_fake_handle_holder = nullptr;
            g_fake_save_dir.clear();
            resolve_bindings(g_bindings->get(), g_exports);
        }
    } guard{dir};

    ol::cr::Bindings b;
    setup_bindings(b);
    Binder binder{b};
    bind_fn(binder, "core.fs.handle_path", &fake_handle_path);
    resolve_bindings(b.get(), g_exports);

    auto path_utf8 = [](const fs::path& p) -> std::string {
        const auto u = p.u8string();
        return std::string(reinterpret_cast<const char*>(u.data()), u.size());
    };

    auto img = d2s_header(0x69, "Hero", 1);
    uint32_t written = 0;
    int holder = 0;

    // 1. Known-good (.d2s, .d2rl) pair rewritten via 1061+1062 removes sibling .d2rl.
    {
        reset_file_fakes();
        const fs::path d2s = dir / "Hero.d2s";
        const fs::path d2rl = dir / "Hero.d2rl";
        write_bytes_file(d2s, "d2s-bytes");
        write_bytes_file(d2rl, "valid-d2rl-sidecar");
        g_fake_handle_holder = &holder;
        g_fake_handle_path = path_utf8(d2s);
        g_orig_ret = 0;
        g_written = static_cast<uint32_t>(img.size());
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
        CR_CHECK(fs::exists(d2rl));
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(!fs::exists(d2rl));
        CR_CHECK(fs::exists(d2s));
        CR_CHECK(log_has('I', "Removed stale .d2rl sidecar"));
    }

    // 2. Failed write in 1061 (Windows error or short write) followed by 1062 preserves .d2rl.
    {
        reset_file_fakes();
        const fs::path d2s = dir / "Hero.d2s";
        const fs::path d2rl = dir / "Hero.d2rl";
        write_bytes_file(d2s, "d2s-bytes");
        write_bytes_file(d2rl, "keep-me");
        g_fake_handle_holder = &holder;
        g_fake_handle_path = path_utf8(d2s);
        g_orig_ret = 112;
        g_written = 0;
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 112);
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(fs::exists(d2rl));
        CR_CHECK_EQ(read_bytes_file(d2rl), std::string("keep-me"));

        g_log.clear();
        g_orig_ret = 0;
        g_written = 100;
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(fs::exists(d2rl));
        CR_CHECK_EQ(read_bytes_file(d2rl), std::string("keep-me"));

        // Handle reuse after a failed 1061+1062 removes .d2rl once a new write succeeds.
        g_log.clear();
        g_orig_ret = 0;
        g_written = static_cast<uint32_t>(img.size());
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(!fs::exists(d2rl));
    }

    // 3. Missing .d2rl (fresh create) rewritten via 1061+1062 succeeds cleanly with no sidecar log.
    {
        reset_file_fakes();
        const fs::path d2s = dir / "Fresh.d2s";
        const fs::path d2rl = dir / "Fresh.d2rl";
        write_bytes_file(d2s, "fresh-d2s");
        fs::remove(d2rl, ec);
        g_fake_handle_holder = &holder;
        g_fake_handle_path = path_utf8(d2s);
        g_orig_ret = 0;
        g_written = static_cast<uint32_t>(img.size());
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(!fs::exists(d2rl));
        CR_CHECK(g_log.empty());
    }

    // 4. Mismatched / junk .d2rl (including uppercase .D2S path) rewritten via 1061+1062 is removed.
    {
        reset_file_fakes();
        const fs::path d2s = dir / "Junk.D2S";
        const fs::path d2rl = dir / "Junk.d2rl";
        write_bytes_file(d2s, "new-d2s");
        write_bytes_file(d2rl, "\xDE\xAD\xBE\xEFjunk");
        g_fake_handle_holder = &holder;
        g_fake_handle_path = path_utf8(d2s);
        g_orig_ret = 0;
        g_written = static_cast<uint32_t>(img.size());
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(!fs::exists(d2rl));
        CR_CHECK(log_has('I', "Removed stale .d2rl sidecar"));
    }

    // 5. Fallback via core.fn.active_save_directory when core.fs.handle_path is unbound.
    {
        ol::cr::Bindings fallbackBindings;
        setup_bindings(fallbackBindings);
        Binder fb{fallbackBindings};
        bind_fn(fb, "core.fn.active_save_directory", &fake_active_save_dir);
        resolve_bindings(fallbackBindings.get(), g_exports);

        reset_file_fakes();
        g_fake_save_dir = path_utf8(dir);
        const fs::path d2rl = dir / "Hero.d2rl";
        write_bytes_file(d2rl, "stale-via-savedir");
        g_orig_ret = 0;
        g_written = static_cast<uint32_t>(img.size());
        CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
        CR_CHECK_EQ(cl(&holder), 0);
        CR_CHECK(!fs::exists(d2rl));
        CR_CHECK(log_has('I', "Removed stale .d2rl sidecar"));

        resolve_bindings(b.get(), g_exports);
    }

    // 6. Symlink .d2rl is never followed or removed.
    {
        reset_file_fakes();
        const fs::path target = dir / "symlink_target.txt";
        const fs::path d2s = dir / "LinkChar.d2s";
        const fs::path d2rl = dir / "LinkChar.d2rl";
        write_bytes_file(target, "do-not-delete");
        write_bytes_file(d2s, "d2s");
        fs::create_symlink(target, d2rl, ec);
        if (!ec) {
            g_fake_handle_holder = &holder;
            g_fake_handle_path = path_utf8(d2s);
            g_orig_ret = 0;
            g_written = static_cast<uint32_t>(img.size());
            CR_CHECK_EQ(wr(&holder, img.data(), static_cast<uint32_t>(img.size()), &written), 0);
            CR_CHECK_EQ(cl(&holder), 0);
            CR_CHECK(fs::is_symlink(fs::symlink_status(d2rl, ec)));
            CR_CHECK(fs::exists(target));
            CR_CHECK_EQ(del(path_utf8(d2s).c_str()), 0);
            CR_CHECK(fs::is_symlink(fs::symlink_status(d2rl, ec)));
            CR_CHECK(fs::exists(target));
        }
    }

    // 7. 1360 DeleteCharacterSaveFile removes sibling .d2rl when present and succeeds when absent.
    {
        reset_file_fakes();
        const fs::path d2s = dir / "Gone.d2s";
        const fs::path d2rl = dir / "Gone.d2rl";
        write_bytes_file(d2s, "d2s");
        write_bytes_file(d2rl, "sidecar");
        CR_CHECK_EQ(del(path_utf8(d2s).c_str()), 0);
        CR_CHECK_EQ(g_orig_calls, 1);
        CR_CHECK(!fs::exists(d2rl));
        CR_CHECK(log_has('I', "Removed .d2rl sidecar"));

        g_log.clear();
        CR_CHECK_EQ(del(path_utf8(d2s).c_str()), 0);
        CR_CHECK_EQ(g_orig_calls, 2);
        CR_CHECK(g_log.empty());
    }
}

std::map<const void*, std::string> g_fake_handle_paths;
bool fake_handle_paths(void* holder, char* buf, size_t cap) {
    if (!holder || !buf || cap == 0) return false;
    auto it = g_fake_handle_paths.find(holder);
    if (it == g_fake_handle_paths.end() || it->second.empty() || it->second.size() + 1 > cap)
        return false;
    std::memcpy(buf, it->second.c_str(), it->second.size() + 1);
    return true;
}

bool g_rebind_close_ran = false;
bool g_rebind_close_saw_inflight = false;
void orig_close_d2s_rebind(void*) {
    ++g_orig_calls;
    g_rebind_close_ran = true;
    resolve_bindings(g_bindings->get(), g_exports);
    g_rebind_close_saw_inflight = ol_cr_saves_has_inflight_writes();
}

// V295: ol_cr_saves_has_inflight_writes tracks active 1061/1062 calls and pending handles.
void test_V295_inflight_writes() {
    REQUIRE_EXPORT(wr, WriteD2sFn, 1061);
    REQUIRE_EXPORT(cl, int32_t(void*), 1062);

    struct ResetGuard {
        ~ResetGuard() {
            std::map<const void*, std::string>().swap(g_fake_handle_paths);
            resolve_bindings(g_bindings->get(), g_exports);
        }
    } guard;

    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    namespace fs = std::filesystem;
    auto path_utf8 = [](const fs::path& p) -> std::string {
        const auto u = p.u8string();
        return std::string(reinterpret_cast<const char*>(u.data()), u.size());
    };
    const fs::path dir = fs::temp_directory_path() / "ol_saves_inflight_test";

    ol::cr::Bindings b;
    setup_bindings(b);
    Binder binder{b};
    bind_fn(binder, "core.fs.handle_path", &fake_handle_paths);
    resolve_bindings(b.get(), g_exports);
    reset_file_fakes();

    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    int d2sHolder = 0;
    int d2iHolder = 0;
    g_fake_handle_paths[&d2sHolder] = path_utf8(dir / "Hero.d2s");
    g_fake_handle_paths[&d2iHolder] = path_utf8(dir / "SharedStashSoftCoreV2.d2i");

    auto d2sImg = d2s_header(0x69, "Hero", 1);
    auto d2iImg = stash_page(0x69, 0x80, 0);
    uint32_t written = 0;

    g_orig_ret = 0;
    g_written = 0;
    g_orig_calls = 0;
    g_write_d2s_saw_inflight = false;
    CR_CHECK_EQ(wr(nullptr, nullptr, 0, &written), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_write_d2s_saw_inflight);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    g_orig_calls = 0;
    g_close_d2s_saw_inflight = false;
    CR_CHECK_EQ(cl(nullptr), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_close_d2s_saw_inflight);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    g_orig_calls = 0;
    g_write_d2s_saw_inflight = false;
    g_written = static_cast<uint32_t>(d2sImg.size());
    CR_CHECK_EQ(wr(&d2sHolder, d2sImg.data(), static_cast<uint32_t>(d2sImg.size()), &written), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_write_d2s_saw_inflight);
    CR_CHECK(ol_cr_saves_has_inflight_writes());

    g_orig_calls = 0;
    g_write_d2s_saw_inflight = false;
    g_written = static_cast<uint32_t>(d2iImg.size());
    CR_CHECK_EQ(wr(&d2iHolder, d2iImg.data(), static_cast<uint32_t>(d2iImg.size()), &written), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_write_d2s_saw_inflight);
    CR_CHECK(ol_cr_saves_has_inflight_writes());

    g_orig_calls = 0;
    g_close_d2s_saw_inflight = false;
    CR_CHECK_EQ(cl(&d2sHolder), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_close_d2s_saw_inflight);
    CR_CHECK(ol_cr_saves_has_inflight_writes());

    g_orig_calls = 0;
    g_close_d2s_saw_inflight = false;
    CR_CHECK_EQ(cl(&d2iHolder), 0);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_close_d2s_saw_inflight);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    g_orig_ret = 112;
    g_written = 0;
    g_orig_calls = 0;
    g_write_d2s_saw_inflight = false;
    g_close_d2s_saw_inflight = false;
    CR_CHECK_EQ(wr(&d2sHolder, d2sImg.data(), static_cast<uint32_t>(d2sImg.size()), &written), 112);
    CR_CHECK_EQ(g_orig_calls, 1);
    CR_CHECK(g_write_d2s_saw_inflight);
    CR_CHECK(ol_cr_saves_has_inflight_writes());
    CR_CHECK_EQ(cl(&d2sHolder), 0);
    CR_CHECK_EQ(g_orig_calls, 2);
    CR_CHECK(g_close_d2s_saw_inflight);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    ol::cr::Bindings unboundClose;
    setup_bindings(unboundClose, "game.fn.CloseD2sFileWithEnvironment.original");
    Binder ub{unboundClose};
    bind_fn(ub, "core.fs.handle_path", &fake_handle_paths);
    resolve_bindings(unboundClose.get(), g_exports);
    reset_file_fakes();

    CR_CHECK(!ol_cr_saves_has_inflight_writes());
    g_orig_ret = 0;
    g_written = static_cast<uint32_t>(d2sImg.size());
    CR_CHECK_EQ(wr(&d2sHolder, d2sImg.data(), static_cast<uint32_t>(d2sImg.size()), &written), 0);
    CR_CHECK(g_write_d2s_saw_inflight);
    CR_CHECK(ol_cr_saves_has_inflight_writes());
    CR_CHECK_EQ(cl(&d2sHolder), 1);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    g_written = static_cast<uint32_t>(d2iImg.size());
    CR_CHECK_EQ(wr(&d2iHolder, d2iImg.data(), static_cast<uint32_t>(d2iImg.size()), &written), 0);
    CR_CHECK(ol_cr_saves_has_inflight_writes());
    resolve_bindings(g_bindings->get(), g_exports);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());

    ol::cr::Bindings rebindClose;
    setup_bindings(rebindClose);
    Binder rb{rebindClose};
    bind_fn(rb, "core.fs.handle_path", &fake_handle_paths);
    bind_fn(rb, "game.fn.CloseD2sFileWithEnvironment.original", &orig_close_d2s_rebind);
    resolve_bindings(rebindClose.get(), g_exports);
    reset_file_fakes();
    g_rebind_close_ran = false;
    g_rebind_close_saw_inflight = false;

    g_orig_ret = 0;
    g_written = static_cast<uint32_t>(d2sImg.size());
    CR_CHECK_EQ(wr(&d2sHolder, d2sImg.data(), static_cast<uint32_t>(d2sImg.size()), &written), 0);
    CR_CHECK(g_write_d2s_saw_inflight);
    CR_CHECK(ol_cr_saves_has_inflight_writes());
    CR_CHECK_EQ(cl(&d2sHolder), 0);
    CR_CHECK(g_rebind_close_ran);
    CR_CHECK(g_rebind_close_saw_inflight);
    CR_CHECK(!ol_cr_saves_has_inflight_writes());
}

struct StandaloneRoundTripState {
    uint32_t flags = 0;
    uint32_t affix = 0;
    int32_t fileIndex = 0;
    uint32_t rareName = 0;
    uint32_t statId = 0;
    int32_t statValue = 0;
    std::vector<uint8_t> bytes;
    uint32_t headerFlags = 0;
    size_t headerBits = 0;
    bool headerWide = false;
    uint32_t decodedFlags = 0;
    uint32_t decodedAffix = 0;
    uint32_t decodedIdentity = 0;
    uint32_t decodedRareName = 0;
    uint32_t decodedStatId = 0;
    uint32_t decodedStatVal = 0;
    uint32_t decodedStatEnd = 0;
    bool decodeWide = false;
};

StandaloneRoundTripState* g_standalone = nullptr;

void body_standalone_serialize() {
    auto* st = g_standalone;
    CR_CHECK(st != nullptr);
    if (!st) return;

    FakeItemData itemData{};
    itemData.flags = st->flags;
    itemData.fileIndex = st->fileIndex;
    FakeStatList statList{};
    statList.set(st->statId, 0, st->statValue);
    FakeUnit unit{};
    unit.kind = kKindItem;
    unit.data = &itemData;
    unit.statList = &statList;

    FakeStream out{};
    ex<WriteFieldFn>(1222)(&out, st->flags, 32);
    ex<WriteFieldFn>(1235)(&out, st->affix, 11);
    call_1208(ex<SetUniqueFn>(1208), &unit, &out);
    ex<WriteFieldFn>(1236)(&out, st->rareName, 8);
    ex<void(void*, void*, void*)>(1224)(&unit, &out, &statList);
    ex<void(void*)>(1225)(&out);

    size_t usedBytes = (out.pos + 7) / 8;
    st->bytes.assign(out.bytes, out.bytes + usedBytes);
    g_orig_ret = out.error == 0 ? static_cast<int32_t>(usedBytes) : 0;
}

void body_standalone_header() {
    auto* st = g_standalone;
    CR_CHECK(st != nullptr);
    if (!st) return;

    FakeStream in{};
    CR_CHECK(st->bytes.size() <= sizeof(in.bytes));
    std::memcpy(in.bytes, st->bytes.data(), st->bytes.size());
    in.limit = st->bytes.size() * 8;
    st->headerWide = tl_item_read.wide;
    st->headerFlags = ex<ReadFieldFn>(1207)(&in, 32);
    st->headerBits = in.pos;
    g_orig_ret = in.error == 0 ? static_cast<int32_t>((in.pos + 7) / 8) : 0;
}

void body_standalone_decode() {
    auto* st = g_standalone;
    CR_CHECK(st != nullptr);
    if (!st) return;

    FakeStream in{};
    CR_CHECK(st->bytes.size() <= sizeof(in.bytes));
    std::memcpy(in.bytes, st->bytes.data(), st->bytes.size());
    in.limit = st->bytes.size() * 8;
    st->decodeWide = tl_item_read.wide;
    st->decodedFlags = ex<ReadFieldFn>(1207)(&in, 32);
    st->decodedAffix = ex<ReadFieldFn>(1237)(&in, 11);
    st->decodedIdentity = ex<ReadFieldFn>(1209)(&in, 12);
    st->decodedRareName = ex<ReadFieldFn>(1238)(&in, 8);
    uint32_t idBits = tl_item_read.wide ? 16u : 9u;
    st->decodedStatId = fake_bit_read(&in, idBits);
    st->decodedStatVal = fake_bit_read(&in, 8);
    st->decodedStatEnd = fake_bit_read(&in, idBits);
    g_orig_ret = in.error == 0 ? static_cast<int32_t>((in.pos + 7) / 8) : 0;
}

void body_read_invalid_wide_identity() {
    FakeStream bad{};
    bad.put(0x8000u, 16);
    bad.pos = 0;
    ex<ReadFieldFn>(1209)(&bad, 12);
}

// V294: standalone 1218(forSave=1) -> 1212(fromSave=1) -> 1211(fromSave=1) symmetry and retail-save guard.
void test_V294_standalone_item_decode_symmetry() {
    REQUIRE_EXPORT(ser, SerializeFn, 1218);
    REQUIRE_EXPORT(hdr, HeaderFn, 1212);
    REQUIRE_EXPORT(dec, DecodeFn, 1211);

    g_isc.clear();
    isc(7, save(8));
    isc(600, save(8));

    std::vector<uint8_t> wideSerialized;
    std::vector<uint8_t> retailSerialized;

    // 1. Standalone extended round-trip (tl_read_context == nullptr, settings().extended == true).
    {
        ExtendedOn extendedOn;
        reset_fakes();
        StandaloneRoundTripState st{};
        st.flags = 0x00800010u;
        st.affix = 0x1234u;
        st.fileIndex = 0x1234;
        st.rareName = 0x1234u;
        st.statId = 600u;
        st.statValue = 42;
        g_standalone = &st;

        g_orig_body = &body_standalone_serialize;
        int32_t written = ser(nullptr, nullptr, 256, 1, 0, 0, nullptr);
        CR_CHECK(written > 0);
        CR_CHECK(g_orig_saw_write_wide);
        CR_CHECK_EQ(st.bytes.size(), static_cast<size_t>(written));
        CR_CHECK((rd32(st.bytes.data()) & kItemFormatBit) != 0u);
        CR_CHECK_EQ(st.bytes[4], kItemFormatByte);
        wideSerialized = st.bytes;

        g_orig_calls = 0;
        g_orig_body = &body_standalone_header;
        int32_t hdrBytes = hdr(nullptr, st.bytes.data(), static_cast<int64_t>(st.bytes.size()), 1, nullptr, 0x69);
        CR_CHECK_EQ(hdrBytes, 5);
        CR_CHECK_EQ(g_orig_calls, 1);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK(st.headerWide);
        CR_CHECK_EQ(st.headerFlags, 0x00800010u);
        CR_CHECK_EQ(st.headerBits, size_t{40});
        CR_CHECK(!tl_item_read.wide);
        CR_CHECK(!tl_item_read.failed);

        g_orig_calls = 0;
        g_orig_body = &body_standalone_decode;
        int32_t outVal = 0;
        int32_t err = 0;
        uint32_t decBytes = dec(nullptr, st.bytes.data(), static_cast<int64_t>(st.bytes.size()), 1, &outVal, 0x69, &err);
        CR_CHECK_EQ(decBytes, static_cast<uint32_t>(st.bytes.size()));
        CR_CHECK_EQ(g_orig_calls, 1);
        CR_CHECK_EQ(err, 0);
        CR_CHECK_EQ(outVal, 0x17E);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK(st.decodeWide);
        CR_CHECK_EQ(st.decodedFlags, 0x00800010u);
        CR_CHECK_EQ(st.decodedAffix, 0x1234u);
        CR_CHECK_EQ(st.decodedIdentity, 0x1234u);
        CR_CHECK_EQ(st.decodedRareName, 0x1234u);
        CR_CHECK_EQ(st.decodedStatId, 600u);
        CR_CHECK_EQ(st.decodedStatVal, 42u);
        CR_CHECK_EQ(st.decodedStatEnd, kWideStatEnd);
        CR_CHECK(!tl_item_read.wide);
        CR_CHECK(!tl_item_read.failed);

        // Standalone retail buffer still decodes non-wide when extended is enabled.
        reset_fakes();
        auto plain = item_bytes(0x00800010u, -1);
        g_orig_ret = 12;
        CR_CHECK_EQ(hdr(nullptr, plain.data(), static_cast<int64_t>(plain.size()), 1, nullptr, 0x69), 12);
        CR_CHECK(!g_orig_saw_item_wide);
        err = 0;
        CR_CHECK_EQ(dec(nullptr, plain.data(), static_cast<int64_t>(plain.size()), 1, &outVal, 0x69, &err), 12u);
        CR_CHECK(!g_orig_saw_item_wide);
        CR_CHECK_EQ(err, 0);

        // Standalone extended probe still rejects bad marker, old version, and truncated header.
        auto badMarker = item_bytes(0x00880010u, 4);
        auto oldWide = item_bytes(0x00880010u, 5, true);
        reset_fakes();
        g_orig_ret = 13;
        CR_CHECK_EQ(hdr(nullptr, badMarker.data(), 13, 1, nullptr, 0x69), 0);
        CR_CHECK_EQ(g_orig_calls, 0);
        outVal = 1;
        err = 0;
        CR_CHECK_EQ(dec(nullptr, badMarker.data(), 13, 1, &outVal, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(outVal, 0);
        CR_CHECK_EQ(g_orig_calls, 0);

        CR_CHECK_EQ(hdr(nullptr, oldWide.data(), static_cast<int64_t>(oldWide.size()), 1, nullptr, 0x60), 0);
        err = 0;
        CR_CHECK_EQ(dec(nullptr, oldWide.data(), static_cast<int64_t>(oldWide.size()), 1, &outVal, 0x60, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), 4, 1, nullptr, 0x69), 0);
        err = 0;
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), 4, 1, &outVal, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(g_orig_calls, 0);

        // Prior probe refusal must not poison subsequent valid standalone decodes.
        CR_CHECK(tl_item_read.failed);
        g_orig_ret = 13;
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, nullptr, 0x69), 13);
        err = 0;
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, &outVal, 0x69, &err), 13u);
        CR_CHECK_EQ(err, 0);
        CR_CHECK_EQ(g_orig_calls, 2);

        // Field reader failure during standalone wide decode still fails cleanly with tl_read_context == nullptr.
        reset_fakes();
        g_orig_ret = 13;
        g_orig_body = &body_read_invalid_wide_identity;
        err = 0;
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, &outVal, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK(!tl_item_read.wide);
        CR_CHECK(!tl_item_read.failed);
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, nullptr, 0x69), 0);
        CR_CHECK(!tl_item_read.wide);
        CR_CHECK(!tl_item_read.failed);

        g_standalone = nullptr;
    }

    // 2. Standalone retail mode (tl_read_context == nullptr, settings().extended == false).
    {
        set_extended(false);
        reset_fakes();
        g_orig_ret = 13;
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, nullptr, 0x69), 0);
        CR_CHECK_EQ(g_orig_calls, 0);
        int32_t outVal = 1;
        int32_t err = 0;
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, &outVal, 0x69, &err), 0u);
        CR_CHECK_EQ(err, 1);
        CR_CHECK_EQ(outVal, 0);
        CR_CHECK_EQ(g_orig_calls, 0);

        reset_fakes();
        StandaloneRoundTripState st{};
        st.flags = 0x00800010u;
        st.affix = 0x123u;
        st.fileIndex = 0x123;
        st.rareName = 0x7Fu;
        st.statId = 7u;
        st.statValue = 42;
        g_standalone = &st;

        g_orig_body = &body_standalone_serialize;
        int32_t written = ser(nullptr, nullptr, 256, 1, 0, 0, nullptr);
        CR_CHECK(written > 0);
        CR_CHECK(!g_orig_saw_write_wide);
        CR_CHECK((rd32(st.bytes.data()) & kItemFormatBit) == 0u);
        retailSerialized = st.bytes;

        g_orig_calls = 0;
        g_orig_body = &body_standalone_header;
        CR_CHECK_EQ(hdr(nullptr, st.bytes.data(), static_cast<int64_t>(st.bytes.size()), 1, nullptr, 0x69), 4);
        CR_CHECK_EQ(g_orig_calls, 1);
        CR_CHECK(!g_orig_saw_item_wide);
        CR_CHECK(!st.headerWide);
        CR_CHECK_EQ(st.headerFlags, 0x00800010u);
        CR_CHECK_EQ(st.headerBits, size_t{32});

        g_orig_calls = 0;
        g_orig_body = &body_standalone_decode;
        outVal = 0;
        err = 0;
        CR_CHECK_EQ(dec(nullptr, st.bytes.data(), static_cast<int64_t>(st.bytes.size()), 1, &outVal, 0x69, &err),
                    static_cast<uint32_t>(st.bytes.size()));
        CR_CHECK_EQ(g_orig_calls, 1);
        CR_CHECK_EQ(err, 0);
        CR_CHECK(!g_orig_saw_item_wide);
        CR_CHECK(!st.decodeWide);
        CR_CHECK_EQ(st.decodedFlags, 0x00800010u);
        CR_CHECK_EQ(st.decodedAffix, 0x123u);
        CR_CHECK_EQ(st.decodedIdentity, 0x123u);
        CR_CHECK_EQ(st.decodedRareName, 0x7Fu);
        CR_CHECK_EQ(st.decodedStatId, 7u);
        CR_CHECK_EQ(st.decodedStatVal, 42u);
        CR_CHECK_EQ(st.decodedStatEnd, kRetailStatEnd);
        g_standalone = nullptr;
    }

    // 3. Active retail save-read context must still reject wide items even with extended enabled.
    {
        ExtendedOn extendedOn;
        reset_fakes();
        g_orig_ret = 13;
        {
            CtxScope rc(tl_read_context, false);
            int32_t outVal = 1;
            int32_t err = 0;
            CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, &outVal, 0x69, &err), 0u);
            CR_CHECK_EQ(err, 1);
            CR_CHECK_EQ(outVal, 0);
            CR_CHECK_EQ(g_orig_calls, 0);
            CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, nullptr, 0x69), 0);
            CR_CHECK_EQ(g_orig_calls, 0);
            CR_CHECK(rc.ctx().failed);
        }
        {
            CtxScope rc(tl_read_context, false);
            int32_t outVal = 0;
            int32_t err = 0;
            CR_CHECK_EQ(hdr(nullptr, retailSerialized.data(), static_cast<int64_t>(retailSerialized.size()), 1, nullptr, 0x69), 13);
            CR_CHECK(!g_orig_saw_item_wide);
            CR_CHECK_EQ(dec(nullptr, retailSerialized.data(), static_cast<int64_t>(retailSerialized.size()), 1, &outVal, 0x69, &err), 13u);
            CR_CHECK(!g_orig_saw_item_wide);
            CR_CHECK_EQ(err, 0);
            CR_CHECK(!rc.ctx().failed);
        }
    }

    // 4. Active extended save-read context and packet decode (fromSave=0) keep accepting wide items.
    {
        ExtendedOn extendedOn;
        reset_fakes();
        g_orig_ret = 13;
        CtxScope rc(tl_read_context, true);
        int32_t outVal = 0;
        int32_t err = 0;
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, nullptr, 0x69), 13);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 1, &outVal, 0x69, &err), 13u);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK_EQ(err, 0);
        CR_CHECK(!rc.ctx().failed);
    }
    for (bool ext : {false, true}) {
        set_extended(ext);
        reset_fakes();
        g_orig_ret = 13;
        int32_t outVal = 0;
        int32_t err = 0;
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 0, nullptr, 0x69), 13);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 0, &outVal, 0x69, &err), 13u);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK_EQ(err, 0);

        CtxScope rc(tl_read_context, false);
        CR_CHECK_EQ(hdr(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 0, nullptr, 0x69), 13);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK_EQ(dec(nullptr, wideSerialized.data(), static_cast<int64_t>(wideSerialized.size()), 0, &outVal, 0x69, &err), 13u);
        CR_CHECK(g_orig_saw_item_wide);
        CR_CHECK_EQ(err, 0);
        CR_CHECK(!rc.ctx().failed);
    }

    set_extended(false);
    g_standalone = nullptr;
    g_orig_body = nullptr;
    g_isc.clear();
    reset_fakes();
}

} // namespace

int main() {
    int rc = 0;
    {
        ol::cr::Bindings bindings;
        ol::cr::ExportTable exports;
        setup_bindings(bindings);
        g_bindings = &bindings;
        g_exports = exports.get();
        register_fake_widestats(exports);
        ol_cr_register_saves(exports.get(), bindings.get());
        std::fprintf(stderr, "Export count: %zu\n", exports.count());
        CR_CHECK_EQ(exports.count(), size_t{45});

        test_V150_version_accepted();
        test_V150_size_cap();
        test_V152_stash_stream_valid();
        test_V153_d2s_checksum_header();
        test_V153_ends_with_d2s();
        test_V155_bitspan();
        test_V156_gf_saturation();
        test_V157_gf_retail_vector();
        test_V158_gf_retail_round_trip();
        test_V159_gf_extended_round_trip();
        test_V160_gf_pet_raw();
        test_V161_gf_decode_failures();
        test_V162_item_stats_encode();
        test_V163_chronicle_vector();
        test_V164_chronicle_round_trip();
        test_V165_chronicle_invalid();
        test_V166_chronicle_capacity();

        test_V170_read_item_format_flags();
        test_V171_read_item_identity();
        test_V172_read_magic_affix();
        test_V173_read_rare_name();
        test_V174_write_item_format_flags();
        test_V175_write_stat_end();
        test_V176_write_magic_affix();
        test_V177_write_rare_name();
        test_V178_stat_id_capture();
        test_V179_write_item_stat_list();
        test_V180_serialize_item();
        test_V181_decode_item();
        test_V182_read_item_header();
        test_V183_read_items_by_version();
        test_V184_place_decoded_item();
        test_V185_read_save_preview();
        test_V186_process_save_file();
        test_V187_read_shared_stash();
        test_V188_write_player_save();
        test_V189_write_versions_and_sections();
        test_V190_player_stats_exports();
        test_V191_pet_stats_exports();
        test_V192_chronicle_exports();
        test_V193_gold_limit();
        test_V194_find_cached_save();
        test_V195_summary_dir_delete();
        test_V196_append_save_input();
        test_V197_increment_stash_quantity();
        test_V198_write_close_d2s();
        test_V167_item_head_bytes();
        test_V168_tv8_limits();
        test_V169_tv1_header_delta();
        test_V151_extended_needs_setting();
        test_V154_extended_write_bound();
        test_V255_set_unique_widths();
        test_V256_set_unique_bounds();
        test_V257_set_unique_fails_save();
        test_V258_tv8_corrected();
        test_V260_write_bindings_and_packets();
        test_V261_missing_binding_refused();
        test_V262_isc_byte_columns();
        test_V263_isc_csv_signed_flag();
        test_V264_game_arity();
        test_V265_oversized_stash_section();
        test_V266_load_bindings_required();
        test_V267_version_gate();
        test_V268_upload_bindings_required();
        test_V278_chronicle_bindings_required();
        test_V279_overflow_fails_save();
        test_V280_oversized_save_count();
        test_V281_rejected_save_is_named();
        test_V282_abort_binding_required();
        test_V283_failed_batch_holds_until_finished();
        test_V284_missing_stat_list_fails_write();
        test_V285_stack_arguments();
        test_V286_cached_save_flag();
        test_V287_decode_refusal_width();
        test_V288_intro_header_bounds();
        test_V289_unapplied_shared_tabs_refuse_saving();
        test_V290_truncated_stash_refused();
        test_V291_charselect_extended_gf_alignment();
        test_V292_set_unique_r14_contract();
        test_V293_sidecar_cleanup();
        test_V294_standalone_item_decode_symmetry();
        test_V295_inflight_writes();

        test_V199_unbound_bindings();
        reset_fakes();

        std::fprintf(stderr, "Tests: %d assertions, %d failed\n", cr_test::g_tests_run,
                     cr_test::g_tests_failed);
        rc = cr_test::g_tests_failed ? 1 : 0;
    }
    std::map<uint32_t, FakeIsc>().swap(g_isc);
    std::vector<std::string>().swap(g_log);
    std::vector<uint32_t>().swap(g_recorded);
    for (auto& l : g_lists) std::vector<Discovery>().swap(l);
    return rc;
}
