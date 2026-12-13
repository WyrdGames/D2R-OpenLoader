/*
 * saves_internal.hpp -- Internal declarations for the saves group (42 exports).
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OPENLOADER_COMPAT_D2RCORE_SAVES_INTERNAL_HPP
#define OPENLOADER_COMPAT_D2RCORE_SAVES_INTERNAL_HPP

#include "openloader/compat/d2rcore_item_read.hpp"
#include "openloader/compat/d2rcore_seam.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ol::cr::saves {

/* ---- File-format facts (docs/specs/d2rcore-compat/saves.md §1) ------ */

inline constexpr uint32_t kSaveSignature = 0xAA55AA55u;
inline constexpr uint32_t kRetailVersion = 0x69u;
inline constexpr uint32_t kOldestVersion = 0x47u;
inline constexpr uint32_t kExtendedVersion = 0x44520005u;
inline constexpr uint32_t kRetailSizeCap = 0xFFFFu;
inline constexpr uint32_t kExtendedSizeCap = 0x100000u;
inline constexpr uint32_t kItemFormatBit = 0x00080000u;
inline constexpr uint8_t kItemFormatByte = 5;
inline constexpr uint32_t kWideItemMinVersion = 0x61u;
inline constexpr uint32_t kRetailStatEnd = 0x1FFu;
inline constexpr uint32_t kRetailStatIdBits = 9;
inline constexpr uint32_t kWideStatEnd = 0xFFFFu;
inline constexpr uint32_t kWideStatIdBits = 16;
inline constexpr uint32_t kStatIdCaptureLimit = 32768;
inline constexpr uint32_t kRetailSetUniqueBits = 12;
inline constexpr uint32_t kRetailSetUniqueMax = 0xFFEu;
inline constexpr uint32_t kWideSetUniqueBits = 16;
inline constexpr uint32_t kWideSetUniqueMax = 0x7FFFu;
inline constexpr uint32_t kD2sHeaderBytes = 0x193;
inline constexpr size_t kD2sLevelOffset = 0x1B;
inline constexpr size_t kD2sNameOffset = 0x12B;
inline constexpr size_t kD2sNameMax = 61;
inline constexpr uint32_t kStashPageHeaderBytes = 0x40;
inline constexpr int32_t kStashPageMaxBytes = 0xFFFF;
inline constexpr uint8_t kStashKindMax = 2;
inline constexpr size_t kStashKindOffset = 0x14;
inline constexpr uint32_t kStashHeaderFormatMax = 2;
inline constexpr uint32_t kStashGoldMax = 0x7FFFFFFFu;
inline constexpr int kResultBadSave = 9;
inline constexpr int kResultItemRejected = 12;
inline constexpr int kResultStatsFailed = 18;
inline constexpr int kResultStashFailed = 27;

/* ---- Pure format helpers (saves_format.cpp) -------------------------- */

inline uint32_t rd32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
inline uint16_t rd16(const uint8_t* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}
inline void wr32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
inline void wr16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }

bool version_accepted(uint32_t version, bool extendedEnabled);
uint32_t size_cap(uint32_t version);
bool stash_stream_valid(const uint8_t* data, uint32_t len, bool extendedEnabled);
uint32_t d2s_checksum(const uint8_t* data, size_t len);
bool d2s_header_well_formed(const uint8_t* data, size_t len);
std::string d2s_name(const uint8_t* data, size_t len);
bool ends_with_d2s(const char* s);

/* LSB-first bit packer over a byte span, as the save formats use. */
class BitSpan {
public:
    BitSpan(uint8_t* data, size_t bytes) : data_(data), bits_(bytes * 8) {}
    BitSpan(const uint8_t* data, size_t bytes)
        : data_(const_cast<uint8_t*>(data)), bits_(bytes * 8) {}
    void put(uint32_t value, uint32_t width);
    uint32_t get(uint32_t width);
    bool failed() const { return failed_; }
    size_t bytes_used() const { return (pos_ + 7) / 8; }

private:
    uint8_t* data_;
    size_t bits_;
    size_t pos_ = 0;
    bool failed_ = false;
};

