/*
 * test_frontend.cpp — Synthetic vectors for the character-launch exports 1103, 1066 and 1067.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "frontend.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct FakeRef {
    uint32_t kind;
    uint32_t pad;
    uint64_t index;
};

struct FakeEntry {
    uint32_t source;
    uint32_t pad;
    char name[256];
    uint16_t progress;
    uint8_t mode;
    uint8_t level;
    uint32_t pad2;
    intptr_t tag;
};

struct FakeVector {
    FakeEntry** data;
    uint32_t count;
};

struct FakePanel {
    uint8_t active;
};

struct FakeSelection {
    FakeRef ref;
    bool valid;
};

struct FakeSummary {
    char name[32];
    uint8_t level;
};

struct CacheEntry {
    std::string name;
    intptr_t tag;
    std::string path;
    std::vector<uint8_t> bytes;
};

constexpr size_t kNameAt = 0x20;
constexpr size_t kLevelAt = 0x1B;

FakeEntry g_entries[4];
FakeEntry* g_ptrs[4];
FakeVector g_list;
FakePanel g_panel;
void* g_root = nullptr;
int g_root_obj = 0;
bool g_modal_exists = false;
FakeSelection g_selection;

std::vector<CacheEntry> g_cache;
int g_container = 0;
bool g_container_ok = true;
uint32_t g_player = 0;
std::string g_dir;
bool g_corrupt_replace = false;
int g_parse_calls = 0;
int g_apply_calls = 0;
uint8_t g_applied_level = 0;

int g_prepare_calls = 0;
FakeRef g_prepare_ref;
bool g_prepare_opens_modal = false;
int g_launch_calls = 0;
uint32_t g_launch_difficulty = 0;
FakeRef g_launch_ref;
int g_selected_calls = 0;
uint64_t g_selected_ctx = 0;
uint32_t g_selected_difficulty = 0;
int g_select_calls = 0;
int32_t g_select_index = -1;

std::vector<std::string> g_logs;
std::string g_closed;
std::string g_opened;
int g_enable_calls = 0;
bool g_enabled = false;

void* fake_entry_at(const void* ref) {
    FakeRef r;
    std::memcpy(&r, ref, sizeof(r));
    if (r.kind != 1 || r.index >= g_list.count) return nullptr;
    return g_list.data[r.index];
}

void fake_select(int32_t i) {
    ++g_select_calls;
    g_select_index = i;
}

void fake_get_selected(void* out) { std::memcpy(out, &g_selection, sizeof(g_selection)); }

void* fake_find_panel(void*, const char* name) {
    if (g_modal_exists && std::strcmp(name, "CharacterDifficultyModal") == 0) return &g_panel;
    if (std::strcmp(name, "QuickPlayButton") == 0 || std::strcmp(name, "TCP") == 0) return &g_panel;
    return nullptr;
}

void fake_prepare(const void* ref) {
    ++g_prepare_calls;
    std::memcpy(&g_prepare_ref, ref, sizeof(g_prepare_ref));
    if (g_prepare_opens_modal) {
        g_modal_exists = true;
        g_panel.active = 1;
    }
}

uintptr_t fake_launch(uint32_t d, const void* ref) {
    ++g_launch_calls;
    g_launch_difficulty = d;
    std::memcpy(&g_launch_ref, ref, sizeof(g_launch_ref));
    return 0;
}

void fake_launch_selected(uint64_t ctx, uint32_t d) {
    ++g_selected_calls;
    g_selected_ctx = ctx;
    g_selected_difficulty = d;
}

void fake_log(const char* level, const char* text) { g_logs.push_back(std::string(level) + " " + text); }

void* fake_container(uint32_t* player) {
    *player = g_player;
    return g_container_ok ? &g_container : nullptr;
}

const char* fake_directory(void*) { return g_dir.c_str(); }

bool fake_parse(const uint8_t* bytes, size_t len, void* out) {
    ++g_parse_calls;
    if (len < kNameAt + 16) return false;
    auto* s = static_cast<FakeSummary*>(out);
    std::memcpy(s->name, bytes + kNameAt, 16);
    s->level = bytes[kLevelAt];
    return true;
}

uint32_t fake_cache_count(void*) { return static_cast<uint32_t>(g_cache.size()); }
const char* fake_cache_name(void*, uint32_t i) { return g_cache[i].name.c_str(); }
intptr_t fake_cache_tag(void*, uint32_t i) { return g_cache[i].tag; }
const char* fake_cache_path(void*, uint32_t i) { return g_cache[i].path.c_str(); }

bool fake_cache_replace(void*, uint32_t i, const uint8_t* b, size_t n) {
    g_cache[i].bytes.assign(b, b + n);
    if (g_corrupt_replace) g_cache[i].bytes[0] ^= 0xFF;
    return true;
}

const uint8_t* fake_cache_bytes(void*, uint32_t i, size_t* n) {
    *n = g_cache[i].bytes.size();
    return g_cache[i].bytes.data();
}

void fake_apply(void* entry, const void* summary) {
    ++g_apply_calls;
    g_applied_level = static_cast<const FakeSummary*>(summary)->level;
    static_cast<FakeEntry*>(entry)->level = g_applied_level;
}

void fake_close_panel(const char* name) { g_closed = name; }

void fake_open_confirmation(const char* text, const char* a, const char* b) {
    g_opened = std::string(text) + "|" + a + "|" + b;
}

void fake_set_enabled(void*, bool on) {
    ++g_enable_calls;
    g_enabled = on;
}

using V = void (*)(void);

void bind_base(ol::cr::Bindings& b) {
    b.set_fn("game.fn.original_PrepareFrontendCharacterLaunchWithEnvironmentWarning", reinterpret_cast<V>(fake_prepare));
    b.set_fn("game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning", reinterpret_cast<V>(fake_launch));
    b.set_fn("game.fn.original_LaunchSelectedFrontendCharacterWithEnvironmentWarning",
             reinterpret_cast<V>(fake_launch_selected));
    b.set_fn("game.fn.frontend_character_at", reinterpret_cast<V>(fake_entry_at));
    b.set_fn("game.fn.frontend_select_character", reinterpret_cast<V>(fake_select));
    b.set_fn("game.fn.frontend_get_selected", reinterpret_cast<V>(fake_get_selected));
    b.set_fn("game.fn.ui_find_panel", reinterpret_cast<V>(fake_find_panel));
    b.set_fn("core.fn.log", reinterpret_cast<V>(fake_log));
    b.set_var("game.var.frontend_character_list", &g_list);
    b.set_var("game.var.root_ui", &g_root);
    b.set_field("game.field.char_ref.kind", offsetof(FakeRef, kind));
    b.set_field("game.field.char_ref.index", offsetof(FakeRef, index));
    b.set_field("game.field.frontend_character.name", offsetof(FakeEntry, name));
    b.set_field("game.field.frontend_character.tag", offsetof(FakeEntry, tag));
    b.set_field("game.field.frontend_character.progress_flags", offsetof(FakeEntry, progress));
    b.set_field("game.field.frontend_character.mode", offsetof(FakeEntry, mode));
    b.set_field("game.field.frontend_selection.ref", offsetof(FakeSelection, ref));
    b.set_field("game.field.frontend_selection.valid", offsetof(FakeSelection, valid));
    b.set_field("game.field.panel.active", offsetof(FakePanel, active));
    b.set_field("game.field.vector.data", offsetof(FakeVector, data));
    b.set_field("game.field.vector.count", offsetof(FakeVector, count));
    b.set_const("game.const.char_ref_size", sizeof(FakeRef));
    b.set_const("game.const.char_ref_kind_list", 1);
    b.set_const("game.const.progress_difficulty_mask", 0x1F00);
    b.set_const("game.const.progress_difficulty_choice_classic", 0x400);
    b.set_const("game.const.progress_difficulty_choice_other", 0x500);
    b.set_const("game.const.frontend_mode_classic", 1);
}

void bind_refresh(ol::cr::Bindings& b) {
    b.set_fn("game.fn.save_container_for_local_player", reinterpret_cast<V>(fake_container));
    b.set_fn("game.fn.save_container_directory", reinterpret_cast<V>(fake_directory));
    b.set_fn("game.fn.save_summary_parse", reinterpret_cast<V>(fake_parse));
    b.set_fn("game.fn.save_cache_entry_count", reinterpret_cast<V>(fake_cache_count));
    b.set_fn("game.fn.save_cache_entry_name", reinterpret_cast<V>(fake_cache_name));
    b.set_fn("game.fn.save_cache_entry_tag", reinterpret_cast<V>(fake_cache_tag));
    b.set_fn("game.fn.save_cache_entry_path", reinterpret_cast<V>(fake_cache_path));
    b.set_fn("game.fn.save_cache_entry_bytes", reinterpret_cast<V>(fake_cache_bytes));
    b.set_fn("game.fn.save_cache_entry_replace", reinterpret_cast<V>(fake_cache_replace));
    b.set_fn("game.fn.frontend_character_apply_summary", reinterpret_cast<V>(fake_apply));
    b.set_field("game.field.save_summary.name", offsetof(FakeSummary, name));
    b.set_field("game.field.save_summary.level", offsetof(FakeSummary, level));
    b.set_const("game.const.save_summary_size", sizeof(FakeSummary));
}

void bind_ui(ol::cr::Bindings& b) {
    b.set_fn("game.fn.ui_close_panel", reinterpret_cast<V>(fake_close_panel));
    b.set_fn("game.fn.ui_open_confirmation_modal", reinterpret_cast<V>(fake_open_confirmation));
    b.set_fn("game.fn.ui_set_enabled", reinterpret_cast<V>(fake_set_enabled));
}

std::vector<uint8_t> make_d2s(const char* name, uint32_t version, size_t size, uint8_t level) {
    std::vector<uint8_t> d(size, 0);
    const uint32_t magic = 0xAA55AA55u;
    std::memcpy(d.data(), &magic, 4);
    std::memcpy(d.data() + 4, &version, 4);
    std::strncpy(reinterpret_cast<char*>(d.data() + kNameAt), name, 15);
    d[kLevelAt] = level;
    return d;
}

void write_d2s(const char* name, const std::vector<uint8_t>& d) {
    std::ofstream out(std::filesystem::path(g_dir) / (std::string(name) + ".d2s"), std::ios::binary);
    out.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
}

void set_entry(int i, const char* name, uint16_t progress, uint8_t mode, intptr_t tag) {
    g_entries[i] = {};
    g_entries[i].source = 1;
    std::strncpy(g_entries[i].name, name, 255);
    g_entries[i].progress = progress;
    g_entries[i].mode = mode;
    g_entries[i].tag = tag;
    g_ptrs[i] = &g_entries[i];
}

void reset_world() {
    std::filesystem::remove_all(g_dir);
    std::filesystem::create_directories(g_dir);
    for (auto*& p : g_ptrs) p = nullptr;
    g_list = {g_ptrs, 0};
    g_panel = {};
    g_root = &g_root_obj;
    g_modal_exists = false;
    g_selection = {};
    g_cache.clear();
    g_container_ok = true;
    g_player = 0;
    g_corrupt_replace = false;
    g_parse_calls = g_apply_calls = 0;
    g_applied_level = 0;
    g_prepare_calls = g_launch_calls = g_selected_calls = g_select_calls = 0;
    g_prepare_opens_modal = false;
    g_select_index = -1;
    g_logs.clear();
    g_closed.clear();
    g_opened.clear();
    g_enable_calls = 0;
    g_enabled = false;
}

bool logged(const std::string& line) {
    for (const auto& l : g_logs)
        if (l == line) return true;
    return false;
}

size_t count_prefix(const std::string& prefix) {
    size_t n = 0;
    for (const auto& l : g_logs) n += l.rfind(prefix, 0) == 0 ? 1 : 0;
    return n;
}

struct Fixture {
    ol::cr::Bindings b;
    ol::cr::ExportTable t;
    void (*prepare)(void*) = nullptr;
    bool (*launch)(uint32_t, void*) = nullptr;
    void (*launch_selected)(uint64_t, uint32_t) = nullptr;

    explicit Fixture(bool refresh, bool ui = true) {
        reset_world();
        bind_base(b);
        if (refresh) bind_refresh(b);
        if (ui) bind_ui(b);
        ol_cr_register_frontend(t.get(), b.get());
        prepare = t.find_by_ordinal<void(void*)>(1103);
        launch = t.find_by_ordinal<bool(uint32_t, void*)>(1066);
        launch_selected = t.find_by_ordinal<void(uint64_t, uint32_t)>(1067);
    }
};

/* One offline LoD character "Ann" at index 0 with a valid save on disk and one cached copy. */
void seed_ann(uint16_t progress = 0, uint8_t mode = 2) {
    set_entry(0, "Ann", progress, mode, 0x111);
    g_list.count = 1;
    write_d2s("Ann", make_d2s("Ann", 0x69, 0x400, 42));
    g_cache.push_back({"Ann", 0x111, g_dir + "/Ann.d2s", std::vector<uint8_t>(16, 0xCC)});
}

