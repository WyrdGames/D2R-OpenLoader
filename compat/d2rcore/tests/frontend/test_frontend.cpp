/*
 * test_frontend.cpp — Synthetic vectors for the character-launch exports 1103, 1066 and 1067.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "frontend.h"
#include "openloader/compat/d2rcore_compose.h"
#include "tables_internal.h"
#include "ui_exports.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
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
    uint8_t appearance[16];
    uint8_t klass;
    uint8_t level;
    uint16_t progress;
    uint8_t mode;
    uint8_t pad2[3];
    uint8_t header_byte;
    uint8_t pad3[7];
    uint64_t tag;
};

struct FakeVector {
    FakeEntry** data;
    uint32_t count;
};

struct FakePanel {
    uint8_t active;
};

struct FakeWidget {
    const void* vtable;
    int32_t active;
    void** children;
    int32_t count;
};

struct FakeSelection {
    FakeRef ref;
    bool valid;
};

struct FakeHandle {
    void* lock;
    void* control;
    void* container;
    uint8_t engaged;
    uint8_t pad[7];
};
static_assert(sizeof(FakeHandle) == 0x20);

struct FakeFile {
    const uint8_t* data;
    uint64_t size;
    const char* name;
    uint64_t name_len;
    uint32_t kept;
    uint64_t tag;
};

struct CachedFile {
    FakeFile f;
    std::string name;
    std::vector<uint8_t> bytes;
};

struct FakeRecord {
    const char* name;
    void** files;
    uint64_t count;
};

struct CachedRecord {
    FakeRecord r;
    std::string name;
    std::vector<std::unique_ptr<CachedFile>> files;
    std::vector<void*> ptrs;
};

struct FakeSlot {
    void** records;
    uint64_t count;
    uint8_t pad[16];
};

FakeEntry g_entries[4];
FakeEntry* g_ptrs[4];
FakeVector g_list;
FakePanel g_panel;
void* g_root = nullptr;
bool g_modal_exists = false;
FakeSelection g_selection;
int g_main_menu_vtable = 0;
FakeWidget g_main_menu = {&g_main_menu_vtable, 0, nullptr, 0};
FakeWidget g_root_widget;
FakeWidget g_modal_widget;
FakeWidget g_other_widget;
std::unique_ptr<void*[]> g_root_children;
void (*g_update_widget)(void*) = nullptr;
std::vector<void*> g_updated;

FakeSlot g_slots[2];
std::vector<std::unique_ptr<CachedRecord>> g_records;
std::vector<void*> g_record_ptrs;
int g_container = 0;
int g_lock_obj = 0;
int g_control_obj = 0;
bool g_system_ok = true;
bool g_lock_ok = true;
bool g_container_ok = true;
bool g_clear_container_on_wait = false;
bool g_wait_ok = true;
int g_open_calls = 0;
uint32_t g_open_index = 99;
int g_wait_calls = 0;
int g_unlock_calls = 0;
int g_release_calls = 0;
int g_release_noop_calls = 0;
int g_write_calls = 0;
int g_lock_depth = 0;
int g_ref_count = 0;
int g_max_lock_depth = 0;
int g_max_ref_count = 0;
uint8_t g_last_engaged_before_release = 0;
uint8_t g_last_engaged_after_release = 0xFF;
std::vector<std::string> g_handle_events;
std::vector<std::string> g_opened_names;
std::vector<std::string> g_written_files;
std::string g_fail_open_name;
std::string g_fail_write_file;
std::string g_dir;
bool g_corrupt_write = false;
bool g_short_write = false;
bool g_wait_throws = false;
bool g_write_throws = false;
bool g_unlock_throws = false;

int g_prepare_calls = 0;
FakeRef g_prepare_ref;
bool g_prepare_opens_modal = false;
bool g_original_throws = false;
bool g_log_throws = false;
bool g_dialog_removes_other = false;
bool g_release_throws = false;
int g_launch_calls = 0;
uint32_t g_launch_difficulty = 0;
FakeRef g_launch_ref;
int g_selected_calls = 0;
uint64_t g_selected_ctx = 0;
uint32_t g_selected_difficulty = 0;
int g_select_calls = 0;
int32_t g_select_index = -1;

std::vector<std::string> g_logs;

struct FakeToken {
    uint64_t handle;
    char name[128];
};

struct FakeMessage {
    FakeToken target;
    FakeToken command;
    char* argument;
    uint8_t has_argument;
    uint8_t pad[7];
};
static_assert(sizeof(FakeToken) == 0x88 && sizeof(FakeMessage) == 0x120);

struct Shown {
    std::string prompt, confirm_label, dismiss_label, confirm_action, dismiss_action;
    int flag = 0;
};

int g_dialog_calls = 0;
Shown g_dialog;
int g_arguments_live = 0;
int g_bad_frees = 0;
int g_enable_calls = 0;
bool g_enabled = false;
void* g_child_parent = nullptr;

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

void set_root_children(const std::vector<void*>& children) {
    auto next = std::make_unique<void*[]>(children.size());
    std::copy(children.begin(), children.end(), next.get());
    g_root_children = std::move(next);
    g_root_widget.children = g_root_children.get();
    g_root_widget.count = static_cast<int32_t>(children.size());
}

std::vector<void*> root_children() {
    return std::vector<void*>(g_root_widget.children, g_root_widget.children + g_root_widget.count);
}

void* fake_find_panel(void*, const char* name) {
    if (std::strcmp(name, "ConfirmationModal") == 0) {
        for (void* child : root_children())
            if (child == &g_modal_widget) return child;
        return nullptr;
    }
    if (g_modal_exists && std::strcmp(name, "CharacterDifficultyModal") == 0) return &g_panel;
    return nullptr;
}

void* fake_find_child(void* parent, const char* name) {
    g_child_parent = parent;
    if (std::strcmp(name, "QuickPlayButton") == 0 || std::strcmp(name, "TCP") == 0) return &g_panel;
    return nullptr;
}

void fake_prepare(const void* ref) {
    ++g_prepare_calls;
    if (g_original_throws) throw std::bad_alloc();
    std::memcpy(&g_prepare_ref, ref, sizeof(g_prepare_ref));
    if (g_prepare_opens_modal) {
        g_modal_exists = true;
        g_panel.active = 1;
    }
}

uintptr_t fake_launch(uint32_t d, const void* ref) {
    ++g_launch_calls;
    if (g_original_throws) throw std::bad_alloc();
    g_launch_difficulty = d;
    std::memcpy(&g_launch_ref, ref, sizeof(g_launch_ref));
    return 0;
}

void fake_launch_selected(uint64_t ctx, uint32_t d) {
    ++g_selected_calls;
    if (g_original_throws) throw std::bad_alloc();
    g_selected_ctx = ctx;
    g_selected_difficulty = d;
}

void fake_log(const char* level, const char* text) {
    if (g_log_throws) throw std::bad_alloc();
    g_logs.push_back(std::string(level) + " " + text);
}

void* fake_system_get() { return g_system_ok ? g_slots : nullptr; }

void* fake_open(void*, void* handle, uint32_t index, const char* name) {
    ++g_open_calls;
    g_open_index = index;
    g_handle_events.push_back("open");
    g_opened_names.push_back(name ? name : "");
    const bool fail_this = !g_fail_open_name.empty() && name && std::strcmp(name, g_fail_open_name.c_str()) == 0;
    auto* h = static_cast<FakeHandle*>(handle);
    h->lock = g_lock_ok ? &g_lock_obj : nullptr;
    h->control = &g_control_obj;
    h->container = (g_container_ok && !fail_this) ? &g_container : nullptr;
    h->engaged = 0;
    ++g_ref_count;
    if (g_ref_count > g_max_ref_count) g_max_ref_count = g_ref_count;
    return handle;
}

bool fake_wait(void* handle, void*) {
    ++g_wait_calls;
    g_handle_events.push_back("wait");
    auto* h = static_cast<FakeHandle*>(handle);
    CR_CHECK(h->lock != nullptr);
    CR_CHECK_EQ(h->engaged, 1);
    if (g_wait_throws) throw std::bad_alloc();
    if (!g_wait_ok) return false;
    ++g_lock_depth;
    if (g_lock_depth > g_max_lock_depth) g_max_lock_depth = g_lock_depth;
    if (g_clear_container_on_wait) h->container = nullptr;
    return true;
}

void fake_leave_cs(void* lock) {
    ++g_unlock_calls;
    g_handle_events.push_back("unlock");
    CR_CHECK(lock == &g_lock_obj);
    CR_CHECK(g_lock_depth > 0);
    --g_lock_depth;
    if (g_unlock_throws) throw std::bad_alloc();
}

void fake_release(void* handle) {
    ++g_release_calls;
    g_handle_events.push_back("release");
    auto* h = static_cast<FakeHandle*>(handle);
    g_last_engaged_before_release = h->engaged;
    if (h->engaged == 0) {
        ++g_release_noop_calls;
        g_last_engaged_after_release = h->engaged;
        return;
    }
    CR_CHECK_EQ(g_lock_depth, 0);
    h->engaged = 0;
    g_last_engaged_after_release = h->engaged;
    --g_ref_count;
    if (g_release_throws) throw std::bad_alloc();
}

size_t fake_write(void* file, const uint8_t* bytes, size_t n) {
    ++g_write_calls;
    g_handle_events.push_back("write");
    if (g_write_throws) throw std::bad_alloc();
    auto* c = reinterpret_cast<CachedFile*>(file);
    g_written_files.push_back(c->name);
    c->bytes.assign(bytes, bytes + n);
    const bool fail_this = !g_fail_write_file.empty() && c->name == g_fail_write_file;
    if ((g_corrupt_write || fail_this) && !c->bytes.empty()) c->bytes[0] ^= 0xFF;
    c->f.data = c->bytes.data();
    c->f.size = n;
    c->f.kept = 0xDEAD;
    return g_short_write ? n - 1 : n;
}

const char* fake_save_dir() { return g_dir.c_str(); }

void* fake_name_token(void* out, const char* name) {
    auto* token = static_cast<FakeToken*>(out);
    *token = {};
    token->handle = 1;
    std::strncpy(token->name, name, sizeof(token->name) - 1);
    return out;
}

void* fake_message_build(void* out, const void* target, const void* command) {
    auto* message = static_cast<FakeMessage*>(out);
    message->target = *static_cast<const FakeToken*>(target);
    message->command = *static_cast<const FakeToken*>(command);
    message->argument = nullptr;
    message->has_argument = 1;
    return out;
}

void* fake_set_argument(void* out, const char* argument) {
    auto* message = static_cast<FakeMessage*>(out);
    message->argument = static_cast<char*>(std::malloc(std::strlen(argument) + 1));
    std::strcpy(message->argument, argument);
    ++g_arguments_live;
    return out;
}

void fake_free_block(void* slot, void* block) {
    if (*static_cast<void**>(slot) != block) ++g_bad_frees;
    std::free(block);
    --g_arguments_live;
}

std::string action_of(const void* out) {
    const auto* m = static_cast<const FakeMessage*>(out);
    return std::string(m->target.name) + "/" + m->command.name + "/" + (m->argument ? m->argument : "<none>");
}

void fake_show_modal(const char* prompt, const char* confirm_label, const char* dismiss_label, const void* on_confirm,
                     const void* on_dismiss, uint8_t flag) {
    ++g_dialog_calls;
    g_dialog = {prompt, confirm_label, dismiss_label, action_of(on_confirm), action_of(on_dismiss), flag};
    std::vector<void*> children = root_children();
    if (!fake_find_panel(nullptr, "ConfirmationModal")) {
        children.push_back(&g_modal_widget);
        set_root_children(children);
    }
    if (g_dialog_removes_other) {
        children.erase(std::remove(children.begin(), children.end(), &g_other_widget), children.end());
        set_root_children(children);
    }
}

void fake_widget_update(void* w) {
    g_updated.push_back(w);
    g_update_widget(w);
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
    b.set_fn("game.fn.save_system_get", reinterpret_cast<V>(fake_system_get));
    b.set_fn("game.fn.save_container_open", reinterpret_cast<V>(fake_open));
    b.set_fn("game.fn.save_container_wait_ready", reinterpret_cast<V>(fake_wait));
    b.set_fn("game.fn.save_handle_release", reinterpret_cast<V>(fake_release));
    b.set_fn("game.fn.savefile_write", reinterpret_cast<V>(fake_write));
    b.set_fn("core.fn.active_save_directory", reinterpret_cast<V>(fake_save_dir));
    b.set_fn("core.fn.leave_critical_section", reinterpret_cast<V>(fake_leave_cs));
    b.set_field("game.field.save_handle.lock", offsetof(FakeHandle, lock));
    b.set_field("game.field.save_handle.container", offsetof(FakeHandle, container));
    b.set_field("game.field.save_handle.engaged", offsetof(FakeHandle, engaged));
    b.set_field("game.field.save_system.records", offsetof(FakeSlot, records));
    b.set_field("game.field.save_system.record_count", offsetof(FakeSlot, count));
    b.set_field("game.field.save_record.name", offsetof(FakeRecord, name));
    b.set_field("game.field.save_record.files", offsetof(FakeRecord, files));
    b.set_field("game.field.save_record.file_count", offsetof(FakeRecord, count));
    b.set_field("game.field.savefile.data", offsetof(FakeFile, data));
    b.set_field("game.field.savefile.size", offsetof(FakeFile, size));
    b.set_field("game.field.savefile.name", offsetof(FakeFile, name));
    b.set_field("game.field.savefile.name_len", offsetof(FakeFile, name_len));
    b.set_field("game.field.savefile.kept", offsetof(FakeFile, kept));
    b.set_field("game.field.savefile.tag", offsetof(FakeFile, tag));
    b.set_field("game.field.frontend_character.appearance", offsetof(FakeEntry, appearance));
    b.set_field("game.field.frontend_character.class", offsetof(FakeEntry, klass));
    b.set_field("game.field.frontend_character.level", offsetof(FakeEntry, level));
    b.set_field("game.field.frontend_character.header_byte", offsetof(FakeEntry, header_byte));
    b.set_const("game.const.save_handle_size", sizeof(FakeHandle));
    b.set_const("game.const.save_system_slot_stride", sizeof(FakeSlot));
}

void bind_ui(ol::cr::Bindings& b) {
    b.set_fn("game.fn.ui_show_confirmation_modal", reinterpret_cast<V>(fake_show_modal));
    b.set_fn("game.fn.ui_name_token_init", reinterpret_cast<V>(fake_name_token));
    b.set_fn("game.fn.ui_message_build", reinterpret_cast<V>(fake_message_build));
    b.set_fn("game.fn.ui_message_set_argument", reinterpret_cast<V>(fake_set_argument));
    b.set_fn("game.fn.ui_free_block", reinterpret_cast<V>(fake_free_block));
    b.set_fn("game.fn.widget_update", reinterpret_cast<V>(fake_widget_update));
    b.set_field("game.field.ui_message.argument", offsetof(FakeMessage, argument));
    b.set_const("game.const.ui_name_token_size", sizeof(FakeToken));
    b.set_const("game.const.ui_message_size", sizeof(FakeMessage));
    b.set_fn("game.fn.ui_set_enabled", reinterpret_cast<V>(fake_set_enabled));
    b.set_fn("game.fn.widget_find_child", reinterpret_cast<V>(fake_find_child));
    b.set_var("game.var.main_menu_panel_vtable", &g_main_menu_vtable);
    b.set_field("game.field.widget.active", offsetof(FakeWidget, active));
    b.set_field("game.field.widget.children", offsetof(FakeWidget, children));
    b.set_field("game.field.widget.children_count", offsetof(FakeWidget, count));
}

struct D2sSpec {
    uint32_t version = 0x69;
    size_t size = 0x400;
    uint8_t level = 42;
    uint8_t klass = 1;
    uint8_t edition = 2;
    uint16_t status = 0x20;
    size_t name_at = 0;
};

std::vector<uint8_t> make_d2s(const char* name, const D2sSpec& spec = {}) {
    std::vector<uint8_t> d(spec.size, 0);
    const bool current = spec.version == 0x69 || spec.version == 0x44520005;
    const bool oldest = spec.version == 0x47;
    const size_t middle_name_at = spec.name_at ? spec.name_at : (spec.version >= 0x63 ? 0x10B : 0x14);
    const size_t name_at = current ? 0x12B : (oldest ? 0x08 : middle_name_at);
    const size_t app_at = current ? 0x78 : (oldest ? 0x26 : 0x88);
    const size_t class_at = current ? 0x18 : (oldest ? 0x22 : 0x28);
    const size_t level_at = current ? 0x1B : (oldest ? 0x24 : 0x2B);
    const size_t status_at = current ? 0x14 : (oldest ? 0x18 : 0x24);
    const uint32_t magic = 0xAA55AA55u;
    const uint32_t size = static_cast<uint32_t>(spec.size);
    std::memcpy(d.data(), &magic, 4);
    std::memcpy(d.data() + 4, &spec.version, 4);
    std::memcpy(d.data() + 8, &size, 4);
    std::strncpy(reinterpret_cast<char*>(d.data() + name_at), name, 15);
    for (size_t i = 0; i < 11; ++i) d[app_at + i] = static_cast<uint8_t>(0xA0 + i);
    d[class_at] = spec.klass;
    d[level_at] = spec.level;
    std::memcpy(d.data() + status_at, &spec.status, 2);
    if (!oldest) {
        d[current ? 0xF8 : 0xD0] = spec.edition;
        d[current ? 0xF7 : 0xCF] = 0x3C;
    }
    uint32_t sum = 0;
    for (uint8_t byte : d) sum = ((sum << 1) | (sum >> 31)) + byte;
    std::memcpy(d.data() + 12, &sum, 4);
    return d;
}

std::filesystem::path u8_path(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

void write_d2s(const char* name, const std::vector<uint8_t>& d) {
    std::ofstream out(u8_path(g_dir) / u8_path(std::string(name) + ".d2s"), std::ios::binary);
    out.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
}

struct D2iPageSpec {
    uint32_t magic = 0xAA55AA55u;
    uint32_t format = 2u;
    uint32_t version = 0x69u;
    uint32_t gold = 0u;
    uint16_t page_len = 68u;
    uint8_t kind = 0u;
    uint8_t fill = 0u;
};

std::vector<uint8_t> make_d2i_page(const D2iPageSpec& spec = {}) {
    std::vector<uint8_t> p(spec.page_len, spec.fill);
    if (p.size() >= 0x40u) {
        std::memset(p.data(), 0, 0x40u);
        std::memcpy(p.data() + 0x00, &spec.magic, 4);
        std::memcpy(p.data() + 0x04, &spec.format, 4);
        std::memcpy(p.data() + 0x08, &spec.version, 4);
        std::memcpy(p.data() + 0x0C, &spec.gold, 4);
        std::memcpy(p.data() + 0x10, &spec.page_len, 2);
        p[0x14] = spec.kind;
    }
    if (p.size() >= 68u) {
        p[64] = 'J';
        p[65] = 'M';
        p[66] = 0;
        p[67] = 0;
    }
    return p;
}

std::vector<uint8_t> make_d2i(const std::vector<D2iPageSpec>& pages) {
    std::vector<uint8_t> out;
    for (const D2iPageSpec& spec : pages) {
        const std::vector<uint8_t> page = make_d2i_page(spec);
        out.insert(out.end(), page.begin(), page.end());
    }
    return out;
}

void write_raw_file(const char* filename, const std::vector<uint8_t>& d) {
    std::ofstream out(u8_path(g_dir) / u8_path(filename), std::ios::binary);
    if (!d.empty()) out.write(reinterpret_cast<const char*>(d.data()), static_cast<std::streamsize>(d.size()));
}

void set_cached_bytes(CachedFile* c, const std::vector<uint8_t>& d, uint32_t kept = 0x1234u) {
    c->bytes = d;
    c->f.data = c->bytes.data();
    c->f.size = c->bytes.size();
    c->f.kept = kept;
}

void sync_cache() {
    g_record_ptrs.clear();
    for (auto& rec : g_records) {
        rec->ptrs.clear();
        for (auto& f : rec->files) rec->ptrs.push_back(&f->f);
        rec->r = {rec->name.c_str(), rec->ptrs.data(), rec->ptrs.size()};
        g_record_ptrs.push_back(&rec->r);
    }
    g_slots[0] = {g_record_ptrs.data(), g_record_ptrs.size(), {}};
}

CachedFile* add_cached(const char* record, const char* file, uint64_t tag) {
    CachedRecord* rec = nullptr;
    for (auto& r : g_records)
        if (r->name == record) rec = r.get();
    if (!rec) {
        g_records.push_back(std::make_unique<CachedRecord>());
        rec = g_records.back().get();
        rec->name = record;
    }
    auto c = std::make_unique<CachedFile>();
    c->name = file;
    c->bytes.assign(16, 0xCC);
    c->f = {c->bytes.data(), c->bytes.size(), c->name.c_str(), c->name.size(), 0x1234, tag};
    rec->files.push_back(std::move(c));
    CachedFile* out = rec->files.back().get();
    sync_cache();
    return out;
}

void set_entry(int i, const char* name, uint16_t progress, uint8_t mode, uint64_t tag) {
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
    g_main_menu.active = 0;
    g_root_widget = {nullptr, 1, nullptr, 0};
    g_modal_widget = {nullptr, 1, nullptr, 0};
    g_other_widget = {nullptr, 1, nullptr, 0};
    set_root_children({&g_main_menu, &g_other_widget});
    g_root = &g_root_widget;
    g_updated.clear();
    g_dialog_calls = g_arguments_live = g_bad_frees = 0;
    g_dialog = {};
    ol::cr::tables::get_store().by_key.clear();
    g_modal_exists = false;
    g_selection = {};
    g_records.clear();
    sync_cache();
    g_system_ok = g_lock_ok = g_container_ok = g_wait_ok = true;
    g_clear_container_on_wait = false;
    g_open_calls = g_wait_calls = g_unlock_calls = g_release_calls = g_release_noop_calls = g_write_calls = 0;
    g_lock_depth = g_ref_count = 0;
    g_max_lock_depth = g_max_ref_count = 0;
    g_last_engaged_before_release = 0;
    g_last_engaged_after_release = 0xFF;
    g_handle_events.clear();
    g_opened_names.clear();
    g_written_files.clear();
    g_fail_open_name.clear();
    g_fail_write_file.clear();
    g_open_index = 99;
    g_corrupt_write = g_short_write = false;
    g_prepare_calls = g_launch_calls = g_selected_calls = g_select_calls = 0;
    g_prepare_opens_modal = false;
    g_original_throws = false;
    g_log_throws = g_wait_throws = g_write_throws = g_unlock_throws = g_release_throws = g_dialog_removes_other = false;
    g_select_index = -1;
    g_logs.clear();
    g_enable_calls = 0;
    g_enabled = false;
    g_child_parent = nullptr;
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
    void (*update_widget)(void*) = nullptr;

    explicit Fixture(bool refresh, bool ui = true, const char* unbound = nullptr) {
        reset_world();
        bind_base(b);
        if (refresh) bind_refresh(b);
        if (ui) bind_ui(b);
        if (unbound) b.set_const(unbound, 0);
        for (const ol_cr_required_binding_t* r = ol_cr_frontend_launch_required; unbound && r->name; ++r)
            if (std::strcmp(r->name, unbound) == 0 && r->kind == OL_CR_BIND_CONST) b.set_field(unbound, 0);
        ol_cr_register_frontend(t.get(), b.get());
        ol_cr_register_ui(t.get(), b.get());
        update_widget = t.find_by_ordinal<void(void*)>(1002);
        g_update_widget = update_widget;
        prepare = t.find_by_ordinal<void(void*)>(1103);
        launch = t.find_by_ordinal<bool(uint32_t, void*)>(1066);
        launch_selected = t.find_by_ordinal<void(uint64_t, uint32_t)>(1067);
    }
};

/* One offline LoD character "Ann" at index 0 with a valid save on disk and one cached copy. */
CachedFile* seed_ann(uint16_t progress = 0, uint8_t mode = 2) {
    set_entry(0, "Ann", progress, mode, 0x111);
    g_list.count = 1;
    write_d2s("Ann", make_d2s("Ann"));
    return add_cached("Ann", "Ann.d2s", 0x111);
}

