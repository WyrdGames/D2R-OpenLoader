/*
 * ui_exports.cpp — Group 11 (UI, 19 exports) for D2RCore compatibility seam.
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */
#include "ui_exports.h"
#include "ui_internal.hpp"
#include "openloader/compat/d2rcore_fallback.hpp"

#include "frontend.h"
#include "session.h"
#include "openloader/compat/d2rcore_record.h"

#include <vector>
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

/* The game's original of every wrapper export: with one unbound, the host does not attach. */
extern "C" const ol_cr_required_binding_t ol_cr_ui_required[] = {
    {"game.fn.orig_AddDefaultImGuiFontWithUnicode", OL_CR_BIND_FN},
    {"game.fn.orig_DrawDesecratedZonesDebugPanel", OL_CR_BIND_FN},
    {"game.fn.orig_DrawPanelManagerWithReloadScreen", OL_CR_BIND_FN},
    {"game.fn.orig_FinalizeImGuiFrameWithPluginOverlays", OL_CR_BIND_FN},
    {"game.fn.orig_FindOrLoadMeshTextureForNullSafeCaller", OL_CR_BIND_FN},
    {"game.fn.orig_FindOrLoadTextureForNullSafeCaller", OL_CR_BIND_FN},
    {"game.fn.orig_LoadPopcornTextureWithoutInvalidOutput", OL_CR_BIND_FN},
    {"game.fn.orig_LoadVfxTextureWithoutInvalidSlot", OL_CR_BIND_FN},
    {"game.fn.orig_ReloadTextRenderResourcesAndFonts", OL_CR_BIND_FN},
    OL_CR_FALLBACK_REQUIRED
    {nullptr, OL_CR_BIND_FN},
};

using namespace ol_cr_ui;

/* ── Binding helpers ─────────────────────────────────────────────────── */

template <typename Fn>
static Fn *get_fn(const char *name) {
    return reinterpret_cast<Fn *>(
        ol_cr_bindings_get_fn(g_ui_bindings, name));
}

static void *get_var(const char *name) {
    return ol_cr_bindings_get_var(g_ui_bindings, name);
}

static intptr_t get_field(const char *name) {
    return ol_cr_bindings_get_field(g_ui_bindings, name);
}

static intptr_t get_const(const char *name) {
    return ol_cr_bindings_get_const(g_ui_bindings, name);
}

template <typename T>
static T field_read(const void *obj, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t *>(obj) + off, sizeof(T));
    return v;
}

template <typename T>
static void field_write(void *obj, intptr_t off, T v) {
    std::memcpy(static_cast<uint8_t *>(obj) + off, &v, sizeof(T));
}

static void log_warn(const char *fmt, ...) {
    auto fn = get_fn<void(const char *)>("core.log.warn");
    if (!fn) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fn(buf);
}

static void log_error(const char *fmt, ...) {
    auto fn = get_fn<void(const char *)>("core.log.error");
    if (!fn) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fn(buf);
}

static void log_info(const char *fmt, ...) {
    auto fn = get_fn<void(const char *)>("core.log.info");
    if (!fn) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fn(buf);
}

static bool font_logging() {
    auto fn = get_fn<bool()>("core.settings.font_logging");
    return fn && fn();
}

static void imgui_text_fmt(const char *fmt, ...) {
    auto fn = reinterpret_cast<void (*)(const char *, ...)>(
        ol_cr_bindings_get_fn(g_ui_bindings, "game.fn.imgui_text"));
    if (!fn) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fn("%s", buf);
}

/* ── Constants ───────────────────────────────────────────────────────── */

static constexpr const char *kBuiltinFontNames[11] = {
    "Exocet", "Formal", "BlizzardGlobal", "Philosopher", "SNReilWA",
    "TB Gothic", "KoDia", "Iris", "AR FangXinShuh",
    "BlizzardGlobalJapanese", "BlizzardGlobalTraditionalChinese"};

const uint16_t ol_cr_ui::kMultilingualGlyphRanges[] = {
    0x0020, 0x00FF, 0x0100, 0x024F, 0x0370, 0x03FF, 0x0400, 0x052F,
    0x0E00, 0x0E7F, 0x1100, 0x11FF, 0x2000, 0x206F, 0x20A0, 0x20CF,
    0x3000, 0x30FF, 0x3130, 0x318F, 0x31F0, 0x31FF, 0x3400, 0x4DBF,
    0x4E00, 0x9FFF, 0xAC00, 0xD7A3, 0xF900, 0xFAFF, 0xFF00, 0xFFEF,
    0x0000};

static const char *eligibility_reason(int32_t idx) {
    static constexpr const char *reasons[20] = {
        "not evaluated", "eligible", "invalid unit or game",
        "monster lacks the Desecrated state",
        "excluded from native kill progress", "monster class is invalid",
        "MonStats row is missing", "MonStats CannotHerald flag",
        "MonStats2 row is missing", "monster is a critter",
        "monster lacks a walk layout", "monster has zero height",
        "monster runtime data is missing",
        "monster is a Herald or Herald minion",
        "runtime NoTreasureClass unit flag", "runtime NoXp unit flag",
        "monster level is invalid", "level runtime is missing",
        "level runtime is not desecrated",
        "level is absent from the active 3.2 config"};
    if (idx >= 0 && idx < 20) return reasons[idx];
    return "unknown";
}

static const char *outcome_text(int32_t idx) {
    static constexpr const char *outcomes[12] = {
        "no attempt recorded", "active zone data rebuilt",
        "monster rejected",
        "natural Herald tiers are disabled for this game mode or difficulty",
        "the current tier curve has not reached a positive chance yet",
        "chance roll failed",
        "Herald accepted; spawner queued for a valid room",
        "Herald accepted; spawner missile created",
        "queued spawner created after a room change",
        "spawner missile configuration is invalid", "Herald materialized",
        "Herald creation failed; spawner returned to the queue"};
    if (idx >= 0 && idx < 12) return outcomes[idx];
    return "unknown";
}

static const char *difficulty_name(int32_t d) {
    switch (d) {
    case 0: return "Normal";
    case 1: return "Nightmare";
    case 2: return "Hell";
    default: return "Unknown";
    }
}


/* ── Font registry ───────────────────────────────────────────────────── */

static std::string make_enum_name(const std::string &src) {
    std::string out;
    bool cap = false;
    for (unsigned char c : src) {
        if (std::isalpha(c) || std::isdigit(c)) {
            if (cap && std::islower(c))
                out += static_cast<char>(std::toupper(c));
            else
                out += static_cast<char>(c);
            cap = false;
        } else if (c == '_') {
            if (!out.empty()) out += '_';
            cap = false;
        } else {
            if (!out.empty()) cap = true;
        }
    }
    if (out.empty()) return {};
    if (std::isdigit(static_cast<unsigned char>(out[0])))
        out = "Font" + out;
    if (std::islower(static_cast<unsigned char>(out[0])))
        out[0] = static_cast<char>(std::toupper(out[0]));
    return out;
}

static std::string process_path(const std::string &raw) {
    std::string p = raw;
    for (char &c : p) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (!p.empty() && p[0] == '/') p.erase(0, 1);
    if (p.size() < 5 || p.substr(0, 5) != "data/")
        p = "data/hd/ui/fonts/" + p;
    return p;
}

bool ol_cr_ui::ol_cr_ui_add_candidate(std::vector<FontCandidate> &candidates,
                                      const std::string &source_name,
                                      const std::string &raw_path,
                                      const std::string &origin) {
    std::string path = process_path(raw_path);

    bool has_ext = false;
    if (path.size() >= 4) {
        auto ext = path.substr(path.size() - 4);
        has_ext = (ext == ".ttf" || ext == ".otf");
    }
    if (!has_ext) {
        log_warn("Font config: skipped %s (%s is not a .ttf/.otf resource).",
                 source_name.c_str(), path.c_str());
        return false;
    }

    std::string name = make_enum_name(source_name);
    if (name.empty()) {
        log_warn(
            "Font config: skipped %s from %s (could not make a reflection "
            "enum name).",
            source_name.c_str(), origin.c_str());
        return false;
    }

    for (int i = 0; i < 11; ++i) {
        if (name == kBuiltinFontNames[i]) {
            log_warn(
                "Font config: skipped %s from %s (name collides with a "
                "built-in D2WinFontFace).",
                name.c_str(), origin.c_str());
            return false;
        }
    }

    for (const auto &c : candidates) {
        if (c.name == name) {
            log_warn(
                "Font config: skipped duplicate custom font %s from %s.",
                name.c_str(), origin.c_str());
            return false;
        }
    }

    candidates.push_back({name, path});
    if (font_logging())
        log_info("Font config: discovered custom font %s => %s.",
                 name.c_str(), path.c_str());
    return true;
}

