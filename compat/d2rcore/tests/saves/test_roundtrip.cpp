/*
 * test_roundtrip.cpp -- An extended character and a 9-page shared stash load and save byte for byte.
 *
 * The fixtures are built here from docs/specs/d2rcore-compat/saves.md §1; the settings, saves and
 * wide-stats code is the real one. The game around it, its layouts and its constants are synthetic.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#include "cr_harness.hpp"
#include "openloader/compat/settings_host.hpp"
#include "saves_internal.hpp"
#include "widestats_types.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

extern "C" void ol_cr_register_widestats(ol_cr_export_table_t* exports, const ol_cr_bindings_t* bindings);
#if defined(_MSC_VER)
extern "C" uintptr_t ol_cr_saves_call_1208(void (*entry)(void), void* item, void* writer,
                                           uintptr_t seedR14);
#endif

namespace {

using openloader::compat::ModSettingsSource;
using openloader::compat::SettingsHost;
using openloader::compat::SettingsHostSources;
using openloader::core::ConfigDocument;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kRetail = 0x69;
constexpr uint32_t kExtended = 0x44520005;
constexpr uint32_t kSignature = 0xAA55AA55;
constexpr size_t kHeaderBytes = 403;
constexpr size_t kPageHeaderBytes = 64;
constexpr int32_t kPlayerType = 0, kItemType = 4;
constexpr uint32_t kRuneword = 0x04000000;
constexpr uint32_t kIscSigned = 1u << 12;
constexpr uint32_t kStatLevel = 12;
constexpr int32_t kVanillaTabs = 5;
constexpr int32_t kAddedTabs = 2;

enum Quality : uint32_t { kNormal = 2, kMagic = 4, kSet = 5, kRare = 6, kUnique = 7 };

/* ---- Stat table -------------------------------------------------------- */

struct Isc {
    uint32_t flags = 0;
    int32_t saveAdd = 0;
    int32_t saveParamBits = 0;
    uint8_t saveBits = 0;
    uint8_t valShift = 0;
    uint8_t csvBits = 0;
    uint8_t csvParam = 0;
    int32_t none = 0;  // hasOpSource, hasOpInputs, queueChanged, damage related
};

Isc item_stat(uint8_t saveBits, int32_t saveAdd = 0, int32_t paramBits = 0, uint8_t shift = 0) {
    Isc r;
    r.saveBits = saveBits;
    r.saveAdd = saveAdd;
    r.saveParamBits = paramBits;
    r.valShift = shift;
    return r;
}

Isc unit_stat(uint8_t csvBits, uint8_t csvParam = 0, bool isSigned = false) {
    Isc r;
    r.csvBits = csvBits;
    r.csvParam = csvParam;
    r.flags = isSigned ? kIscSigned : 0;
    return r;
}

std::map<uint32_t, Isc>& stat_table() {
    static std::map<uint32_t, Isc> t = {
        {0, [] { Isc r = item_stat(12, 32); r.csvBits = 10; return r; }()},
        {7, [] { Isc r = item_stat(9, 32, 0, 8); r.csvBits = 21; return r; }()},
        {kStatLevel, unit_stat(8)},
        {13, unit_stat(32)},
        {48, item_stat(8)},
        {49, item_stat(10)},
        {97, item_stat(6, 0, 9)},
        {359, unit_stat(25, 16)},
        {520, unit_stat(32, 0, true)},
        {600, item_stat(17, 100)},
        {601, item_stat(8, 0, 16)},
    };
    return t;
}

struct Stat {
    uint32_t id;
    uint32_t layer;
    int32_t value;
};

/* ---- What the saves hold ------------------------------------------------ */

struct ItemSpec {
    Quality quality = kNormal;
    uint8_t page = 0;
    uint32_t flags = 0x10;
    int32_t autoAffix = -1;
    uint32_t prefix = 0, suffix = 0;
    int32_t fileIndex = 0;
    uint32_t names[2] = {0, 0};
    int32_t slots[6] = {-1, -1, -1, -1, -1, -1};
    std::vector<Stat> stats;  // sorted by (id, layer), as the stat arrays keep them
};

struct TabSpec {
    uint8_t kind = 0;
    uint32_t gold = 0;
    std::vector<ItemSpec> items;
};

struct Found {
    uint32_t id;
    uint16_t tag;
    uint32_t value;
};

struct SaveSpec {
    std::string name = "Fixture";
    std::vector<Stat> stats;
    std::vector<ItemSpec> items;
    std::vector<TabSpec> tabs;
    std::vector<Found> chronicle[3];
};

std::vector<ItemSpec> showcase_items() {
    ItemSpec magic;
    magic.quality = kMagic;
    magic.autoAffix = 2500;
    magic.prefix = 3000;
    magic.suffix = 0x8000;
    magic.stats = {{0, 0, 15}, {48, 0, 5}, {49, 0, 700}, {97, 54, 3}, {600, 0, 70000}, {601, 70000, 9}};

    ItemSpec unique;
    unique.quality = kUnique;
    unique.fileIndex = 0x7FFF;
    unique.stats = {{7, 0, 40 << 8}, {600, 0, 1}};

    ItemSpec set;
    set.quality = kSet;
    set.fileIndex = 4096;

    ItemSpec rare;
    rare.quality = kRare;
    rare.names[0] = 300;
    rare.names[1] = 0x10000;
    rare.slots[0] = 2048;
    rare.slots[3] = 4000;
    rare.slots[5] = 1;
    rare.stats = {{0, 0, -20}};

    ItemSpec runeword;
    runeword.flags = kRuneword | 0x10;
    runeword.stats = {{600, 0, 12}};

    return {magic, unique, set, rare, runeword};
}

// Enough items that the character passes the retail 64 KiB cap, as large mod characters do.
SaveSpec make_spec() {
    SaveSpec s;
    s.stats = {{0, 0, 450}, {7, 0, 90000}, {kStatLevel, 0, 150}, {13, 0, 2000000000},
               {359, 100000, 12345}, {520, 0, -7}};
    s.items = showcase_items();
    for (uint32_t i = 0; i < 4000; ++i) {
        ItemSpec filler;
        filler.stats = {{600, 0, static_cast<int32_t>(i + 1)}, {601, 70000 + i, 3}};
        s.items.push_back(filler);
    }
    const std::vector<ItemSpec> show = showcase_items();
    for (int32_t i = 0; i < kVanillaTabs; ++i) {
        TabSpec tab;
        tab.gold = static_cast<uint32_t>(1000 * i);
        if (i != 2) tab.items = {show[static_cast<size_t>(i)]};
        s.tabs.push_back(tab);
    }
    TabSpec advanced;
    advanced.kind = 1;
    advanced.items = {show[4], show[0]};
    s.tabs.push_back(advanced);
    for (int32_t i = 0; i < kAddedTabs; ++i) {
        TabSpec extra;
        extra.gold = 0x7FFFFFFF;
        extra.items = {show[static_cast<size_t>(i + 1)]};
        s.tabs.push_back(extra);
    }
    s.chronicle[0] = {{5000, 27229, 11}, {1, 7, 12}};
    s.chronicle[1] = {{4999, 9, 13}};
    s.chronicle[2] = {{3, 0, 14}};
    return s;
}

