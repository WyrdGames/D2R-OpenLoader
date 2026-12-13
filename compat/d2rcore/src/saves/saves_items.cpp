/*
 * saves_items.cpp -- Item records: the item-format probe, the widened item
 * fields, item stat lists and the page-6 item hand-off.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "saves_internal.hpp"

namespace ol::cr::saves {

static uint32_t bit_read(void* reader, uint32_t bits) {
    if (!g().bit_read) {
        fail_stream(reader);
        return 0;
    }
    return g().bit_read(reader, bits);
}

static int32_t fail_write(void* writer) {
    fail_stream(writer);
    mark_write_failed();
    return 0;
}

// The game's writer returns nothing, so a field that does not fit has to fail the save here.
static int32_t bit_write(void* writer, uint32_t value, uint32_t bits) {
    if (!g().bit_write) return fail_write(writer);
    g().bit_write(writer, value, bits);
    return stream_failed(writer) ? fail_write(writer) : 1;
}

static void put_stream(void* writer, uint32_t value, uint32_t bits) {
    bit_write(writer, value, bits);
}

/* ---- Item-format probe (1211, 1212) ----------------------------------- */

static bool probe_item(const uint8_t* data, int64_t size, int32_t fromSave,
                       uint32_t version, bool* wide) {
    int64_t off = (fromSave != 0 && version < kWideItemMinVersion) ? 2 : 0;
    *wide = false;
    if (!data || size < off + 4) return false;
    uint32_t flags = rd32(data + off);
    if (!(flags & kItemFormatBit)) return true;
    *wide = true;
    // Mirror SerializeItem: standalone save-format items follow settings().extended outside a save read.
    bool allowWide = fromSave == 0 || (tl_read_context ? tl_read_context->wide : settings().extended);
    return version >= kWideItemMinVersion && size > off + 4 &&
           data[off + 4] == kItemFormatByte && allowWide;
}

/* 1211 */
static uint32_t DecodeItem(void* ctx, const uint8_t* data, int64_t size, int32_t fromSave,
                           int32_t* outValue, uint32_t version, int32_t* outError) {
    auto orig = original<uint32_t(void*, const uint8_t*, int64_t, int32_t, int32_t*, uint32_t,
                                  int32_t*)>("game.fn.DecodeItem.original");
    bool wide = false;
    if (!orig || !probe_item(data, size, fromSave, version, &wide)) {
        tl_item_read.failed = true;
        if (outError) *outError = 1;
        if (outValue) *outValue = 0;
        return 0;
    }
    ItemReadState saved = tl_item_read;
    tl_item_read = ItemReadState{wide, false, 0};
    uint32_t r = orig(ctx, data, size, fromSave, outValue, version, outError);
    if (wide && (static_cast<int32_t>(r) <= 0 || (outError && *outError))) mark_read_failed();
    if (tl_item_read.failed) {
        r = 0;
        if (outError) *outError = 1;
    }
    tl_item_read = saved;
    return r;
}

/* 1212 */
static int32_t ReadItemHeader(void* ctx, const uint8_t* data, int64_t size, int32_t fromSave,
                              void* a5, uint32_t version) {
    auto orig = original<int32_t(void*, const uint8_t*, int64_t, int32_t, void*, uint32_t)>(
        "game.fn.ReadItemHeader.original");
    bool wide = false;
    if (!orig || !probe_item(data, size, fromSave, version, &wide)) {
        mark_item_failed();
        return 0;
    }
    ItemReadState saved = tl_item_read;
    tl_item_read = ItemReadState{wide, false, 0};
    int32_t r = orig(ctx, data, size, fromSave, a5, version);
    if (wide && r <= 0) mark_read_failed();
    if (tl_item_read.failed) {
        r = 0;
        mark_read_failed();
    }
    tl_item_read = saved;
    return r;
}

/* ---- Widened item fields: reads --------------------------------------- */

/* 1207 */
static uint32_t ReadItemFormatFlags(void* reader, uint32_t bits) {
    uint32_t v = bit_read(reader, bits);
    if (v & kItemFormatBit) {
        uint32_t marker = bit_read(reader, 8);
        if (marker != kItemFormatByte || stream_failed(reader)) mark_item_failed();
    }
    v &= ~kItemFormatBit;
    tl_item_read.flags = v;
    return v;
}