void test_V1_prepare_null() {
    Fixture f(true);
    f.prepare(nullptr);
    CR_CHECK(logged("INFO route=prepare result=no-character-index."));
    CR_CHECK_EQ(g_prepare_calls, 0);
}

void test_V2_prepare_reloads_from_disk() {
    Fixture f(true);
    seed_ann();
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK_EQ(g_prepare_ref.index, 0u);
    CR_CHECK_EQ(g_parse_calls, 1);
    CR_CHECK_EQ(g_apply_calls, 1);
    CR_CHECK_EQ(g_entries[0].level, 42);
    CR_CHECK_EQ(g_cache[0].bytes.size(), 0x400u);
    CR_CHECK(!ol_cr_frontend_load_failed());
}

void test_V3_prepare_waits_for_difficulty() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("INFO route=prepare result=waiting-for-difficulty."));
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK_EQ(g_parse_calls, 0);
    CR_CHECK(ol_cr_frontend_has_pending());
    CR_CHECK(ol_cr_frontend_difficulty_modal_open());
    CR_CHECK_EQ(std::string(ol_cr_frontend_pending_name()), std::string("Ann"));
}

void test_V4_classic_progression_4_waits() {
    Fixture f(true);
    seed_ann(0x400, 1);
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("INFO route=prepare result=waiting-for-difficulty."));
    CR_CHECK(!ol_cr_frontend_has_pending());
}