CachedFile* seed_ann_spec(const D2sSpec& spec) {
    set_entry(0, "Ann", 0, spec.edition, 0x111);
    g_list.count = 1;
    write_d2s("Ann", make_d2s("Ann", spec));
    return add_cached("Ann", "Ann.d2s", 0x111);
}

const char* kCancelPrepare = "WARN Offline character launch cancelled: route=prepare result=";

bool cancelled(const char* route_prefix, const char* result) {
    return logged(std::string(route_prefix) + result + ".");
}

void test_V1_prepare_null() {
    Fixture f(true);
    f.prepare(nullptr);
    CR_CHECK(logged("INFO Character environment launch check: route=prepare result=no-character-index."));
    CR_CHECK_EQ(g_prepare_calls, 0);
}

void test_V2_prepare_reloads_from_disk() {
    Fixture f(true);
    CachedFile* c = seed_ann();
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK_EQ(g_prepare_ref.index, 0u);
    CR_CHECK_EQ(g_open_calls, 1);
    CR_CHECK_EQ(g_open_index, 0u);
    CR_CHECK_EQ(g_release_calls, 1);
    CR_CHECK_EQ(g_write_calls, 1);
    CR_CHECK_EQ(c->bytes.size(), 0x400u);
    CR_CHECK_EQ(c->f.kept, 0x1234u);
    CR_CHECK_EQ(c->f.tag, 0x111u);
    CR_CHECK_EQ(g_entries[0].level, 42);
    CR_CHECK_EQ(g_entries[0].klass, 1);
    CR_CHECK_EQ(g_entries[0].progress, 0x20);
    CR_CHECK_EQ(g_entries[0].mode, 2);
    CR_CHECK_EQ(g_entries[0].header_byte, 0x3C);
    CR_CHECK_EQ(g_entries[0].appearance[0], 0xA0);
    CR_CHECK_EQ(g_entries[0].appearance[10], 0xAA);
    CR_CHECK_EQ(g_entries[0].appearance[11], 0);
    CR_CHECK_EQ(g_entries[0].tag, 0x111u);
    CR_CHECK(!ol_cr_frontend_load_failed());
}

