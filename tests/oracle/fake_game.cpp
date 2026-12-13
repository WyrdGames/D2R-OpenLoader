// SPDX-License-Identifier: LGPL-3.0-or-later
#include "fake_game.hpp"

#include "binding_hook.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace oracle {

namespace {

int32_t g_debug_disabled = 0;
int32_t g_frame_advance_enabled = 0;
int32_t g_frame_advance_pending_steps = 0;
bool g_debug_disabled_by_mod = false;
bool g_reload_restart_active = false;
bool g_startup_suppress = false;
// The host's plugin-host value before any config is read: the documented default (released ordinal 217 note), never 0.
uint32_t g_plugin_host_value = 32;
char g_command_line_a[] = "fakegame.exe -replay";
wchar_t g_command_line_w[] = L"fakegame.exe -replay";

constexpr intptr_t kBitReaderOverflow = 4;
constexpr intptr_t kStatIdTerminator = 511;

struct FakeStatDescOrderVec {
    uint16_t *data = nullptr;
    uint64_t size = 0;
    uint64_t capacity = 0;
};

std::vector<uint16_t> g_stat_desc_order_buf;

void used(const char *name);

// Sizes the embedded description-order vector in host storage without touching any recorded pointer in vec->data.
// Tagged as fake data: it writes host storage into recorded memory that the call's out bytes are compared on.
void fake_stat_desc_order_resize(void *vec, uint64_t count) {
    used("game.fn.stat_desc_order_resize");
    if (!vec) return;
    g_stat_desc_order_buf.resize(static_cast<size_t>(count));
    auto *v = static_cast<FakeStatDescOrderVec *>(vec);
    v->data = count ? g_stat_desc_order_buf.data() : nullptr;
    v->size = count;
    v->capacity = g_stat_desc_order_buf.capacity();
}

// Live blocks handed out by fake_mem_alloc and the allocator object, plus per-call allocations and freed spans.
std::map<uint64_t, size_t> g_blocks;
std::map<uint64_t, size_t> g_call_blocks;
std::vector<std::pair<uint64_t, size_t>> g_freed_blocks;
bool g_real_bitstream = false;

void *fake_mem_alloc(size_t size, size_t align) {
    if (align < sizeof(void *)) align = sizeof(void *);
    if (size > ~size_t{0} - align) return nullptr;
    const size_t rounded = (size + align - 1) / align * align;
    const size_t bytes = rounded ? rounded : align;
    void *p = std::aligned_alloc(align, bytes);
    if (p) {
        const uint64_t a = reinterpret_cast<uintptr_t>(p);
        g_blocks[a] = bytes;
        g_call_blocks[a] = bytes;
    }
    return p;
}

// A pointer the fake never handed out is recorded game memory, which the replay does not own.
void fake_mem_free(void *p) {
    if (!p) return;
    const uint64_t a = reinterpret_cast<uintptr_t>(p);
    auto it = g_blocks.find(a);
    if (it != g_blocks.end()) {
        g_freed_blocks.emplace_back(a, it->second);
        g_blocks.erase(it);
        g_call_blocks.erase(a);
        std::free(p);
    }
}

void *fake_allocator_alloc(void *, size_t size, size_t align) { return fake_mem_alloc(size, align); }

void fake_allocator_free(void *, void *p) { fake_mem_free(p); }

void *g_allocator_table[5] = {nullptr, reinterpret_cast<void *>(&fake_allocator_alloc), nullptr, nullptr,
                              reinterpret_cast<void *>(&fake_allocator_free)};
void **g_allocator_object = g_allocator_table;

void *fake_default_allocator() { return &g_allocator_object; }

bool g_graph_call = false;
GraphStandins g_standins;
std::vector<StatCallback> g_stat_callbacks;
size_t g_remove_callbacks = 0;

constexpr char kTimeOfDay[] = "game.fn.TimeOfDay";
constexpr char kBlockStatDecrease[] = "game.fn.BlockStatDecrease";
constexpr char kStatGainPush[] = "game.fn.StatGainQueue.push";
constexpr char kEventHub[] = "game.fn.EventHub";

struct FakeStatGainQueue {
    std::vector<StatGain> pushed;
};

struct FakeEventHub {
    FakeStatGainQueue stat_gain;
};

FakeEventHub g_event_hub;

int32_t fake_time_of_day(void *act, int32_t *out) {
    for (const TimeAnswer &a : g_standins.time_of_day) {
        if (a.act != reinterpret_cast<uintptr_t>(act)) continue;
        if (a.borrowed) used("game.fn.TimeOfDay (another call's record)");
        if (out) *out = a.time;
        return a.ret;
    }
    hook::note(kTimeOfDay);
    if (out) *out = 0;
    return 0;
}

int32_t fake_block_stat_decrease(uint32_t, int32_t) {
    if (!g_graph_call) hook::note(kBlockStatDecrease);
    return g_standins.block_decrease;
}

void *fake_event_hub() {
    if (g_graph_call) return &g_event_hub;
    hook::note(kEventHub);
    return nullptr;
}

// The queue only feeds the screen: no stat list changes.
void fake_stat_gain_push(void *queue, const StatGain *gain) {
    if (g_graph_call) static_cast<FakeStatGainQueue *>(queue)->pushed.push_back(*gain);
    else hook::note(kStatGainPush);
}

void fake_stat_callback(void *ctx, void *owner, void *source, uint64_t key, int32_t old_value, int32_t new_value) {
    g_stat_callbacks.push_back({reinterpret_cast<uintptr_t>(ctx), reinterpret_cast<uintptr_t>(owner),
                                reinterpret_cast<uintptr_t>(source), key});
    auto fwd = g_standins.stat_callback_forwards.find(reinterpret_cast<uintptr_t>(ctx));
    if (fwd != g_standins.stat_callback_forwards.end()) fwd->second(ctx, owner, source, key, old_value, new_value);
}

void fake_remove_callback(uint8_t, void *, int32_t, void *) { ++g_remove_callbacks; }

// Reader layout: u32 value at +0, u32 overflow flag at +kBitReaderOverflow.
uint32_t fake_bit_reader_read(void *reader, uint32_t bits, uint64_t, uint64_t) {
    if (g_real_bitstream) used("game.fn.bit_reader_read");
    uint32_t v;
    std::memcpy(&v, reader, sizeof v);
    return bits >= 32 ? v : v & ((1u << bits) - 1u);
}

// Fake-data bindings: what the core computes from them is the fake game's answer, not the recording's.
constexpr char kBuiltinFontTable[] = "game.var.builtin_font_table";
constexpr char kBuiltinFontPaths[] = "game.var.builtin_font_paths";
constexpr char kFtSetPixelSizes[] = "game.fn.ft_set_pixel_sizes";
constexpr char kTextSystem[] = "game.fn.text_system";
constexpr char kGetLanguage[] = "game.fn.get_language";
constexpr char kMissingText[] = "game.var.missing_text";
constexpr char kLoadStringTableSet[] = "game.fn.LoadNamespacedStringTableSet.original";
constexpr char kStringSetMain[] = "game.var.string_set_main";
constexpr char kStringSetAlt[] = "game.var.string_set_alt";
constexpr char kGetLevelRecord[] = "game.fn.get_level_record";
constexpr char kClientSession[] = "game.var.client_session";
constexpr char kDevlog[] = "core.fn.devlog";
constexpr char kDbgQueueTakeDropped[] = "core.fn.dbg_queue_take_dropped";
constexpr char kDbgQueuePopOldest[] = "core.fn.dbg_queue_pop_oldest";
constexpr char kGetAsyncKeyState[] = "core.fn.get_async_key_state";
constexpr char kQuery1135[] = "game.slot.query_1135";

// Variables are seen at lookup; functions report themselves when called.
constexpr const char *kFakeDataVars[] = {kBuiltinFontTable, kBuiltinFontPaths, kMissingText,
                                         kStringSetMain,    kStringSetAlt,     kClientSession};

std::string g_fake_data;
std::string g_fatal;

void used(const char *name) {
    for (size_t at = 0; at < g_fake_data.size();) {
        size_t end = g_fake_data.find(", ", at);
        if (end == std::string::npos) end = g_fake_data.size();
        if (g_fake_data.compare(at, end - at, name) == 0) return;
        at = end + 2;
    }
    if (!g_fake_data.empty()) g_fake_data += ", ";
    g_fake_data += name;
}

// Fonts: the core's builtin table holds 11 slots, each pointing at a FreeType-like face.
constexpr size_t kBuiltinFonts = 11;

struct FakeFtSize {
    int32_t ascender = 0;
    int32_t descender = 0;
    int32_t height = 0;
    int32_t max_advance = 0;
};

struct FakeFtFace {
    FakeFtSize *size = nullptr;
    FakeFtSize size_storage;
};

struct FakeFontSlot {
    FakeFtFace *face = nullptr;
    uint32_t size = 0;
};

struct FakeTextSystem {
    void *font_map = nullptr;
};

FakeFtFace g_faces[kBuiltinFonts];
FakeFontSlot g_font_slots[kBuiltinFonts];
const char *g_builtin_font_paths[kBuiltinFonts];
FakeTextSystem g_text_system;

// Synthetic 26.6 metrics: ascender 4/5 em, descender 1/5 em, line 6/5 em, advance 1 em, a little wider per face.
int fake_ft_set_pixel_sizes(void *face, uint32_t width, uint32_t height) {
    used(kFtSetPixelSizes);
    auto *f = static_cast<FakeFtFace *>(face);
    const int32_t em = static_cast<int32_t>(height ? height : width) * 64;
    const int32_t index = static_cast<int32_t>(f - g_faces);
    f->size->ascender = em * 4 / 5;
    f->size->descender = -em / 5;
    f->size->height = em * 6 / 5;
    f->size->max_advance = em + index * 64;
    return 0;
}

void *fake_text_system() {
    used(kTextSystem);
    return &g_text_system;
}

// Strings: no language is ever returned by an export, so the fake game runs in language 0.
int fake_get_language() {
    used(kGetLanguage);
    return 0;
}

const char *g_missing_text = "[fake missing text]";

// A synthetic string set per game set (main and alt); the original-loader stand-in reports it as loaded. The core reads
// it as the game's chained hash set: a bucket array of singly linked nodes, each with a key view, an id and a text view.
// The layout is the fake's own, and every offset bound below wins over a bindings file.
constexpr int32_t kFakeStrings = 16;
constexpr size_t kFakeBuckets = 4;
constexpr uint32_t kFakeStringIdBase[2] = {1, 101};

struct FakeStrView {
    const char *data = nullptr;
    size_t length = 0;
};

struct FakeStrNode {
    FakeStrNode *next = nullptr;
    FakeStrView key;
    uint16_t id = 0;
    FakeStrView text;
};

struct FakeStringSet {
    uint64_t bucket_count = 0;
    FakeStrNode **buckets = nullptr;
};

char g_string_keys[2][kFakeStrings][32];
char g_string_texts[2][kFakeStrings][32];
FakeStrNode g_string_nodes[2][kFakeStrings];
FakeStrNode *g_string_buckets[2][kFakeBuckets];
FakeStringSet g_string_sets[2];

bool fake_load_string_table_set(uint8_t) {
    used(kLoadStringTableSet);
    return true;
}

// Level records: synthetic layout and acts (40 levels per act), not the game's table.
constexpr int32_t kFakeLevels = 256;
constexpr int32_t kFakeLevelsPerAct = 40;
constexpr intptr_t kActCount = 5;

struct FakeLevelRecord {
    int32_t id = 0;
    int32_t act = 0;
};

struct FakeLevelEntry {
    int32_t id = 0;
    uint32_t activation_count = 0;
};

FakeLevelRecord g_levels[kFakeLevels];

void *fake_get_level_record(uint64_t, int32_t level_id) {
    used(kGetLevelRecord);
    if (level_id < 0 || level_id >= kFakeLevels) return nullptr;
    return &g_levels[level_id];
}

// Client session: the fake game is never inside a game.
struct FakeClientSession {
    void *active_game = nullptr;
};

FakeClientSession g_client_session;

bool fake_devlog(const char *) {
    used(kDevlog);
    return false;
}

void fake_native_log_sink(int, const char *, int32_t, const char *, int32_t, const char *) {}
void fake_core_log(const char *, const char *) {}
void fake_log_init_stage(const char *) {}

// Console frame: the debug queues are always empty and no key is down.
uint32_t fake_dbg_queue_take_dropped(int) {
    used(kDbgQueueTakeDropped);
    return 0;
}

bool fake_dbg_queue_pop_oldest(int, char *, uint32_t) {
    used(kDbgQueuePopOldest);
    return false;
}

uint32_t fake_get_async_key_state(uint32_t) {
    used(kGetAsyncKeyState);
    return 0;
}

// The fake game's query always succeeds, so the core never releases the object.
bool fake_query_1135(void **) {
    used(kQuery1135);
    return true;
}

void fake_release_1135(void *) {}

// The game would terminate here; the stand-in keeps the message so the call can be judged.
void fake_fatal_error(const char *message) {
    if (g_fatal.empty()) g_fatal = message ? message : "(null)";
}

// Passthrough slots: the core forwards these to the game unchanged; the stand-in records what it was handed.
struct PassSlot {
    const char *name;
    const char *classes;
};

constexpr char kSuppressed118[] = "game.slot.suppressed_118";
constexpr char kNativeGameCreate[] = "game.fn.native_game_create";

constexpr PassSlot kPassSlots[] = {
    {"game.slot.casc_file_lookup", "qqqq"},
    {"game.slot.casc_file_manager", "qqqq"},
    {"game.slot.casc_prefetch_summary", "qqqq"},
    {"game.slot.casc_fetch_keep", "qqqqq"},
    {"game.slot.casc_residency", "qqqq"},
    {"game.slot.casc_materialize", "qqqq"},
    {"game.slot.casc_progress_cb", "qqqq"},
    {"game.slot.casc_prefetch_cb", "qqqq"},
    {"game.slot.casc_index_manifest", "qqqq"},
    {"game.slot.casc_metadata_batch", "qqqqi"},
    {"game.slot.casc_selected_files", "qqqq"},
    {"game.slot.casc_make_resident_req", "qqqqq"},
    {"game.slot.casc_make_resident_wait", "qqqq"},
    {"game.slot.casc_resolve_metadata", "qqqq"},
    {"game.slot.casc_tvfs_parse", "qqqq"},
    {"game.slot.casc_file_manifest", "qqqq"},
    {"game.slot.casc_open_tact", "qqqqb"},
    {"game.slot.archive_open", "q"},
    {"game.slot.archive_lookup", "q"},
    {"game.slot.archive_open_logged", "q"},
    {"game.slot.excel_read_archive", "iqq"},
    {"game.slot.build_layout", "qqqq"},
    {kSuppressed118, "qfi"},
    {"game.slot.suppressed_119", "qqq"},
    {"game.slot.suppressed_120", "qqq"},
    {"game.slot.suppressed_195", "qqq"},
    {"game.slot.save_136", "qqq"},
    {"game.slot.select_stash_panel_unit", "qq"},
    {"game.slot.translate_client_unit", "qqqq"},
    {"game.slot.release_render_entity", "qqib"},
    {"game.slot.shared_stash_142", "qqq"},
    {"game.slot.load_panel", "qqqq"},
    {"game.slot.load_controller_layout", "qqqq"},
    {"game.slot.load_string_file", "qb"},
    {"game.slot.encounter_1070", "qqqq"},
    {"game.fn.client_main_loop", "iqq"},
    {"game.fn.network_init", ""},
    {"game.fn.stage_ui_extensions", ""},
    {"game.fn.stage_console_and_plugins", "iq"},
    {"game.fn.stage_mount_archives", "q"},
    {"game.fn.stage_common_data_overlay", "q"},
    {"game.fn.stage_frontend_launch_task", "qiq"},
    {"game.fn.stage_platform_services", "iq"},
    {"game.fn.stage_task_manager", "qq"},
    {"game.fn.stage_job_system", "q"},
    {"game.fn.stage_huffman_tables", ""},
    {"game.fn.stage_language_settings", ""},
    {"game.fn.stage_startup_action", "qq"},
    {"game.fn.stage_input_events", "qii"},
    {"game.fn.stage_ui_system", ""},
    {"game.fn.stage_sound_tables", ""},
    {"game.fn.stage_ui_panels", ""},
    {"game.fn.stage_string_tables", ""},
    {"game.fn.stage_graphics_context", "qq"},
    {"game.fn.stage_render_context", "q"},
    {"game.fn.stage_shutdown", ""},
    {kNativeGameCreate, "qqqqqqqqqqqqqq"},
    {"game.fn.orig_DrawPanelManagerWithReloadScreen", "q"},
    {"game.fn.orig_FinalizeImGuiFrameWithPluginOverlays", ""},
};

constexpr size_t slot_index(const char *name) {
    for (size_t k = 0; k < std::size(kPassSlots); ++k) {
        const char *a = kPassSlots[k].name;
        const char *b = name;
        while (*a && *a == *b) ++a, ++b;
        if (*a == *b) return k;
    }
    return std::size(kPassSlots);
}

Forwarded g_forwarded;
uint64_t g_slot_ret = 0;

uint64_t on_forward(size_t slot, const std::array<uint64_t, kArgSlots> &ints, const std::array<uint64_t, 4> &floats) {
    if (g_forwarded.count++ == 0) {
        g_forwarded.slot = kPassSlots[slot].name;
        g_forwarded.classes = kPassSlots[slot].classes;
        g_forwarded.args = ints;
        g_forwarded.floats = floats;
    }
    return g_slot_ret;
}

template <size_t I>
uint64_t pass_slot(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
    return on_forward(I, {a, b, c, d, e, f}, {});
}

// Slot 118 is (void*, float, int32_t): the float arrives in an XMM register, which the integer stand-in cannot read.
void pass_118(void *self, float value, int32_t mode) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    on_forward(slot_index(kSuppressed118), {reinterpret_cast<uintptr_t>(self), static_cast<uint32_t>(mode)},
               {bits, 0, 0, 0});
}