static void rebuild_font_registry() {
    try {
        std::vector<FontCandidate> candidates;

        auto list_fn = get_fn<size_t(const char *, const char **, size_t)>(
            "core.resource.list");
        if (list_fn) {
            const char *names[512];
            size_t n =
                list_fn("data/hd/ui/fonts/", names, 512);
            for (size_t i = 0; i < n; ++i) {
                std::string rname = names[i];
                auto slash = rname.rfind('/');
                std::string fname =
                    (slash != std::string::npos) ? rname.substr(slash + 1)
                                                 : rname;
                auto dot = fname.rfind('.');
                std::string stem =
                    (dot != std::string::npos) ? fname.substr(0, dot) : fname;
                ol_cr_ui_add_candidate(candidates, stem, rname, rname);
            }
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const FontCandidate &a, const FontCandidate &b) {
                      return a.name < b.name;
                  });
        size_t step1_end = candidates.size();

        auto get_settings =
            get_fn<const char *()>("core.paths.mod_settings_file");
        const char *settings_path =
            get_settings ? get_settings() : nullptr;
        if (settings_path && settings_path[0]) {
#ifdef _WIN32
            const std::filesystem::path wide_path(std::u8string(
                settings_path, settings_path + std::strlen(settings_path)));
            std::FILE *f = _wfopen(wide_path.c_str(), L"rb");
#else
            std::FILE *f = std::fopen(settings_path, "rb");
#endif
            if (f) {
                std::fseek(f, 0, SEEK_END);
                long len = std::ftell(f);
                if (len > 0 && len <= 1048576) {
                    std::fseek(f, 0, SEEK_SET);
                    std::string content(static_cast<size_t>(len), '\0');
                    size_t got =
                        std::fread(content.data(), 1,
                                   static_cast<size_t>(len), f);
                    content.resize(got);
                    std::fclose(f);

                    std::string section;
                    size_t pos = 0;
                    while (pos < content.size()) {
                        size_t eol = content.find('\n', pos);
                        if (eol == std::string::npos)
                            eol = content.size();
                        std::string line =
                            content.substr(pos, eol - pos);
                        pos = eol + 1;
                        if (!line.empty() && line.back() == '\r')
                            line.pop_back();

                        if (!line.empty() && line[0] == '[') {
                            auto rb = line.find(']');
                            if (rb != std::string::npos) {
                                section = line.substr(1, rb - 1);
                                for (char &c : section)
                                    if (c >= 'A' && c <= 'Z')
                                        c = static_cast<char>(
                                            c - 'A' + 'a');
                            }
                        } else if (section == "d2rcore.fonts") {
                            auto eq = line.find('=');
                            if (eq == std::string::npos) continue;
                            std::string key = line.substr(0, eq);
                            std::string val = line.substr(eq + 1);
                            auto ltrim = [](std::string &s) {
                                while (!s.empty() &&
                                       (s.front() == ' ' ||
                                        s.front() == '\t'))
                                    s.erase(s.begin());
                            };
                            auto rtrim = [](std::string &s) {
                                while (!s.empty() &&
                                       (s.back() == ' ' ||
                                        s.back() == '\t'))
                                    s.pop_back();
                            };
                            ltrim(key);
                            rtrim(key);
                            ltrim(val);
                            rtrim(val);
                            if (val.size() >= 2 &&
                                ((val.front() == '\'' &&
                                  val.back() == '\'') ||
                                 (val.front() == '"' &&
                                  val.back() == '"')))
                                val = val.substr(1, val.size() - 2);
                            ol_cr_ui_add_candidate(
                                candidates, key, val,
                                settings_path);
                        }
                    }
                } else {
                    std::fclose(f);
                }
            }
        }

        auto get_mod_dir =
            get_fn<const char *()>("core.paths.mod_data_dir");
        const char *mod_dir = get_mod_dir ? get_mod_dir() : nullptr;
        if (mod_dir && mod_dir[0]) {
            namespace fs = std::filesystem;
            auto font_path = fs::path(mod_dir) / "data" / "hd" / "ui" /
                             "fonts";
            try {
                if (fs::is_directory(font_path)) {
                    for (const auto &entry :
                         fs::directory_iterator(font_path)) {
                        if (entry.is_regular_file()) {
                            auto stem =
                                entry.path().stem().string();
                            auto fname =
                                entry.path().filename().string();
                            ol_cr_ui_add_candidate(
                                candidates, stem, fname,
                                "loose font directory");
                        }
                    }
                }
            } catch (...) {
                log_warn(
                    "Font config: loose font auto-discovery failed.");
            }
        }

        if (candidates.size() > step1_end) {
            std::sort(candidates.begin() +
                          static_cast<ptrdiff_t>(step1_end),
                      candidates.end(),
                      [](const FontCandidate &a,
                         const FontCandidate &b) {
                          return a.name < b.name;
                      });
        }

        std::unique_lock wl(g_ui_font_registry.mtx);
        auto &reg = g_ui_font_registry.entries;

        auto ft_done =
            get_fn<void(void *)>("game.fn.ft_done_face");
        auto g_free = get_fn<void(void *)>("game.fn.game_free");

        std::vector<FontRegistryEntry> new_reg;
        uint32_t next_index = 11;
        for (auto &existing : reg) {
            if (existing.index >= next_index)
                next_index = existing.index + 1;
        }
        next_index = 11;

        for (auto &c : candidates) {
            FontRegistryEntry *existing_entry = nullptr;
            for (auto &e : reg) {
                if (e.name == c.name) {
                    existing_entry = &e;
                    break;
                }
            }
            if (existing_entry) {
                FontRegistryEntry ne = *existing_entry;
                ne.path = c.path;
                ne.active = true;
                new_reg.push_back(std::move(ne));
            } else {
                FontRegistryEntry ne;
                ne.name = c.name;
                ne.path = c.path;
                ne.active = true;
                ne.index = next_index++;
                new_reg.push_back(std::move(ne));
            }
        }

        for (auto &old : reg) {
            bool found = false;
            for (auto &ne : new_reg) {
                if (ne.name == old.name) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                if (old.face && ft_done) ft_done(old.face);
                if (old.bytes && g_free) g_free(old.bytes);
            }
        }

        uint32_t idx = 11;
        for (auto &e : new_reg) {
            bool reused = false;
            for (auto &old : reg) {
                if (old.name == e.name) {
                    e.index = old.index;
                    reused = true;
                    break;
                }
            }
            if (!reused) e.index = idx;
            ++idx;
        }

        reg = std::move(new_reg);

        auto enum_add =
            get_fn<bool(const char *, const char *, int32_t)>(
                "game.fn.reflection_enum_add_value");
        if (enum_add) {
            bool ok = true;
            for (auto &e : reg) {
                if (!enum_add("D2WinFontFace", e.name.c_str(),
                              static_cast<int32_t>(e.index)))
                    ok = false;
            }
            if (!reg.empty()) {
                if (ok && font_logging())
                    log_info(
                        "Font config: registered %zu custom "
                        "D2WinFontFace enum value(s).",
                        reg.size());
                if (!ok)
                    log_error(
                        "Font config: failed to register custom font "
                        "enum values.");
            }
        }
    } catch (...) {
        log_error(
            "Font config: failed to refresh custom font definitions.");
    }
}

/* ── Shared helpers ──────────────────────────────────────────────────── */