/* ---- Fixture bytes, built from the format spec --------------------------- */

struct Bits {
    Bytes out;
    size_t pos = 0;
    void put(uint32_t v, uint32_t bits) {
        for (uint32_t i = 0; i < bits; ++i, ++pos) {
            if (pos / 8 == out.size()) out.push_back(0);
            if ((v >> i) & 1u) out[pos / 8] = static_cast<uint8_t>(out[pos / 8] | (1u << (pos % 8)));
        }
    }
};

void append(Bytes& to, const Bytes& from) { to.insert(to.end(), from.begin(), from.end()); }
void put16(Bytes& to, uint16_t v) { append(to, {static_cast<uint8_t>(v), static_cast<uint8_t>(v >> 8)}); }
void put32(Bytes& to, uint32_t v) {
    put16(to, static_cast<uint16_t>(v));
    put16(to, static_cast<uint16_t>(v >> 16));
}
void set32(Bytes& b, size_t at, uint32_t v) {
    for (size_t i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(v >> (8 * i));
}

uint32_t checksum_of(const Bytes& b) {
    uint32_t c = 0;
    for (size_t i = 0; i < b.size(); ++i)
        c = ((c << 1) | (c >> 31)) + ((i >= 12 && i < 16) ? 0u : b[i]);
    return c;
}

const Stat* follower(const ItemSpec& item, uint32_t id) {
    for (const Stat& s : item.stats)
        if (s.id == id) return &s;
    return nullptr;
}

Bytes item_record(const ItemSpec& it) {
    Bits w;
    w.put(it.flags | 0x00080000u, 32);
    w.put(5, 8);
    w.put(it.quality, 4);
    w.put(it.page, 4);
    w.put(it.autoAffix >= 0 ? 1u : 0u, 1);
    if (it.autoAffix >= 0) w.put(static_cast<uint32_t>(it.autoAffix), 16);
    if (it.quality == kMagic) {
        w.put(it.prefix, 16);
        w.put(it.suffix, 16);
    }
    if (it.quality == kSet || it.quality == kUnique) w.put(static_cast<uint32_t>(it.fileIndex), 16);
    if (it.quality == kRare) {
        w.put(it.names[0], 17);
        w.put(it.names[1], 17);
        for (int32_t slot : it.slots) {
            w.put(slot >= 0 ? 1u : 0u, 1);
            if (slot >= 0) w.put(static_cast<uint32_t>(slot), 16);
        }
    }
    for (const Stat& s : it.stats) {
        if (s.id == 49) continue;
        const Isc& row = stat_table().at(s.id);
        w.put(s.id, 16);
        if (row.saveParamBits != 0) w.put(s.layer, 32);
        w.put(static_cast<uint32_t>((s.value >> row.valShift) + row.saveAdd), row.saveBits);
        if (s.id == 48) {
            const Isc& max = stat_table().at(49);
            w.put(static_cast<uint32_t>(follower(it, 49)->value + max.saveAdd), max.saveBits);
        }
    }
    w.put(0xFFFF, 16);
    return w.out;
}

Bytes item_list(const std::vector<ItemSpec>& items) {
    Bytes b = {'J', 'M'};
    put16(b, static_cast<uint16_t>(items.size()));
    for (const ItemSpec& it : items) append(b, item_record(it));
    return b;
}

Bytes character_file(const SaveSpec& s) {
    Bytes b(kHeaderBytes, 0);
    set32(b, 0, kSignature);
    set32(b, 4, kExtended);
    b[27] = 150;
    std::memcpy(b.data() + 299, s.name.data(), s.name.size());
    Bits gf;
    for (const Stat& st : s.stats) {
        const Isc& row = stat_table().at(st.id);
        gf.put(st.id, 16);
        if (row.csvParam != 0) gf.put(st.layer, 32);
        gf.put(static_cast<uint32_t>(st.value), row.csvBits);
    }
    gf.put(0xFFFF, 16);
    append(b, {'g', 'f'});
    append(b, gf.out);
    append(b, item_list(s.items));
    set32(b, 8, static_cast<uint32_t>(b.size()));
    set32(b, 12, checksum_of(b));
    return b;
}

Bytes stash_page(uint8_t kind, uint32_t gold, const Bytes& body) {
    Bytes b;
    put32(b, kSignature);
    put32(b, 2);
    put32(b, kExtended);
    put32(b, gold);
    put16(b, static_cast<uint16_t>(kPageHeaderBytes + body.size()));
    put16(b, 0);
    put32(b, kind);
    b.resize(kPageHeaderBytes, 0);
    append(b, body);
    return b;
}

Bytes chronicle_body(const SaveSpec& s) {
    Bytes b;
    put32(b, 0xC0EAEDC0u);
    put16(b, 1);
    for (const auto& list : s.chronicle) put16(b, static_cast<uint16_t>(list.size()));
    b.resize(20, 0);
    for (const auto& list : s.chronicle)
        for (const Found& f : list) {
            put32(b, f.id);
            put16(b, f.tag);
            put32(b, f.value);
        }
    return b;
}

struct SaveSet {
    Bytes character;
    std::vector<Bytes> pages;
    bool operator==(const SaveSet&) const = default;
};

SaveSet fixture(const SaveSpec& s) {
    SaveSet out;
    out.character = character_file(s);
    for (const TabSpec& t : s.tabs) out.pages.push_back(stash_page(t.kind, t.gold, item_list(t.items)));
    out.pages.push_back(stash_page(2, 0, chronicle_body(s)));
    return out;
}

/* ---- The synthetic game: objects ---------------------------------------- */

struct Allocator {
    void* const* table;
};
void* game_alloc(Allocator*, size_t bytes, size_t) { return std::malloc(bytes); }
void game_release(Allocator*, void* p) { std::free(p); }
void* const g_alloc_table[5] = {nullptr, reinterpret_cast<void*>(&game_alloc), nullptr, nullptr,
                                reinterpret_cast<void*>(&game_release)};
Allocator g_allocator{g_alloc_table};
void* default_allocator() { return &g_allocator; }

struct StatList {
    uint32_t flags = 0;
    uint32_t ownerType = 0;
    void* parent = nullptr;
    ws::WideVec baseStats{};
    ws::WideVec fullStats{};
    ws::KeySet changedKeys{};
    ws::PoisonSources poisonSources{};

    StatList() = default;
    StatList(const StatList&) = delete;
    StatList& operator=(const StatList&) = delete;
    ~StatList() {
        baseStats.free_mem();
        fullStats.free_mem();
        changedKeys.free_mem();
        poisonSources.free_mem();
    }
};

struct Unit {
    int32_t type = kPlayerType;
    int32_t classId = 0;
    uint32_t id = 0;
    uint8_t dataCtx = 0;
    StatList* statList = nullptr;
    void* data = nullptr;
};

struct PlayerData {
    char name[64] = {};
};

struct ItemData {
    uint32_t flags = 0;
    uint8_t page = 0;
    int32_t fileIndex = 0;
    uint32_t quantity = 0;
};

struct Item {
    Unit unit;
    ItemData data;
    StatList stats;
    ItemSpec fields;  // the fields the game itself holds; stats and the file index live above

    Item() {
        unit.type = kItemType;
        unit.statList = &stats;
        unit.data = &data;
    }
};
using Items = std::vector<std::unique_ptr<Item>>;

struct Player {
    Unit unit;
    PlayerData data;
    StatList stats;
    Items items;

    Player() {
        unit.statList = &stats;
        unit.data = &data;
    }
};

struct Tab {
    uint8_t kind = 0;
    uint32_t gold = 0;
    Items items;
};

struct ChronicleNode {
    ChronicleNode* next = nullptr;
    uint8_t category = 0;
    uint32_t id = 0;
    uint16_t tag = 0;
    uint32_t value = 0;
};
struct ChronicleTable {
    ChronicleNode** buckets = nullptr;
    size_t bucketCount = 0;
};
struct ChronicleSets {
    ChronicleTable sets, uniques, runewords;
};
struct ChronicleEntry {
    uint32_t id;
    uint16_t category;
    uint16_t tag;
    uint32_t value;
};
struct ChronicleList {
    ChronicleEntry* entries = nullptr;
    uint64_t count = 0;
    uint64_t capacity = 0;
    uint8_t valid = 0;
};
struct DataTables {
    uint32_t setCount = 6000;
    uint32_t uniqueCount = 5000;
    uint64_t itemStatCostCount = 1024;
};

struct ClientStream {
    const uint8_t* data = nullptr;
    uint32_t size = 0;
};
struct Client {
    ClientStream* streams = nullptr;
    int32_t count = 0;
};

struct BitStream {
    uint8_t* buffer = nullptr;
    int32_t bitLen = 0;
    int32_t byteCursor = 0;
    int32_t bitCursor = 0;
    int32_t error = 0;

    BitStream(uint8_t* data, size_t bytes) : buffer(data), bitLen(static_cast<int32_t>(bytes * 8)) {}
    int32_t pos() const { return byteCursor * 8 + bitCursor; }
    size_t bytes_used() const { return static_cast<size_t>((pos() + 7) / 8); }
};

struct World {
    std::unique_ptr<Player> player;
    std::vector<Tab> tabs;
    ChronicleSets chronicle;
    std::vector<std::unique_ptr<ChronicleNode>> nodes;
    ChronicleNode* heads[3] = {};
    SaveSet pending;
    SaveSet disk;
    Items* destination = nullptr;
    int32_t tabsWritable = 0;
    int commits = 0;
    int aborts = 0;
    DataTables tables;
};

World* g_world = nullptr;
ol_cr_export_table_t* g_exports = nullptr;
std::vector<std::string> g_errors;

template <typename F>
F* ex(uint32_t ordinal) {
    void* p = ol_cr_export_table_find_by_ordinal(g_exports, ordinal);
    CR_CHECK(p != nullptr);
    return reinterpret_cast<F*>(p);
}

/* ---- The synthetic game: leaf functions ---------------------------------- */

void log_quiet(const char*) {}
void log_error(const char* m) { g_errors.push_back(m); }

uint32_t bit_read(void* p, uint32_t bits) {
    auto* s = static_cast<BitStream*>(p);
    if (s->error || s->pos() + static_cast<int32_t>(bits) > s->bitLen) {
        s->error = 1;
        return 0;
    }
    uint32_t v = 0;
    for (uint32_t i = 0; i < bits; ++i) {
        if (*s->buffer & (1u << s->bitCursor)) v |= 1u << i;
        if (++s->bitCursor == 8) {
            s->bitCursor = 0;
            ++s->byteCursor;
            ++s->buffer;
        }
    }
    return v;
}

void bit_write(void* p, uint32_t v, uint32_t bits) {
    auto* s = static_cast<BitStream*>(p);
    if (s->error || s->pos() + static_cast<int32_t>(bits) > s->bitLen) {
        s->error = 1;
        return;
    }
    for (uint32_t i = 0; i < bits; ++i) {
        if ((v >> i) & 1u) *s->buffer = static_cast<uint8_t>(*s->buffer | (1u << s->bitCursor));
        if (++s->bitCursor == 8) {
            s->bitCursor = 0;
            ++s->byteCursor;
            ++s->buffer;
        }
    }
}

void* isc_row(uint8_t, uint32_t id) {
    auto it = stat_table().find(id);
    return it == stat_table().end() ? nullptr : &it->second;
}
int32_t isc_row_count(uint8_t) { return 1024; }
uint8_t block_stat_decrease(uint32_t, int32_t) { return 0; }
void stat_gain_push(void*, const void*) {}
struct FakeEventHub { uint8_t head[0x10]; uint8_t statGain[0x10]; };
FakeEventHub g_event_hub;
void* event_hub() { return &g_event_hub; }
void* data_tables(uint8_t) { return &g_world->tables; }
int32_t runeword_valid(uint32_t id) { return id == 3; }
void* mem_alloc(size_t size, size_t) { return std::malloc(size); }
void* find_client(uint32_t) { return nullptr; }
void* unit_room(void*) { return nullptr; }
void room_remove(void*, int32_t, uint32_t) {}
void free_unit(void*, void*) {}
void reset_client(void*, void*) {}

/* ---- The synthetic game: reading ----------------------------------------- */

uint32_t preview_original(void* size, const uint8_t*, void*, int64_t) { return *static_cast<uint32_t*>(size); }

uint32_t decode_item_original(void* ctx, const uint8_t* data, int64_t size, int32_t, int32_t*, uint32_t version,
                              int32_t* outError) {
    auto* item = static_cast<Item*>(ctx);
    BitStream in(const_cast<uint8_t*>(data), static_cast<size_t>(size));
    auto* flags = ex<uint32_t(void*, uint32_t)>(1207);
    auto* identity = ex<uint32_t(void*, uint32_t)>(1209);
    auto* affix = ex<uint32_t(void*, uint32_t)>(1237);
    auto* rareName = ex<uint32_t(void*, uint32_t)>(1238);
    ItemSpec& f = item->fields;
    item->data.flags = flags(&in, 32);
    f.quality = static_cast<Quality>(bit_read(&in, 4));
    f.page = static_cast<uint8_t>(bit_read(&in, 4));
    item->data.page = f.page;
    if (bit_read(&in, 1)) f.autoAffix = static_cast<int32_t>(affix(&in, 11));
    if (f.quality == kMagic) {
        f.prefix = affix(&in, 11);
        f.suffix = affix(&in, 11);
    }
    if (f.quality == kSet || f.quality == kUnique)
        item->data.fileIndex = static_cast<int32_t>(identity(&in, 12));
    if (f.quality == kRare) {
        f.names[0] = rareName(&in, 8);
        f.names[1] = rareName(&in, 8);
        for (int32_t& slot : f.slots)
            if (bit_read(&in, 1)) slot = static_cast<int32_t>(affix(&in, 11));
    }
    bool ok = ex<bool(void*, void*, void*, uint32_t)>(1320)(&item->unit, &item->stats, &in, version);
    if (!ok || in.error) {
        if (outError) *outError = 1;
        return 0;
    }
    return static_cast<uint32_t>(in.bytes_used());
}

struct ListRequest {
    const uint8_t* data;
    size_t size;
};

int32_t read_items_original(void* game, void* player, void* request, uint32_t version, uint32_t, uint32_t,
                            uint32_t* outCount) {
    auto* req = static_cast<ListRequest*>(request);
    if (req->size < 4 || req->data[0] != 'J' || req->data[1] != 'M') return 1;
    const uint32_t count = static_cast<uint32_t>(req->data[2] | (req->data[3] << 8));
    size_t at = 4;
    for (uint32_t i = 0; i < count; ++i) {
        auto item = std::make_unique<Item>();
        int32_t error = 0;
        uint32_t used = ex<uint32_t(void*, const uint8_t*, int64_t, int32_t, int32_t*, uint32_t, int32_t*)>(1211)(
            item.get(), req->data + at, static_cast<int64_t>(req->size - at), 1, nullptr, version, &error);
        if (!used || error) return 1;
        at += used;
        void* unit = &item->unit;
        if (ex<int32_t(void*, void*, void**, void**)>(1044)(game, player, &unit, nullptr) != 0) return 1;
        g_world->destination->push_back(std::move(item));
    }
    if (outCount) *outCount = count;
    return at == req->size ? 0 : 1;
}

int32_t place_item_original(void*, void*, void**, void**) { return 0; }

bool g_page6_provider_enabled = false;
int g_page6_placed = 0;
int g_page6_token = 1;

void* page6_load_begin(void*, void*) {
    return g_page6_provider_enabled ? &g_page6_token : nullptr;
}

int32_t page6_place(void* token, void*, void* player, void** item, void** parentSlot) {
    if (!g_page6_provider_enabled || token != &g_page6_token || !player || !item || !*item || (parentSlot && *parentSlot))
        return 0;
    auto* unit = static_cast<Unit*>(*item);
    if (unit->type != kItemType || !unit->data || static_cast<ItemData*>(unit->data)->page != 6) return 0;
    ++g_page6_placed;
    return 1;
}

bool page6_load_end(void* token, bool loadSucceeded) {
    return g_page6_provider_enabled && token == &g_page6_token && loadSucceeded;
}

int32_t process_save_original(void* game, void* client, const uint8_t* data, uint32_t size, void** outPlayer, void*,
                              uint32_t, uint32_t, uint32_t version) {
    const int32_t code = ol::cr::saves::ol_cr_saves_version_code(ol::cr::saves::rd32(data + 4));
    if (code != 0 && code != 1) return 1;
    uint32_t previewSize = size;
    if (ex<uint32_t(void*, const uint8_t*, void*, int64_t)>(1219)(&previewSize, data, nullptr, 0) != size) return 1;
    g_world->player = std::make_unique<Player>();
    Player& player = *g_world->player;
    std::memcpy(player.data.name, data + 299, sizeof(player.data.name) - 1);
    *outPlayer = &player.unit;
    const uint8_t* cursor = data + kHeaderBytes;
    if (ex<int32_t(void*, void*, const uint8_t**, const uint8_t*)>(1228)(client, &player.unit, &cursor, data + size))
        return 1;
    ListRequest req{cursor, static_cast<size_t>(data + size - cursor)};
    g_world->destination = &player.items;
    return ex<int32_t(void*, void*, void*, uint32_t, uint32_t, uint32_t, uint32_t*)>(1043)(
        game, &player.unit, &req, version, 0, 0, nullptr);
}

void load_chronicle(const uint8_t* body, size_t size) {
    World& w = *g_world;
    ChronicleList list;
    const uint8_t* cursor = body;
    ex<void*(void*, const uint8_t**, const uint8_t*)>(1105)(&list, &cursor, body + size);
    CR_CHECK(list.valid == 1);
    CR_CHECK(cursor == body + size);
    ChronicleNode* tails[3] = {};
    for (uint64_t i = 0; i < list.count; ++i) {
        const ChronicleEntry& e = list.entries[i];
        auto node = std::make_unique<ChronicleNode>();
        node->category = static_cast<uint8_t>(e.category);
        node->id = e.id;
        node->tag = e.tag;
        node->value = e.value;
        if (tails[e.category]) tails[e.category]->next = node.get();
        else w.heads[e.category] = node.get();
        tails[e.category] = node.get();
        w.nodes.push_back(std::move(node));
    }
    std::free(list.entries);
    ChronicleTable* tables[3] = {&w.chronicle.sets, &w.chronicle.uniques, &w.chronicle.runewords};
    for (int i = 0; i < 3; ++i) *tables[i] = {&w.heads[i], 1};
}

int32_t read_stash_original(void* game, void* client, void* player) {
    auto* c = static_cast<Client*>(client);
    for (int32_t i = 1; i < c->count; ++i) {
        const ClientStream& page = c->streams[i];
        const uint8_t* body = page.data + kPageHeaderBytes;
        const size_t size = page.size - kPageHeaderBytes;
        const uint8_t kind = page.data[20];
        if (kind == 2) {
            load_chronicle(body, size);
            continue;
        }
        Tab& tab = g_world->tabs.emplace_back();
        tab.kind = kind;
        tab.gold = ol::cr::saves::rd32(page.data + 12);
        ListRequest req{body, size};
        g_world->destination = &tab.items;
        if (ex<int32_t(void*, void*, void*, uint32_t, uint32_t, uint32_t, uint32_t*)>(1043)(
                game, player, &req, ol::cr::saves::rd32(page.data + 8), 0, 0, nullptr))
            return 27;
    }
    return 0;
}

/* ---- The synthetic game: writing ----------------------------------------- */

int32_t serialize_item_original(void* unit, void* buffer, int64_t capacity, int32_t, intptr_t, intptr_t, void*) {
    auto* item = reinterpret_cast<Item*>(unit);
    const ItemSpec& f = item->fields;
    BitStream out(static_cast<uint8_t*>(buffer), static_cast<size_t>(capacity));
    auto* flags = ex<int32_t(void*, uint32_t, uint32_t)>(1222);
    auto* affix = ex<int32_t(void*, uint32_t, uint32_t)>(1235);
    auto* rareName = ex<int32_t(void*, uint32_t, uint32_t)>(1236);
    flags(&out, item->data.flags, 32);
    bit_write(&out, f.quality, 4);
    bit_write(&out, item->data.page, 4);
    affix(&out, f.autoAffix >= 0 ? 1u : 0u, 1);
    if (f.autoAffix >= 0) affix(&out, static_cast<uint32_t>(f.autoAffix), 11);
    if (f.quality == kMagic) {
        affix(&out, f.prefix, 11);
        affix(&out, f.suffix, 11);
    }
    if (f.quality == kSet || f.quality == kUnique) {
#if defined(_MSC_VER)
        CR_CHECK_EQ(ol_cr_saves_call_1208(ex<void(void)>(1208), unit, &out, 0x3bf),
                    reinterpret_cast<uintptr_t>(&out));
#else
        ex<void(void*, void*, void*, void*, void*, void*)>(1208)(unit, nullptr, nullptr, nullptr, nullptr, &out);
#endif
    }
    if (f.quality == kRare) {
        rareName(&out, f.names[0], 8);
        rareName(&out, f.names[1], 8);
        for (int32_t slot : f.slots) {
            affix(&out, slot >= 0 ? 1u : 0u, 1);
            if (slot >= 0) affix(&out, static_cast<uint32_t>(slot), 11);
        }
    }
    ex<void(void*, void*, void*)>(1224)(unit, &out, &item->stats);
    ex<void(void*)>(1225)(&out);
    return out.error ? 0 : static_cast<int32_t>(out.bytes_used());
}

bool write_items(const Items& items, uint8_t*& cursor, uint8_t* end) {
    if (end - cursor < 4) return false;
    *cursor++ = 'J';
    *cursor++ = 'M';
    ol::cr::saves::wr16(cursor, static_cast<uint16_t>(items.size()));
    cursor += 2;
    auto* serialize = ex<int32_t(void*, void*, int64_t, int32_t, intptr_t, intptr_t, void*)>(1218);
    for (const auto& item : items) {
        int32_t n = serialize(&item->unit, cursor, end - cursor, 1, 0, 0, nullptr);
        if (n <= 0) return false;
        cursor += n;
    }
    return true;
}

int32_t intro_original(void*, void* player, void*, uint8_t** cursor, uint8_t* end) {
    if (end - *cursor < static_cast<ptrdiff_t>(kHeaderBytes)) return 1;
    auto* unit = static_cast<Unit*>(player);
    uint8_t* h = *cursor;
    std::memset(h, 0, kHeaderBytes);
    ol::cr::saves::wr32(h, kSignature);
    ol::cr::saves::wr32(h + 4, kRetail);
    h[27] = static_cast<uint8_t>(ex<int32_t(void*, uint32_t, uint32_t)>(1242)(unit, kStatLevel, 0));
    std::memcpy(h + 299, static_cast<PlayerData*>(unit->data)->name, 61);
    *cursor += kHeaderBytes;
    return 0;
}

int32_t write_player_original(void* game, void* player, uint8_t* buffer, int32_t* outSize, int32_t capacity,
                              uint32_t) {
    uint8_t* cursor = buffer;
    uint8_t* end = buffer + capacity;
    if (ex<int32_t(void*, void*, void*, uint8_t**, uint8_t*)>(1213)(game, player, nullptr, &cursor, end)) return 1;
    if (ex<int32_t(void*, void*, uint8_t**, uint8_t*)>(1227)(game, player, &cursor, end)) return 1;
    if (!write_items(g_world->player->items, cursor, end)) return 1;
    const size_t n = static_cast<size_t>(cursor - buffer);
    ol::cr::saves::wr32(buffer + 8, static_cast<uint32_t>(n));
    ol::cr::saves::wr32(buffer + 12, checksum_of(Bytes(buffer, buffer + n)));
    *outSize = static_cast<int32_t>(n);
    return 0;
}

int32_t write_file_original(void*, const uint8_t* data, uint32_t requested, uint32_t* written) {
    g_world->pending.character.assign(data, data + requested);
    *written = requested;
    return 0;
}
void close_file_original(void*) {}

void put_page_header(uint8_t* h, uint8_t kind, uint32_t gold, size_t length) {
    std::memset(h, 0, kPageHeaderBytes);
    ol::cr::saves::wr32(h, kSignature);
    ol::cr::saves::wr32(h + 4, 2);
    ol::cr::saves::wr32(h + 8, kRetail);
    ol::cr::saves::wr32(h + 12, gold);
    ol::cr::saves::wr16(h + 16, static_cast<uint16_t>(length));
    h[20] = kind;
}

int32_t write_tab_original(void* tabPointer, void*, uint8_t* header, intptr_t) {
    auto* tab = static_cast<Tab*>(tabPointer);
    uint8_t* cursor = header + kPageHeaderBytes;
    if (!write_items(tab->items, cursor, header + 0x20000)) return 0;
    const size_t n = static_cast<size_t>(cursor - header);
    put_page_header(header, tab->kind, tab->gold, n);
    return static_cast<int32_t>(n);
}

int32_t write_chronicle_original(void*, void*, uint8_t* header) {
    uint8_t* cursor = header + kPageHeaderBytes;
    if (!ex<int32_t(const void*, uint8_t**, uint8_t*)>(1104)(&g_world->chronicle, &cursor, header + 0x10000))
        return 0;
    const size_t n = static_cast<size_t>(cursor - header);
    put_page_header(header, 2, 0, n);
    return static_cast<int32_t>(n);
}

void commit_original(void*) {
    ++g_world->commits;
    g_world->disk = g_world->pending;
}
void abort_batch(void*) { ++g_world->aborts; }

/* One Save and Exit: every stash page, then the character, then the batch. */
void save_all(Client* client) {
    World& w = *g_world;
    w.pending = {};
    Bytes page(0x20000, 0);
    auto emit = [&](int32_t n) {
        if (n > 0) w.pending.pages.emplace_back(page.begin(), page.begin() + n);
        std::fill(page.begin(), page.end(), uint8_t{0});
    };
    int32_t tabsLeft = w.tabsWritable;
    for (Tab& tab : w.tabs) {
        if (tabsLeft-- <= 0) break;
        emit(ex<int32_t(void*, void*, uint8_t*, intptr_t)>(1216)(&tab, &w.player->unit, page.data(), 0));
    }
    emit(ex<int32_t(void*, void*, uint8_t*)>(1217)(nullptr, &w.player->unit, page.data()));

    Bytes buffer(0x200000, 0);
    int32_t size = 0;
    int32_t r = ex<int32_t(void*, void*, uint8_t*, int32_t*, int32_t, uint32_t)>(1058)(
        nullptr, &w.player->unit, buffer.data(), &size, static_cast<int32_t>(buffer.size()), 0);
    if (r == 0) {
        uint32_t written = 0;
        ex<int32_t(void*, const uint8_t*, uint32_t, uint32_t*)>(1061)(&w, buffer.data(), static_cast<uint32_t>(size),
                                                                     &written);
        ex<int32_t(void*)>(1062)(&w);
    }
    ex<void(void*)>(1221)(client);
}

/* ---- Settings and bindings ------------------------------------------------ */

struct ModFile final : ModSettingsSource {
    std::string text;
    std::optional<ConfigDocument> read() override { return ConfigDocument::Parse(text); }
};

struct Binder {
    ol::cr::Bindings& b;
    template <typename F>
    void fn(const char* name, F* f) {
        CR_CHECK(b.set_fn(name, reinterpret_cast<void (*)(void)>(f)));
    }
    void field(const char* name, size_t v) { CR_CHECK(b.set_field(name, static_cast<intptr_t>(v))); }
    void con(const char* name, intptr_t v) { CR_CHECK(b.set_const(name, v)); }
};

void bind_game(ol::cr::Bindings& reg) {
    Binder b{reg};
    b.fn("core.log.info", &log_quiet);
    b.fn("core.log.warn", &log_quiet);
    b.fn("core.log.error", &log_error);

    b.field("game.field.unit.kind", offsetof(Unit, type));
    b.field("game.field.Unit.type", offsetof(Unit, type));
    b.field("game.field.unit.id", offsetof(Unit, id));
    b.field("game.field.Unit.id", offsetof(Unit, id));
    b.field("game.field.unit.class_id", offsetof(Unit, classId));
    b.field("game.field.Unit.classId", offsetof(Unit, classId));
    b.field("game.field.unit.data", offsetof(Unit, data));
    b.field("game.field.Unit.itemData", offsetof(Unit, data));
    b.field("game.field.Unit.statList", offsetof(Unit, statList));
    b.field("game.field.Unit.dataCtx", offsetof(Unit, dataCtx));
    b.field("game.field.item_data.flags", offsetof(ItemData, flags));
    b.field("game.field.item_data.page", offsetof(ItemData, page));
    b.field("game.field.item_data.file_index", offsetof(ItemData, fileIndex));
    b.field("game.field.item_data.advanced_stash_quantity", offsetof(ItemData, quantity));
    b.field("game.field.player_data.name", offsetof(PlayerData, name));
    b.con("game.const.unit_type_player", kPlayerType);
    b.con("game.const.unit_type_item", kItemType);
    b.con("game.const.UnitTypePlayer", kPlayerType);
    b.con("game.const.UnitTypeItem", kItemType);
    b.con("game.const.item_flag_runeword", kRuneword);
    b.con("game.const.item_page_custom", 6);

    b.fn("game.fn.default_allocator", &default_allocator);
    b.field("game.field.StatList.flags", offsetof(StatList, flags));
    b.field("game.field.StatList.ownerType", offsetof(StatList, ownerType));
    b.field("game.field.StatList.parent", offsetof(StatList, parent));
    b.field("game.field.StatList.baseStats", offsetof(StatList, baseStats));
    b.field("game.field.StatList.fullStats", offsetof(StatList, fullStats));
    b.field("game.field.StatList.changedKeys", offsetof(StatList, changedKeys));
    b.field("game.field.StatList.poisonSources", offsetof(StatList, poisonSources));
    b.con("game.const.StatListFlagExtended", 1);

    b.fn("game.fn.ItemStatCostRow", &isc_row);
    b.fn("game.fn.ItemStatCostRowCount", &isc_row_count);
    b.fn("game.fn.BlockStatDecrease", &block_stat_decrease);
    b.fn("game.fn.StatGainQueue.push", &stat_gain_push);
    b.fn("game.fn.EventHub", &event_hub);
    b.field("game.field.EventHub.statGain", offsetof(FakeEventHub, statGain));
    b.field("game.field.ItemStatCost.flags", offsetof(Isc, flags));
    b.field("game.field.ItemStatCost.saveBits", offsetof(Isc, saveBits));
    b.field("game.field.ItemStatCost.saveAdd", offsetof(Isc, saveAdd));
    b.field("game.field.ItemStatCost.saveParamBits", offsetof(Isc, saveParamBits));
    b.field("game.field.ItemStatCost.valShift", offsetof(Isc, valShift));
    b.field("game.field.ItemStatCost.csvBits", offsetof(Isc, csvBits));
    b.field("game.field.ItemStatCost.csvParam", offsetof(Isc, csvParam));
    b.field("game.field.ItemStatCost.hasOpSource", offsetof(Isc, none));
    b.field("game.field.ItemStatCost.hasOpInputs", offsetof(Isc, none));
    b.field("game.field.ItemStatCost.queueChanged", offsetof(Isc, none));
    b.con("game.const.isc_flag_csv_signed", kIscSigned);
    b.con("game.const.ItemStatIdBits", 9);
    b.con("game.const.ItemStatTerminator", 0x1FF);
    b.con("game.const.LegacyItemVersionLimit", 0x61);

    b.fn("game.fn.bit_reader_read", &bit_read);
    b.fn("game.fn.bit_writer_write", &bit_write);
    b.field("game.field.BitStream.buffer", offsetof(BitStream, buffer));
    b.field("game.field.BitStream.bitLen", offsetof(BitStream, bitLen));
    b.field("game.field.BitStream.byteCursor", offsetof(BitStream, byteCursor));
    b.field("game.field.BitStream.bitCursor", offsetof(BitStream, bitCursor));
    b.field("game.field.BitStream.error", offsetof(BitStream, error));

    b.fn("game.fn.ReadSavePreviewBytes.original", &preview_original);
    b.fn("game.fn.ProcessSaveFile.original", &process_save_original);
    b.fn("game.fn.ReadSharedStashStreams.original", &read_stash_original);
    b.fn("game.fn.ReadItemsByVersion.original", &read_items_original);
    b.fn("game.fn.DecodeItem.original", &decode_item_original);
    b.fn("game.fn.PlaceDecodedSaveItem.original", &place_item_original);
    b.fn("svc.inventory.saved_page_load_begin", &page6_load_begin);
    b.fn("svc.inventory.saved_page_place", &page6_place);
    b.fn("svc.inventory.saved_page_load_end", &page6_load_end);
    b.fn("game.fn.SerializeItem.original", &serialize_item_original);
    b.fn("game.fn.WritePlayerSaveWithEnvironmentCapture.original", &write_player_original);
    b.fn("game.fn.WritePlayerSaveIntro.original", &intro_original);
    b.fn("game.fn.WriteD2sFileWithEnvironment.original", &write_file_original);
    b.fn("game.fn.CloseD2sFileWithEnvironment.original", &close_file_original);
    b.fn("game.fn.WriteAdvancedStashProxySaveToBuffer.original", &write_tab_original);
    b.fn("game.fn.WriteExpansionPlayerDataSaveToBuffer.original", &write_chronicle_original);
    b.fn("game.fn.FinishSaveBatch.original", &commit_original);
    b.fn("game.fn.save_batch_abort", &abort_batch);

    b.fn("game.fn.find_client", &find_client);
    b.fn("game.fn.unit_room", &unit_room);
    b.fn("game.fn.end_death_room_cleanup", &room_remove);
    b.fn("game.fn.end_death_unit_cleanup", &free_unit);
    b.fn("game.fn.client_reset_save_streams", &reset_client);
    b.field("game.field.client.save_streams", offsetof(Client, streams));
    b.field("game.field.client.save_stream_count", offsetof(Client, count));
    b.field("game.field.save_stream.data", offsetof(ClientStream, data));
    b.field("game.field.save_stream.size", offsetof(ClientStream, size));
    b.con("game.const.save_stream_stride", sizeof(ClientStream));
    b.field("game.field.launch_params.extra_shared_tabs", 0);

    b.fn("game.fn.get_data_tables", &data_tables);
    b.fn("game.fn.runeword_id_valid", &runeword_valid);
    b.fn("game.fn.mem_alloc", &mem_alloc);
    b.con("game.const.chronicle_data_edition", 1);
    b.field("game.field.data_tables.setitems_count", offsetof(DataTables, setCount));
    b.field("game.field.data_tables.uniqueitems_count", offsetof(DataTables, uniqueCount));
    b.field("game.field.data_tables.itemstatcost_count", offsetof(DataTables, itemStatCostCount));
    b.field("game.field.chronicle_sets.sets", offsetof(ChronicleSets, sets));
    b.field("game.field.chronicle_sets.uniques", offsetof(ChronicleSets, uniques));
    b.field("game.field.chronicle_sets.runewords", offsetof(ChronicleSets, runewords));
    b.field("game.field.chronicle_table.buckets", offsetof(ChronicleTable, buckets));
    b.field("game.field.chronicle_table.bucket_count", offsetof(ChronicleTable, bucketCount));
    b.field("game.field.chronicle_node.next", offsetof(ChronicleNode, next));
    b.field("game.field.chronicle_node.category", offsetof(ChronicleNode, category));
    b.field("game.field.chronicle_node.id", offsetof(ChronicleNode, id));
    b.field("game.field.chronicle_node.tag", offsetof(ChronicleNode, tag));
    b.field("game.field.chronicle_node.value", offsetof(ChronicleNode, value));
    b.field("game.field.chronicle_list.entries", offsetof(ChronicleList, entries));
    b.field("game.field.chronicle_list.count", offsetof(ChronicleList, count));
    b.field("game.field.chronicle_list.capacity", offsetof(ChronicleList, capacity));
    b.field("game.field.chronicle_list.valid", offsetof(ChronicleList, valid));
}

/* One process start with this mod config: settings first, then both export groups. */
class Process {
public:
    explicit Process(const char* modConfig) {
        file_.text = modConfig;
        host_.Refresh();
        CR_CHECK(host_.Install());
        CR_CHECK(SettingsHost::Bind(bindings_.get()));
        bind_game(bindings_);
        ol_cr_register_widestats(exports_.get(), bindings_.get());
        ol::cr::saves::ol_cr_register_saves(exports_.get(), bindings_.get());
        g_errors.clear();  // the wide-stats group announces the bindings no save path needs
        g_exports = exports_.get();
    }
    ~Process() { g_exports = nullptr; }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

private:
    ModFile file_;
    SettingsHost host_{SettingsHostSources{&file_, nullptr, {}, {}}};
    ol::cr::Bindings bindings_;
    ol::cr::ExportTable exports_;
};

constexpr const char* kExtendedConfig =
    "[d2rcore.save_format]\nmode = \"extended\"\n[d2rcore.stash]\nadd_shared_tabs = 2\n";
constexpr const char* kRetailConfig = "[d2rcore.stash]\nadd_shared_tabs = 2\n";

/* The client's upload: the character, then every stash page. */
struct Upload {
    SaveSet files;
    std::vector<ClientStream> streams;
    Client client;

    explicit Upload(SaveSet from) : files(std::move(from)) {
        streams.push_back({files.character.data(), static_cast<uint32_t>(files.character.size())});
        for (const Bytes& p : files.pages) streams.push_back({p.data(), static_cast<uint32_t>(p.size())});
        client.streams = streams.data();
        client.count = static_cast<int32_t>(streams.size());
    }
};

int32_t load_character(Upload& up, void** outPlayer) {
    const Bytes& c = up.files.character;
    return ex<int32_t(void*, void*, const uint8_t*, uint32_t, void**, void*, uint32_t, uint32_t, uint32_t)>(1215)(
        nullptr, &up.client, c.data(), static_cast<uint32_t>(c.size()), outPlayer, nullptr, 0, 0,
        ol::cr::saves::rd32(c.data() + 4));
}

bool load_all(Upload& up) {
    void* player = nullptr;
    if (load_character(up, &player) != 0 || !player) return false;
    return ex<int32_t(void*, void*, void*)>(1214)(nullptr, &up.client, player) == 0;
}

/* ---- What was loaded ------------------------------------------------------ */

void check_stats(const StatList& list, const std::vector<Stat>& want) {
    CR_CHECK_EQ(list.baseStats.count, static_cast<int64_t>(want.size()));
    for (size_t i = 0; i < want.size() && static_cast<int64_t>(i) < list.baseStats.count; ++i) {
        const ws::WideEntry& e = list.baseStats.data[i];
        CR_CHECK_EQ(ws::stat_of(e.key), want[i].id);
        CR_CHECK_EQ(ws::layer_of(e.key), want[i].layer);
        CR_CHECK_EQ(e.value, want[i].value);
    }
}

void check_items(const Items& items, const std::vector<ItemSpec>& want) {
    CR_CHECK_EQ(items.size(), want.size());
    for (size_t i = 0; i < want.size() && i < items.size(); ++i) {
        const Item& got = *items[i];
        const ItemSpec& w = want[i];
        CR_CHECK_EQ(got.fields.quality, w.quality);
        CR_CHECK_EQ(got.data.flags, w.flags);
        CR_CHECK_EQ(got.data.fileIndex, w.fileIndex);
        CR_CHECK_EQ(got.fields.autoAffix, w.autoAffix);
        CR_CHECK_EQ(got.fields.prefix, w.prefix);
        CR_CHECK_EQ(got.fields.suffix, w.suffix);
        CR_CHECK_EQ(got.fields.names[0], w.names[0]);
        CR_CHECK_EQ(got.fields.names[1], w.names[1]);
        CR_CHECK(std::equal(std::begin(w.slots), std::end(w.slots), std::begin(got.fields.slots)));
        check_stats(got.stats, w.stats);
    }
}

void report_errors() {
    for (const std::string& e : g_errors) std::fprintf(stderr, "  logged: %s\n", e.c_str());
}

/* ---- Tests ----------------------------------------------------------------- */

void test_extended_round_trip() {
    const SaveSpec spec = make_spec();
    const SaveSet files = fixture(spec);
    CR_CHECK(files.character.size() > 0xFFFF);
    CR_CHECK_EQ(files.pages.size(), size_t{9});

    Process process(kExtendedConfig);
    SaveSet current = files;
    for (int round = 0; round < 2; ++round) {
        World world;
        g_world = &world;
        Upload up(current);
        CR_CHECK(load_all(up));
        CR_CHECK(world.player != nullptr);
        if (!world.player) break;
        check_stats(world.player->stats, spec.stats);
        check_items(world.player->items, spec.items);
        CR_CHECK_EQ(world.tabs.size(), static_cast<size_t>(kVanillaTabs + 1 + kAddedTabs));
        for (size_t i = 0; i < world.tabs.size() && i < spec.tabs.size(); ++i) {
            CR_CHECK_EQ(world.tabs[i].kind, spec.tabs[i].kind);
            check_items(world.tabs[i].items, spec.tabs[i].items);
        }

        world.tabsWritable = static_cast<int32_t>(world.tabs.size());
        save_all(&up.client);
        CR_CHECK_EQ(world.commits, 1);
        CR_CHECK_EQ(world.aborts, 0);
        CR_CHECK(world.disk.character == files.character);
        CR_CHECK_EQ(world.disk.pages.size(), files.pages.size());
        for (size_t i = 0; i < files.pages.size() && i < world.disk.pages.size(); ++i)
            CR_CHECK(world.disk.pages[i] == files.pages[i]);
        report_errors();
        CR_CHECK(g_errors.empty());
        current = world.disk;
        g_world = nullptr;
    }
}

// A game that did not take the extra tabs would drop two pages: the batch is cancelled.
void test_dropped_tabs_are_not_committed() {
    const SaveSet files = fixture(make_spec());
    Process process(kExtendedConfig);
    World world;
    g_world = &world;
    world.disk = files;
    Upload up(files);
    CR_CHECK(load_all(up));
    world.tabsWritable = static_cast<int32_t>(world.tabs.size()) - kAddedTabs;
    if (world.player) save_all(&up.client);
    CR_CHECK_EQ(world.commits, 0);
    CR_CHECK_EQ(world.aborts, 1);
    CR_CHECK(world.disk == files);
    g_world = nullptr;
}

void test_extended_files_need_the_setting() {
    const SaveSet files = fixture(make_spec());
    Process process(kRetailConfig);
    World world;
    g_world = &world;
    Upload up(files);
    void* player = &world;
    CR_CHECK_EQ(load_character(up, &player), 9);
    CR_CHECK(player == nullptr);
    CR_CHECK_EQ(ex<int32_t(void*, void*, void*)>(1214)(nullptr, &up.client, nullptr), 27);
    CR_CHECK_EQ(ol::cr::saves::ol_cr_saves_version_code(kExtended), -1);
    CR_CHECK(world.tabs.empty());
    CR_CHECK(up.files == files);
    g_world = nullptr;
}

void test_page6_round_trip() {
    SaveSpec spec;
    spec.stats = {{kStatLevel, 0, 150}};
    ItemSpec custom;
    custom.quality = kMagic;
    custom.page = 6;
    custom.prefix = 12;
    custom.suffix = 34;
    custom.stats = {{0, 0, 10}};
    spec.items = {custom};
    const SaveSet files = fixture(spec);

    Process process(kExtendedConfig);

    // Without a custom page-6 provider configured, loading fails closed and logs the error.
    g_page6_provider_enabled = false;
    g_page6_placed = 0;
    g_errors.clear();
    {
        World world;
        g_world = &world;
        Upload up(files);
        void* player = nullptr;
        CR_CHECK(load_character(up, &player) != 0);
        CR_CHECK_EQ(g_page6_placed, 0);
        const bool logged = std::any_of(g_errors.begin(), g_errors.end(), [](const std::string& e) {
            return e.find("no custom player inventory provider is configured") != std::string::npos;
        });
        CR_CHECK(logged);
        g_world = nullptr;
    }

    // With a custom page-6 provider configured, loading places the item and saving round-trips byte-for-byte.
    g_page6_provider_enabled = true;
    g_page6_placed = 0;
    g_errors.clear();
    {
        World world;
        g_world = &world;
        Upload up(files);
        void* player = nullptr;
        CR_CHECK_EQ(load_character(up, &player), 0);
        CR_CHECK(player != nullptr);
        CR_CHECK_EQ(g_page6_placed, 1);
        CR_CHECK_EQ(world.player->items.size(), size_t{1});
        CR_CHECK_EQ(world.player->items[0]->data.page, uint8_t{6});
        save_all(&up.client);
        CR_CHECK_EQ(world.commits, 1);
        CR_CHECK(world.disk.character == files.character);
        report_errors();
        CR_CHECK(g_errors.empty());
        g_world = nullptr;
    }
    g_page6_provider_enabled = false;
}

} // namespace

int main() {
    test_extended_round_trip();
    test_dropped_tabs_are_not_committed();
    test_extended_files_need_the_setting();
    test_page6_round_trip();
    std::fprintf(stderr, "%d checks, %d failed\n", cr_test::g_tests_run, cr_test::g_tests_failed);
    return cr_test::g_tests_failed == 0 ? 0 : 1;
}