void test_V3_prepare_waits_for_difficulty() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("INFO Character environment launch check: route=prepare result=waiting-for-difficulty."));
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK_EQ(g_write_calls, 0);
    CR_CHECK(ol_cr_frontend_has_pending());
    CR_CHECK(ol_cr_frontend_difficulty_modal_open());
    CR_CHECK_EQ(std::string(ol_cr_frontend_pending_name()), std::string("Ann"));
}

void test_V4_classic_progression_4_waits() {
    Fixture f(true);
    seed_ann(0x400, 1);
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(logged("INFO Character environment launch check: route=prepare result=waiting-for-difficulty."));
    CR_CHECK(!ol_cr_frontend_has_pending());
}

void test_V5_prepare_missing_save() {
    Fixture f(true);
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
    CR_CHECK(logged("INFO Character environment launch check: route=prepare result=record-not-found."));
    CR_CHECK_EQ(g_prepare_calls, 0);
    CR_CHECK_EQ(g_release_calls, 1);
    CR_CHECK(ol_cr_frontend_load_failed());
    f.update_widget(&g_main_menu);
    CR_CHECK(!ol_cr_frontend_load_failed());
    CR_CHECK_EQ(g_dialog_calls, 1);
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
    CR_CHECK_EQ(g_open_calls, 0);
}

void test_V10_null_ref_nothing_pending() {
    Fixture f(true);
    CR_CHECK(!f.launch(1, nullptr));
    CR_CHECK(logged("INFO Character environment launch check: route=direct result=no-character-index."));
    CR_CHECK_EQ(g_launch_calls, 0);
}