void test_V5_prepare_missing_save() {
    Fixture f(true);
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=disk-read-failed."));
    CR_CHECK(logged("INFO route=prepare result=record-not-found."));
    CR_CHECK_EQ(g_prepare_calls, 0);
    CR_CHECK(ol_cr_frontend_load_failed());
    ol_cr_frontend_tick();
    CR_CHECK(!ol_cr_frontend_load_failed());
    CR_CHECK_EQ(g_closed, std::string("ConfirmationModal"));
    CR_CHECK_EQ(g_opened, std::string("d2rloader:D2RLoaderCharacterLoadFailed|strOk|strClose"));
}

void test_V6_sidecar_is_ignored() {
    Fixture f(true);
    seed_ann();
    std::ofstream(std::filesystem::path(g_dir) / "Ann.d2rl", std::ios::binary) << "not a sidecar";
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK(std::filesystem::exists(std::filesystem::path(g_dir) / "Ann.d2rl"));
}

void test_V7_pending_then_save_deleted() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    CR_CHECK(!f.launch(1, nullptr));
    CR_CHECK(logged("WARN Offline character launch cancelled: route=direct result=disk-read-failed."));
    CR_CHECK_EQ(g_launch_calls, 0);
    CR_CHECK(ol_cr_frontend_load_failed());
    CR_CHECK(!ol_cr_frontend_has_pending());
}