/* 1209 */
static uint32_t ReadItemFormatIdentity(void* reader, uint32_t bits) {
    bool wide = tl_item_read.wide;
    uint32_t width = wide ? 16u : bits;
    uint32_t v = bit_read(reader, width);
    uint32_t none = width >= 32 ? 0xFFFFFFFFu : ((1u << width) - 1);
    if (wide && ((v >= 0x8000u && v != 0xFFFFu) || stream_failed(reader))) mark_item_failed();
    return v == none ? 0xFFFFFFFFu : v;
}

/* 1237 */
static uint32_t ReadItemFormatMagicAffix(void* reader, uint32_t bits) {
    bool wide = tl_item_read.wide;
    uint32_t v = bit_read(reader, wide ? 16u : bits);
    bool clean = !stream_failed(reader);
    if (v <= 0x8000u && clean) return v;
    bool runeword = (tl_item_read.flags & static_cast<uint32_t>(g().c_item_runeword)) != 0;
    if (wide && clean && runeword) return 0;
    fail_stream(reader);
    mark_item_failed();
    return 0;
}

/* 1238 */
static uint32_t ReadItemFormatRareName(void* reader, uint32_t bits) {
    uint32_t v = bit_read(reader, tl_item_read.wide ? 17u : bits);
    if (v > 0x10000u || stream_failed(reader)) {
        fail_stream(reader);
        mark_item_failed();
        return 0;
    }
    return v;
}

/* ---- Widened item fields: writes -------------------------------------- */

/* 1222 */
static int32_t WriteItemFormatFlags(void* writer, uint32_t flags, uint32_t bits) {
    bool wide = write_wide();
    int32_t r = bit_write(writer, (flags & ~kItemFormatBit) | (wide ? kItemFormatBit : 0u), bits);
    if (wide) bit_write(writer, kItemFormatByte, 8);
    return r;
}

/* 1225 */
static void WriteItemFormatStatEnd(void* writer) {
    if (write_wide()) bit_write(writer, kWideStatEnd, kWideStatIdBits);
    else bit_write(writer, kRetailStatEnd, kRetailStatIdBits);
}

/* 1235 */
static int32_t WriteItemFormatMagicAffix(void* writer, uint32_t value, uint32_t bits) {
    if (bits == 1) return value < 2 ? bit_write(writer, value, 1) : fail_write(writer);
    if (write_wide()) {
        if (value <= 0x8000u) return bit_write(writer, value, 16);
        return is_runeword_item(tls().writeItem) ? bit_write(writer, 0, 16) : fail_write(writer);
    }
    return value <= 0x7FFu ? bit_write(writer, value, bits) : fail_write(writer);
}

/* 1208: rcx is the item; writer arrives in slot 6 and MSVC returns with r14 == writer via saves_1208.asm. */
extern "C" void ol_cr_saves_write_set_unique_id(void* item, void* writer) {
    if (write_refused()) return;
    bool wide = write_wide();
    uint32_t bits = wide ? kWideSetUniqueBits : kRetailSetUniqueBits;
    uint32_t max = wide ? kWideSetUniqueMax : kRetailSetUniqueMax;
    void* data = item_data(item);
    if (!data) {
        fail_write(writer);
        return;
    }
    int32_t id = fr<int32_t>(data, g().f_item_file_index);
    if (id < 0) {
        bit_write(writer, (1u << bits) - 1, bits);
        return;
    }
    if (static_cast<uint32_t>(id) > max) {
        fail_write(writer);
        return;
    }
    bit_write(writer, static_cast<uint32_t>(id), bits);
}

#if defined(_MSC_VER)
extern "C" void ol_cr_saves_1208_entry(void);
#else
static void WriteItemFormatSetUniqueId(void* item, void*, void*, void*, void*, void* writer) {
    ol_cr_saves_write_set_unique_id(item, writer);
}
#endif