void test_V11_selected_none() {
    Fixture f(true);
    f.launch_selected(0xC0FFEE, 2);
    CR_CHECK(logged("INFO Character environment launch check: route=selected result=no-selected-character."));
    CR_CHECK_EQ(g_selected_calls, 1);
    CR_CHECK_EQ(g_selected_ctx, 0xC0FFEEu);
}

void test_V12_selected_reloads() {
    Fixture f(true);
    seed_ann();
    g_selection = {{1, 0, 0}, true};
    f.launch_selected(7, 1);
    CR_CHECK_EQ(g_write_calls, 1);
    CR_CHECK_EQ(g_entries[0].level, 42);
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
    FakeRef ref{1, 0, 0};
    struct Case {
        uint32_t version;
        size_t size;
        int prepares;
    };
    const Case cases[] = {
        {0x69, 0xFFFF, 1}, {0x69, 0x10000, 0}, {0x44520005, 0x10000, 1}, {0x44520005, 0x100001, 0},
        {0x46, 0x400, 0},  {0x6A, 0x400, 0},
    };
    for (const Case& c : cases) {
        Fixture f(true);
        seed_ann();
        D2sSpec spec;
        spec.version = c.version;
        spec.size = c.size;
        write_d2s("Ann", make_d2s("Ann", spec));
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, c.prepares);
        if (!c.prepares) CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
    }
}

void test_V15_level_fixup_by_version() {
    FakeRef ref{1, 0, 0};
    const uint32_t versions[] = {0x69, 0x44520005, 0x60};
    const uint8_t want[] = {255, 255, 0};
    for (int i = 0; i < 3; ++i) {
        Fixture f(true);
        seed_ann();
        D2sSpec spec;
        spec.version = versions[i];
        spec.level = 0;
        write_d2s("Ann", make_d2s("Ann", spec));
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_entries[0].level, want[i]);
    }
}

void test_V16_cache_lookup_order() {
    FakeRef ref{1, 0, 0};
    {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x111);
        g_list.count = 1;
        write_d2s("Ann", make_d2s("Ann"));
        CachedFile* other = add_cached("Bob", "Ann.d2s", 0x111);
        f.prepare(&ref);
        CR_CHECK(cancelled(kCancelPrepare, "cache-file-not-found"));
        CR_CHECK_EQ(other->bytes.size(), 16u);
    }
    {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x111);
        g_list.count = 1;
        write_d2s("Ann", make_d2s("Ann"));
        CachedFile* a = add_cached("ANN", "Ann.d2s", 0x999);
        CachedFile* b = add_cached("ANN", "Ann.d2s", 0x111);
        f.prepare(&ref);
        CR_CHECK_EQ(a->bytes.size(), 16u);
        CR_CHECK_EQ(b->bytes.size(), 0x400u);
    }
    {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x111);
        g_list.count = 1;
        write_d2s("Ann", make_d2s("Ann"));
        std::filesystem::rename(std::filesystem::path(g_dir) / "Ann.d2s", std::filesystem::path(g_dir) / "Ann.D2S");
        add_cached("ann", "Ann.ctlo", 0);
        CachedFile* only = add_cached("ann", "Ann.D2S", 0x5);
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(only->bytes.size(), 0x400u);
    }
    {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x111);
        g_list.count = 1;
        write_d2s("Ann", make_d2s("Ann"));
        add_cached("Ann", "Ann.d2s", 0x5);
        add_cached("Ann", "Ann.d2s", 0x6);
        f.prepare(&ref);
        CR_CHECK(cancelled(kCancelPrepare, "cache-file-not-found"));
        CR_CHECK_EQ(g_write_calls, 0);
    }
}

void test_V17_cache_verify_mismatch() {
    FakeRef ref{1, 0, 0};
    for (int mode = 0; mode < 2; ++mode) {
        Fixture f(true);
        seed_ann();
        (mode == 0 ? g_corrupt_write : g_short_write) = true;
        f.prepare(&ref);
        CR_CHECK(cancelled(kCancelPrepare, "cache-file-not-found"));
        CR_CHECK_EQ(g_prepare_calls, 0);
    }
}

void test_V18_summary_name_differs() {
    Fixture f(true);
    seed_ann();
    write_d2s("Ann", make_d2s("Zed"));
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
    CR_CHECK_EQ(g_write_calls, 0);
}

void test_V19_save_container_unavailable() {
    FakeRef ref{1, 0, 0};
    for (int mode = 0; mode < 5; ++mode) {
        Fixture f(true);
        seed_ann();
        if (mode == 0) g_system_ok = false;
        if (mode == 1) g_container_ok = false;
        if (mode == 2) g_wait_ok = false;
        if (mode == 3) g_lock_ok = false;
        if (mode == 4) g_clear_container_on_wait = true;
        f.prepare(&ref);
        CR_CHECK(cancelled(kCancelPrepare, "save-container-unavailable"));
        CR_CHECK_EQ(g_release_calls, mode == 0 ? 0 : 1);
        CR_CHECK_EQ(g_unlock_calls, mode == 4 ? 1 : 0);
        CR_CHECK_EQ(g_wait_calls, (mode == 2 || mode == 4) ? 1 : 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        if (mode == 0) CR_CHECK(g_handle_events.empty());
        if (mode == 1 || mode == 3) CR_CHECK(g_handle_events == (std::vector<std::string>{"open", "release"}));
        if (mode == 2) CR_CHECK(g_handle_events == (std::vector<std::string>{"open", "wait", "release"}));
        if (mode == 4) CR_CHECK(g_handle_events == (std::vector<std::string>{"open", "wait", "unlock", "release"}));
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
    CR_CHECK_EQ(count_prefix("WARN pre-launch re-read unavailable: unbound game.fn.save_system_get"), 1u);
    CR_CHECK(!ol_cr_frontend_load_failed());
}

void test_V21_tick_cancels_closed_modal() {
    Fixture f(true);
    seed_ann(0x500, 2);
    g_prepare_opens_modal = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    g_panel.active = 0;
    f.update_widget(&g_main_menu);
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
    f.update_widget(&g_main_menu);
    CR_CHECK_EQ(g_enable_calls, 2);
    CR_CHECK(g_enabled);
    CR_CHECK(g_child_parent == &g_main_menu);
    g_selection = {{1, 0, 5}, true};
    f.update_widget(&g_main_menu);
    CR_CHECK(!g_enabled);
    f.update_widget(nullptr);
    CR_CHECK_EQ(g_enable_calls, 4);
}

void test_V23_any_missing_binding_launches_untouched() {
    size_t listed = 0;
    for (const ol_cr_required_binding_t* r = ol_cr_frontend_launch_required; r->name; ++r, ++listed) {
        Fixture f(true, true, r->name);
        seed_ann(0x500, 2);
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        g_selection = {{1, 0, 0}, true};
        g_prepare_opens_modal = true;
        const FakeEntry before = g_entries[0];
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK(!ol_cr_frontend_has_pending());
        CR_CHECK(f.launch(2, &ref));
        f.launch_selected(7, 2);
        f.update_widget(&g_main_menu);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_launch_calls, 1);
        CR_CHECK_EQ(g_selected_calls, 1);
        CR_CHECK_EQ(g_open_calls, 0);
        CR_CHECK_EQ(g_select_calls, 0);
        CR_CHECK_EQ(g_dialog_calls, 0);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK(std::memcmp(&before, &g_entries[0], sizeof(before)) == 0);
        CR_CHECK_EQ(count_prefix(std::string("WARN pre-launch re-read unavailable: unbound ") + r->name), 1u);
    }
    CR_CHECK_EQ(listed, 62u);
}

void test_V28_cancel_shows_load_failed_modal() {
    Fixture f(true);
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    auto& strings = ol::cr::tables::get_store().by_key;
    strings["d2rloader:D2RLoaderCharacterLoadFailed"].text = "Load failed";
    strings["d2r:strOk"].text = "OK";
    strings["d2r:strClose"].text = "Close";
    set_root_children({&g_modal_widget, &g_main_menu, &g_other_widget});
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 0);
    CR_CHECK_EQ(g_dialog_calls, 0);
    f.update_widget(&g_main_menu);
    CR_CHECK_EQ(g_dialog_calls, 1);
    CR_CHECK_EQ(g_dialog.prompt, std::string("Load failed"));
    CR_CHECK_EQ(g_dialog.confirm_label, std::string("OK"));
    CR_CHECK_EQ(g_dialog.dismiss_label, std::string("Close"));
    CR_CHECK_EQ(g_dialog.confirm_action, std::string("PanelManager/ClosePanel/ConfirmationModal"));
    CR_CHECK_EQ(g_dialog.dismiss_action, g_dialog.confirm_action);
    CR_CHECK_EQ(g_dialog.flag, 1);
    CR_CHECK_EQ(g_arguments_live, 0);
    CR_CHECK_EQ(g_bad_frees, 0);
    CR_CHECK(root_children() == (std::vector<void*>{&g_main_menu, &g_other_widget, &g_modal_widget}));
    f.update_widget(&g_main_menu);
    CR_CHECK_EQ(g_dialog_calls, 1);
}