// The built-in font table is an inline array of slots in the game global, not an array of pointers.
static void *builtin_font_slot(uint32_t i) {
    auto *table = static_cast<char *>(get_var("game.var.builtin_font_table"));
    intptr_t stride = get_const("game.const.font_slot_stride");
    if (!table || stride <= 0 || i >= 11) return nullptr;
    return table + static_cast<size_t>(i) * static_cast<size_t>(stride);
}

static void *builtin_face(uint32_t i) {
    void *slot = builtin_font_slot(i);
    return slot ? field_read<void *>(slot, get_field("game.field.font_slot.face"))
                : nullptr;
}

struct FontExport {
    uint32_t ordinal;
    const char *name;
};

static constexpr FontExport kMetricsExport{1008, "GetHDTextFontMetrics"};
static constexpr FontExport kGlyphExport{1009,
                                         "HasGlyphOrClassicControlMarker"};
static constexpr FontExport kFaceExport{1010, "GetLoadedTextFontFace"};

static void log_unbound(const FontExport &exp, const char *binding) {
    char line[160];
    std::snprintf(line, sizeof(line), "%s: %s is unbound", exp.name, binding);
    if (auto fn = get_fn<void(const char *)>("core.log.error"))
        fn(line);
    else
        std::fprintf(stderr, "[ERROR] %s\n", line);
    (void)ol_cr_record(exp.ordinal, OL_CR_KIND_UNBOUND, binding, nullptr);
}

struct RequiredBinding {
    const char *name;
    ol_cr_binding_kind_t kind;
};

static constexpr RequiredBinding kBuiltinFontBindings[] = {
    {"game.var.builtin_font_table", OL_CR_BIND_VAR},
    {"game.const.font_slot_stride", OL_CR_BIND_CONST},
    {"game.field.font_slot.face", OL_CR_BIND_FIELD},
};

static constexpr RequiredBinding kTextSystemBindings[] = {
    {"game.fn.text_system", OL_CR_BIND_FN},
};

// Needed only once text_system returns a non-null system; a null system falls back to slot 2.
static constexpr RequiredBinding kTextSystemFontMapBindings[] = {
    {"game.field.text_system.font_map", OL_CR_BIND_FIELD},
};

static constexpr RequiredBinding kFontMapBindings[] = {
    {"game.fn.font_map_resolve_face", OL_CR_BIND_FN},
    {"game.fn.current_language", OL_CR_BIND_FN},
};

static constexpr RequiredBinding kFontMetricsBindings[] = {
    {"game.fn.ft_set_pixel_sizes", OL_CR_BIND_FN},
    {"game.field.ft_face.size", OL_CR_BIND_FIELD},
    {"game.field.ft_size.ascender", OL_CR_BIND_FIELD},
    {"game.field.ft_size.descender", OL_CR_BIND_FIELD},
    {"game.field.ft_size.height", OL_CR_BIND_FIELD},
    {"game.field.ft_size.max_advance", OL_CR_BIND_FIELD},
};

static constexpr RequiredBinding kGlyphBindings[] = {
    {"game.fn.ft_get_char_index", OL_CR_BIND_FN},
};

// Logs the first unbound name; these exports only read game data, so they never invent a face or metrics.
template <size_t... N>
static bool require_bound(const FontExport &exp,
                          const RequiredBinding (&...sets)[N]) {
    const char *missing = nullptr;
    auto scan = [&](const RequiredBinding *set, size_t n) {
        for (size_t i = 0; i < n && !missing; ++i)
            if (!ol_cr_bindings_is_bound(g_ui_bindings, set[i].name,
                                         set[i].kind))
                missing = set[i].name;
    };
    (scan(sets, N), ...);
    if (missing) log_unbound(exp, missing);
    return !missing;
}

static void *face_by_index(const FontExport &exp, uint32_t idx) {
    if (idx >= 11) {
        std::shared_lock rl(g_ui_font_registry.mtx);
        for (auto &e : g_ui_font_registry.entries) {
            if (e.index == idx && e.active && e.face)
                return e.face;
        }
    }
    if (!require_bound(exp, kBuiltinFontBindings)) return nullptr;
    if (idx < 11)
        if (void *f = builtin_face(idx)) return f;
    if (void *f = builtin_face(2)) return f;
    return builtin_face(0);
}

static void *face_for_key(const FontExport &exp, int64_t fontKey) {
    void *ts = get_fn<void *()>("game.fn.text_system")();
    if (!ts) return face_by_index(exp, 2);

    if (!require_bound(exp, kTextSystemFontMapBindings)) return nullptr;
    void *fontMap =
        field_read<void *>(ts, get_field("game.field.text_system.font_map"));
    if (!fontMap) return face_by_index(exp, 2);

    if (!require_bound(exp, kFontMapBindings)) return nullptr;
    auto resolve = get_fn<uint32_t(void *, int64_t, int32_t)>(
        "game.fn.font_map_resolve_face");
    auto lang = get_fn<int32_t()>("game.fn.current_language");
    return face_by_index(exp, resolve(fontMap, fontKey, lang()));
}

static int32_t floor_div_64(int32_t v) {
    if (v >= 0) return v / 64;
    return (v - 63) / 64;
}

static void clear_invalid(void **slot) {
    auto *pp_a = static_cast<void **>(
        get_var("game.var.invalid_texture_primary"));
    void *a_val = (pp_a) ? *pp_a : nullptr;
    auto *pp_b = static_cast<void **>(
        get_var("game.var.invalid_texture_secondary"));
    void *b_val = (pp_b) ? *pp_b : nullptr;
    auto release = get_fn<void(void *)>("game.fn.texture_release");

    if (slot && a_val) {
        void *expected = a_val;
        if (std::atomic_ref<void *>(*slot).compare_exchange_strong(
                expected, nullptr,
                std::memory_order_acq_rel)) {
            if (release) release(a_val);
            return;
        }
    }
    if (slot && b_val && b_val != a_val) {
        void *expected = b_val;
        if (std::atomic_ref<void *>(*slot).compare_exchange_strong(
                expected, nullptr,
                std::memory_order_acq_rel)) {
            if (release) release(b_val);
        }
    }
}

/* ── Export: 1144 AddDefaultImGuiFontWithUnicode ─────────────────────── */

static void *ui_AddDefaultImGuiFontWithUnicode(
    void *atlas, void *a2, void *a3, void *a4, void *a5, void *a6) {
    auto orig =
        get_fn<void *(void *, void *, void *, void *, void *, void *)>(
            "game.fn.orig_AddDefaultImGuiFontWithUnicode");
    void *font = orig ? orig(atlas, a2, a3, a4, a5, a6) : nullptr;
    if (!font) return nullptr;

    try {
        auto res_read =
            get_fn<bool(const char *, ResourceReadResult *)>(
                "core.resource.read");
        ResourceReadResult rr{};
        bool ok = res_read &&
                  res_read(
                      "data/d2rloader/fonts/blizzardglobaltcunicode.ttf",
                      &rr);
        if (!ok || rr.size == 0) {
            log_error(
                "ImGui multilingual font could not be loaded; Korean "
                "and Chinese debug text may be missing.");
            return font;
        }
        if (rr.size >= (1ull << 31)) {
            log_error(
                "ImGui multilingual font is too large to load.");
            return font;
        }

        OlImFontConfig config{};
        std::memset(&config, 0, sizeof(config));
        config.FontData = const_cast<uint8_t *>(rr.bytes);
        config.FontDataSize = static_cast<int32_t>(rr.size);
        config.FontDataOwnedByAtlas = false;
        config.SizePixels = 13.0f;
        config.OversampleH = 3;
        config.OversampleV = 1;
        config.PixelSnapH = false;
        config.GlyphRanges = kMultilingualGlyphRanges;
        config.GlyphMinAdvanceX = 0.0f;
        config.GlyphMaxAdvanceX = FLT_MAX;
        config.MergeMode = true;
        config.RasterizerMultiply = 1.0f;
        config.EllipsisChar = 0xFFFF;
        config.DstFont = font;

        auto add_font =
            get_fn<void *(void *, void *)>(
                "game.fn.imgui_atlas_add_font");
        if (add_font && !add_font(atlas, &config))
            log_error(
                "ImGui multilingual font could not be merged; Korean "
                "and Chinese debug text may be missing.");
    } catch (...) {
        log_error(
            "ImGui multilingual font setup failed unexpectedly; the "
            "default font will remain active.");
    }
    return font;
}