// NativeGameCreate forwards 14 integer args (8 on the stack), so it needs its own stand-in.
uint64_t pass_native_game_create(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                                 uint64_t a6, uint64_t a7, uint64_t a8, uint64_t a9, uint64_t a10, uint64_t a11,
                                 uint64_t a12, uint64_t a13) {
    return on_forward(slot_index(kNativeGameCreate),
                      {a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13}, {});
}

template <class F>
void (*as_fn(F *f))(void) {
    return reinterpret_cast<void (*)(void)>(f);
}

template <size_t... I>
void install_pass_slots(ol_cr_bindings_t *b, std::index_sequence<I...>) {
    (ol_cr_bindings_set_fn(b, kPassSlots[I].name, as_fn(&pass_slot<I>)), ...);
    ol_cr_bindings_set_fn(b, kSuppressed118, as_fn(&pass_118));
    ol_cr_bindings_set_fn(b, kNativeGameCreate, as_fn(&pass_native_game_create));
}

intptr_t offset(size_t off) { return static_cast<intptr_t>(off); }

void install_fonts(ol_cr_bindings_t *b) {
    for (size_t i = 0; i < kBuiltinFonts; ++i) {
        g_faces[i].size = &g_faces[i].size_storage;
        g_font_slots[i].face = &g_faces[i];
        g_builtin_font_paths[i] = "fake/font.ttf";
    }
    // The core reads the table as an inline array of slots spaced by the stride, not as an array of pointers.
    ol_cr_bindings_set_var(b, kBuiltinFontTable, g_font_slots);
    ol_cr_bindings_set_const(b, "game.const.font_slot_stride", offset(sizeof(FakeFontSlot)));
    ol_cr_bindings_set_var(b, kBuiltinFontPaths, g_builtin_font_paths);
    ol_cr_bindings_set_field(b, "game.field.font_slot.face", offset(offsetof(FakeFontSlot, face)));
    ol_cr_bindings_set_field(b, "game.field.font_slot.size", offset(offsetof(FakeFontSlot, size)));
    ol_cr_bindings_set_field(b, "game.field.ft_face.size", offset(offsetof(FakeFtFace, size)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.ascender", offset(offsetof(FakeFtSize, ascender)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.descender", offset(offsetof(FakeFtSize, descender)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.height", offset(offsetof(FakeFtSize, height)));
    ol_cr_bindings_set_field(b, "game.field.ft_size.max_advance", offset(offsetof(FakeFtSize, max_advance)));
    ol_cr_bindings_set_fn(b, kFtSetPixelSizes, as_fn(&fake_ft_set_pixel_sizes));
    ol_cr_bindings_set_fn(b, kTextSystem, as_fn(&fake_text_system));
    ol_cr_bindings_set_field(b, "game.field.text_system.font_map", offset(offsetof(FakeTextSystem, font_map)));
}

void install_strings(ol_cr_bindings_t *b) {
    for (size_t set = 0; set < 2; ++set) {
        for (int32_t i = 0; i < kFakeStrings; ++i) {
            char *text_buf = g_string_texts[set][i];
            char *name_buf = g_string_keys[set][i];
            std::snprintf(name_buf, sizeof g_string_keys[set][i], "Fake%sKey%d", set ? "Alt" : "", i);
            std::snprintf(text_buf, sizeof g_string_texts[set][i], "fake %s text %d", set ? "alt" : "main", i);
            FakeStrNode &item = g_string_nodes[set][i];
            item.key = {name_buf, std::strlen(name_buf)};
            item.text = {text_buf, std::strlen(text_buf)};
            item.id = static_cast<uint16_t>(kFakeStringIdBase[set] + static_cast<uint32_t>(i));
            FakeStrNode *&head = g_string_buckets[set][static_cast<size_t>(i) % kFakeBuckets];
            item.next = head;
            head = &item;
        }
        g_string_sets[set] = {kFakeBuckets, g_string_buckets[set]};
    }
    ol_cr_bindings_set_fn(b, kGetLanguage, as_fn(&fake_get_language));
    ol_cr_bindings_set_var(b, kMissingText, &g_missing_text);
    ol_cr_bindings_set_fn(b, kLoadStringTableSet, as_fn(&fake_load_string_table_set));
    ol_cr_bindings_set_var(b, kStringSetMain, &g_string_sets[0]);
    ol_cr_bindings_set_var(b, kStringSetAlt, &g_string_sets[1]);
    ol_cr_bindings_set_field(b, "game.field.string_set.bucket_count", offset(offsetof(FakeStringSet, bucket_count)));
    ol_cr_bindings_set_field(b, "game.field.string_set.buckets", offset(offsetof(FakeStringSet, buckets)));
    ol_cr_bindings_set_field(b, "game.field.string_set_node.next", offset(offsetof(FakeStrNode, next)));
    ol_cr_bindings_set_field(b, "game.field.string_set_node.key", offset(offsetof(FakeStrNode, key)));
    ol_cr_bindings_set_field(b, "game.field.string_set_node.id", offset(offsetof(FakeStrNode, id)));
    ol_cr_bindings_set_field(b, "game.field.string_set_node.text", offset(offsetof(FakeStrNode, text)));
    ol_cr_bindings_set_field(b, "game.field.str_view.data", offset(offsetof(FakeStrView, data)));
    ol_cr_bindings_set_field(b, "game.field.str_view.length", offset(offsetof(FakeStrView, length)));
}

void install_levels(ol_cr_bindings_t *b) {
    for (int32_t id = 0; id < kFakeLevels; ++id) {
        g_levels[id].id = id;
        g_levels[id].act = id > 0 ? std::min<int32_t>((id - 1) / kFakeLevelsPerAct, kActCount - 1) : 0;
    }
    ol_cr_bindings_set_fn(b, kGetLevelRecord, as_fn(&fake_get_level_record));
    ol_cr_bindings_set_field(b, "game.field.level_record.act", offset(offsetof(FakeLevelRecord, act)));
    ol_cr_bindings_set_const(b, "game.const.act_count", kActCount);
}

} // namespace

void fake_game_begin_call(uint64_t slot_ret) {
    g_forwarded = Forwarded{};
    g_slot_ret = slot_ret;
    g_fake_data.clear();
    g_fatal.clear();
    g_call_blocks.clear();
    g_graph_call = false;
    g_standins = GraphStandins{};
    g_event_hub.stat_gain.pushed.clear();
    g_stat_callbacks.clear();
    g_remove_callbacks = 0;
}

void fake_game_begin_graph_call(GraphStandins standins) {
    g_graph_call = true;
    g_standins = std::move(standins);
}

const std::vector<StatGain> &fake_game_stat_gains() { return g_event_hub.stat_gain.pushed; }

const std::vector<StatCallback> &fake_game_stat_callbacks() { return g_stat_callbacks; }

size_t fake_game_remove_callbacks() { return g_remove_callbacks; }

uint64_t fake_game_stat_callback_address() { return reinterpret_cast<uintptr_t>(&fake_stat_callback); }

uint64_t fake_game_remove_callback_address() { return reinterpret_cast<uintptr_t>(&fake_remove_callback); }

void *fake_game_alloc(size_t size) { return fake_allocator_alloc(nullptr, size, 16); }

void fake_game_free(void *p) { fake_allocator_free(nullptr, p); }

const Forwarded &fake_game_forwarded() { return g_forwarded; }

const std::string &fake_game_fake_data() { return g_fake_data; }

const std::string &fake_game_fatal() { return g_fatal; }

bool fake_game_allocated(uint64_t addr) { return g_blocks.count(addr) != 0; }

bool fake_game_allocated_this_call(uint64_t addr) {
    auto it = g_call_blocks.upper_bound(addr);
    if (it == g_call_blocks.begin()) return false;
    --it;
    return addr - it->first < it->second;
}

std::vector<std::pair<uint64_t, size_t>> fake_game_take_freed() {
    std::vector<std::pair<uint64_t, size_t>> out;
    out.swap(g_freed_blocks);
    return out;
}

void fake_game_set_real_bitstream(bool active) { g_real_bitstream = active; }

void fake_game_note_lookup(const char *name) {
    if (!name) return;
    for (const char *tagged : kFakeDataVars)
        if (std::strcmp(name, tagged) == 0) used(tagged);
}

void fake_game_install(ol_cr_bindings_t *b) {
    g_real_bitstream = false;
    ol_cr_bindings_set_fn(b, "game.fn.mem_alloc", as_fn(&fake_mem_alloc));
    ol_cr_bindings_set_fn(b, "game.fn.mem_free", as_fn(&fake_mem_free));
    ol_cr_bindings_set_fn(b, "game.fn.default_allocator", as_fn(&fake_default_allocator));
    ol_cr_bindings_set_fn(b, kTimeOfDay, as_fn(&fake_time_of_day));
    ol_cr_bindings_set_fn(b, kBlockStatDecrease, as_fn(&fake_block_stat_decrease));
    ol_cr_bindings_set_fn(b, kEventHub, as_fn(&fake_event_hub));
    ol_cr_bindings_set_field(b, "game.field.EventHub.statGain", offset(offsetof(FakeEventHub, stat_gain)));
    ol_cr_bindings_set_fn(b, kStatGainPush, as_fn(&fake_stat_gain_push));
    ol_cr_bindings_set_var(b, "game.var.debug_disabled", &g_debug_disabled);
    ol_cr_bindings_set_var(b, "game.var.frame_advance_enabled", &g_frame_advance_enabled);
    ol_cr_bindings_set_var(b, "game.var.frame_advance_pending_steps", &g_frame_advance_pending_steps);
    ol_cr_bindings_set_var(b, "core.var.debug_disabled_by_mod", &g_debug_disabled_by_mod);
    ol_cr_bindings_set_var(b, "core.var.reload_restart_active", &g_reload_restart_active);
    ol_cr_bindings_set_var(b, "core.flag.startup_suppress", &g_startup_suppress);
    ol_cr_bindings_set_var(b, "core.plugin_host_value", &g_plugin_host_value);
    ol_cr_bindings_set_var(b, "game.var.launch_command_line_a", g_command_line_a);
    ol_cr_bindings_set_var(b, "game.var.launch_command_line_w", g_command_line_w);
    ol_cr_bindings_set_fn(b, "game.fn.bit_reader_read", as_fn(&fake_bit_reader_read));
    ol_cr_bindings_set_field(b, "game.field.bit_reader.overflow", kBitReaderOverflow);
    ol_cr_bindings_set_const(b, "game.const.player_stat_id_terminator", kStatIdTerminator);
    ol_cr_bindings_set_fn(b, "game.fn.stat_desc_order_resize", as_fn(&fake_stat_desc_order_resize));

    install_fonts(b);
    install_strings(b);
    install_levels(b);
    ol_cr_bindings_set_var(b, kClientSession, &g_client_session);
    ol_cr_bindings_set_field(b, "game.field.client_session_active_game",
                             offset(offsetof(FakeClientSession, active_game)));
    ol_cr_bindings_set_fn(b, kDevlog, as_fn(&fake_devlog));
    ol_cr_bindings_set_fn(b, "core.fn.log", as_fn(&fake_core_log));
    ol_cr_bindings_set_fn(b, "core.fn.log_init_stage", as_fn(&fake_log_init_stage));
    ol_cr_bindings_set_fn(b, "game.fn.native_log_sink", as_fn(&fake_native_log_sink));
    ol_cr_bindings_set_fn(b, kDbgQueueTakeDropped, as_fn(&fake_dbg_queue_take_dropped));
    ol_cr_bindings_set_fn(b, kDbgQueuePopOldest, as_fn(&fake_dbg_queue_pop_oldest));
    ol_cr_bindings_set_fn(b, kGetAsyncKeyState, as_fn(&fake_get_async_key_state));
    ol_cr_bindings_set_fn(b, kQuery1135, as_fn(&fake_query_1135));
    ol_cr_bindings_set_fn(b, "game.slot.release_1135", as_fn(&fake_release_1135));
    ol_cr_bindings_set_fn(b, "game.fn.fatal_error", as_fn(&fake_fatal_error));
    install_pass_slots(b, std::make_index_sequence<std::size(kPassSlots)>{});
}

} // namespace oracle
