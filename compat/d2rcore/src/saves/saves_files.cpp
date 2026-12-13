/*
 * saves_files.cpp -- Character and stash files: load and save entry points,
 * the save batch, the save upload, the character list and stash limits.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace ol::cr::saves {

namespace {

/* ---- Binding checks ---------------------------------------------------- */

struct Need {
    const char* name;
    ol_cr_binding_kind_t kind;
};

const char* first_unbound(const Need* begin, const Need* end) {
    for (const Need* n = begin; n != end; ++n)
        if (!g().raw || !ol_cr_bindings_is_bound(g().raw, n->name, n->kind)) return n->name;
    return nullptr;
}

const char* first_unbound(std::initializer_list<Need> needs) {
    return first_unbound(needs.begin(), needs.end());
}

bool first_report(const char* exportName, const char* binding) {
    static std::mutex m;
    static std::set<std::string> reported;
    std::lock_guard<std::mutex> lock(m);
    return reported.insert(std::string(exportName) + '/' + binding).second;
}

void log_unbound(const char* exportName, const char* binding) {
    if (!first_report(exportName, binding)) return;
    log_line(kError, "%s: binding %s is not bound; the export runs without its added checks.",
             exportName, binding);
}

/* Returns true when every binding is present; otherwise logs once and returns false. */
bool ready(const char* exportName, std::initializer_list<Need> needs) {
    const char* missing = first_unbound(needs);
    if (!missing) return true;
    log_unbound(exportName, missing);
    return false;
}

template <typename Fn>
Fn* need_original(const char* exportName, const char* binding) {
    Fn* f = original<Fn>(binding);
    if (!f) log_unbound(exportName, binding);
    return f;
}

constexpr Need kStreamNeeds[] = {
    {"game.field.client.save_streams", OL_CR_BIND_FIELD},
    {"game.field.client.save_stream_count", OL_CR_BIND_FIELD},
    {"game.field.save_stream.data", OL_CR_BIND_FIELD},
    {"game.field.save_stream.size", OL_CR_BIND_FIELD},
    {"game.const.save_stream_stride", OL_CR_BIND_CONST},
};

const char* unbound_stream_binding() {
    return first_unbound(std::begin(kStreamNeeds), std::end(kStreamNeeds));
}

std::string player_name(void* unit) {
    if (first_unbound({{"game.field.unit.kind", OL_CR_BIND_FIELD},
                       {"game.field.unit.data", OL_CR_BIND_FIELD},
                       {"game.field.player_data.name", OL_CR_BIND_FIELD},
                       {"game.const.unit_type_player", OL_CR_BIND_CONST}}))
        return "<unknown>";
    return unit_name(unit);
}

const char* format_name(bool wide) { return wide ? "extended" : "retail"; }

std::string file_label(const uint8_t* data, size_t len) {
    std::string name = d2s_name(data, len);
    return name.empty() ? "<unknown>" : name + ".d2s";
}

void log_stash_unchecked(const char* binding, const std::string& character) {
    log_line(kError, "Shared stash rejected: %s is not bound, so its pages cannot be checked. The "
                     "stash of \"%s\" was left unchanged.", binding, character.c_str());
}

void log_stash_rejected(const std::string& character) {
    log_line(kError, "Shared stash rejected: a page is damaged or its save format is unsupported or "
                     "disabled for this mod. The stash of \"%s\" was left unchanged.",
             character.c_str());
}

/* Pages 1..n of a client's save upload, as §0.5 checks them. */
bool stash_streams_valid(const std::vector<SaveStream>& streams) {
    for (size_t i = 1; i < streams.size(); ++i)
        if (!stash_stream_valid(streams[i].data, streams[i].size, settings().extended)) return false;
    return true;
}

/* Signed pages of kind 0 (normal tab) or 1 (advanced stash); the streams have already passed the page check. */
uint32_t tab_page_count(const std::vector<SaveStream>& streams) {
    uint32_t n = 0;
    for (size_t i = 1; i < streams.size(); ++i) {
        const SaveStream& s = streams[i];
        if (s.size >= kStashPageHeaderBytes && rd32(s.data) == kSaveSignature && s.data[kStashKindOffset] <= 1) ++n;
    }
    return n;
}