/* ── Export: 1007 ReloadTextRenderResourcesAndFonts ──────────────────── */

static void ui_ReloadTextRenderResourcesAndFonts() {
    try {
        auto in_prog = get_fn<bool()>("core.startup.in_progress");
        if (in_prog && in_prog()) {
            auto announce =
                get_fn<void(const char *)>("core.startup.announce");
            if (announce)
                announce("Loading text and font resources");
        }

        {
            std::unique_lock wl(g_ui_font_registry.mtx);
            for (auto &e : g_ui_font_registry.entries) {
                e.size = 0;
                e.bytes = nullptr;
                e.face = nullptr;
            }
        }

        auto orig = get_fn<void()>(
            "game.fn.orig_ReloadTextRenderResourcesAndFonts");
        if (orig) orig();

        if (font_logging()) {
            auto **paths = static_cast<const char **>(
                get_var("game.var.builtin_font_paths"));
            auto face_off =
                get_field("game.field.font_slot.face");
            auto size_off =
                get_field("game.field.font_slot.size");
            auto from_mod_fn =
                get_fn<bool(const char *)>(
                    "core.assets.from_mod");
            if (builtin_font_slot(0) && paths) {
                for (int i = 0; i < 11; ++i) {
                    void *slot = builtin_font_slot(i);
                    void *fc = field_read<void *>(slot, face_off);
                    uint32_t sz = field_read<uint32_t>(slot, size_off);
                    const char *p = paths[i] ? paths[i] : "<null>";
                    const char *state =
                        fc ? "loaded" : "not loaded";
                    const char *src_tag = "UNKNOWN";
                    if (fc) {
                        bool is_mod =
                            paths[i] && paths[i][0] &&
                            from_mod_fn && from_mod_fn(paths[i]);
                        src_tag = is_mod ? "MOD" : "CASC";
                    }
                    log_info(
                        "Font load: built-in [%d] %s %s from %s "
                        "(%llu bytes, face=%p).",
                        i, kBuiltinFontNames[i], state, p,
                        static_cast<unsigned long long>(sz), fc);
                    (void)src_tag;
                }
            }
        }

        rebuild_font_registry();

        {
            std::unique_lock wl(g_ui_font_registry.mtx);
            auto **ft_lib_pp = static_cast<void **>(
                get_var("game.var.ft_library"));
            void *ft_lib =
                (ft_lib_pp) ? *ft_lib_pp : nullptr;
            if (!ft_lib) {
                log_warn(
                    "Font load: FreeType library is unavailable; "
                    "custom fonts were not loaded.");
            } else {
                auto ft_new =
                    get_fn<int(void *, const void *, long, long,
                               void **)>(
                        "game.fn.ft_new_memory_face");
                auto ft_done =
                    get_fn<void(void *)>("game.fn.ft_done_face");
                auto g_alloc =
                    get_fn<void *(size_t)>("game.fn.game_alloc");
                auto g_free =
                    get_fn<void(void *)>("game.fn.game_free");
                auto res_fn =
                    get_fn<void(const char *,
                                AssetResolveResult *)>(
                        "core.assets.resolve");
                auto from_mod_fn =
                    get_fn<bool(const char *)>(
                        "core.assets.from_mod");
                auto f_open =
                    get_fn<void *(const char *)>(
                        "game.fn.file_open");
                auto f_size =
                    get_fn<uint64_t(void *)>("game.fn.file_size");
                auto f_read =
                    get_fn<bool(void *, void *, size_t, size_t *)>(
                        "game.fn.file_read");
                auto f_close =
                    get_fn<void(void *)>("game.fn.file_close");

                for (auto &entry :
                     g_ui_font_registry.entries) {
                    if (!entry.active) continue;

                    if (entry.face && ft_done)
                        ft_done(entry.face);
                    if (entry.bytes && g_free)
                        g_free(entry.bytes);
                    entry.size = 0;
                    entry.bytes = nullptr;
                    entry.face = nullptr;

                    AssetResolveResult ar{};
                    if (res_fn) res_fn(entry.path.c_str(), &ar);
                    bool rejected = false;
                    int src_tag = 0;
                    void *loaded_buf = nullptr;
                    size_t loaded_sz = 0;

                    if (ar.status == 1) {
                        if (ar.size == 0 ||
                            ar.size >= (1ull << 32)) {
                            log_warn(
                                "Font load: skipped fallback "
                                "custom font %s at %s (invalid "
                                "size).",
                                entry.name.c_str(),
                                entry.path.c_str());
                            rejected = true;
                        } else if (g_alloc) {
                            void *buf = g_alloc(ar.size);
                            if (!buf) {
                                log_warn(
                                    "Font load: failed to "
                                    "allocate fallback bytes for "
                                    "custom font %s at %s.",
                                    entry.name.c_str(),
                                    entry.path.c_str());
                                rejected = true;
                            } else {
                                std::memcpy(buf, ar.bytes,
                                            ar.size);
                                loaded_buf = buf;
                                loaded_sz = ar.size;
                                src_tag = ar.source;
                            }
                        }
                    } else if (ar.status == 0) {
                        void *h =
                            f_open
                                ? f_open(entry.path.c_str())
                                : nullptr;
                        if (!h) {
                            log_warn(
                                "Font load: failed to open "
                                "custom font %s at %s.",
                                entry.name.c_str(),
                                entry.path.c_str());
                            continue;
                        }
                        uint64_t fsz =
                            f_size ? f_size(h) : 0;
                        if (fsz == 0 ||
                            fsz >= (1ull << 32)) {
                            if (f_close) f_close(h);
                            log_warn(
                                "Font load: skipped custom "
                                "font %s at %s (invalid "
                                "size).",
                                entry.name.c_str(),
                                entry.path.c_str());
                            log_warn(
                                "Font load: failed to open "
                                "custom font %s at %s.",
                                entry.name.c_str(),
                                entry.path.c_str());
                            continue;
                        }
                        void *buf =
                            g_alloc
                                ? g_alloc(
                                      static_cast<size_t>(fsz))
                                : nullptr;
                        if (!buf) {
                            if (f_close) f_close(h);
                            log_warn(
                                "Font load: failed to allocate "
                                "bytes for custom font %s at "
                                "%s.",
                                entry.name.c_str(),
                                entry.path.c_str());
                            log_warn(
                                "Font load: failed to open "
                                "custom font %s at %s.",
                                entry.name.c_str(),
                                entry.path.c_str());
                            continue;
                        }
                        size_t got = 0;
                        bool read_ok =
                            f_read &&
                            f_read(h, buf,
                                   static_cast<size_t>(fsz),
                                   &got);
                        if (f_close) f_close(h);
                        if (!read_ok ||
                            got != static_cast<size_t>(fsz)) {
                            if (g_free) g_free(buf);
                            log_warn(
                                "Font load: failed to read "
                                "custom font %s at %s.",
                                entry.name.c_str(),
                                entry.path.c_str());
                            log_warn(
                                "Font load: failed to open "
                                "custom font %s at %s.",
                                entry.name.c_str(),
                                entry.path.c_str());
                            continue;
                        }
                        loaded_buf = buf;
                        loaded_sz = static_cast<size_t>(fsz);
                        bool is_mod =
                            from_mod_fn &&
                            from_mod_fn(entry.path.c_str());
                        src_tag = is_mod ? 2 : 6;
                    } else {
                        rejected = true;
                    }

                    if (rejected) {
                        log_warn(
                            "Font load: rejected invalid "
                            "higher-priority custom font %s at "
                            "%s.",
                            entry.name.c_str(),
                            entry.path.c_str());
                        continue;
                    }
                    if (!loaded_buf) continue;

                    void *new_face = nullptr;
                    int err =
                        ft_new
                            ? ft_new(ft_lib, loaded_buf,
                                     static_cast<long>(loaded_sz),
                                     0, &new_face)
                            : -1;
                    if (err != 0 || !new_face) {
                        if (g_free) g_free(loaded_buf);
                        log_warn(
                            "Font load: FreeType rejected custom "
                            "font %s at %s.",
                            entry.name.c_str(),
                            entry.path.c_str());
                        continue;
                    }

                    entry.size = loaded_sz;
                    entry.bytes = loaded_buf;
                    entry.face = new_face;
                    if (font_logging())
                        log_info(
                            "Font load: custom [%u] %s loaded "
                            "from %s (%zu bytes, face=%p).",
                            entry.index, entry.name.c_str(),
                            entry.path.c_str(), loaded_sz,
                            new_face);
                    (void)src_tag;
                }
            }
        }

        auto in_prog2 = get_fn<bool()>("core.startup.in_progress");
        if (in_prog2 && in_prog2()) {
            auto step_done =
                get_fn<void(const char *)>(
                    "core.startup.step_done");
            if (step_done)
                step_done(
                    "Text and font resources loaded.");
        }
    } catch (...) {
    }
}