void test_V8_pending_entry_moved() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    set_entry(0, "Bob", 0, 2, 0x222);
    set_entry(1, "Ann", 0x500, 2, 0x111);
    g_list.count = 2;
    CR_CHECK(f.launch(2, nullptr));
    CR_CHECK_EQ(g_select_calls, 1);
    CR_CHECK_EQ(g_select_index, 1);
    CR_CHECK_EQ(g_launch_calls, 1);
    CR_CHECK_EQ(g_launch_difficulty, 2u);
    CR_CHECK_EQ(g_launch_ref.index, 1u);
}

void test_V9_online_ref() {
    Fixture f(true);
    FakeRef ref{0, 0, 3};
    CR_CHECK(f.launch(1, &ref));
    CR_CHECK_EQ(g_launch_calls, 1);
    CR_CHECK_EQ(g_parse_calls, 0);
}

void test_V10_null_ref_nothing_pending() {
    Fixture f(true);
    CR_CHECK(!f.launch(1, nullptr));
    CR_CHECK(logged("INFO route=direct result=no-character-index."));
    CR_CHECK_EQ(g_launch_calls, 0);
}

void test_V11_selected_none() {
    Fixture f(true);
    f.launch_selected(0xC0FFEE, 2);
    CR_CHECK(logged("INFO route=selected result=no-selected-character."));
    CR_CHECK_EQ(g_selected_calls, 1);
    CR_CHECK_EQ(g_selected_ctx, 0xC0FFEEu);
}