void test_V29_name_offset_before_rotw() {
    struct Case {
        uint32_t version;
        size_t name_at;
        const char* stale;
    };
    const Case cases[] = {
        {0x60, 0x14, nullptr}, {0x62, 0x10B, nullptr}, {0x63, 0x10B, nullptr}, {0x63, 0x10B, "Zed"},
    };
    for (const Case& c : cases) {
        Fixture f(true);
        seed_ann();
        D2sSpec spec;
        spec.version = c.version;
        spec.name_at = c.name_at;
        std::vector<uint8_t> d = make_d2s("Ann", spec);
        if (c.stale) {
            std::memcpy(d.data() + 0x14, c.stale, 4);
            std::memset(d.data() + 12, 0, 4);
            uint32_t sum = 0;
            for (uint8_t byte : d) sum = ((sum << 1) | (sum >> 31)) + byte;
            std::memcpy(d.data() + 12, &sum, 4);
        }
        write_d2s("Ann", d);
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_entries[0].level, 42);
    }
}

void test_V30_exceptions_stay_inside_exports() {
    Fixture f(true);
    seed_ann();
    g_selection = {{1, 0, 0}, true};
    g_original_throws = true;
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(!f.launch(2, &ref));
    f.launch_selected(7, 2);
    CR_CHECK_EQ(g_prepare_calls + g_launch_calls + g_selected_calls, 3);
    CR_CHECK_EQ(count_prefix("ERROR Offline character launch failed: an internal exception was caught."), 3u);
}

void test_V24_bad_header_rejected() {
    FakeRef ref{1, 0, 0};
    for (int mode = 0; mode < 4; ++mode) {
        Fixture f(true);
        seed_ann();
        D2sSpec spec;
        if (mode == 2) spec.klass = 8;
        if (mode == 3) spec.edition = 0;
        std::vector<uint8_t> d = make_d2s("Ann", spec);
        if (mode == 0) d[0x200] ^= 1;
        if (mode == 1) d[8] = 0x10;
        write_d2s("Ann", d);
        f.prepare(&ref);
        CR_CHECK(logged("WARN Offline character load failed: could not read a valid D2S at \"" +
                        (std::filesystem::path(g_dir) / "Ann.d2s").string() + "\"."));
        CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
    }
}

void test_V25_older_layouts_derive_edition() {
    FakeRef ref{1, 0, 0};
    struct Case {
        uint32_t version;
        uint8_t klass, edition;
        uint16_t status;
        uint8_t want;
    };
    const Case cases[] = {
        {0x60, 1, 9, 0x20, 2}, {0x60, 7, 0, 0, 3}, {0x60, 1, 0, 0, 1}, {0x68, 1, 3, 0, 3},
    };
    for (const Case& c : cases) {
        Fixture f(true);
        seed_ann();
        D2sSpec spec;
        spec.version = c.version;
        spec.klass = c.klass;
        spec.edition = c.edition;
        spec.status = c.status;
        write_d2s("Ann", make_d2s("Ann", spec));
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_entries[0].mode, c.want);
        CR_CHECK_EQ(g_entries[0].header_byte, 0x3C);
    }
}

void test_V27_v71_has_no_size_or_checksum_field() {
    Fixture f(true);
    seed_ann();
    D2sSpec spec;
    spec.version = 0x47;
    write_d2s("Ann", make_d2s("Ann", spec));
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
}

void test_V26_cached_name_must_be_plain() {
    FakeRef ref{1, 0, 0};
    for (const char* name : {"..Ann.d2s", "sub/Ann.d2s", "sub\\Ann.d2s", "C:Ann.d2s"}) {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x111);
        g_list.count = 1;
        write_d2s("Ann", make_d2s("Ann"));
        add_cached("Ann", name, 0x111);
        f.prepare(&ref);
        CR_CHECK(logged("WARN Offline character load failed: the cached save filename or active save directory "
                        "could not be resolved."));
        CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
    }
}

void test_V31_no_main_menu_vtable_never_cancels_silently() {
    Fixture f(true, true, "game.var.main_menu_panel_vtable");
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    f.update_widget(&g_main_menu);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK(!ol_cr_frontend_load_failed());
    CR_CHECK_EQ(g_dialog_calls, 0);
}

void test_V32_null_ref_and_missing_original() {
    for (const char* missing : {static_cast<const char*>(nullptr), "game.fn.save_system_get"}) {
        Fixture f(true, true, missing);
        seed_ann();
        f.prepare(nullptr);
        CR_CHECK(!f.launch(2, nullptr));
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK_EQ(g_launch_calls, 0);
        f.b.set_fn("game.fn.original_LaunchFrontendCharacterWithEnvironmentWarning", nullptr);
        FakeRef ref{1, 0, 0};
        CR_CHECK(!f.launch(2, &ref));
        FakeRef online{2, 0, 0};
        CR_CHECK(!f.launch(2, &online));
        CR_CHECK_EQ(g_launch_calls, 0);
    }
}

void test_V33_null_variable_address_is_unbound() {
    for (const char* name : {"game.var.root_ui", "game.var.frontend_character_list", "game.var.main_menu_panel_vtable"}) {
        Fixture f(true);
        seed_ann(0x500, 2);
        f.b.set_var(name, nullptr);
        g_prepare_opens_modal = true;
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK(f.launch(2, &ref));
        f.update_widget(&g_main_menu);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_launch_calls, 1);
        CR_CHECK_EQ(g_open_calls, 0);
        CR_CHECK(!ol_cr_frontend_has_pending());
    }
}

void test_V34_throwing_log_and_release_callbacks() {
    FakeRef ref{1, 0, 0};
    {
        Fixture f(true);
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        g_selection = {{1, 0, 0}, true};
        g_log_throws = true;
        f.prepare(&ref);
        CR_CHECK(!f.launch(2, &ref));
        f.launch_selected(7, 2);
        CR_CHECK_EQ(g_prepare_calls + g_launch_calls + g_selected_calls, 0);
    }
    Fixture f(true);
    seed_ann();
    g_selection = {{1, 0, 0}, true};
    g_release_throws = true;
    f.prepare(&ref);
    CR_CHECK(f.launch(2, &ref));
    f.launch_selected(7, 2);
    CR_CHECK_EQ(g_release_calls, 3);
    CR_CHECK_EQ(g_prepare_calls + g_launch_calls + g_selected_calls, 3);
    CR_CHECK_EQ(count_prefix("ERROR Offline character load: releasing the save handle threw."), 3u);
}

void test_V35_dialog_shown_during_the_root_walk() {
    Fixture f(true);
    f.b.set_var("game.var.panel_manager", &g_root);
    g_main_menu.active = 1;
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    f.update_widget(&g_root_widget);
    CR_CHECK_EQ(g_dialog_calls, 1);
    CR_CHECK_EQ(g_dialog.prompt, std::string(""));
    CR_CHECK(g_updated == (std::vector<void*>{&g_main_menu, &g_other_widget}));
    g_updated.clear();
    f.update_widget(&g_root_widget);
    CR_CHECK(g_updated == (std::vector<void*>{&g_main_menu, &g_other_widget, &g_modal_widget}));
}

void test_V36_unusable_message_layout_disables_the_reread() {
    for (const intptr_t size : {intptr_t{0}, intptr_t{0x1000}, intptr_t{0x80}}) {
        Fixture f(true);
        f.b.set_const("game.const.ui_message_size", size);
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        f.update_widget(&g_main_menu);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_dialog_calls, 0);
        CR_CHECK_EQ(count_prefix("WARN pre-launch re-read unavailable: the bound UI message layout does not fit"), 1u);
    }
}

} // namespace

void test_V37_no_widget_dispatch_never_cancels_silently() {
    for (const char* missing : {"game.fn.widget_update", "game.field.widget.active"}) {
        Fixture f(true, true, missing);
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK(f.launch(2, &ref));
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_launch_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
    }
}

void test_V38_children_reordered_or_removed_during_the_root_walk() {
    for (const bool removes : {false, true}) {
        Fixture f(true);
        f.b.set_var("game.var.panel_manager", &g_root);
        g_main_menu.active = 1;
        set_root_children({&g_modal_widget, &g_main_menu, &g_other_widget});
        g_dialog_removes_other = removes;
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        f.update_widget(&g_root_widget);
        CR_CHECK_EQ(g_dialog_calls, 1);
        std::vector<void*> expected{&g_modal_widget, &g_main_menu};
        if (!removes) expected.push_back(&g_other_widget);
        CR_CHECK(g_updated == expected);
        CR_CHECK(root_children().back() == &g_modal_widget);
    }
}

void test_V39_throwing_logger_never_changes_the_launch() {
    FakeRef ref{1, 0, 0};
    {
        Fixture f(true, true, "game.fn.save_system_get");
        seed_ann();
        g_log_throws = true;
        CR_CHECK(f.launch(2, &ref));
        CR_CHECK_EQ(g_launch_calls, 1);
    }
    Fixture f(true);
    seed_ann();
    std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
    g_log_throws = true;
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 0);
    CR_CHECK(ol_cr_frontend_load_failed());
    f.update_widget(&g_main_menu);
    CR_CHECK_EQ(g_dialog_calls, 1);
}

void test_V40_widget_vtable_update_enables_reread() {
    {
        Fixture f(true, true, "game.fn.widget_update");
        f.b.set_const("game.const.widget_vtable_update", static_cast<intptr_t>(2 * sizeof(void*)));
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(ol_cr_frontend_load_failed());
    }
    {
        Fixture f(true, true, "game.fn.widget_update");
        f.b.set_const("game.const.widget_vtable_update", static_cast<intptr_t>(2 * sizeof(void*)));
        seed_ann();
        D2sSpec spec;
        spec.level = 77;
        write_d2s("Ann", make_d2s("Ann", spec));
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_entries[0].level, 77u);
    }
    {
        Fixture f(true, true, "game.fn.widget_update");
        f.b.set_const("game.const.widget_vtable_update", 3);
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        FakeRef ref{1, 0, 0};
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
    }
}

