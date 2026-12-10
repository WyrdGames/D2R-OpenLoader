// SPDX-License-Identifier: LGPL-3.0-or-later
#include "fake_game.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

namespace oracle {

namespace {

int32_t g_debug_disabled = 0;
int32_t g_frame_advance_enabled = 0;
int32_t g_frame_advance_pending_steps = 0;
bool g_debug_disabled_by_mod = false;
bool g_reload_restart_active = false;
char g_command_line_a[] = "fakegame.exe -replay";
wchar_t g_command_line_w[] = L"fakegame.exe -replay";

constexpr intptr_t kBitReaderOverflow = 4;
constexpr intptr_t kStatIdTerminator = 511;

void *fake_mem_alloc(size_t size, size_t align) {
    if (align < sizeof(void *)) align = sizeof(void *);
    size_t rounded = (size + align - 1) / align * align;
    return std::aligned_alloc(align, rounded ? rounded : align);
}

void fake_mem_free(void *p) { std::free(p); }

// Reader layout: u32 value at +0, u32 overflow flag at +kBitReaderOverflow.
uint32_t fake_bit_reader_read(void *reader, uint32_t bits, uint64_t, uint64_t) {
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
constexpr char kStringSetCount[] = "game.fn.string_set_count";
constexpr char kStringSetEntry[] = "game.fn.string_set_entry";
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
void *g_builtin_font_table[kBuiltinFonts];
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

// A synthetic string table per set (main and alt) that the original-loader stand-in reports as loaded.
constexpr int32_t kFakeStrings = 16;
constexpr uint32_t kFakeStringIdBase[2] = {1, 101};

struct FakeStringEntry {
    const char *key = nullptr;
    const char *text = nullptr;
    uint32_t id = 0;
};

struct FakeStringSet {
    int32_t count = 0;
    FakeStringEntry *entries = nullptr;
};

char g_string_keys[2][kFakeStrings][32];
char g_string_texts[2][kFakeStrings][32];
FakeStringEntry g_string_entries[2][kFakeStrings];
FakeStringSet g_string_sets[2];

bool fake_load_string_table_set(uint8_t) {
    used(kLoadStringTableSet);
    return true;
}

int32_t fake_string_set_count(void *set) {
    used(kStringSetCount);
    return static_cast<FakeStringSet *>(set)->count;
}

void *fake_string_set_entry(void *set, int32_t i) {
    used(kStringSetEntry);
    auto *s = static_cast<FakeStringSet *>(set);
    return i >= 0 && i < s->count ? &s->entries[i] : nullptr;
}

// Level records: synthetic layout and acts (40 levels per act), not the game's table.
constexpr int32_t kFakeLevels = 256;
constexpr int32_t kFakeLevelsPerAct = 40;
constexpr intptr_t kActCount = 5;

struct FakeLevelRecord {
    int32_t id = 0;
    int32_t act = 0;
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

constexpr PassSlot kPassSlots[] = {
    {"game.slot.casc_file_lookup", "qqqq"},
    {"game.slot.archive_open", "q"},
    {"game.slot.archive_lookup", "q"},
    {"game.slot.archive_open_logged", "q"},
    {"game.slot.build_layout", "qqqq"},
    {kSuppressed118, "qfi"},
    {"game.slot.suppressed_119", "qqq"},
    {"game.slot.save_136", "qqq"},
    {"game.slot.load_panel", "qqqq"},
    {"game.slot.load_controller_layout", "qqqq"},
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

uint64_t on_forward(size_t slot, const std::array<uint64_t, 4> &ints, const std::array<uint64_t, 4> &floats) {
    if (g_forwarded.count++ == 0) {
        g_forwarded.slot = kPassSlots[slot].name;
        g_forwarded.classes = kPassSlots[slot].classes;
        g_forwarded.args = ints;
        g_forwarded.floats = floats;
    }
    return g_slot_ret;
}

template <size_t I>
uint64_t pass_slot(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    return on_forward(I, {a, b, c, d}, {});
}

// Slot 118 is (void*, float, int32_t): the float arrives in an XMM register, which the integer stand-in cannot read.
void pass_118(void *self, float value, int32_t mode) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    on_forward(slot_index(kSuppressed118), {reinterpret_cast<uintptr_t>(self), static_cast<uint32_t>(mode), 0, 0},
               {bits, 0, 0, 0});
}

template <class F>
void (*as_fn(F *f))(void) {
    return reinterpret_cast<void (*)(void)>(f);
}

template <size_t... I>
void install_pass_slots(ol_cr_bindings_t *b, std::index_sequence<I...>) {
    (ol_cr_bindings_set_fn(b, kPassSlots[I].name, as_fn(&pass_slot<I>)), ...);
    ol_cr_bindings_set_fn(b, kSuppressed118, as_fn(&pass_118));
}

intptr_t offset(size_t off) { return static_cast<intptr_t>(off); }

void install_fonts(ol_cr_bindings_t *b) {
    for (size_t i = 0; i < kBuiltinFonts; ++i) {
        g_faces[i].size = &g_faces[i].size_storage;
        g_font_slots[i].face = &g_faces[i];
        g_builtin_font_table[i] = &g_font_slots[i];
        g_builtin_font_paths[i] = "fake/font.ttf";
    }
    ol_cr_bindings_set_var(b, kBuiltinFontTable, g_builtin_font_table);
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
            char *key = g_string_keys[set][i];
            char *text = g_string_texts[set][i];
            std::snprintf(key, sizeof g_string_keys[set][i], "Fake%sKey%d", set ? "Alt" : "", i);
            std::snprintf(text, sizeof g_string_texts[set][i], "fake %s text %d", set ? "alt" : "main", i);
            g_string_entries[set][i] = {key, text, kFakeStringIdBase[set] + static_cast<uint32_t>(i)};
        }
        g_string_sets[set] = {kFakeStrings, g_string_entries[set]};
    }
    ol_cr_bindings_set_fn(b, kGetLanguage, as_fn(&fake_get_language));
    ol_cr_bindings_set_var(b, kMissingText, &g_missing_text);
    ol_cr_bindings_set_fn(b, kLoadStringTableSet, as_fn(&fake_load_string_table_set));
    ol_cr_bindings_set_var(b, kStringSetMain, &g_string_sets[0]);
    ol_cr_bindings_set_var(b, kStringSetAlt, &g_string_sets[1]);
    ol_cr_bindings_set_fn(b, kStringSetCount, as_fn(&fake_string_set_count));
    ol_cr_bindings_set_fn(b, kStringSetEntry, as_fn(&fake_string_set_entry));
    ol_cr_bindings_set_field(b, "game.field.string_set_entry.key", offset(offsetof(FakeStringEntry, key)));
    ol_cr_bindings_set_field(b, "game.field.string_set_entry.text", offset(offsetof(FakeStringEntry, text)));
    ol_cr_bindings_set_field(b, "game.field.string_set_entry.id", offset(offsetof(FakeStringEntry, id)));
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
}

const Forwarded &fake_game_forwarded() { return g_forwarded; }

const std::string &fake_game_fake_data() { return g_fake_data; }

const std::string &fake_game_fatal() { return g_fatal; }

void fake_game_note_lookup(const char *name) {
    if (!name) return;
    for (const char *tagged : kFakeDataVars)
        if (std::strcmp(name, tagged) == 0) used(tagged);
}

void fake_game_install(ol_cr_bindings_t *b) {
    ol_cr_bindings_set_fn(b, "game.fn.mem_alloc", as_fn(&fake_mem_alloc));
    ol_cr_bindings_set_fn(b, "game.fn.mem_free", as_fn(&fake_mem_free));
    ol_cr_bindings_set_var(b, "game.var.debug_disabled", &g_debug_disabled);
    ol_cr_bindings_set_var(b, "game.var.frame_advance_enabled", &g_frame_advance_enabled);
    ol_cr_bindings_set_var(b, "game.var.frame_advance_pending_steps", &g_frame_advance_pending_steps);
    ol_cr_bindings_set_var(b, "core.var.debug_disabled_by_mod", &g_debug_disabled_by_mod);
    ol_cr_bindings_set_var(b, "core.var.reload_restart_active", &g_reload_restart_active);
    ol_cr_bindings_set_var(b, "game.var.launch_command_line_a", g_command_line_a);
    ol_cr_bindings_set_var(b, "game.var.launch_command_line_w", g_command_line_w);
    ol_cr_bindings_set_fn(b, "game.fn.bit_reader_read", as_fn(&fake_bit_reader_read));
    ol_cr_bindings_set_field(b, "game.field.bit_reader.overflow", kBitReaderOverflow);
    ol_cr_bindings_set_const(b, "game.const.player_stat_id_terminator", kStatIdTerminator);

    install_fonts(b);
    install_strings(b);
    install_levels(b);
    ol_cr_bindings_set_var(b, kClientSession, &g_client_session);
    ol_cr_bindings_set_field(b, "game.field.client_session_active_game",
                             offset(offsetof(FakeClientSession, active_game)));
    ol_cr_bindings_set_fn(b, kDevlog, as_fn(&fake_devlog));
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