void test_V12_selected_reloads() {
    Fixture f(true);
    seed_ann();
    g_selection = {{1, 0, 0}, true};
    f.launch_selected(7, 1);
    CR_CHECK_EQ(g_apply_calls, 1);
    CR_CHECK_EQ(g_selected_calls, 1);
    CR_CHECK_EQ(g_selected_difficulty, 1u);
}

void test_V13_selected_pending_gone() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    g_list.count = 0;
    f.launch_selected(7, 1);
    CR_CHECK(logged("WARN Offline character launch cancelled because the character chosen before difficulty "
                    "selection is no longer available."));
    CR_CHECK_EQ(g_selected_calls, 0);
    CR_CHECK(ol_cr_frontend_load_failed());
}

void test_V14_size_cap_by_version() {
    Fixture f(true);
    seed_ann();
    write_d2s("Ann", make_d2s("Ann", 0x69, 0x10000, 42));
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=disk-read-failed."));

    Fixture g(true);
    seed_ann();
    write_d2s("Ann", make_d2s("Ann", 0x44520005, 0x10000, 42));
    g.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);

    Fixture h(true);
    seed_ann();
    write_d2s("Ann", make_d2s("Ann", 0x44520005, 0x100001, 42));
    h.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 0);
}

void test_V15_level_fixup_by_version() {
    FakeRef ref{1, 0, 0};
    const uint32_t versions[] = {0x69, 0x44520005, 0x60};
    const uint8_t want[] = {255, 255, 0};
    for (int i = 0; i < 3; ++i) {
        Fixture f(true);
        seed_ann();
        write_d2s("Ann", make_d2s("Ann", versions[i], 0x400, 0));
        f.prepare(&ref);
        CR_CHECK_EQ(g_applied_level, want[i]);
    }
}