void test_V41_utf8_cached_filename() {
    FakeRef ref{1, 0, 0};
    for (const char* name : {"\xC3\x89" "clair", "\xE5\x8B\x87\xE8\x80\x85"}) {
        Fixture f(true);
        set_entry(0, name, 0, 2, 0x333);
        g_list.count = 1;
        write_d2s(name, make_d2s(name));
        const std::string d2s_name = std::string(name) + ".d2s";
        CachedFile* c = add_cached(name, d2s_name.c_str(), 0x333);
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_write_calls, 1);
        CR_CHECK_EQ(c->bytes.size(), 0x400u);
        CR_CHECK_EQ(g_entries[0].level, 42);
    }
    // Boundary rejections: null pointer, zero length, overlong length (>256), and embedded NUL byte.
    const std::string long_d2s(260, 'a');
    const std::string long_name = long_d2s + ".d2s";
    const char nul_name[] = {'A', 'n', 'n', '\0', '.', 'd', '2', 's'};
    struct BadCase {
        const char* ptr;
        uint64_t len;
    };
    const BadCase bad_cases[] = {
        {nullptr, 7},
        {"Ann.d2s", 0},
        {long_name.c_str(), static_cast<uint64_t>(long_name.size())},
        {nul_name, sizeof(nul_name)},
    };
    for (const auto& bc : bad_cases) {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x333);
        g_list.count = 1;
        write_d2s("Ann", make_d2s("Ann"));
        CachedFile* c = add_cached("Ann", "Ann.d2s", 0x333);
        c->f.name = bc.ptr;
        c->f.name_len = bc.len;
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(ol_cr_frontend_load_failed());
    }
    // Direct ol_cr_frontend_tick exception barrier: throwing logger never unwinds out of tick.
    {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x333);
        g_list.count = 1;
        f.prepare(&ref);
        CR_CHECK(ol_cr_frontend_load_failed());
        g_log_throws = true;
        ol_cr_frontend_tick(&g_main_menu);
        g_log_throws = false;
        CR_CHECK(!ol_cr_frontend_load_failed());
    }
}