/* ItemStatCost columns the save formats use, at the widths the game stores them. */
struct StatColumns {
    bool present = false;
    uint8_t saveBits = 0;
    int32_t saveAdd = 0;
    int32_t saveParamBits = 0;
    uint8_t valShift = 0;
    uint8_t csvBits = 0;
    uint8_t csvParam = 0;
    bool csvSigned = false;
};

struct BaseStat {
    uint32_t stat;
    uint32_t layer;
    int32_t value;
};

using StatColumnsFn = StatColumns (*)(void* ctx, uint32_t stat);

struct StatSink {
    void* ctx;
    StatColumnsFn columns;
    void (*record_id)(uint32_t stat);
};

/* Character-stat ("gf") section body: §5.3 of the public spec. */
bool encode_unit_stats(const std::vector<BaseStat>& stats, const StatSink& sink,
                       bool wide, bool rawValues,
                       void (*put)(void* w, uint32_t v, uint32_t bits), void* writer);
bool decode_unit_stats(const uint8_t* data, size_t len, const StatSink& sink,
                       bool wide, bool rawValues, std::vector<BaseStat>* out,
                       size_t* consumed);

/* Item stat list body: §4.6 of the public spec. */
bool encode_item_stats(const std::vector<BaseStat>& stats, const StatSink& sink,
                       bool wide,
                       void (*put)(void* w, uint32_t v, uint32_t bits), void* writer);

/* Chronicle discovery block: §6 of the public spec. */
inline constexpr uint32_t kChronicleMagic = 0xC0EAEDC0u;
inline constexpr uint16_t kChronicleVersion = 1;
inline constexpr uint32_t kChronicleHeaderBytes = 20;
inline constexpr uint32_t kChronicleRecordBytes = 10;
inline constexpr uint16_t kChronicleZeroTag = 27229;

enum ChronicleCategory : uint8_t { kChronicleSets = 0, kChronicleUniques = 1, kChronicleRunewords = 2 };

struct Discovery {
    uint8_t category;
    uint32_t id;
    uint16_t tag;
    uint32_t value;
};

struct ChronicleLimits {
    int64_t setRows = -1;
    int64_t uniqueRows = -1;
    int32_t (*runewordValid)(uint32_t id) = nullptr;
};

struct ChronicleWriteStats {
    size_t written = 0;
    bool truncated = false;
    bool skipped = false;
};

ChronicleWriteStats write_chronicle(const std::vector<Discovery> lists[3],
                                    const ChronicleLimits& limits,
                                    uint8_t* out, size_t room);
bool read_chronicle(const uint8_t* data, size_t len, const ChronicleLimits& limits,
                    std::vector<Discovery>* out, size_t* consumed);

/* ---- Per-thread save state (public spec §2) -------------------------- */

struct StatIdCapture {
    std::vector<bool> item = std::vector<bool>(kStatIdCaptureLimit);
    std::vector<bool> player = std::vector<bool>(kStatIdCaptureLimit);
};

struct ThreadState {
    SaveCtx* write = nullptr;
    void* writeItem = nullptr;
    bool characterFailed = false;  // set by 1058; the next 1058 or 1221 clears it
    bool stashFailed = false;      // set by 1216, 1217 and 1104; only 1221 clears it
    uint32_t tabPagesWritten = 0;  // successful 1216 calls; only 1221 clears it
    StatIdCapture* capture = nullptr;
    void* pageScope = nullptr;
    bool pageScopeOpen = false;
};

ThreadState& tls();

/* Opens a nested context and restores the outer one on exit; OR-s failed outward when asked. */
class CtxScope {
public:
    CtxScope(SaveCtx*& slot, bool wide, bool propagate = true)
        : slot_(slot), prev_(slot), propagate_(propagate) {
        ctx_.wide = wide;
        slot_ = &ctx_;
    }
    ~CtxScope() {
        slot_ = prev_;
        if (prev_ && propagate_ && ctx_.failed) prev_->failed = true;
    }
    CtxScope(const CtxScope&) = delete;
    CtxScope& operator=(const CtxScope&) = delete;
    SaveCtx& ctx() { return ctx_; }
    SaveCtx* outer() { return prev_; }

private:
    SaveCtx*& slot_;
    SaveCtx* prev_;
    bool propagate_;
    SaveCtx ctx_{};
};