void test_V16_cache_lookup_order() {
    FakeRef ref{1, 0, 0};
    {
        Fixture f(true);
        seed_ann();
        g_cache.clear();
        g_cache.push_back({"Bob", 0x222, g_dir + "/Bob.d2s", std::vector<uint8_t>(4, 1)});
        g_cache.push_back({"ANN", 0x999, g_dir + "/x.d2s", std::vector<uint8_t>(4, 2)});
        f.prepare(&ref);
        CR_CHECK_EQ(g_cache[0].bytes.size(), 4u);
        CR_CHECK_EQ(g_cache[1].bytes.size(), 0x400u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_cache.clear();
        g_cache.push_back({"Bob", 0x222, g_dir + "/Bob.d2s", std::vector<uint8_t>(4, 1)});
        g_cache.push_back({"", 0x111, g_dir + "/y.d2s", std::vector<uint8_t>(4, 2)});
        f.prepare(&ref);
        CR_CHECK_EQ(g_cache[1].bytes.size(), 0x400u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_cache.clear();
        g_cache.push_back({"", 0x5, g_dir + "/ann.D2S", std::vector<uint8_t>(4, 2)});
        f.prepare(&ref);
        CR_CHECK_EQ(g_cache[0].bytes.size(), 0x400u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_cache.clear();
        g_cache.push_back({"Bob", 0x222, g_dir + "/Bob.d2s", std::vector<uint8_t>(4, 1)});
        f.prepare(&ref);
        CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=cache-file-not-found."));
        CR_CHECK_EQ(g_cache[0].bytes.size(), 4u);
    }
}

void test_V17_cache_verify_mismatch() {
    Fixture f(true);
    seed_ann();
    g_corrupt_replace = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=cache-file-not-found."));
    CR_CHECK_EQ(g_prepare_calls, 0);
}

void test_V18_summary_name_differs() {
    Fixture f(true);
    seed_ann();
    write_d2s("Ann", make_d2s("Zed", 0x69, 0x400, 42));
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=disk-read-failed."));
}

void test_V19_save_container_unavailable() {
    FakeRef ref{1, 0, 0};
    {
        Fixture f(true);
        seed_ann();
        g_container_ok = false;
        f.prepare(&ref);
        CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=save-container-unavailable."));
    }
    {
        Fixture f(true);
        seed_ann();
        g_player = 4;
        f.prepare(&ref);
        CR_CHECK(logged("WARN Offline character launch cancelled: route=prepare result=save-container-unavailable."));
    }
}

void test_V20_fail_open_when_unbound() {
    Fixture f(false);
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 2);
    CR_CHECK_EQ(count_prefix("WARN pre-launch re-read unavailable: unbound game.fn.save_container_for_local_player"), 1u);
    CR_CHECK(!ol_cr_frontend_load_failed());
}

void test_V21_tick_cancels_closed_modal() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    g_panel.active = 0;
    ol_cr_frontend_tick();
    CR_CHECK(!ol_cr_frontend_has_pending());
    CR_CHECK_EQ(g_select_index, 0);
    CR_CHECK_EQ(std::string(ol_cr_frontend_reselect_name()), std::string("Ann"));
    f.prepare(&ref);
    CR_CHECK_EQ(std::string(ol_cr_frontend_reselect_name()), std::string("Ann"));
    g_modal_exists = false;
    set_entry(0, "Ann", 0, 2, 0x111);
    f.prepare(&ref);
    CR_CHECK_EQ(std::string(ol_cr_frontend_reselect_name()), std::string(""));
}

void test_V22_tick_launch_buttons() {
    Fixture f(true);
    seed_ann();
    g_selection = {{1, 0, 0}, true};
    ol_cr_frontend_tick();
    CR_CHECK_EQ(g_enable_calls, 2);
    CR_CHECK(g_enabled);
    g_selection = {{1, 0, 5}, true};
    ol_cr_frontend_tick();
    CR_CHECK(!g_enabled);
}

void test_V23_load_failed_modal_unbound() {
    Fixture f(true, false);
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    ol_cr_frontend_tick();
    CR_CHECK(logged("ERROR Character load failed: game.fn.ui_close_panel is unbound"));
    CR_CHECK(!ol_cr_frontend_load_failed());
}

} // namespace

int main() {
    g_dir = (std::filesystem::temp_directory_path() / "ol_cr_frontend_tests").string();
    test_V1_prepare_null();
    test_V2_prepare_reloads_from_disk();
    test_V3_prepare_waits_for_difficulty();
    test_V4_classic_progression_4_waits();
    test_V5_prepare_missing_save();
    test_V6_sidecar_is_ignored();
    test_V7_pending_then_save_deleted();
    test_V8_pending_entry_moved();
    test_V9_online_ref();
    test_V10_null_ref_nothing_pending();
    test_V11_selected_none();
    test_V12_selected_reloads();
    test_V13_selected_pending_gone();
    test_V14_size_cap_by_version();
    test_V15_level_fixup_by_version();
    test_V16_cache_lookup_order();
    test_V17_cache_verify_mismatch();
    test_V18_summary_name_differs();
    test_V19_save_container_unavailable();
    test_V20_fail_open_when_unbound();
    test_V21_tick_cancels_closed_modal();
    test_V22_tick_launch_buttons();
    test_V23_load_failed_modal_unbound();
    std::filesystem::remove_all(g_dir);
    std::printf("frontend: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