void test_V42_save_handle_lock_and_release_lifecycle() {
    FakeRef ref{1, 0, 0};
    const std::vector<std::string> kFullCycle{"open", "wait", "write", "unlock", "release"};
    const std::vector<std::string> kEarlyCycle{"open", "wait", "unlock", "release"};
    {
        Fixture f(true);
        seed_ann();
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(g_handle_events == kFullCycle);
        CR_CHECK_EQ(g_last_engaged_before_release, 1);
        CR_CHECK_EQ(g_last_engaged_after_release, 0);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_unlock_calls, 1);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }
    for (int mode = 0; mode < 4; ++mode) {
        Fixture f(true);
        seed_ann();
        if (mode == 0) std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        if (mode == 1) {
            g_records.clear();
            sync_cache();
        }
        if (mode == 2) write_d2s("Ann", make_d2s("Zed"));
        if (mode == 3) g_corrupt_write = true;
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(cancelled(kCancelPrepare, (mode == 1 || mode == 3) ? "cache-file-not-found" : "disk-read-failed"));
        CR_CHECK(g_handle_events == (mode == 3 ? kFullCycle : kEarlyCycle));
        CR_CHECK_EQ(g_last_engaged_before_release, 1);
        CR_CHECK_EQ(g_last_engaged_after_release, 0);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_unlock_calls, 1);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }
    {
        Fixture f(true);
        seed_ann();
        g_wait_throws = true;
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(g_handle_events == (std::vector<std::string>{"open", "wait", "release"}));
        CR_CHECK_EQ(g_unlock_calls, 0);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        CR_CHECK_EQ(count_prefix("ERROR Offline character launch failed: an internal exception was caught."), 1u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_write_throws = true;
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(g_handle_events == kFullCycle);
        CR_CHECK_EQ(g_unlock_calls, 1);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        CR_CHECK_EQ(count_prefix("ERROR Offline character launch failed: an internal exception was caught."), 1u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_unlock_throws = true;
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(g_handle_events == kFullCycle);
        CR_CHECK_EQ(g_unlock_calls, 1);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        CR_CHECK_EQ(count_prefix("ERROR Offline character load: unlocking the save container threw."), 1u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_release_throws = true;
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(g_handle_events == kFullCycle);
        CR_CHECK_EQ(g_unlock_calls, 1);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        CR_CHECK_EQ(count_prefix("ERROR Offline character load: releasing the save handle threw."), 1u);
    }
    {
        Fixture f(true);
        seed_ann();
        g_selection = {{1, 0, 0}, true};
        f.prepare(&ref);
        CR_CHECK(f.launch(1, &ref));
        f.launch_selected(7, 2);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_launch_calls, 1);
        CR_CHECK_EQ(g_selected_calls, 1);
        CR_CHECK_EQ(g_open_calls, 3);
        CR_CHECK_EQ(g_wait_calls, 3);
        CR_CHECK_EQ(g_write_calls, 3);
        CR_CHECK_EQ(g_unlock_calls, 3);
        CR_CHECK_EQ(g_release_calls, 3);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        std::vector<std::string> expected;
        for (int i = 0; i < 3; ++i) expected.insert(expected.end(), kFullCycle.begin(), kFullCycle.end());
        CR_CHECK(g_handle_events == expected);
    }
    {
        Fixture f(true);
        set_entry(0, "Ann", 0, 2, 0x111);
        set_entry(1, "Bob", 0, 2, 0x222);
        g_list.count = 2;
        D2sSpec ann_spec;
        ann_spec.level = 42;
        D2sSpec bob_spec;
        bob_spec.level = 77;
        write_d2s("Ann", make_d2s("Ann", ann_spec));
        write_d2s("Bob", make_d2s("Bob", bob_spec));
        add_cached("Ann", "Ann.d2s", 0x111);
        add_cached("Bob", "Bob.d2s", 0x222);
        FakeRef ref_ann{1, 0, 0};
        FakeRef ref_bob{1, 0, 1};
        f.prepare(&ref_ann);
        CR_CHECK(f.launch(1, &ref_bob));
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_launch_calls, 1);
        CR_CHECK_EQ(g_entries[0].level, 42);
        CR_CHECK_EQ(g_entries[1].level, 77);
        CR_CHECK_EQ(g_open_calls, 2);
        CR_CHECK_EQ(g_unlock_calls, 2);
        CR_CHECK_EQ(g_release_calls, 2);
        CR_CHECK_EQ(g_release_noop_calls, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        std::vector<std::string> expected;
        for (int i = 0; i < 2; ++i) expected.insert(expected.end(), kFullCycle.begin(), kFullCycle.end());
        CR_CHECK(g_handle_events == expected);
    }
}

void test_V43_unusable_handle_layout_disables_reread() {
    constexpr auto kPtr = static_cast<intptr_t>(sizeof(void*));
    constexpr auto kSize = static_cast<intptr_t>(sizeof(FakeHandle));
    constexpr auto kLock = static_cast<intptr_t>(offsetof(FakeHandle, lock));
    constexpr auto kContainer = static_cast<intptr_t>(offsetof(FakeHandle, container));
    constexpr auto kEngaged = static_cast<intptr_t>(offsetof(FakeHandle, engaged));
    struct BadLayout {
        intptr_t size;
        intptr_t lock;
        intptr_t container;
        intptr_t engaged;
    };
    const BadLayout cases[] = {
        {0, kLock, kContainer, kEngaged},
        {-8, kLock, kContainer, kEngaged},
        {65, kLock, kContainer, kEngaged},
        {0x100, kLock, kContainer, kEngaged},
        {kSize, -1, kContainer, kEngaged},
        {kSize, kSize - kPtr + 1, kContainer, kEngaged},
        {kSize, kLock, -1, kEngaged},
        {kSize, kLock, kSize - kPtr + 1, kEngaged},
        {kSize, kLock, kContainer, -1},
        {kSize, kLock, kContainer, kSize},
        {kSize, kLock, kContainer, kLock},
        {kSize, kLock, kContainer, kLock + kPtr - 1},
        {kSize, kLock, kContainer, kContainer},
        {kSize, kLock, kContainer, kContainer + kPtr - 1},
    };
    FakeRef ref{1, 0, 0};
    for (const BadLayout& c : cases) {
        Fixture f(true);
        f.b.set_const("game.const.save_handle_size", c.size);
        f.b.set_field("game.field.save_handle.lock", c.lock);
        f.b.set_field("game.field.save_handle.container", c.container);
        f.b.set_field("game.field.save_handle.engaged", c.engaged);
        seed_ann();
        std::filesystem::remove(std::filesystem::path(g_dir) / "Ann.d2s");
        g_selection = {{1, 0, 0}, true};
        f.prepare(&ref);
        CR_CHECK(f.launch(2, &ref));
        f.launch_selected(7, 2);
        f.update_widget(&g_main_menu);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK_EQ(g_launch_calls, 1);
        CR_CHECK_EQ(g_selected_calls, 1);
        CR_CHECK_EQ(g_open_calls, 0);
        CR_CHECK_EQ(g_unlock_calls, 0);
        CR_CHECK_EQ(g_release_calls, 0);
        CR_CHECK_EQ(g_dialog_calls, 0);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK_EQ(count_prefix("WARN pre-launch re-read unavailable: the bound save handle layout does not fit"), 1u);
    }
}

void test_V44_cached_shared_stash_reloads_on_play() {
    Fixture f(true);
    D2sSpec ann_spec;
    ann_spec.edition = 3;
    ann_spec.status = 0x20;
    seed_ann_spec(ann_spec);
    CachedFile* stash = add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
    stash->f.kept = 0x5678u;

    D2iPageSpec p1;
    p1.version = 0x44520006u;
    p1.gold = 1000u;
    p1.page_len = 80u;
    p1.kind = 0u;
    p1.fill = 0x2Au;
    D2iPageSpec p2;
    p2.version = 0x44520005u;
    p2.gold = 0u;
    p2.page_len = 96u;
    p2.kind = 1u;
    p2.fill = 0x3Bu;
    const std::vector<uint8_t> disk_big = make_d2i({p1, p2});
    write_raw_file("ModernSharedStashSoftCoreV2.d2i", disk_big);

    const std::vector<std::string> kTwoCycles{"open", "wait", "write", "unlock", "release",
                                              "open", "wait", "write", "unlock", "release"};
    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK(!ol_cr_frontend_load_failed());
    CR_CHECK_EQ(g_open_calls, 2);
    CR_CHECK_EQ(g_wait_calls, 2);
    CR_CHECK_EQ(g_write_calls, 2);
    CR_CHECK_EQ(g_unlock_calls, 2);
    CR_CHECK_EQ(g_release_calls, 2);
    CR_CHECK_EQ(g_lock_depth, 0);
    CR_CHECK_EQ(g_ref_count, 0);
    CR_CHECK_EQ(g_max_lock_depth, 1);
    CR_CHECK_EQ(g_max_ref_count, 1);
    CR_CHECK(g_opened_names == (std::vector<std::string>{"Ann", "ModernSharedStashSoftCoreV2"}));
    CR_CHECK(g_handle_events == kTwoCycles);
    CR_CHECK(stash->bytes == disk_big);
    CR_CHECK_EQ(stash->bytes.size(), 176u);
    CR_CHECK_EQ(stash->f.kept, 0x5678u);
    CR_CHECK(logged("INFO Offline shared stash reloaded from disk: file=\"ModernSharedStashSoftCoreV2.d2i\" bytes=176."));

    D2iPageSpec p_small;
    p_small.version = 0x69u;
    p_small.gold = 500u;
    p_small.page_len = 68u;
    p_small.kind = 0u;
    const std::vector<uint8_t> disk_small = make_d2i({p_small});
    write_raw_file("ModernSharedStashSoftCoreV2.d2i", disk_small);

    g_handle_events.clear();
    g_opened_names.clear();
    g_logs.clear();
    CR_CHECK(f.launch(1, &ref));
    CR_CHECK_EQ(g_launch_calls, 1);
    CR_CHECK(g_opened_names == (std::vector<std::string>{"Ann", "ModernSharedStashSoftCoreV2"}));
    CR_CHECK(g_handle_events == kTwoCycles);
    CR_CHECK(stash->bytes == disk_small);
    CR_CHECK_EQ(stash->bytes.size(), 68u);
    CR_CHECK_EQ(stash->f.kept, 0x5678u);
    CR_CHECK_EQ(g_lock_depth, 0);
    CR_CHECK_EQ(g_ref_count, 0);
    CR_CHECK_EQ(g_max_lock_depth, 1);
    CR_CHECK_EQ(g_max_ref_count, 1);
    CR_CHECK(logged("INFO Offline shared stash reloaded from disk: file=\"ModernSharedStashSoftCoreV2.d2i\" bytes=68."));
}

void test_V45_identical_shared_stash_skips_write() {
    Fixture f(true);
    D2sSpec ann_spec;
    ann_spec.edition = 3;
    ann_spec.status = 0x20;
    seed_ann_spec(ann_spec);
    const std::vector<uint8_t> disk_d2i = make_d2i({D2iPageSpec{}});
    write_raw_file("ModernSharedStashSoftCoreV2.d2i", disk_d2i);
    CachedFile* stash = add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
    set_cached_bytes(stash, disk_d2i, 3u);

    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK(!ol_cr_frontend_load_failed());
    CR_CHECK_EQ(g_open_calls, 2);
    CR_CHECK_EQ(g_write_calls, 1);
    CR_CHECK(g_written_files == (std::vector<std::string>{"Ann.d2s"}));
    CR_CHECK(g_handle_events == (std::vector<std::string>{"open", "wait", "write", "unlock", "release",
                                                          "open", "wait", "unlock", "release"}));
    CR_CHECK_EQ(stash->f.kept, 3u);
    CR_CHECK_EQ(count_prefix("INFO Offline shared stash reloaded from disk:"), 0u);
    CR_CHECK_EQ(g_lock_depth, 0);
    CR_CHECK_EQ(g_ref_count, 0);
}

void test_V46_uncached_shared_stash_never_opened() {
    Fixture f(true);
    D2sSpec ann_spec;
    ann_spec.edition = 3;
    ann_spec.status = 0x20;
    seed_ann_spec(ann_spec);
    write_raw_file("ModernSharedStashSoftCoreV2.d2i", std::vector<uint8_t>{1, 2, 3});
    write_raw_file("ModernSharedStashHardCoreV2.d2i", make_d2i({D2iPageSpec{}}));
    write_raw_file("SharedStashSoftCoreV2.d2i", make_d2i({D2iPageSpec{}}));
    write_raw_file("SharedStashHardCoreV2.d2i", make_d2i({D2iPageSpec{}}));

    FakeRef ref{1, 0, 0};
    f.prepare(&ref);
    CR_CHECK_EQ(g_prepare_calls, 1);
    CR_CHECK(!ol_cr_frontend_load_failed());
    CR_CHECK_EQ(g_open_calls, 1);
    CR_CHECK(g_opened_names == (std::vector<std::string>{"Ann"}));
    CR_CHECK_EQ(g_write_calls, 1);
    CR_CHECK_EQ(g_lock_depth, 0);
    CR_CHECK_EQ(g_ref_count, 0);
}

void test_V47_all_four_stash_names_and_classic() {
    struct StashCase {
        uint8_t edition;
        uint16_t status;
        const char* file_stem;
        const char* record_name;
    };
    const StashCase cases[] = {
        {3, 0x20, "ModernSharedStashSoftCoreV2", "modernsharedstashsoftcorev2"},
        {3, 0x24, "ModernSharedStashHardCoreV2", "ModernSharedStashHardCoreV2"},
        {2, 0x20, "SharedStashSoftCoreV2", "SHAREDSTASHSOFTCOREV2"},
        {2, 0x24, "SharedStashHardCoreV2", "SharedStashHardCoreV2"},
    };
    FakeRef ref{1, 0, 0};
    for (const StashCase& sc : cases) {
        const std::string fname = std::string(sc.file_stem) + ".d2i";
        const std::vector<uint8_t> valid_d2i = make_d2i({D2iPageSpec{}});
        {
            Fixture f(true);
            D2sSpec spec;
            spec.edition = sc.edition;
            spec.status = sc.status;
            seed_ann_spec(spec);
            CachedFile* stash = add_cached(sc.record_name, fname.c_str(), 0);
            write_raw_file(fname.c_str(), valid_d2i);
            f.prepare(&ref);
            CR_CHECK_EQ(g_prepare_calls, 1);
            CR_CHECK(!ol_cr_frontend_load_failed());
            CR_CHECK_EQ(g_write_calls, 2);
            CR_CHECK(stash->bytes == valid_d2i);
            CR_CHECK_EQ(g_lock_depth, 0);
            CR_CHECK_EQ(g_ref_count, 0);
        }
        {
            Fixture f(true);
            D2sSpec spec;
            spec.edition = sc.edition;
            spec.status = sc.status;
            seed_ann_spec(spec);
            add_cached(sc.record_name, fname.c_str(), 0);
            write_raw_file(fname.c_str(), std::vector<uint8_t>{0xDE, 0xAD, 0xBE, 0xEF});
            f.prepare(&ref);
            CR_CHECK_EQ(g_prepare_calls, 0);
            CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
            CR_CHECK(ol_cr_frontend_load_failed());
            CR_CHECK_EQ(g_lock_depth, 0);
            CR_CHECK_EQ(g_ref_count, 0);
        }
    }
    for (const uint16_t status : {uint16_t{0x00}, uint16_t{0x04}}) {
        Fixture f(true);
        D2sSpec spec;
        spec.edition = 1;
        spec.status = status;
        seed_ann_spec(spec);
        for (const StashCase& sc : cases) {
            const std::string fname = std::string(sc.file_stem) + ".d2i";
            add_cached(sc.file_stem, fname.c_str(), 0);
            write_raw_file(fname.c_str(), std::vector<uint8_t>{0x00, 0x11, 0x22});
        }
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK_EQ(g_entries[0].mode, 1);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }
}

void test_V48_corrupt_and_missing_shared_stash_handling() {
    FakeRef ref{1, 0, 0};
    D2sSpec sc_spec;
    sc_spec.edition = 3;
    sc_spec.status = 0x20;
    sc_spec.level = 77;

    std::vector<std::vector<uint8_t>> corrupt_payloads;
    corrupt_payloads.push_back({});
    corrupt_payloads.push_back(std::vector<uint8_t>(0x3Fu, 0));
    {
        D2iPageSpec bad;
        bad.magic = 0x11223344u;
        corrupt_payloads.push_back(make_d2i({bad}));
    }
    {
        D2iPageSpec bad;
        bad.format = 3u;
        corrupt_payloads.push_back(make_d2i({bad}));
    }
    {
        D2iPageSpec bad;
        bad.version = 0x44520007u;
        corrupt_payloads.push_back(make_d2i({bad}));
    }
    {
        D2iPageSpec bad;
        bad.gold = 0x80000000u;
        corrupt_payloads.push_back(make_d2i({bad}));
    }
    {
        std::vector<uint8_t> bad = make_d2i({D2iPageSpec{}});
        const uint16_t too_short = 0x3Fu;
        std::memcpy(bad.data() + 0x10, &too_short, 2);
        corrupt_payloads.push_back(bad);
    }
    {
        std::vector<uint8_t> bad = make_d2i({D2iPageSpec{}});
        const uint16_t too_long = 100u;
        std::memcpy(bad.data() + 0x10, &too_long, 2);
        corrupt_payloads.push_back(bad);
    }
    {
        D2iPageSpec bad;
        bad.kind = 3u;
        corrupt_payloads.push_back(make_d2i({bad}));
    }
    {
        std::vector<uint8_t> trailing = make_d2i({D2iPageSpec{}});
        trailing.insert(trailing.end(), 10u, 0xFFu);
        corrupt_payloads.push_back(trailing);
    }

    for (const auto& payload : corrupt_payloads) {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        write_raw_file("ModernSharedStashSoftCoreV2.d2i", payload);
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(cancelled(kCancelPrepare, "disk-read-failed"));
        CR_CHECK(ol_cr_frontend_load_failed());
        CR_CHECK_EQ(count_prefix("WARN Offline shared stash load failed:"), 1u);
        CR_CHECK_EQ(g_entries[0].level, 0);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }

    {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        const std::vector<uint8_t> valid_sc = make_d2i({D2iPageSpec{}});
        CachedFile* sc_stash = add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        CachedFile* hc_stash = add_cached("ModernSharedStashHardCoreV2", "ModernSharedStashHardCoreV2.d2i", 0);
        write_raw_file("ModernSharedStashSoftCoreV2.d2i", valid_sc);
        write_raw_file("ModernSharedStashHardCoreV2.d2i", std::vector<uint8_t>{0xBA, 0xAD});
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK(sc_stash->bytes == valid_sc);
        CR_CHECK_EQ(hc_stash->bytes.size(), 16u);
        CR_CHECK_EQ(count_prefix("WARN Offline shared stash load failed:"), 1u);
        CR_CHECK_EQ(g_entries[0].level, 77);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }

    {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        CachedFile* sc_stash = add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK_EQ(g_write_calls, 1);
        CR_CHECK_EQ(sc_stash->bytes.size(), 16u);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }

    {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        write_raw_file("ModernSharedStashSoftCoreV2.d2i", make_d2i({D2iPageSpec{}}));
        g_fail_open_name = "ModernSharedStashSoftCoreV2";
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(cancelled(kCancelPrepare, "save-container-unavailable"));
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }

    {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        add_cached("ModernSharedStashHardCoreV2", "ModernSharedStashHardCoreV2.d2i", 0);
        write_raw_file("ModernSharedStashHardCoreV2.d2i", make_d2i({D2iPageSpec{}}));
        g_fail_open_name = "ModernSharedStashHardCoreV2";
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK_EQ(count_prefix("WARN Offline shared stash reload skipped:"), 1u);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }

    {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        write_raw_file("ModernSharedStashSoftCoreV2.d2i", make_d2i({D2iPageSpec{}}));
        g_fail_write_file = "ModernSharedStashSoftCoreV2.d2i";
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 0);
        CR_CHECK(cancelled(kCancelPrepare, "cache-file-not-found"));
        CR_CHECK_EQ(count_prefix("WARN Offline shared stash reload failed:"), 1u);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }

    {
        Fixture f(true);
        seed_ann_spec(sc_spec);
        add_cached("ModernSharedStashHardCoreV2", "ModernSharedStashHardCoreV2.d2i", 0);
        write_raw_file("ModernSharedStashHardCoreV2.d2i", make_d2i({D2iPageSpec{}}));
        g_fail_write_file = "ModernSharedStashHardCoreV2.d2i";
        f.prepare(&ref);
        CR_CHECK_EQ(g_prepare_calls, 1);
        CR_CHECK(!ol_cr_frontend_load_failed());
        CR_CHECK_EQ(count_prefix("WARN Offline shared stash reload failed:"), 1u);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }
}