/* ── Export: 1008 GetHDTextFontMetrics ────────────────────────────────── */

static void ui_GetHDTextFontMetrics(int64_t fontKey, int32_t pointSize,
                                    int32_t *out, void * /*a4*/) {
    try {
        if (!out) return;
        out[0] = out[1] = out[2] = out[3] = 0;
        if (!require_bound(kMetricsExport, kTextSystemBindings,
                           kFontMetricsBindings))
            return;

        void *fc = face_for_key(kMetricsExport, fontKey);
        if (!fc) return;

        float px_f =
            std::truncf(static_cast<float>(pointSize) * 100.0f / 72.0f +
                        0.5f);
        uint32_t px = static_cast<uint32_t>(px_f);
        get_fn<int(void *, uint32_t, uint32_t)>(
            "game.fn.ft_set_pixel_sizes")(fc, px, px);

        void *sz_ptr =
            field_read<void *>(fc, get_field("game.field.ft_face.size"));
        if (!sz_ptr) return;

        out[0] = floor_div_64(
            field_read<int32_t>(
                sz_ptr,
                get_field("game.field.ft_size.ascender")));
        out[1] = floor_div_64(
            field_read<int32_t>(
                sz_ptr,
                get_field("game.field.ft_size.descender")));
        out[2] = floor_div_64(
            field_read<int32_t>(
                sz_ptr,
                get_field("game.field.ft_size.height")));
        out[3] = floor_div_64(
            field_read<int32_t>(
                sz_ptr,
                get_field("game.field.ft_size.max_advance")));
    } catch (...) {
    }
}

/* ── Export: 1009 HasGlyphOrClassicControlMarker ─────────────────────── */

static bool ui_HasGlyphOrClassicControlMarker(uint32_t cp,
                                              int32_t fontKey,
                                              void * /*a3*/,
                                              void * /*a4*/) {
    try {
        if (cp == 0xE07E) return true;
        if (!require_bound(kGlyphExport, kTextSystemBindings, kGlyphBindings))
            return false;
        void *fc = face_for_key(kGlyphExport, fontKey);
        if (!fc) return false;
        return get_fn<uint32_t(void *, uint32_t)>(
                   "game.fn.ft_get_char_index")(fc, cp) != 0;
    } catch (...) {
        return false;
    }
}

/* ── Export: 1010 GetLoadedTextFontFace ───────────────────────────────── */

static void *ui_GetLoadedTextFontFace(uint32_t faceIndex) {
    try {
        return face_by_index(kFaceExport, faceIndex);
    } catch (...) {
        return nullptr;
    }
}

/* ── Export: 1116 DrawDesecratedZonesDebugPanel ──────────────────────── */