bool write_wide();
void mark_write_failed();
bool read_wide();
void mark_read_failed();

/* ---- Settings, read once at registration ----------------------------- */

struct Settings {
    bool extended = false;                // [d2rcore.save_format] mode = "extended"
    const char* writeBlocker = nullptr;   // first missing write binding: every save is refused
    const char* chronicleBlocker = nullptr;  // first missing 1104 binding: the save batch is cancelled
    uint32_t materialsLimit = 99;
};

Settings& settings();

/* The bindings every save write needs, ended by a null name. */
extern const ol_cr_required_binding_t kWriteBindings[];

/* Why saving is blocked (the missing binding), or null. */
const char* write_blocker();

/* True when saving is blocked; also fails the current write and the batch. */
bool write_refused();

/* Tab pages (kind 0 and 1) the client's stash held when it last loaded or was committed. */
void note_tab_pages(const void* client, uint32_t pages);
uint32_t known_tab_pages(const void* client);

struct PendingD2sWrite {
    std::string path;
    bool succeeded = false;
    bool failed = false;
};
void note_d2s_write(const void* holder, const std::string& path, bool ok);
bool take_d2s_write(const void* holder, PendingD2sWrite* out);

class ScopedInflightSaveWrite {
public:
    ScopedInflightSaveWrite();
    ~ScopedInflightSaveWrite();
    ScopedInflightSaveWrite(const ScopedInflightSaveWrite&) = delete;
    ScopedInflightSaveWrite& operator=(const ScopedInflightSaveWrite&) = delete;
};

/* ---- Game and host bindings (resolved at registration) --------------- */

struct Bindings {
    const ol_cr_bindings_t* raw = nullptr;

    uint32_t (*bit_read)(void*, uint32_t) = nullptr;
    void (*bit_write)(void*, uint32_t, uint32_t) = nullptr;  // the game writer returns nothing
    intptr_t f_stream_error = 0;

    intptr_t f_unit_kind = 0, f_unit_id = 0, f_unit_class_id = 0, f_unit_data = 0, f_unit_statlist = 0, f_unit_dc = 0;
    intptr_t f_item_flags = 0, f_item_page = 0, f_item_file_index = 0, f_item_stash_qty = 0;
    intptr_t f_player_name = 0;
    intptr_t c_unit_player = 0, c_unit_item = 0, c_item_runeword = 0, c_page_custom = 0;
    intptr_t c_stat_level = 0, c_state_adv_stash = 0;

    void* (*isc_row)(uint8_t, uint32_t) = nullptr;
    intptr_t f_isc_saveBits = 0, f_isc_saveAdd = 0, f_isc_saveParamBits = 0, f_isc_valShift = 0;
    intptr_t f_isc_csvBits = 0, f_isc_csvParam = 0, f_isc_flags = 0;
    intptr_t c_isc_csv_signed = 0;

    int32_t (*unit_has_state)(void*, int32_t) = nullptr;
    void* (*unit_room)(void*) = nullptr;
    void (*room_remove_unit)(void*, int32_t, uint32_t) = nullptr;
    void (*free_unit)(void*, void*) = nullptr;
    void* (*find_client)(uint32_t) = nullptr;
    void (*reset_client_saves)(void*, void*) = nullptr;  // (client, unit); null unit clears
    intptr_t f_client_pages = 0, f_client_page_count = 0, f_page_data = 0, f_page_size = 0;
    intptr_t c_page_stride = 0;

    void* (*data_tables)(uint8_t) = nullptr;
    intptr_t c_chronicle_edition = 0, f_tables_set_count = 0, f_tables_unique_count = 0;
    int32_t (*runeword_valid)(uint32_t) = nullptr;
    intptr_t f_cs_sets = 0, f_cs_uniques = 0, f_cs_runewords = 0;
    intptr_t f_ct_buckets = 0, f_ct_bucket_count = 0;
    intptr_t f_cn_next = 0, f_cn_category = 0, f_cn_id = 0, f_cn_tag = 0, f_cn_value = 0;
    intptr_t f_cl_entries = 0, f_cl_count = 0, f_cl_capacity = 0, f_cl_valid = 0;
    ol_cr_mem_alloc_fn mem_alloc = nullptr;