/* 1236 */
static int32_t WriteItemFormatRareName(void* writer, uint32_t value, uint32_t bits) {
    bool wide = write_wide();
    uint32_t max = wide ? 0x10000u : 0xFFu;
    if (value > max) return fail_write(writer);
    return bit_write(writer, value, wide ? 17u : bits);
}

/* 1059 */
static int32_t WriteItemSaveStatId(void* writer, uint32_t statId, uint32_t bits) {
    capture_item_stat_id(statId);
    return bit_write(writer, statId, bits);
}

/* 1060 */
static int32_t WritePlayerSaveStatId(void* writer, uint32_t statId, uint32_t bits) {
    capture_player_stat_id(statId);
    return bit_write(writer, statId, bits);
}

/* 1224 */
static void WriteItemFormatStatList(void* item, void* writer, void* statList) {
    if (!item) {
        fail_write(writer);
        return;
    }
    uint8_t dc = unit_data_ctx(item);
    StatSink sink{&dc, &stat_columns, &capture_item_stat_id};
    bool ok = encode_item_stats(base_stats(statList), sink, write_wide(), &put_stream, writer);
    if (!ok || stream_failed(writer)) fail_write(writer);
}

/* 1218: the game passes seven arguments, three of them on the stack; all are forwarded. */
static int32_t SerializeItem(void* item, void* buffer, int64_t capacity, int32_t forSave, intptr_t a5,
                             intptr_t a6, void* a7) {
    auto orig = original<int32_t(void*, void*, int64_t, int32_t, intptr_t, intptr_t, void*)>(
        "game.fn.SerializeItem.original");
    SaveCtx* outer = tls().write;
    if (write_blocker()) {
        if (forSave != 0) write_refused();
        return 0;
    }
    // Packet items are always wide; a save item never goes wider than the save being written.
    bool wide = forSave == 0 || (outer ? outer->wide : settings().extended);
    CtxScope scope(tls().write, wide, forSave != 0);
    void* savedItem = tls().writeItem;
    tls().writeItem = item;
    int32_t r = orig ? orig(item, buffer, capacity, forSave, a5, a6, a7) : 0;
    tls().writeItem = savedItem;
    if (r <= 0 && outer) outer->failed = true;
    if (scope.ctx().failed) r = 0;
    return r;
}

/* ---- Item lists and page-6 items (1043, 1044) ------------------------- */

namespace {

class PageLoadScope {
public:
    PageLoadScope(void* game, void* player)
        : prevToken_(tls().pageScope), prevOpen_(tls().pageScopeOpen) {
        token_ = g().page_load_begin ? g().page_load_begin(game, player) : nullptr;
        tls().pageScope = token_;
        tls().pageScopeOpen = true;
    }
    ~PageLoadScope() {
        tls().pageScope = prevToken_;
        tls().pageScopeOpen = prevOpen_;
    }
    PageLoadScope(const PageLoadScope&) = delete;
    PageLoadScope& operator=(const PageLoadScope&) = delete;

    int32_t finish(int32_t result) {
        if (token_ && g().page_load_end && !g().page_load_end(token_, result == 0) && result == 0) {
            log_line(kError, "Character item-list load failed because its custom player inventory "
                             "could not be restored safely.");
            return 1;
        }
        return result;
    }

private:
    void* prevToken_;
    bool prevOpen_;
    void* token_ = nullptr;
};

} // namespace

/* 1043 */
static int32_t ReadItemsByVersion(void* game, void* player, void* a3, uint32_t version,
                                  uint32_t a5, uint32_t a6, uint32_t* outCount) {
    if (!version_accepted(version, settings().extended)) {
        if (outCount) *outCount = 0;
        return 1;
    }
    auto orig = original<int32_t(void*, void*, void*, uint32_t, uint32_t, uint32_t, uint32_t*)>(
        "game.fn.ReadItemsByVersion.original");
    bool wide = version == kExtendedVersion;
    if (version == kRetailVersion && tl_read_context) wide = tl_read_context->wide;
    CtxScope scope(tl_read_context, wide);
    PageLoadScope pages(game, player);
    int32_t r = orig ? orig(game, player, a3, wide ? kRetailVersion : version, a5, a6, outCount) : 1;
    if (scope.ctx().failed) r = 1;
    return pages.finish(r);
}