static void ui_DrawDesecratedZonesDebugPanel(void *host) {
    try {
        if (!host) return;

        auto copy_snap =
            get_fn<bool(void *)>("core.herald.copy_snapshot");
        HeraldSnapshot s{};
        bool valid = copy_snap && copy_snap(&s);
        if (!valid) {
            auto orig =
                get_fn<void(void *)>(
                    "game.fn.orig_DrawDesecratedZonesDebugPanel");
            if (orig) orig(host);
            return;
        }

        auto open_off =
            get_field(
                "game.field.debug_panel_host.desecrated_zones_open");
        int32_t open_flag =
            field_read<int32_t>(host, open_off);
        if (open_flag != 1) return;

        auto imgui_begin =
            get_fn<bool(const char *, int32_t *, int)>(
                "game.fn.imgui_begin");
        auto imgui_end =
            get_fn<void()>("game.fn.imgui_end");
        int32_t open_mut = open_flag;
        if (!imgui_begin ||
            !imgui_begin("Desecrated Zones", &open_mut, 0)) {
            if (imgui_end) imgui_end();
            field_write(host, open_off, open_mut);
            return;
        }
        field_write(host, open_off, open_mut);

        auto btn = get_fn<bool(const char *)>(
            "game.fn.imgui_button");
        auto same =
            get_fn<void(float, float)>(
                "game.fn.imgui_same_line");
        auto sep = get_fn<void()>("game.fn.imgui_separator");
        auto hdr =
            get_fn<bool(const char *, int)>(
                "game.fn.imgui_collapsing_header");
        auto exec =
            get_fn<void(const char *)>(
                "game.fn.console_execute");

        imgui_text_fmt(
            "3.2 Herald progress - RotW %s - game %d",
            difficulty_name(s.difficulty), s.game_number);
        imgui_text_fmt("Current Herald tier: %d/%d",
                       s.current_tier, s.max_tier);
        imgui_text_fmt("Active levels: %d (%d Herald-enabled)",
                       s.active_levels, s.herald_levels);

        if (s.max_tier > 0) {
            int32_t t =
                s.current_tier > 1 ? s.current_tier : 1;

            auto try_exec = [&](const char *fmt, int arg) {
                char cmd[64];
                std::snprintf(cmd, sizeof(cmd), fmt, arg);
                size_t len = std::strlen(cmd);
                if (len >= 1 && len <= 15 && exec) exec(cmd);
            };

            if (btn && btn("Tier +")) {
                if (t < s.max_tier)
                    try_exec("setheraldtier %d", t + 1);
            }
            if (same) same(0.0f, -1.0f);
            if (btn && btn("Tier -")) {
                if (s.current_tier > 1)
                    try_exec("setheraldtier %d", t - 1);
            }
            if (same) same(0.0f, -1.0f);
            if (btn && btn("Max Tier"))
                try_exec("setheraldtier %d", s.max_tier);
            if (same) same(0.0f, -1.0f);
            if (btn && btn("Reset Tier")) {
                char cmd[] = "setheraldtier 1";
                if (exec) exec(cmd);
            }
            if (same) same(0.0f, -1.0f);
            if (btn && btn("Spawn Herald")) {
                char cmd[] = "heraldspawn 0";
                if (exec) exec(cmd);
            }
        }

        if (hdr && hdr("Active 3.2 level progress", 0)) {
            imgui_text_fmt(
                "Progress belongs to levels and their shared "
                "groups, not individual players.");
            for (int32_t i = 0; i < s.shown_levels; ++i) {
                auto &lv = s.levels[i];
                if (sep) sep();
                if (lv.latest_group)
                    imgui_text_fmt(
                        "Level %d - latest evaluated group",
                        lv.level);
                else
                    imgui_text_fmt("Level %d", lv.level);
                imgui_text_fmt(
                    "Group %08X, weight %.3f, max tiers %d, "
                    "configured curves %d",
                    lv.group, static_cast<double>(lv.weight),
                    lv.max_tiers, lv.curves);
                if (!lv.evaluated) {
                    imgui_text_fmt(
                        "Progress has not been evaluated for this "
                        "group yet.");
                } else {
                    imgui_text_fmt(
                        "Rooms: %d/%d (%.2f%%), TXT override %d",
                        lv.rooms_done, lv.rooms_total,
                        static_cast<double>(lv.room_fraction) *
                            100.0,
                        lv.txt_override);
                    imgui_text_fmt(
                        "Kills: %d/%d (%.2f%%)", lv.kills,
                        lv.kills_total,
                        static_cast<double>(lv.kill_fraction) *
                            100.0);
                    imgui_text_fmt(
                        "Level product: %.2f%%; weighted group "
                        "contribution: %.2f percentage points",
                        static_cast<double>(lv.level_product) *
                            100.0,
                        static_cast<double>(
                            lv.weighted_contribution));
                    imgui_text_fmt(
                        "Group completion at this evaluation: "
                        "%.2f%%",
                        static_cast<double>(lv.group_completion));
                }
            }
            if (s.shown_levels < s.active_levels)
                imgui_text_fmt(
                    "%d additional levels are not displayed.",
                    s.active_levels - s.shown_levels);
        }

        if (sep) sep();
        imgui_text_fmt(
            "Last death: monster %d, level %d",
            s.last_monster, s.last_level);
        imgui_text_fmt("Runtime unit flags: %08X", s.unit_flags);
        imgui_text_fmt("Eligibility: %s",
                       eligibility_reason(s.eligibility));
        if (s.eligibility == 14)
            imgui_text_fmt(
                "NoTreasureClass is unit flag 0x00020000, not a "
                "MonStats TreasureClass column.");
        imgui_text_fmt("Outcome: %s",
                       outcome_text(s.outcome));

        if (sep) sep();
        imgui_text_fmt(
            "Last eligible evaluation (level %d):",
            s.eval_level);
        imgui_text_fmt(
            "Level kill progress: %d/%d (%.2f%%)",
            s.eval_kills, s.eval_kills_total,
            static_cast<double>(s.eval_kill_fraction) * 100.0);
        imgui_text_fmt(
            "Level accumulated room progress: %d/%d (%.2f%%), "
            "TXT override %d",
            s.eval_rooms, s.eval_rooms_total,
            static_cast<double>(s.eval_room_fraction) * 100.0,
            s.eval_txt_override);
        imgui_text_fmt(
            "Herald progress for this level's group: %.2f%%",
            static_cast<double>(s.eval_progress));
        imgui_text_fmt(
            "Each level contributes room progress x native kill "
            "progress, using its configured weight.");
        imgui_text_fmt(
            "The latest eligible death from any player selects the "
            "group shown here.");
        imgui_text_fmt(
            "Kill progress may fall when newly populated rooms add "
            "monsters to the level total.");
        imgui_text_fmt("Previous Herald completion: %.2f%%",
                       static_cast<double>(s.previous_completion));
        imgui_text_fmt("Progress since previous Herald: %.2f%%",
                       static_cast<double>(s.since_previous));

        if (sep) sep();
        imgui_text_fmt("Selected tier: %d/%d",
                       s.selected_tier, s.selected_max);
        imgui_text_fmt(
            "Chance: %.5f%% base + %.5f%% curve = %.5f%%",
            static_cast<double>(s.chance_base),
            static_cast<double>(s.chance_curve),
            static_cast<double>(s.chance_total));

        if (s.selected_tier >= 1) {
            auto C = [&](float p) -> float {
                float denom =
                    1.0f +
                    std::exp(-s.slope * (p - s.midpoint));
                if (denom == 0.0f) return 0.0f;
                return s.asymptote / denom + s.shift;
            };
            auto T = [&](float p) -> float {
                float v = C(p) + s.chance_base;
                if (v < 0.0f) return 0.0f;
                if (v > 100.0f) return 100.0f;
                return v;
            };

            if (C(0.0f) + s.chance_base > 0.0f) {
                imgui_text_fmt(
                    "Positive chance begins after about 0.00%% "
                    "progress since the previous Herald.");
            } else if (C(100.0f) + s.chance_base < 0.0f ||
                       T(100.0f) == 0.0f) {
                imgui_text_fmt(
                    "This tier does not reach a positive chance "
                    "within 100%% progress.");
            } else {
                float lo = 0.0f, hi = 100.0f;
                for (int iter = 0; iter < 24; ++iter) {
                    float m = (lo + hi) * 0.5f;
                    float mp = m > 0.0f ? m : 0.0f;
                    if (T(mp) > 0.0f)
                        hi = m;
                    else
                        lo = m;
                }
                imgui_text_fmt(
                    "Positive chance begins after about %.2f%% "
                    "progress since the previous Herald.",
                    static_cast<double>(hi));
            }
        }

        if (s.roll_made)
            imgui_text_fmt(
                "Last roll: %.5f%% (%s)",
                static_cast<double>(s.roll),
                s.roll <= s.chance_total ? "passed" : "failed");
        else
            imgui_text_fmt("Last roll: not made");
        imgui_text_fmt(
            "Curve: slope %.5f, midpoint %.2f, asymptote %.5f, "
            "shift %.5f",
            static_cast<double>(s.slope),
            static_cast<double>(s.midpoint),
            static_cast<double>(s.asymptote),
            static_cast<double>(s.shift));

        if (sep) sep();
        imgui_text_fmt(
            "Pipeline: deaths %llu, eligible %llu, rolls %llu, "
            "accepted %llu, materialized %llu",
            static_cast<unsigned long long>(s.deaths),
            static_cast<unsigned long long>(s.eligible_count),
            static_cast<unsigned long long>(s.rolls_count),
            static_cast<unsigned long long>(s.accepted),
            static_cast<unsigned long long>(s.materialized));
        imgui_text_fmt(
            "Pending: %llu queued, %llu active spawner missiles",
            static_cast<unsigned long long>(s.queued),
            static_cast<unsigned long long>(s.active_spawners));

        if (hdr && hdr("Rejected deaths by reason", 0)) {
            bool any = false;
            for (int r = 0; r < 20; ++r) {
                if (s.rejections[r].count > 0) {
                    imgui_text_fmt(
                        "%s: %llu (last monster %d, level %d, "
                        "flags %08X)",
                        eligibility_reason(r),
                        static_cast<unsigned long long>(
                            s.rejections[r].count),
                        s.rejections[r].monster,
                        s.rejections[r].level,
                        s.rejections[r].flags);
                    any = true;
                }
            }
            if (!any)
                imgui_text_fmt(
                    "No rejected deaths recorded in the current "
                    "zone.");
        }

        if (imgui_end) imgui_end();
    } catch (...) {
    }
}

/* ── Exports: 1118/1120/1123/1124 overlay toggles ───────────────────── */

static bool toggle_overlay(const char *var_name) {
    auto mod_dd =
        get_fn<bool()>("core.debug.mod_disabled_debug");
    if (mod_dd && mod_dd()) return false;

    auto *toggle = static_cast<int32_t *>(get_var(var_name));
    if (!toggle) return false;

    auto *dd = static_cast<uint8_t *>(
        get_var("game.var.debug_disabled"));
    if (dd && *dd != 0) return false;

    if (*toggle == 0) {
        *toggle = 1;
        return true;
    }
    *toggle = 0;
    return false;
}

static bool ui_ToggleRoomBoundsOverlay() {
    try {
        return toggle_overlay("game.var.overlay_room_bounds");
    } catch (...) {
        return false;
    }
}

static bool ui_ToggleLogicalRoomOverlay() {
    try {
        return toggle_overlay("game.var.overlay_logical_rooms");
    } catch (...) {
        return false;
    }
}

static bool ui_ToggleEnvironmentDetailsOverlay() {
    try {
        return toggle_overlay(
            "game.var.overlay_environment_details");
    } catch (...) {
        return false;
    }
}

static bool ui_TogglePathingDetailsOverlay() {
    try {
        return toggle_overlay(
            "game.var.overlay_pathing_details");
    } catch (...) {
        return false;
    }
}

/* ── Export: 1119 SetCollisionOverlayMode ─────────────────────────────── */

static uint8_t ui_SetCollisionOverlayMode(uint8_t mode) {
    try {
        auto mod_dd =
            get_fn<bool()>("core.debug.mod_disabled_debug");
        if (mod_dd && mod_dd()) return 0;

        auto *col = static_cast<uint8_t *>(
            get_var("game.var.overlay_collision"));
        if (!col) return 0;

        auto *dd = static_cast<uint8_t *>(
            get_var("game.var.debug_disabled"));
        if (dd && *dd != 0) return 0;

        if (*col == 1) {
            *col = 0;
            return 0;
        }
        *col = (mode != 0) ? 1 : 0;
        return mode;
    } catch (...) {
        return 0;
    }
}