    intptr_t f_summary_level = 0;
    intptr_t f_cache_entries = 0, f_cache_count = 0, f_cache_entry_path = 0;

    void* (*stash_item_by_id)(void*, uint32_t) = nullptr;
    void* (*items_row)(uint8_t, int32_t) = nullptr;
    intptr_t f_items_adv_stackable = 0;
    uint32_t (*shared_tab_count)() = nullptr;
    void (*save_batch_abort)(void*) = nullptr;  // (client)

    int32_t (*base_stat)(void*, uint32_t, uint32_t) = nullptr;
    bool (*set_base_stat)(void*, uint32_t, int32_t, uint32_t) = nullptr;
    int32_t (*copy_base_stats)(void*, void*, int32_t) = nullptr;

    void* (*page_load_begin)(void*, void*) = nullptr;
    int32_t (*page_place)(void*, void*, void*, void**, void**) = nullptr;
    bool (*page_load_end)(void*, bool) = nullptr;

    void (*log_info)(const char*) = nullptr;
    void (*log_warn)(const char*) = nullptr;
    void (*log_error)(const char*) = nullptr;
    bool (*devlog)(const char*) = nullptr;
    const char* (*mod_name)() = nullptr;
    bool (*china_region)() = nullptr;
    int32_t (*add_shared_tabs)() = nullptr;
    bool (*handle_path)(void*, char*, size_t) = nullptr;
    const char* (*active_save_directory)() = nullptr;
};

Bindings& g();
void resolve_bindings(const ol_cr_bindings_t* b, const ol_cr_export_table_t* exports);

template <typename Fn>
Fn* original(const char* name) {
    return reinterpret_cast<Fn*>(ol_cr_bindings_get_fn(g().raw, name));
}

template <typename T>
T fr(const void* obj, intptr_t off) {
    T v{};
    std::memcpy(&v, static_cast<const char*>(obj) + off, sizeof(T));
    return v;
}
template <typename T>
void fw(void* obj, intptr_t off, T v) {
    std::memcpy(static_cast<char*>(obj) + off, &v, sizeof(T));
}

/* ---- Shared game helpers (saves_state.cpp) --------------------------- */

void log_line(int level, const char* fmt, ...);
enum { kInfo = 0, kWarn = 1, kError = 2 };

bool stream_failed(void* stream);
void fail_stream(void* stream);
void stream_put(void* stream, uint32_t value, uint32_t bits);
void* item_data(void* unit);
bool is_runeword_item(void* unit);
std::string unit_name(void* unit);
std::string mod_name();
uint8_t unit_data_ctx(void* unit);
StatColumns stat_columns(void* dcPtr, uint32_t stat);
std::vector<BaseStat> base_stats(void* statList);
void capture_item_stat_id(uint32_t stat);
void capture_player_stat_id(uint32_t stat);

/* Client save-upload streams; index 0 is the character. */
struct SaveStream {
    const uint8_t* data;
    uint32_t size;
};
bool client_streams(void* client, std::vector<SaveStream>* out);

/* ---- Version gate (1210) ----------------------------------------------- */

// The reader's code for a file version: 0 or 1 accepted, negative refused.
extern "C" int32_t ol_cr_saves_version_code(uint32_t version);
#if defined(_MSC_VER)
extern "C" void ol_cr_saves_1210_entry(void);
#endif

/* ---- Export entry points ---------------------------------------------- */

void register_item_exports(ol_cr_export_table_t* exports);
void register_file_exports(ol_cr_export_table_t* exports);
void register_stat_exports(ol_cr_export_table_t* exports);

void ol_cr_register_saves(ol_cr_export_table_t* exports,
                          const ol_cr_bindings_t* bindings);

} // namespace ol::cr::saves

#endif