/* 1044 */
static int32_t PlaceDecodedSaveItem(void* game, void* player, void** item, void** parentSlot) {
    const Bindings& b = g();
    void* it = item ? *item : nullptr;
    bool custom = false;
    if (it && fr<int32_t>(it, b.f_unit_kind) == static_cast<int32_t>(b.c_unit_item)) {
        void* data = fr<void*>(it, b.f_unit_data);
        custom = data && fr<uint8_t>(data, b.f_item_page) == static_cast<uint8_t>(b.c_page_custom) &&
                 (!parentSlot || !*parentSlot);
    }
    if (!custom) {
        auto orig = original<int32_t(void*, void*, void**, void**)>(
            "game.fn.PlaceDecodedSaveItem.original");
        return orig ? orig(game, player, item, parentSlot) : kResultItemRejected;
    }
    if (!tls().pageScopeOpen) {
        log_line(kError, "Custom page-6 item reached the save placement adapter outside a guarded "
                         "player item-list load.");
        return kResultItemRejected;
    }
    if (!tls().pageScope || !b.page_place) {
        log_line(kError, "Character contains a custom page-6 item, but no custom player inventory "
                         "provider is configured.");
        return kResultItemRejected;
    }
    return b.page_place(tls().pageScope, game, player, item, parentSlot) == 1 ? 0 : kResultItemRejected;
}

/* ---- Registration ------------------------------------------------------ */

void register_item_exports(ol_cr_export_table_t* t) {
    struct {
        uint32_t ordinal;
        const char* name;
        void (*fn)(void);
    } const table[] = {
        {1043, "ReadItemsByVersion", reinterpret_cast<void (*)(void)>(&ReadItemsByVersion)},
        {1044, "PlaceDecodedSaveItem", reinterpret_cast<void (*)(void)>(&PlaceDecodedSaveItem)},
        {1059, "WriteItemSaveStatId", reinterpret_cast<void (*)(void)>(&WriteItemSaveStatId)},
        {1060, "WritePlayerSaveStatId", reinterpret_cast<void (*)(void)>(&WritePlayerSaveStatId)},
        {1207, "ReadItemFormatFlags", reinterpret_cast<void (*)(void)>(&ReadItemFormatFlags)},
#if defined(_MSC_VER)
        {1208, "WriteItemFormatSetUniqueId", &ol_cr_saves_1208_entry},
#else
        {1208, "WriteItemFormatSetUniqueId", reinterpret_cast<void (*)(void)>(&WriteItemFormatSetUniqueId)},
#endif
        {1209, "ReadItemFormatIdentity", reinterpret_cast<void (*)(void)>(&ReadItemFormatIdentity)},
        {1211, "DecodeItem", reinterpret_cast<void (*)(void)>(&DecodeItem)},
        {1212, "ReadItemHeader", reinterpret_cast<void (*)(void)>(&ReadItemHeader)},
        {1218, "SerializeItem", reinterpret_cast<void (*)(void)>(&SerializeItem)},
        {1222, "WriteItemFormatFlags", reinterpret_cast<void (*)(void)>(&WriteItemFormatFlags)},
        {1224, "WriteItemFormatStatList", reinterpret_cast<void (*)(void)>(&WriteItemFormatStatList)},
        {1225, "WriteItemFormatStatEnd", reinterpret_cast<void (*)(void)>(&WriteItemFormatStatEnd)},
        {1235, "WriteItemFormatMagicAffix", reinterpret_cast<void (*)(void)>(&WriteItemFormatMagicAffix)},
        {1236, "WriteItemFormatRareName", reinterpret_cast<void (*)(void)>(&WriteItemFormatRareName)},
        {1237, "ReadItemFormatMagicAffix", reinterpret_cast<void (*)(void)>(&ReadItemFormatMagicAffix)},
        {1238, "ReadItemFormatRareName", reinterpret_cast<void (*)(void)>(&ReadItemFormatRareName)},
    };
    for (const auto& e : table) ol_cr_export_table_register(t, e.ordinal, e.name, e.fn);
}

} // namespace ol::cr::saves