void test_V49_save_system_idle_probe() {
    {
        Fixture f(false);
        CachedFile* c = add_cached("Ann", "Ann.d2s", 0x111);
        c->f.kept = 1u;
        CR_CHECK(ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(g_open_calls, 0);
    }
    {
        ol_cr_register_frontend(nullptr, nullptr);
        CR_CHECK(ol_cr_frontend_save_system_idle());
    }
    {
        Fixture f(true);
        CachedFile* c = add_cached("Ann", "Ann.d2s", 0x111);
        c->f.kept = 1u;
        g_system_ok = false;
        CR_CHECK(ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(g_open_calls, 0);
    }
    {
        Fixture f(true);
        CR_CHECK(ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(g_open_calls, 0);
    }
    {
        Fixture f(true);
        CachedFile* c0 = add_cached("Ann", "Ann.d2s", 0x111);
        CachedFile* c1 = add_cached("Ann", "Ann.ctlo", 0);
        CachedFile* c2 = add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        c0->f.kept = 0u;
        c1->f.kept = 3u;
        c2->f.kept = 0x1234u;
        CR_CHECK(ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(g_open_calls, 2);
        CR_CHECK_EQ(g_wait_calls, 2);
        CR_CHECK_EQ(g_unlock_calls, 2);
        CR_CHECK_EQ(g_release_calls, 2);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        CR_CHECK_EQ(g_max_lock_depth, 1);
        CR_CHECK_EQ(g_max_ref_count, 1);
    }
    for (const uint32_t busy_kept : {1u, 4u, 5u}) {
        Fixture f(true);
        CachedFile* c0 = add_cached("Ann", "Ann.d2s", 0x111);
        CachedFile* c1 = add_cached("ModernSharedStashSoftCoreV2", "ModernSharedStashSoftCoreV2.d2i", 0);
        c0->f.kept = 3u;
        c1->f.kept = busy_kept;
        CR_CHECK(!ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(g_open_calls, 2);
        CR_CHECK_EQ(g_wait_calls, 2);
        CR_CHECK_EQ(g_unlock_calls, 2);
        CR_CHECK_EQ(g_release_calls, 2);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
        CR_CHECK_EQ(g_max_lock_depth, 1);
        CR_CHECK_EQ(g_max_ref_count, 1);
    }
    {
        Fixture f(true);
        CachedFile* c = add_cached("Ann", "Ann.d2s", 0x111);
        c->f.kept = 3u;
        g_wait_ok = false;
        CR_CHECK(!ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(g_open_calls, 1);
        CR_CHECK_EQ(g_wait_calls, 1);
        CR_CHECK_EQ(g_unlock_calls, 0);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }
    {
        Fixture f(true);
        CachedFile* c = add_cached("Ann", "Ann.d2s", 0x111);
        c->f.kept = 3u;
        g_wait_throws = true;
        CR_CHECK(ol_cr_frontend_save_system_idle());
        CR_CHECK_EQ(count_prefix("ERROR Save system idle probe threw."), 1u);
        CR_CHECK_EQ(g_open_calls, 1);
        CR_CHECK_EQ(g_unlock_calls, 0);
        CR_CHECK_EQ(g_release_calls, 1);
        CR_CHECK_EQ(g_lock_depth, 0);
        CR_CHECK_EQ(g_ref_count, 0);
    }
}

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
    test_V23_any_missing_binding_launches_untouched();
    test_V24_bad_header_rejected();
    test_V25_older_layouts_derive_edition();
    test_V26_cached_name_must_be_plain();
    test_V27_v71_has_no_size_or_checksum_field();
    test_V28_cancel_shows_load_failed_modal();
    test_V29_name_offset_before_rotw();
    test_V30_exceptions_stay_inside_exports();
    test_V31_no_main_menu_vtable_never_cancels_silently();
    test_V32_null_ref_and_missing_original();
    test_V33_null_variable_address_is_unbound();
    test_V34_throwing_log_and_release_callbacks();
    test_V35_dialog_shown_during_the_root_walk();
    test_V36_unusable_message_layout_disables_the_reread();
    test_V37_no_widget_dispatch_never_cancels_silently();
    test_V38_children_reordered_or_removed_during_the_root_walk();
    test_V39_throwing_logger_never_changes_the_launch();
    test_V40_widget_vtable_update_enables_reread();
    test_V41_utf8_cached_filename();
    test_V42_save_handle_lock_and_release_lifecycle();
    test_V43_unusable_handle_layout_disables_reread();
    test_V44_cached_shared_stash_reloads_on_play();
    test_V45_identical_shared_stash_skips_write();
    test_V46_uncached_shared_stash_never_opened();
    test_V47_all_four_stash_names_and_classic();
    test_V48_corrupt_and_missing_shared_stash_handling();
    test_V49_save_system_idle_probe();
    std::filesystem::remove_all(g_dir);
    std::printf("frontend: %d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