/* ── Exports: 1136/1137/1139 texture loads ───────────────────────────── */

static uint64_t ui_FindOrLoadTextureForNullSafeCaller(
    void *a1, void **out, void *a3, void *a4) {
    try {
        auto orig =
            get_fn<uint64_t(void *, void **, void *, void *)>(
                "game.fn."
                "orig_FindOrLoadTextureForNullSafeCaller");
        uint64_t r = orig ? orig(a1, out, a3, a4) : 0;
        clear_invalid(out);
        return r;
    } catch (...) {
        return 0;
    }
}

/* 1137 loads a texture array. Besides the texture cache and the output
 * slot, the game passes the array name, the member names, their count, a
 * texture state and a flag. The original routine reads all seven, so every
 * one of them is forwarded; dropping the stack arguments hands it a garbage
 * count and it walks past the end of the member names. */
static uint64_t ui_FindOrLoadMeshTextureForNullSafeCaller(
    void *a1, void **out, void *a3, void *a4, uint32_t count,
    uint8_t state, uint8_t flag) {
    try {
        auto orig =
            get_fn<uint64_t(void *, void **, void *, void *, uint32_t,
                            uint8_t, uint8_t)>(
                "game.fn."
                "orig_FindOrLoadMeshTextureForNullSafeCaller");
        uint64_t r =
            orig ? orig(a1, out, a3, a4, count, state, flag) : 0;
        clear_invalid(out);
        return r;
    } catch (...) {
        return 0;
    }
}

static uint64_t ui_LoadPopcornTextureWithoutInvalidOutput(
    void *a1, void **out, void *a3, void *a4) {
    try {
        auto orig =
            get_fn<uint64_t(void *, void **, void *, void *)>(
                "game.fn."
                "orig_LoadPopcornTextureWithoutInvalidOutput");
        uint64_t r = orig ? orig(a1, out, a3, a4) : 0;
        clear_invalid(out);
        return r;
    } catch (...) {
        return 0;
    }
}

/* ── Export: 1138 LoadVfxTextureWithoutInvalidSlot ────────────────────── */

static uint64_t ui_LoadVfxTextureWithoutInvalidSlot(
    uint8_t **owner, void *a2, void *a3, void *a4,
    uint32_t slotOffset, uint32_t a6) {
    try {
        auto orig =
            get_fn<uint64_t(uint8_t **, void *, void *, void *,
                            uint32_t, uint32_t)>(
                "game.fn."
                "orig_LoadVfxTextureWithoutInvalidSlot");
        uint64_t r =
            orig ? orig(owner, a2, a3, a4, slotOffset, a6) : 0;

        void **slot_ptr = nullptr;
        if (owner && *owner && slotOffset <= 1048576)
            slot_ptr =
                reinterpret_cast<void **>(*owner + slotOffset);
        clear_invalid(slot_ptr);
        return r;
    } catch (...) {
        return 0;
    }
}

/* ── Export: 1140 GetNullInvalid3DTexture ─────────────────────────────── */

static void ui_GetNullInvalid3DTexture(void * /*a1*/, void **out) {
    try {
        if (out) *out = nullptr;
    } catch (...) {
    }
}

/* ── Export: 1002 UpdateWidget ────────────────────────────────────────── */

static void ui_UpdateWidget(void *w) {
    try {
        auto **pm_pp = static_cast<void **>(
            get_var("game.var.panel_manager"));
        void *pm = pm_pp ? *pm_pp : nullptr;
        const bool is_root = (w && w == pm);
        bool ui_frame_ran = false;
        auto run_ui_frame = [&]() {
            if (ui_frame_ran) return;
            ui_frame_ran = true;

            auto lc = get_fn<void()>(
                "core.lifecycle.ui_frame");
            if (lc) lc();

            ol_cr_session_ui_frame_restore();

            auto ntf = get_fn<void()>(
                "core.notify.ui_frame");
            if (ntf) ntf();
        };

        if (is_root) {
            auto pump = get_fn<void()>("core.net.ui_pump");
            if (pump) pump();

            auto set_th =
                get_fn<void(uint32_t)>(
                    "core.thread.set_ui_thread");
            if (set_th)
                set_th(static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(
                        &w))); // placeholder thread id
            auto drain =
                get_fn<void()>(
                    "core.thread.drain_ui_queue");
            if (drain) drain();
        } else {
            auto req = get_fn<bool()>(
                "core.net.ui_pump_requested");
            if (req && req()) {
                auto pump =
                    get_fn<void()>("core.net.ui_pump");
                if (pump) pump();
            }
            if (!w) return;
        }

        auto act_off =
            get_field("game.field.widget.active");
        auto child_off =
            get_field("game.field.widget.children");
        auto cnt_off =
            get_field("game.field.widget.children_count");
        const bool has_vslot = ol_cr_bindings_is_bound(
            g_ui_bindings, "game.const.widget_vtable_update", OL_CR_BIND_CONST);
        const intptr_t vslot =
            has_vslot ? get_const("game.const.widget_vtable_update") : -1;
        const bool use_vslot =
            has_vslot && vslot >= 0 &&
            vslot % static_cast<intptr_t>(sizeof(void *)) == 0;
        auto wupd = use_vslot
                        ? nullptr
                        : get_fn<void(void *)>("game.fn.widget_update");

        uint8_t act = field_read<uint8_t>(w, act_off);
        if (act == 1 && (use_vslot || wupd)) {
            // A child's update can add, remove or reorder children and move the array, so walk a snapshot.
            void **first = field_read<void **>(w, child_off);
            const int32_t count = field_read<int32_t>(w, cnt_off);
            std::vector<void *> snapshot;
            if (first && count > 0) snapshot.assign(first, first + count);
            void *focus_mgr = nullptr;
            if (is_root && !snapshot.empty() &&
                ol_cr_bindings_is_bound(g_ui_bindings,
                                        "game.fn.focus_manager_get",
                                        OL_CR_BIND_FN)) {
                auto focus_mgr_get =
                    get_fn<void *()>("game.fn.focus_manager_get");
                if (focus_mgr_get) focus_mgr = focus_mgr_get();
            }
            size_t cursor = 0;
            for (void *child : snapshot) {
                if (!child) {
                    ++cursor;
                    continue;
                }
                void **now = field_read<void **>(w, child_off);
                const int32_t left = field_read<int32_t>(w, cnt_off);
                if (!ol_cr_ui_child_is_live(now, left, child, cursor)) continue;
                uint8_t ca = field_read<uint8_t>(child, act_off);
                if (ca == 1) {
                    if (is_root && focus_mgr && child == focus_mgr &&
                        !ui_frame_ran)
                        run_ui_frame();
                    if (use_vslot) {
                        void **vtable = *static_cast<void ***>(child);
                        if (vtable) {
                            auto fn = reinterpret_cast<void (*)(void *)>(
                                vtable[static_cast<size_t>(vslot) /
                                       sizeof(void *)]);
                            if (fn) fn(child);
                        }
                    } else {
                        wupd(child);
                    }
                }
            }
        }
        if (is_root && !ui_frame_ran) run_ui_frame();

        void *main_menu_vtable =
            get_var("game.var.main_menu_panel_vtable");
        if (main_menu_vtable &&
            *static_cast<void **>(w) == main_menu_vtable)
            ol_cr_frontend_tick(w);
    } catch (...) {
    }
}

/* ── Export: 1168 DrawPanelManagerWithReloadScreen ────────────────────── */

static bool has_modal_in_chain(void *w) {
    auto chain_fn =
        get_fn<void *(void *)>(
            "game.fn.widget_type_chain");
    if (!chain_fn) return false;
    auto n_off = get_field("game.field.type_node.name");
    auto nx_off = get_field("game.field.type_node.next");
    void *node = chain_fn(w);
    while (node) {
        const char *nm =
            field_read<const char *>(node, n_off);
        if (nm && std::strcmp(nm, "Modal") == 0) return true;
        node = field_read<void *>(node, nx_off);
    }
    return false;
}