/* Character name of a cache path or a requested save name: file name without ".d2s". */
std::string character_key(const char* path) {
    std::string s = path ? path : "";
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s.erase(0, slash + 1);
    if (ends_with_d2s(s.c_str())) s.resize(s.size() - 4);
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::filesystem::path u8_path(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string resolve_handle_path(void* holder) {
    char buf[1024] = {};
    if (!holder || !g().handle_path || !g().handle_path(holder, buf, sizeof(buf)) || !buf[0])
        return {};
    buf[sizeof(buf) - 1] = '\0';
    return buf;
}

std::string handle_path(void* holder) {
    std::string p = resolve_handle_path(holder);
    return p.empty() ? "<unavailable>" : p;
}

bool is_plain_character_name(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    return name.find("..") == std::string::npos && name.find_first_of("/\\:") == std::string::npos;
}

std::string resolve_d2s_write_path(void* holder, const uint8_t* data, uint32_t requested,
                                   const std::string& character) {
    if (std::string p = resolve_handle_path(holder); !p.empty()) return p;
    if (!g().active_save_directory || !data || requested < 8 || rd32(data) != kSaveSignature ||
        !is_plain_character_name(character))
        return {};
    const char* dir = g().active_save_directory();
    if (!dir || !dir[0]) return {};
    try {
        std::u8string u8 = (u8_path(dir) / u8_path(character + ".d2s")).u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    } catch (...) {
        return {};
    }
}

void remove_stale_d2rl(const std::string& d2sPath, bool onDelete) {
    if (!ends_with_d2s(d2sPath.c_str())) return;
    std::string sidecar = d2sPath.substr(0, d2sPath.size() - 4) + ".d2rl";
    try {
        std::filesystem::path p = u8_path(sidecar);
        std::error_code ec;
        std::filesystem::file_status st = std::filesystem::symlink_status(p, ec);
        if (ec || !std::filesystem::is_regular_file(st)) return;
        std::error_code rmEc;
        bool removed = std::filesystem::remove(p, rmEc);
        if (rmEc) {
            log_line(kWarn, "Failed to remove stale .d2rl sidecar \"%s\": %s",
                     sidecar.c_str(), rmEc.message().c_str());
        } else if (removed) {
            if (onDelete) {
                log_line(kInfo, "Removed .d2rl sidecar \"%s\" after character save delete.",
                         sidecar.c_str());
            } else {
                log_line(kInfo, "Removed stale .d2rl sidecar \"%s\" after .d2s rewrite so plugins do not see a mismatched pair.",
                         sidecar.c_str());
            }
        }
    } catch (...) {
        log_line(kWarn, "Failed to remove stale .d2rl sidecar \"%s\".", sidecar.c_str());
    }
}

/* The last 1061 call on this thread, so a failed 1062 can log the same fields. */
struct LastWrite {
    void* holder = nullptr;
    std::string character;
    uint32_t requested = 0;
    uint32_t written = 0;
};

LastWrite& last_write() {
    static thread_local LastWrite w;
    return w;
}

void log_file_failure(const char* op, unsigned long err, const char* reason, uint32_t requested,
                      uint32_t written, const std::string& character, void* holder) {
    log_line(kError,
             "Character save %s failed: Windows-error=%lu reason=\"%s\" requested-bytes=%u "
             "written-bytes=%u character=\"%s\" mod=\"%s\" path=\"%s\". Check free disk space "
             "and write access to the save folder.",
             op, err, reason, requested, written, character.c_str(), mod_name().c_str(),
             handle_path(holder).c_str());
}

std::string id_list(const std::vector<bool>& set) {
    std::string out;
    for (uint32_t i = 0; i < set.size(); ++i) {
        if (!set[i]) continue;
        if (!out.empty()) out += ", ";
        out += std::to_string(i);
    }
    return out.empty() ? "(none)" : out;
}

void log_id_list(const char* label, const std::vector<bool>& set) {
    constexpr size_t kChunk = 900;
    std::string ids = id_list(set);
    for (size_t at = 0; at < ids.size(); at += kChunk)
        log_line(kInfo, "  %s: %s", label, ids.substr(at, kChunk).c_str());
}

class CaptureScope {
public:
    CaptureScope() : prev_(tls().capture) { tls().capture = &cap_; }
    ~CaptureScope() { tls().capture = prev_; }
    CaptureScope(const CaptureScope&) = delete;
    CaptureScope& operator=(const CaptureScope&) = delete;
    const StatIdCapture& sets() const { return cap_; }

private:
    StatIdCapture* prev_;
    StatIdCapture cap_{};
};

constexpr int32_t kStatLevel = 12;
constexpr uint8_t kLevelMax = 0xFF;
constexpr size_t kD2sChecksumOffset = 0x0C;
constexpr uint32_t kSmallUploadBytes = 0x10000u;
constexpr int32_t kGoldPerSharedTab = 2500000;
constexpr uint32_t kGoldTabLimit = 859;
constexpr int32_t kGoldMax = 2147483647;
constexpr unsigned long kNoOriginalError = 1;

} // namespace

/* ---- Character list and character-select ------------------------------- */

/* 1063 */
static uint8_t ReadOfflineCharacterSummaryWithEnvironment(void* request, void* summary, void* a3,
                                                         void* a4, void* a5) {
    static constexpr const char* kName = "ReadOfflineCharacterSummaryWithEnvironment";
    auto orig = need_original<uint8_t(void*, void*, void*, void*, void*)>(
        kName, "game.fn.ReadOfflineCharacterSummaryWithEnvironment.original");
    if (!orig) return 0;
    CtxScope scope(tl_read_context, false);
    bool ok = orig(request, summary, a3, a4, a5) != 0 && !scope.ctx().failed;
    if (!ok) return 0;
    // The version 1219 accepted during this read; older layouts store a real level 0.
    uint32_t version = scope.ctx().version;
    if (summary && (version == kRetailVersion || version == kExtendedVersion) &&
        ready(kName, {{"game.field.char_summary.level", OL_CR_BIND_FIELD}}) &&
        fr<uint8_t>(summary, g().f_summary_level) == 0)
        fw<uint8_t>(summary, g().f_summary_level, kLevelMax);
    return 1;
}

/* 1141 */
static void* FindFrontendLaunchCachedSaveFile(void* cache, const char* name, intptr_t flag) {
    static constexpr const char* kName = "FindFrontendLaunchCachedSaveFile";
    if (!cache || !name || !name[0]) return nullptr;
    auto orig = need_original<void*(void*, const char*, intptr_t)>(
        kName, "game.fn.FindFrontendLaunchCachedSaveFile.original");
    if (!orig) return nullptr;
    if (void* hit = orig(cache, name, flag)) return hit;
    if (!ready(kName, {{"game.field.save_cache.entries", OL_CR_BIND_FIELD},
                       {"game.field.save_cache.count", OL_CR_BIND_FIELD},
                       {"game.field.save_cache_entry.path", OL_CR_BIND_FIELD}}))
        return nullptr;
    std::string want = character_key(name);
    if (want.empty()) return nullptr;
    const Bindings& b = g();
    // Assumed layout: entries is an array of entry pointers; each entry holds a char* path.
    auto* entries = fr<void**>(cache, b.f_cache_entries);
    int32_t count = fr<int32_t>(cache, b.f_cache_count);
    if (!entries) return nullptr;
    void* match = nullptr;
    for (int32_t i = 0; i < count; ++i) {
        void* e = entries[i];
        const char* path = e ? fr<const char*>(e, b.f_cache_entry_path) : nullptr;
        if (!ends_with_d2s(path) || character_key(path) != want) continue;
        if (match) return nullptr;
        match = e;
    }
    return match;
}

/* 1142 */
static void SetSavedGameDirectoryName(const char* name) {
    static constexpr const char* kName = "SetSavedGameDirectoryName";
    auto orig = need_original<void(const char*)>(kName, "game.fn.SetSavedGameDirectoryName.original");
    if (!orig) return;
    if (!g().china_region) log_unbound(kName, "core.settings.china_region");
    else if (g().china_region()) name = "Diablo II Resurrected (CN)";
    orig(name);
}

/* 1360: the game's delete returns nothing, so a call that reached it counts as success. */
static int32_t DeleteCharacterSaveFile(const char* path) {
    auto orig = need_original<void(const char*)>("DeleteCharacterSaveFile",
                                                 "game.fn.DeleteCharacterSaveFile.original");
    if (!orig) return static_cast<int32_t>(kNoOriginalError);
    orig(path);
    if (path && path[0]) remove_stale_d2rl(path, true);
    return 0;
}

/* ---- Reading a character ----------------------------------------------- */

/* 1210 */
extern "C" int32_t ol_cr_saves_version_code(uint32_t version) {
    if (version == kExtendedVersion) return settings().extended ? 1 : -1;
    if (version < kOldestVersion || version > kRetailVersion) return -1;
    return static_cast<int32_t>(version) - static_cast<int32_t>(kRetailVersion - 1);
}

/* 1219 */
static uint32_t ReadSavePreviewBytes(void* a1, const uint8_t* data, void* a3, int64_t notCharacter) {
    auto orig = need_original<uint32_t(void*, const uint8_t*, void*, int64_t)>(
        "ReadSavePreviewBytes", "game.fn.ReadSavePreviewBytes.original");
    if (!orig) return 0;
    uint32_t n = orig(a1, data, a3, notCharacter);
    if (n < 8 || notCharacter != 0) return n;
    if (!data) return 0;
    uint32_t version = rd32(data + 4);
    if (rd32(data) != kSaveSignature || !version_accepted(version, settings().extended) ||
        n > size_cap(version)) {
        log_line(kError, "Save rejected: its save format is unsupported or disabled for this mod. "
                         "File \"%s\" was left unchanged.", file_label(data, n).c_str());
        return 0;
    }
    if (tl_read_context) {
        tl_read_context->wide = version == kExtendedVersion;
        tl_read_context->version = version;
    }
    return n;
}

/* 1215 */
static int32_t ProcessSaveFile(void* game, void* client, const uint8_t* data, uint32_t size,
                               void** outPlayer, void* a6, uint32_t a7, uint32_t a8,
                               uint32_t version) {
    static constexpr const char* kName = "ProcessSaveFile";
    auto orig = need_original<int32_t(void*, void*, const uint8_t*, uint32_t, void**, void*,
                                      uint32_t, uint32_t, uint32_t)>(
        kName, "game.fn.ProcessSaveFile.original");
    if (size < 8 || !data || !outPlayer) return kResultBadSave;
    uint32_t fileVersion = rd32(data + 4);
    if (rd32(data) != kSaveSignature || !version_accepted(fileVersion, settings().extended) ||
        size > size_cap(fileVersion) || fileVersion != version) {
        *outPlayer = nullptr;
        log_line(kError, "Character save rejected: its save format is unsupported or disabled for "
                         "this mod. File \"%s\" was left unchanged.", file_label(data, size).c_str());
        return kResultBadSave;
    }
    if (!orig) {
        *outPlayer = nullptr;
        return kResultBadSave;
    }
    const char* missing = unbound_stream_binding();
    if (!missing)
        missing = first_unbound({{"game.fn.unit_room", OL_CR_BIND_FN},
                                 {"game.fn.end_death_room_cleanup", OL_CR_BIND_FN},
                                 {"game.fn.end_death_unit_cleanup", OL_CR_BIND_FN},
                                 {"game.fn.client_reset_save_streams", OL_CR_BIND_FN},
                                 {"game.field.unit.kind", OL_CR_BIND_FIELD},
                                 {"game.field.unit.id", OL_CR_BIND_FIELD}});
    if (missing) {
        *outPlayer = nullptr;
        log_line(kError, "Character save rejected: %s is not bound, so the load cannot be checked. "
                         "File \"%s\" was left unchanged.", missing, file_label(data, size).c_str());
        return kResultBadSave;
    }

    std::vector<SaveStream> streams;
    if (client && (!client_streams(client, &streams) || !stash_streams_valid(streams))) {
        *outPlayer = nullptr;
        log_stash_rejected(file_label(data, size));
        return kResultBadSave;
    }

    if (client) note_tab_pages(client, tab_page_count(streams));
    bool wide = version == kExtendedVersion;
    CtxScope scope(tl_read_context, wide);
    int32_t r = orig(game, client, data, size, outPlayer, a6, a7, a8, wide ? kRetailVersion : version);
    if (r != 0 || !scope.ctx().failed) return r;

    const std::string label = file_label(data, size);  // data can be a client stream the cleanup releases
    const Bindings& b = g();
    if (void* unit = *outPlayer) {
        if (void* room = b.unit_room(unit))
            b.room_remove_unit(room, fr<int32_t>(unit, b.f_unit_kind), fr<uint32_t>(unit, b.f_unit_id));
        b.free_unit(game, unit);
    }
    *outPlayer = nullptr;
    if (client) b.reset_client_saves(client, nullptr);
    log_line(kError, "Character save rejected: an extended item record is damaged or unsupported. "
                     "File \"%s\" was left unchanged.", label.c_str());
    return kResultBadSave;
}

/* 1214 */
static int32_t ReadSharedStashStreams(void* game, void* client, void* player) {
    static constexpr const char* kName = "ReadSharedStashStreams";
    auto orig = need_original<int32_t(void*, void*, void*)>(kName, "game.fn.ReadSharedStashStreams.original");
    if (!orig || !client) return kResultStashFailed;
    if (const char* missing = unbound_stream_binding()) {
        log_stash_unchecked(missing, player_name(player));
        return kResultStashFailed;
    }
    std::vector<SaveStream> streams;
    if (!client_streams(client, &streams) || !stash_streams_valid(streams)) {
        log_stash_rejected(player_name(player));
        return kResultStashFailed;
    }
    note_tab_pages(client, tab_page_count(streams));
    CtxScope scope(tl_read_context, false);
    int32_t r = orig(game, client, player);
    return scope.ctx().failed ? kResultStashFailed : r;
}

/* ---- Writing a character ----------------------------------------------- */

/* 1058 */
static int32_t WritePlayerSaveWithEnvironmentCapture(void* game, void* player, uint8_t* buffer,
                                                     int32_t* outSize, int32_t capacity,
                                                     uint32_t a6) {
    static constexpr const char* kName = "WritePlayerSaveWithEnvironmentCapture";
    auto orig = need_original<int32_t(void*, void*, uint8_t*, int32_t*, int32_t, uint32_t)>(
        kName, "game.fn.WritePlayerSaveWithEnvironmentCapture.original");
    ThreadState& t = tls();
    t.characterFailed = false;
    if (write_refused()) {
        log_line(kError, "Character save refused: %s is not bound. The existing save of \"%s\" was "
                         "left unchanged.", write_blocker(), player_name(player).c_str());
        if (outSize) *outSize = 0;
        return 1;
    }
    CaptureScope capture;
    bool wide = settings().extended;
    int32_t cap = capacity;
    int32_t limit = static_cast<int32_t>(size_cap(wide ? kExtendedVersion : kRetailVersion));
    if (cap > limit) cap = limit;

    int32_t r = 1;
    bool encodingError = false;
    {
        CtxScope scope(t.write, wide);
        if (orig) r = orig(game, player, buffer, outSize, cap, a6);
        encodingError = scope.ctx().failed;
    }
    if (r != 0 || encodingError || !outSize || *outSize < 1 || *outSize > cap) {
        std::string bytes = (r == 0 && outSize) ? std::to_string(*outSize) : "<unavailable>";
        log_line(kError,
                 "Character save failed before the disk write: character=\"%s\" mod=\"%s\" "
                 "format=%s native-result=%d encoding-error=%s output-bytes=%s capacity=%d. The "
                 "save was cancelled. Check earlier save errors and the mod's item and stat data.",
                 player_name(player).c_str(), mod_name().c_str(), format_name(wide), r,
                 encodingError ? "yes" : "no", bytes.c_str(), cap);
        t.characterFailed = true;
        if (outSize) *outSize = 0;
        return r != 0 ? r : 1;
    }

    size_t n = static_cast<size_t>(*outSize);
    if (!g().base_stat) {
        log_unbound(kName, "export 1242");
    } else if (g().base_stat(player, kStatLevel, 0) > kLevelMax) {
        if (d2s_header_well_formed(buffer, n)) {
            buffer[kD2sLevelOffset] = kLevelMax;
            wr32(buffer + kD2sChecksumOffset, d2s_checksum(buffer, n));
        } else {
            log_line(kWarn, "Unable to saturate the character save's front-end level byte.");
        }
    }

    if (g().devlog && g().devlog("character_environment")) {
        uint32_t checksum = n >= kD2sChecksumOffset + 4 ? rd32(buffer + kD2sChecksumOffset) : 0;
        log_line(kInfo, "Character save environment: name=\"%s\" size=%d checksum=0x%08X",
                 d2s_name(buffer, n).c_str(), *outSize, checksum);
        log_line(kInfo, "  mod: name=\"%s\"", mod_name().c_str());
        log_id_list("player stat ids", capture.sets().player);
        log_id_list("item stat ids", capture.sets().item);
    }
    return 0;
}

/* 1213 */
static int32_t WritePlayerSaveIntro(void* a1, void* player, void* a3, uint8_t** cursor, uint8_t* end) {
    auto orig = need_original<int32_t(void*, void*, void*, uint8_t**, uint8_t*)>(
        "WritePlayerSaveIntro", "game.fn.WritePlayerSaveIntro.original");
    if (!orig) {
        mark_write_failed();
        return 1;
    }
    uint8_t* start = cursor ? *cursor : nullptr;
    // A file is never stamped wider than the save being written, so no context follows the setting.
    bool wide = tls().write ? tls().write->wide : settings().extended;
    int32_t r = orig(a1, player, a3, cursor, end);
    if (r != 0 || !start) return r;
    if (!(start + 8 <= end)) {
        log_line(kError, "Character save refused: no room in the write buffer for the header version.");
        mark_write_failed();
        return 1;
    }
    wr32(start + 4, wide ? kExtendedVersion : kRetailVersion);
    return 0;
}

/* 1220: the game passes six arguments where the spec lists none; all are forwarded. */
static int32_t WriteStashItemList(void* game, void* body, uint8_t* buffer, uint32_t capacity,
                                  int32_t flag, intptr_t reserved) {
    auto orig = need_original<int32_t(void*, void*, uint8_t*, uint32_t, int32_t, intptr_t)>(
        "WriteStashItemList", "game.fn.WriteStashItemList.original");
    if (write_refused()) return 0;
    int32_t r = orig ? orig(game, body, buffer, capacity, flag, reserved) : -1;
    if (r >= 0) return r;
    mark_write_failed();
    return 0;
}

/* 1061: the game passes the buffer itself, not the pointer-to-pointer the spec describes. */
static int32_t WriteD2sFileWithEnvironment(void* holder, const uint8_t* data, uint32_t requested,
                                           uint32_t* written) {
    ScopedInflightSaveWrite inflight_guard;
    auto orig = need_original<int32_t(void*, const uint8_t*, uint32_t, uint32_t*)>(
        "WriteD2sFileWithEnvironment", "game.fn.WriteD2sFileWithEnvironment.original");
    int32_t r = orig ? orig(holder, data, requested, written) : static_cast<int32_t>(kNoOriginalError);
    LastWrite& last = last_write();
    last.holder = holder;
    last.character = data ? d2s_name(data, requested) : std::string();
    last.requested = requested;
    last.written = written ? *written : 0;
    bool ok = r == 0 && written && *written == requested;
    if (holder) {
        std::string path = ok ? resolve_d2s_write_path(holder, data, requested, last.character)
                              : std::string();
        note_d2s_write(holder, path, ok);
    }
    if (ok) return r;

    unsigned long err = static_cast<unsigned long>(static_cast<uint32_t>(r));
    std::string reason = r != 0   ? "Windows error " + std::to_string(err) + "."
                         : written ? "The write reported fewer bytes than requested."
                                   : "Windows did not report an error code.";
    log_file_failure("write", err, reason.c_str(), requested, last.written, last.character, holder);
    return r;
}

/* 1062: the game's close returns nothing, so only a missing original can fail here. */
static int32_t CloseD2sFileWithEnvironment(void* holder) {
    ScopedInflightSaveWrite inflight_guard;
    auto orig = need_original<void(void*)>("CloseD2sFileWithEnvironment",
                                           "game.fn.CloseD2sFileWithEnvironment.original");
    LastWrite last;
    if (last_write().holder == holder) last = std::move(last_write());
    last_write() = LastWrite{};
    PendingD2sWrite pending;
    bool tracked = holder && take_d2s_write(holder, &pending);
    if (tracked && pending.succeeded && !pending.failed && pending.path.empty())
        pending.path = resolve_handle_path(holder);
    if (orig) {
        orig(holder);
        if (tracked && pending.succeeded && !pending.failed && !pending.path.empty())
            remove_stale_d2rl(pending.path, false);
        return 0;
    }
    std::string reason = "Windows error " + std::to_string(kNoOriginalError) + ".";
    log_file_failure("close", kNoOriginalError, reason.c_str(), last.requested, last.written,
                     last.character, holder);
    return static_cast<int32_t>(kNoOriginalError);
}

/* ---- Shared-stash sections and the save batch -------------------------- */

template <typename Call>
static int32_t write_stash_section(const char* section, void* owner, uint8_t* pageHeader, Call call) {
    if (write_refused()) {
        log_line(kError, "Shared stash save refused: section=%s, %s is not bound. The existing stash "
                         "was left unchanged.", section, write_blocker());
        return 0;
    }
    bool wide = settings().extended;
    int32_t r = 0;
    bool encodingError = false;
    {
        CtxScope scope(tls().write, wide);
        r = call();
        encodingError = scope.ctx().failed;
    }
    if (r <= 0 || encodingError) {
        log_line(kError,
                 "Shared stash save failed: section=%s character=\"%s\" format=%s native-result=%d "
                 "encoding-error=%s. The save batch was cancelled. Check item and stat data for "
                 "this mod.",
                 section, player_name(owner).c_str(), format_name(wide), r,
                 encodingError ? "yes" : "no");
        tls().stashFailed = true;
        return 0;
    }
    if (r > kStashPageMaxBytes) {
        log_line(kError,
                 "Shared stash save failed: section=%s character=\"%s\" is %d bytes, more than the "
                 "%d a stash page header can record. The save batch was cancelled.",
                 section, player_name(owner).c_str(), r, kStashPageMaxBytes);
        tls().stashFailed = true;
        return 0;
    }
    if (pageHeader) wr32(pageHeader + 8, wide ? kExtendedVersion : kRetailVersion);
    return r;
}

/* 1216: every tab body, kind 0 and kind 1; the game passes a fourth argument the spec omits. */
static int32_t WriteAdvancedStashProxySaveToBuffer(void* a1, void* owner, uint8_t* pageHeader,
                                                   intptr_t a4) {
    auto orig = need_original<int32_t(void*, void*, uint8_t*, intptr_t)>(
        "WriteAdvancedStashProxySaveToBuffer", "game.fn.WriteAdvancedStashProxySaveToBuffer.original");
    int32_t r = write_stash_section("advanced stash", owner, pageHeader,
                                    [&] { return orig ? orig(a1, owner, pageHeader, a4) : 0; });
    if (r > 0) ++tls().tabPagesWritten;
    return r;
}

/* 1217: the original writes the page behind the header, so all three arguments go to it. */
static int32_t WriteExpansionPlayerDataSaveToBuffer(void* a1, void* owner, uint8_t* pageHeader) {
    auto orig = need_original<int32_t(void*, void*, uint8_t*)>(
        "WriteExpansionPlayerDataSaveToBuffer", "game.fn.WriteExpansionPlayerDataSaveToBuffer.original");
    return write_stash_section("expansion player data", owner, pageHeader,
                               [&] { return orig ? orig(a1, owner, pageHeader) : 0; });
}

/* 1221: the game passes the client, which the spec omits; commit and abort both receive it. */
static void FinishSaveBatch(void* client) {
    static constexpr const char* kName = "FinishSaveBatch";
    ThreadState& t = tls();
    bool failed = t.characterFailed || t.stashFailed;
    const uint32_t written = t.tabPagesWritten;
    t.characterFailed = t.stashFailed = false;
    t.tabPagesWritten = 0;
    const uint32_t known = known_tab_pages(client);
    if (!failed && !write_blocker() && written > 0 && written < known) {
        log_line(kError, "Shared stash save refused: only %u of the %u tab pages the stash holds would be "
                         "written. Check [d2rcore.stash] add_shared_tabs for this mod.", written, known);
        failed = true;
    }
    if (!failed && !write_blocker()) {
        if (auto commit = need_original<void(void*)>(kName, "game.fn.FinishSaveBatch.original")) {
            commit(client);
            if (written > 0) note_tab_pages(client, written);
        }
        return;
    }
    if (!g().save_batch_abort) {
        log_line(kError, "Save batch could not be cancelled: game.fn.save_batch_abort is not bound. "
                         "See the earlier save errors.");
        return;
    }
    g().save_batch_abort(client);
    log_line(kError, "Save batch cancelled. Existing files were not replaced. See the earlier "
                     "character or shared stash save error for the failed step.");
}

/* ---- TCP/IP save upload ------------------------------------------------ */

/* 1343 */
static uint64_t AppendSaveInputBytes(uint32_t clientId, const uint8_t* bytes, int64_t count,
                                     bool startNew) {
    static constexpr const char* kName = "AppendSaveInputBytes";
    auto orig = need_original<uint64_t(uint32_t, const uint8_t*, int64_t, bool)>(
        kName, "game.fn.AppendSaveInputBytes.original");
    if (!orig || count < 0 || (!bytes && count != 0)) return 0;
    const char* missing = unbound_stream_binding();
    if (!missing) missing = first_unbound({{"game.fn.find_client", OL_CR_BIND_FN}});
    if (missing) {
        // Once per binding: the game calls this for every chunk of an upload.
        if (first_report(kName, missing))
            log_line(kError, "Save upload rejected: %s is not bound, so the upload cannot be checked.", missing);
        return 0;
    }
    void* client = g().find_client(clientId);
    if (!client) return 0;
    std::vector<SaveStream> streams;
    if (!client_streams(client, &streams)) return 0;
    if (streams.empty() && !startNew) return 0;

    size_t index = startNew ? streams.size() : streams.size() - 1;
    SaveStream existing = startNew ? SaveStream{nullptr, 0} : streams[index];
    if (!existing.data && existing.size != 0) return 0;
    uint64_t total = static_cast<uint64_t>(existing.size) + static_cast<uint64_t>(count);
    if (total < kSmallUploadBytes) return orig(clientId, bytes, count, startNew);

    uint8_t head[8] = {};
    for (size_t i = 0; i < sizeof(head) && i < total; ++i)
        head[i] = i < existing.size ? existing.data[i] : bytes[i - existing.size];
    bool signed_ = rd32(head) == kSaveSignature;
    bool forward = index == 0
                       ? settings().extended && total <= kExtendedSizeCap && signed_ &&
                             rd32(head + 4) == kExtendedVersion
                       : !signed_;
    return forward ? orig(clientId, bytes, count, startNew) : 0;
}

/* ---- Stash limits ------------------------------------------------------ */

/* 1000 */
static void* IncrementAdvancedStashItemQuantity(void* owner, uint32_t itemId) {
    static constexpr const char* kName = "IncrementAdvancedStashItemQuantity";
    if (!owner || !ready(kName, {{"game.fn.unit_has_state", OL_CR_BIND_FN},
                                 {"game.fn.advanced_stash_item_by_id", OL_CR_BIND_FN},
                                 {"game.fn.ItemsRow", OL_CR_BIND_FN},
                                 {"game.const.state_advanced_stash", OL_CR_BIND_CONST},
                                 {"game.field.unit.data", OL_CR_BIND_FIELD},
                                 {"game.field.Unit.dataCtx", OL_CR_BIND_FIELD},
                                 {"game.field.unit.class_id", OL_CR_BIND_FIELD},
                                 {"game.field.item_data.advanced_stash_quantity", OL_CR_BIND_FIELD},
                                 {"game.field.ItemsRow.advancedStashStackable", OL_CR_BIND_FIELD}}))
        return nullptr;
    const Bindings& b = g();
    if (b.unit_has_state(owner, static_cast<int32_t>(b.c_state_adv_stash)) == 0) return nullptr;
    void* item = b.stash_item_by_id(owner, itemId);
    if (!item) {
        log_line(kError, "Advanced stash item %u was not found on its owner.", itemId);
        return nullptr;
    }
    void* data = fr<void*>(item, b.f_unit_data);
    if (!data) return nullptr;
    void* row = b.items_row(unit_data_ctx(item), fr<int32_t>(item, b.f_unit_class_id));
    if (!row || fr<uint8_t>(row, b.f_items_adv_stackable) == 0) return nullptr;
    uint32_t qty = fr<uint32_t>(data, b.f_item_stash_qty);
    if (qty >= settings().materialsLimit) return nullptr;
    fw<uint32_t>(data, b.f_item_stash_qty, qty + 1);
    return item;
}

/* 1125 */
static int32_t GetSharedStashGoldLimit() {
    if (!g().shared_tab_count) {
        log_unbound("GetSharedStashGoldLimit", "game.fn.shared_stash_tab_count");
        return 0;
    }
    // The game's total normal-tab count (3, or 5 in RotW, plus add_shared_tabs), not add_shared_tabs.
    uint32_t n = g().shared_tab_count();
    return n < kGoldTabLimit ? static_cast<int32_t>(n) * kGoldPerSharedTab : kGoldMax;
}

/* ---- Registration ------------------------------------------------------ */

void register_file_exports(ol_cr_export_table_t* t) {
    struct {
        uint32_t ordinal;
        const char* name;
        void (*fn)(void);
    } const table[] = {
        {1000, "IncrementAdvancedStashItemQuantity",
         reinterpret_cast<void (*)(void)>(&IncrementAdvancedStashItemQuantity)},
        {1058, "WritePlayerSaveWithEnvironmentCapture",
         reinterpret_cast<void (*)(void)>(&WritePlayerSaveWithEnvironmentCapture)},
        {1061, "WriteD2sFileWithEnvironment", reinterpret_cast<void (*)(void)>(&WriteD2sFileWithEnvironment)},
        {1062, "CloseD2sFileWithEnvironment", reinterpret_cast<void (*)(void)>(&CloseD2sFileWithEnvironment)},
        {1063, "ReadOfflineCharacterSummaryWithEnvironment",
         reinterpret_cast<void (*)(void)>(&ReadOfflineCharacterSummaryWithEnvironment)},
        {1125, "GetSharedStashGoldLimit", reinterpret_cast<void (*)(void)>(&GetSharedStashGoldLimit)},
        {1141, "FindFrontendLaunchCachedSaveFile",
         reinterpret_cast<void (*)(void)>(&FindFrontendLaunchCachedSaveFile)},
        {1142, "SetSavedGameDirectoryName", reinterpret_cast<void (*)(void)>(&SetSavedGameDirectoryName)},
#if defined(_MSC_VER)
        {1210, "ValidateSaveVersion", &ol_cr_saves_1210_entry},
#else
        {1210, "ValidateSaveVersion", reinterpret_cast<void (*)(void)>(&ol_cr_saves_version_code)},
#endif
        {1213, "WritePlayerSaveIntro", reinterpret_cast<void (*)(void)>(&WritePlayerSaveIntro)},
        {1214, "ReadSharedStashStreams", reinterpret_cast<void (*)(void)>(&ReadSharedStashStreams)},
        {1215, "ProcessSaveFile", reinterpret_cast<void (*)(void)>(&ProcessSaveFile)},
        {1216, "WriteAdvancedStashProxySaveToBuffer",
         reinterpret_cast<void (*)(void)>(&WriteAdvancedStashProxySaveToBuffer)},
        {1217, "WriteExpansionPlayerDataSaveToBuffer",
         reinterpret_cast<void (*)(void)>(&WriteExpansionPlayerDataSaveToBuffer)},
        {1219, "ReadSavePreviewBytes", reinterpret_cast<void (*)(void)>(&ReadSavePreviewBytes)},
        {1220, "WriteStashItemList", reinterpret_cast<void (*)(void)>(&WriteStashItemList)},
        {1221, "FinishSaveBatch", reinterpret_cast<void (*)(void)>(&FinishSaveBatch)},
        {1343, "AppendSaveInputBytes", reinterpret_cast<void (*)(void)>(&AppendSaveInputBytes)},
        {1360, "DeleteCharacterSaveFile", reinterpret_cast<void (*)(void)>(&DeleteCharacterSaveFile)},
    };
    for (const auto& e : table) ol_cr_export_table_register(t, e.ordinal, e.name, e.fn);
}

} // namespace ol::cr::saves