static bool reload_screen_active(void *pm_arg) {
    auto phase_fn =
        get_fn<int()>("core.reload.phase");
    int ph = phase_fn ? phase_fn() : 0;
    if (ph == 0 || ph == 1) return false;

    auto **pm_pp = static_cast<void **>(
        get_var("game.var.panel_manager"));
    void *pm = pm_pp ? *pm_pp : nullptr;
    if (!pm_arg || pm_arg != pm) return false;

    auto lwp = get_fn<bool()>(
        "core.frontend.launch_warning_pending");
    if (lwp && lwp()) return false;

    auto child_off =
        get_field("game.field.widget.children");
    auto cnt_off =
        get_field("game.field.widget.children_count");
    auto vis_off =
        get_field("game.field.widget.visible");
    auto name_off =
        get_field("game.field.widget.name");

    int32_t cnt = field_read<int32_t>(pm_arg, cnt_off);
    void **children =
        field_read<void **>(pm_arg, child_off);
    if (children) {
        for (int32_t i = 0; i < cnt; ++i) {
            void *ch = children[i];
            if (!ch) continue;
            int32_t vis =
                field_read<int32_t>(ch, vis_off);
            if (vis != 1) continue;
            const char *nm =
                field_read<const char *>(ch, name_off);
            if (nm &&
                std::strcmp(nm, "MainMenuLoadingPanel") == 0)
                continue;
            if (has_modal_in_chain(ch)) return false;
        }
    }
    return true;
}

static void ui_DrawPanelManagerWithReloadScreen(void *pm_arg) {
    try {
        auto orig =
            get_fn<void(void *)>(
                "game.fn."
                "orig_DrawPanelManagerWithReloadScreen");

        if (reload_screen_active(pm_arg)) {
            auto find_child =
                get_fn<void *(void *, const char *)>(
                    "game.fn.panel_find_child");
            auto create_child =
                get_fn<void *(void *, const char *)>(
                    "game.fn.panel_create_child");
            void *p = find_child
                          ? find_child(pm_arg, "LoadScreenPanel")
                          : nullptr;
            if (!p) {
                p = create_child
                        ? create_child(pm_arg, "LoadScreenPanel")
                        : nullptr;
                if (!p) {
                    if (orig) orig(pm_arg);
                    return;
                }
                auto act_off =
                    get_field("game.field.widget.active");
                auto vis_off =
                    get_field("game.field.widget.visible");
                field_write(p, act_off, int32_t{0});
                field_write(p, vis_off, int32_t{0});
            }

            auto screen_rect =
                get_fn<void(void *, float *)>(
                    "game.fn.panel_screen_rect");
            float r[4] = {};
            if (screen_rect) screen_rect(pm_arg, r);
            auto draw_rect =
                get_fn<void(float, float, float, float,
                            const float *, int)>(
                    "game.fn.draw_filled_rect");
            float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            if (draw_rect)
                draw_rect(r[0], r[1], r[0] + r[2],
                          r[1] + r[3], black, 1);

            auto vis_off =
                get_field("game.field.widget.visible");
            auto par_off =
                get_field("game.field.widget.parent");
            int32_t saved_vis =
                field_read<int32_t>(p, vis_off);
            void *saved_parent =
                field_read<void *>(p, par_off);
            field_write(p, vis_off, int32_t{1});
            if (!saved_parent)
                field_write(p, par_off, pm_arg);
            auto wdraw =
                get_fn<void(void *)>(
                    "game.fn.widget_draw");
            if (wdraw) wdraw(p);
            field_write(p, vis_off, saved_vis);
            field_write(p, par_off, saved_parent);
            return;
        }

        if (orig) orig(pm_arg);

        auto hold_fn =
            get_fn<bool()>(
                "core.reload.load_screen_hold");
        auto phase_fn =
            get_fn<int()>("core.reload.phase");
        int ph = phase_fn ? phase_fn() : -1;
        bool hold = hold_fn && hold_fn();
        if (hold && (ph == 0 || ph == 1)) {
            auto **pm_pp = static_cast<void **>(
                get_var("game.var.panel_manager"));
            void *pm = pm_pp ? *pm_pp : nullptr;
            if (pm_arg && pm_arg == pm) {
                auto find_child =
                    get_fn<void *(void *, const char *)>(
                        "game.fn.panel_find_child");
                void *lsp = find_child
                                ? find_child(pm_arg,
                                             "LoadScreenPanel")
                                : nullptr;
                bool lsp_vis = false;
                if (lsp) {
                    auto vis_off =
                        get_field(
                            "game.field.widget.visible");
                    lsp_vis =
                        field_read<int32_t>(lsp, vis_off) != 0;
                }
                if (!lsp || !lsp_vis) {
                    auto clear_hold =
                        get_fn<void()>(
                            "core.reload."
                            "clear_load_screen_hold");
                    if (clear_hold) clear_hold();
                }
            }
        }
    } catch (...) {
    }
}

/* ── Export: 1372 FinalizeImGuiFrameWithPluginOverlays ───────────────── */

static void ui_FinalizeImGuiFrameWithPluginOverlays() {
    try {
        auto overlay =
            get_fn<void()>(
                "core.overlay.render_plugin_frame");
        if (overlay) overlay();

        auto orig =
            get_fn<void()>(
                "game.fn."
                "orig_FinalizeImGuiFrameWithPluginOverlays");
        if (orig) orig();
    } catch (...) {
    }
}

/* ── Registration ────────────────────────────────────────────────────── */

extern "C" void ol_cr_register_ui(ol_cr_export_table_t *exports,
                                  const ol_cr_bindings_t *bindings) {
    g_ui_bindings = bindings;

    using V = void (*)(void);
#define REG(ord, name, fn) \
    ol_cr_export_table_register(exports, ord, name, reinterpret_cast<V>(fn))

    REG(1002, "UpdateWidget", &ui_UpdateWidget);
    REG(1007, "ReloadTextRenderResourcesAndFonts",
        &ui_ReloadTextRenderResourcesAndFonts);
    REG(1008, "GetHDTextFontMetrics",
        &ui_GetHDTextFontMetrics);
    REG(1009, "HasGlyphOrClassicControlMarker",
        &ui_HasGlyphOrClassicControlMarker);
    REG(1010, "GetLoadedTextFontFace",
        &ui_GetLoadedTextFontFace);
    REG(1116, "DrawDesecratedZonesDebugPanel",
        &ui_DrawDesecratedZonesDebugPanel);
    REG(1118, "ToggleRoomBoundsOverlay",
        &ui_ToggleRoomBoundsOverlay);
    REG(1119, "SetCollisionOverlayMode",
        &ui_SetCollisionOverlayMode);
    REG(1120, "ToggleLogicalRoomOverlay",
        &ui_ToggleLogicalRoomOverlay);
    REG(1123, "ToggleEnvironmentDetailsOverlay",
        &ui_ToggleEnvironmentDetailsOverlay);
    REG(1124, "TogglePathingDetailsOverlay",
        &ui_TogglePathingDetailsOverlay);
    REG(1136, "FindOrLoadTextureForNullSafeCaller",
        &ui_FindOrLoadTextureForNullSafeCaller);
    REG(1137, "FindOrLoadMeshTextureForNullSafeCaller",
        &ui_FindOrLoadMeshTextureForNullSafeCaller);
    REG(1138, "LoadVfxTextureWithoutInvalidSlot",
        &ui_LoadVfxTextureWithoutInvalidSlot);
    REG(1139, "LoadPopcornTextureWithoutInvalidOutput",
        &ui_LoadPopcornTextureWithoutInvalidOutput);
    REG(1140, "GetNullInvalid3DTexture",
        &ui_GetNullInvalid3DTexture);
    REG(1144, "AddDefaultImGuiFontWithUnicode",
        &ui_AddDefaultImGuiFontWithUnicode);
    REG(1168, "DrawPanelManagerWithReloadScreen",
        &ui_DrawPanelManagerWithReloadScreen);
    REG(1372, "FinalizeImGuiFrameWithPluginOverlays",
        &ui_FinalizeImGuiFrameWithPluginOverlays);

#undef REG
}
