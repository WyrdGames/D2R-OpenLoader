// SPDX-License-Identifier: LGPL-3.0-or-later
#include "replay.hpp"

#include "fake_game.hpp"

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <climits>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>

namespace oracle {

namespace {

constexpr uint64_t kPtrLo = 0x10000;
constexpr uint64_t kPtrHi = 0x7fffffffffffULL;
constexpr size_t kMinRegion = 64;
constexpr size_t kOpaqueStride = 16;
constexpr size_t kOpaqueHandles = 1 << 20;
constexpr size_t kTxtReaderSize = 40;
constexpr size_t kMaxContiguousSpan = 16u << 20;

uint64_t addr(const void *p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

constexpr OrdinalRule kRules[] = {
    {2, 0, nullptr, nullptr, 0, nullptr, "core.session.has_active_mod (fake host default false)"},
    // LoadPanel / LoadControllerLayout dereference arg 0 / arg 1 (const char**) when plugin resource lookup is active.
    {102, 0, nullptr, nullptr, 1u},
    {103, 0, nullptr, nullptr, 2u},
    {112, 0, "intentional no-op (noname.md section 8.2); original core populates title-screen version text"},
    {114, 0, "intentional no-op (noname.md section 8.2); original core populates title-screen version text"},
    {118, 'v', nullptr, "pfi"},
    {132, 'v', nullptr},
    // The archive manager's request: arg 0 is the game's request struct (noname.md, section 5.1), which the capture types intptr_t.
    {168, 0, nullptr, nullptr, 1u},
    // The plugin-host getter returns the host's floor-item label limit, which holds its documented default (a guaranteed nonzero
    // value) until a config is read (released ordinal 217 note). The fake game binds that default; the call is checked against it.
    {217, 0, nullptr, nullptr, 0, nullptr, "core.plugin_host_value (documented default)"},
    {1041, 'v', nullptr},
    {1043, 0, nullptr, nullptr, 0, nullptr, "core.settings.save_format_extended (fake host default false)"},
    {1047, 0, "its 4th input is RSI at the patched game site, and the trace records R9 there"},
    {1051, 0, "its 4th input is RBP at the patched game site, and the trace records R9 there"},
    {1052, 0, "its 4th input is RDI at the patched game site, and the trace records R9 there"},
    {1064, 0, "takes a register-forwarded context from the patched game site, which the trace does not capture"},
    {1065, 0, "takes a register-forwarded context from the patched game site, which the trace does not capture"},
    {1072, 0, "takes a register-forwarded unit pointer from the patched game site, which the trace does not capture"},
    {1073, 0, "takes register-derived arguments from the patched game site, which the trace does not capture"},
    {1080, 'B', nullptr},
    {1081, 'B', nullptr},
    {1092, 'v', nullptr},
    {1106, 0, "takes the item pointer in RDI at the patched game site, which the trace does not capture"},
    {1173, 'v', nullptr},
    {1200, 'b', nullptr},
    {1208, 0, "writer via caller stack; return unused (the trace does not capture the caller's stack)"},
    {1210, 0, "entered from a patched game site that reads the caller's stack frame, which the trace does not capture"},
    {1344, 0, "entered with the game's TXT reader in RSI, which the trace does not capture", nullptr, 0, nullptr, nullptr, -1, false,
     false, "rsi", 1},
    {1361, 'v', nullptr},
    {1369, 'v', nullptr},
    // Both return a bool in AL with noise above it (handoff.md, sections 2.1 and 2.2), so only AL is compared. Their success paths
    // need what the harness lacks; a recorded failure (a null image, or InitializeGame before PrepareGame) is replayed.
    {2040, 'b', nullptr, nullptr, 0, "recorded true: the success path needs a prepared core, and PrepareGame cannot run here", nullptr,
     -1, true},
    // PrepareGame rejects a null image first (handoff.md, section 2.2), before it reads the path or anything else.
    {2042, 'b', nullptr, nullptr, 0,
     "recorded true: the success path takes the game's mapped image and needs the host's static TLS block for its index, which the fake game lacks",
     nullptr, 0, false, true},
};

// The packet decoders of the widestats spec (docs/specs/d2rcore-compat/widestats.md, section 10): 1333 reads the length at
// byte 1 before it checks the opcode 62 and rejects a length outside 2..32; 1336 checks the opcode 168, then reads the length at
// byte 2 (11..253); 1337 checks game.const.MonsterSpawnPacketId, then reads the length at game.const.MonsterSpawnLengthOffset
// and rejects one outside [MonsterSpawnMinLength, MonsterSpawnMaxLength].
constexpr PacketRule kPacketRules[] = {
    {1333, 0, {62, nullptr}, {1, nullptr}, {2, nullptr}, {32, nullptr}, true},
    {1336, 0, {168, nullptr}, {2, nullptr}, {11, nullptr}, {253, nullptr}, false},
    {1337, 0, {-1, "game.const.MonsterSpawnPacketId"}, {-1, "game.const.MonsterSpawnLengthOffset"},
     {-1, "game.const.MonsterSpawnMinLength"}, {-1, "game.const.MonsterSpawnMaxLength"}, false},
};

// Buffers the released network spec pairs with a size argument (docs/specs/d2rcore-compat/network.md, sections 3.2 and 3.23):
// 1012 takes (game, sender, packet, size) and 1134 takes (packet, size). Both read at most `size` bytes of the packet.
// 1012 returns before it touches the packet when size <= client_chat_min_size, and rejects an opcode other than
// packet_client_chat at byte 0 before it reads any more (network.md, section 3.2).
struct DeepRead {
    uint32_t ord;
    int arg;
    const char *field;
    size_t width = 1;
    const char *extent_const = nullptr;
};

// Known struct fields read or written past typical fixed-size argument dumps.
constexpr DeepRead kDeepReads[] = {
    {168, 0, "game.field.archive_request.build_info_path", 16},
    {168, 0, "game.field.archive_request.data_path", 16},
    {168, 0, "game.field.archive_request.app_id_backed", 1},
    {168, 0, "game.field.archive_request.static_config", 1},
    {1013, 0, "game.field.roster_record.name", 1},
    {1013, 0, "game.field.roster_record.alt_name", 1, "game.const.roster_alt_name_max"},
    {1013, 0, "game.field.roster_record.social_name", 1, "game.const.roster_social_name_max"},
    {1016, 0, "game.field.chat_data.dirty", 1},
    {1156, 0, "game.field.game.monster_regions", 8},
    {1181, 0, "game.field.tables.gems.count", 4},
    {1181, 0, "game.field.tables.items.count", 4},
    {1181, 0, "game.field.tables.gems.rows", 8},
    {1181, 0, "game.field.tables.items.rows", 8},
    {1182, 0, "game.field.tables.item_types.count", 4},
    {1182, 0, "game.field.tables.item_types.rows", 8},
    {1182, 0, "game.field.tables.item_type_relations", 8},
    {1182, 0, "game.field.tables.item_type_relations_wc", 8},
    {1207, 0, "game.field.BitStream.error", 4},
    {1209, 0, "game.field.BitStream.error", 4},
    {1223, 0, "game.field.tables.item_stat_cost_count", 8},
    {1223, 0, "game.field.tables.item_stat_cost_data", 8},
    {1223, 0, "game.field.tables.item_stat_desc_order", 24},
    {1224, 0, "game.field.Unit.dataCtx", 1},
    {1227, 1, "game.field.Unit.dataCtx", 1},
    {1228, 1, "game.field.Unit.dataCtx", 1},
    {1229, 0, "game.field.bit_reader.overflow", 4},
    {1230, 0, "game.field.Unit.dataCtx", 1},
    {1231, 1, "game.field.Unit.dataCtx", 1},
    {1232, 0, "game.field.unit.data_set", 4},
    {1233, 0, "game.field.unit.data_set", 4},
    {1234, 0, "game.field.unit.data_set", 4},
    {1237, 0, "game.field.BitStream.error", 4},
    {1238, 0, "game.field.BitStream.error", 4},
    {1242, 0, "game.field.Unit.dataCtx", 1},
    {1243, 0, "game.field.Unit.dataCtx", 1},
    {1244, 0, "game.field.Unit.dataCtx", 1},
    {1245, 0, "game.field.Unit.dataCtx", 1},
    {1249, 0, "game.field.Unit.dataCtx", 1},
    {1250, 0, "game.field.Unit.dataCtx", 1},
    {1252, 0, "game.field.Unit.dataCtx", 1},
    {1253, 0, "game.field.Unit.dataCtx", 1},
    {1254, 0, "game.field.Unit.dataCtx", 1},
    {1257, 0, "game.field.Unit.dataCtx", 1},
    {1258, 0, "game.field.Unit.dataCtx", 1},
    {1259, 0, "game.field.Unit.dataCtx", 1},
    {1261, 0, "game.field.Unit.dataCtx", 1},
    {1262, 0, "game.field.Unit.dataCtx", 1},
    {1267, 0, "game.field.Unit.dataCtx", 1},
    {1268, 0, "game.field.Unit.dataCtx", 1},
    {1269, 0, "game.field.Unit.dataCtx", 1},
    {1270, 0, "game.field.Unit.dataCtx", 1},
    {1271, 0, "game.field.Unit.dataCtx", 1},
    {1275, 0, "game.field.Unit.dataCtx", 1},
    {1277, 1, "game.field.Unit.dataCtx", 1},
    {1278, 0, "game.field.Unit.dataCtx", 1},
    {1279, 0, "game.field.Unit.dataCtx", 1},
    {1283, 0, "game.field.Unit.dataCtx", 1},
    {1284, 0, "game.field.Unit.dataCtx", 1},
    {1285, 0, "game.field.Unit.dataCtx", 1},
    {1287, 0, "game.field.Unit.dataCtx", 1},
    {1289, 0, "game.field.Unit.dataCtx", 1},
    {1290, 0, "game.field.Unit.dataCtx", 1},
    {1293, 0, "game.field.Unit.dataCtx", 1},
    {1294, 0, "game.field.Unit.dataCtx", 1},
    {1295, 0, "game.field.Unit.dataCtx", 1},
    {1295, 1, "game.field.Unit.dataCtx", 1},
    {1296, 0, "game.field.Unit.dataCtx", 1},
    {1297, 0, "game.field.Unit.dataCtx", 1},
    {1298, 1, "game.field.Unit.dataCtx", 1},
    {1299, 1, "game.field.Unit.dataCtx", 1},
    {1301, 1, "game.field.Unit.dataCtx", 1},
    {1319, 1, "game.field.Unit.dataCtx", 1},
    {1320, 0, "game.field.Unit.dataCtx", 1},
    {1323, 0, "game.field.Unit.dataCtx", 1},
    {1324, 0, "game.field.Unit.dataCtx", 1},
    {1325, 0, "game.field.Unit.dataCtx", 1},
    {1326, 0, "game.field.Unit.dataCtx", 1},
    {1330, 1, "game.field.Unit.dataCtx", 1},
    {1331, 0, "game.field.Unit.dataCtx", 1},
    {1334, 0, "game.field.Unit.dataCtx", 1},
    {1335, 0, "game.field.Unit.dataCtx", 1},
    {1338, 0, "game.field.Unit.dataCtx", 1},
    {1339, 0, "game.field.Unit.dataCtx", 1},
    {1358, 0, "game.field.packet_reader.state", 4},
    {1358, 0, "game.field.packet_reader.pending", 4},
};

// Scoped embedded pointer fields whose undumped targets classify a subsequent fault as unreplayable instead of crash.
struct EmbeddedPtr {
    uint32_t ord;
    int arg;
    const char *base_field;
    const char *field;
    const char *label;
    intptr_t fixed_offset = 0;
};

constexpr EmbeddedPtr kEmbeddedPtrs[] = {
    {0, -1, nullptr, "game.field.Unit.statList", nullptr},
    {0, -1, nullptr, "game.field.Unit.itemData", nullptr},
    {0, -1, nullptr, "game.field.Unit.inventory", nullptr},
    {0, -1, nullptr, "game.field.Unit.effects", nullptr},
    {0, -1, nullptr, "game.field.StatList.unit", nullptr},
    {0, -1, nullptr, "game.field.StatList.ownerUnit", nullptr},
    {0, -1, nullptr, "game.field.StatList.parent", nullptr},
    {0, -1, nullptr, "game.field.StatList.firstModifier", nullptr},
    {0, -1, nullptr, "game.field.StatList.secondModifierHead", nullptr},
    {0, -1, nullptr, "game.field.StatList.next", nullptr},
    {0, -1, nullptr, "game.field.StatList.prev", nullptr},
    {0, -1, nullptr, "game.field.StatList.baseStats", nullptr},
    {0, -1, nullptr, "game.field.StatList.fullStats", nullptr},
    {0, -1, nullptr, "game.field.StatList.changedKeys", nullptr},
    {0, -1, nullptr, "game.field.StatList.poisonSources", nullptr},
    {0, -1, nullptr, "game.field.MonsterData.monStatsRow", nullptr},
    {0, -1, nullptr, "game.field.Skill.row", nullptr},
    {0, -1, nullptr, "game.field.BitStream.buffer", nullptr},
    {0, -1, nullptr, "game.field.data_tables.stat_order", nullptr},
    {0, -1, nullptr, "game.field.data_tables.itemstatcost_names", nullptr},
    {4, 0, nullptr, nullptr, "arg0 CommandRegistration.name", 8},
    {4, 0, nullptr, nullptr, "arg0 CommandRegistration.description", 16},
    {4, 0, nullptr, nullptr, "arg0 CommandRegistration.usage", 40},
    {4, 0, nullptr, nullptr, "arg0 CommandRegistration.aliases", 48},
    {4, 0, nullptr, nullptr, "arg0 CommandRegistration.source", 56},
    {168, 0, nullptr, "game.field.archive_request.build_info_path", nullptr},
    {168, 0, nullptr, "game.field.archive_request.data_path", nullptr},
    {192, 0, nullptr, nullptr, "arg0 frame->begin"},
    {1031, 0, nullptr, "game.field.byte_span.begin", nullptr},
    {1044, 2, nullptr, nullptr, "arg2 *item"},
    {1044, -1, nullptr, "game.field.unit.data", nullptr},
    {1104, 1, nullptr, nullptr, "arg1 *cursor"},
    {1105, 1, nullptr, nullptr, "arg1 *cursor"},
    {1158, 0, nullptr, "game.field.unit.data", nullptr},
    {1174, 0, nullptr, "game.field.cube_rows_holder.rows", nullptr},
    {1174, -1, nullptr, "game.field.vector.data", nullptr},
    {1175, 0, nullptr, "game.field.vector.data", nullptr},
    {1175, 1, nullptr, "game.field.vector.data", nullptr},
    {1176, 0, "game.field.tc.entries", "game.field.vector.data", "game.field.tc.entries+vector.data"},
    {1177, 0, "game.field.tc.entries", "game.field.vector.data", "game.field.tc.entries+vector.data"},
    {1181, 0, nullptr, "game.field.tables.gems.rows", nullptr},
    {1181, 0, nullptr, "game.field.tables.items.rows", nullptr},
    {1182, 0, nullptr, "game.field.tables.item_types.rows", nullptr},
    {1182, 0, nullptr, "game.field.tables.item_type_relations", nullptr},
    {1183, 1, nullptr, "game.field.row_span.first", nullptr},
    {1183, 2, nullptr, "game.field.name_index.buckets", nullptr},
    {1201, 0, nullptr, "game.field.str_view.data", nullptr},
    {1203, 0, nullptr, "game.field.str_view.data", nullptr},
    {1204, 0, nullptr, "game.field.str_view.data", nullptr},
    {1207, 0, nullptr, "game.field.BitStream.buffer", nullptr},
    {1209, 0, nullptr, "game.field.BitStream.buffer", nullptr},
    {1223, 0, nullptr, "game.field.tables.item_stat_cost_data", nullptr},
    {1224, 2, nullptr, "game.field.StatList.baseStats", nullptr},
    {1227, 1, nullptr, "game.field.Unit.statList", nullptr},
    {1227, 2, nullptr, nullptr, "arg2 *cursor"},
    {1228, 2, nullptr, nullptr, "arg2 *cursor"},
    {1229, 0, nullptr, "game.field.BitStream.buffer", nullptr},
    {1230, 0, nullptr, "game.field.Unit.statList", nullptr},
    {1231, 2, nullptr, nullptr, "arg2 *cursor"},
    {1237, 0, nullptr, "game.field.BitStream.buffer", nullptr},
    {1238, 0, nullptr, "game.field.BitStream.buffer", nullptr},
    {1239, 1, nullptr, "game.field.row_span.first", nullptr},
    {1239, 2, nullptr, "game.field.name_index.buckets", nullptr},
    {1350, 1, nullptr, "game.field.level.outdoor", nullptr},
    {1351, 0, nullptr, "game.field.level.outdoor", nullptr},
    {1352, 1, nullptr, "game.field.level.outdoor", nullptr},
    {1353, 1, nullptr, "game.field.level.outdoor", nullptr},
    {1354, 1, nullptr, "game.field.level.outdoor", nullptr},
    {1354, 1, nullptr, "game.field.level.generator", nullptr},
    {1355, 1, nullptr, "game.field.outdoor_ctx.level", nullptr},
    {1355, 1, nullptr, "game.field.outdoor_ctx.grid", nullptr},
    {1355, -1, nullptr, "game.field.level.layout_flags", nullptr},
};

struct CursorSpan {
    uint32_t ord;
    int cursor_arg;
    int end_arg;
};

constexpr CursorSpan kCursorSpans[] = {
    {1104, 1, 2},
    {1105, 1, 2},
    {1227, 2, 3},
    {1228, 2, 3},
    {1231, 2, 3},
};

bool iequals_dump_cstr(const std::vector<uint8_t> &bytes, std::string_view want) {
    size_t len = 0;
    while (len < bytes.size() && bytes[len] != 0) ++len;
    if (len != want.size()) return false;
    for (size_t i = 0; i < len; ++i)
        if (std::tolower(static_cast<unsigned char>(bytes[i])) != std::tolower(static_cast<unsigned char>(want[i])))
            return false;
    return true;
}

constexpr SizedBuffer kSizedBuffers[] = {
    {1012, 2, 3, {-1, "game.const.client_chat_min_size"}, {-1, "game.const.packet_client_chat"}},
    {1134, 0, 1},
};

// The class the call is judged by: the ordinal's rule, else the signature's, else '?' (no prototype).
char return_class(uint32_t ord, const Proto *proto) {
    const OrdinalRule *rule = ordinal_rule(ord);
    if (rule && rule->ret) return rule->ret;
    return proto ? proto->ret : '?';
}

// The value of the size argument `arg`, in the width its class has (the upper bits of a 32-bit argument's register are noise).
std::optional<uint64_t> sized_arg_value(const Call &c, const Proto &proto, int arg) {
    if (arg < 0 || static_cast<size_t>(arg) >= proto.args.size()) return std::nullopt;
    const uint64_t v = c.a[static_cast<size_t>(arg)];
    switch (proto.args[static_cast<size_t>(arg)]) {
    case 'b': return v & 0xff;
    case 'h': return v & 0xffff;
    case 'i': return v & 0xffffffffULL;
    case 'q': return v;
    default: return std::nullopt;
    }
}

} // namespace

const OrdinalRule *ordinal_rule(uint32_t ord) {
    for (const OrdinalRule &r : kRules)
        if (r.ord == ord) return &r;
    return nullptr;
}

const PacketRule *packet_rule(uint32_t ord) {
    for (const PacketRule &r : kPacketRules)
        if (r.ord == ord) return &r;
    return nullptr;
}

const SizedBuffer *sized_buffer(uint32_t ord, int arg) {
    for (const SizedBuffer &r : kSizedBuffers)
        if (r.ord == ord && r.buf == arg) return &r;
    return nullptr;
}

std::vector<const char *> packet_rule_constants() {
    std::vector<const char *> names;
    for (const PacketRule &r : kPacketRules)
        for (const Bound *b : {&r.opcode, &r.length_offset, &r.min_length, &r.max_length})
            if (b->constant) names.push_back(b->constant);
    for (const SizedBuffer &r : kSizedBuffers)
        for (const Bound *b : {&r.min_size, &r.opcode})
            if (b->constant) names.push_back(b->constant);
    return names;
}

std::vector<const char *> replay_constant_names() {
    std::vector<const char *> names = packet_rule_constants();
    auto push_unique = [&](const char *n) {
        if (!n) return;
        for (const char *existing : names)
            if (std::strcmp(existing, n) == 0) return;
        names.push_back(n);
    };
    for (const DeepRead &r : kDeepReads) push_unique(r.extent_const);
    push_unique("game.const.tc_entry_element_size");
    push_unique("game.const.excel_field_stride");
    push_unique("game.const.excel_field_end");
    push_unique("game.const.UnitTypePlayer");
    push_unique("game.const.UnitTypeItem");
    return names;
}

std::vector<const char *> replay_field_names() {
    std::vector<const char *> names;
    auto push_unique = [&](const char *n) {
        if (!n) return;
        for (const char *existing : names)
            if (std::strcmp(existing, n) == 0) return;
        names.push_back(n);
    };
    for (const DeepRead &r : kDeepReads) push_unique(r.field);
    for (const EmbeddedPtr &e : kEmbeddedPtrs) {
        push_unique(e.base_field);
        push_unique(e.field);
    }
    push_unique("game.field.byte_span.end");
    push_unique("game.field.vector.count");
    push_unique("game.field.excel_field.type");
    push_unique("game.field.str_view.length");
    push_unique("game.field.object_data.interact_type");
    push_unique("game.field.object_data.interact_type_high");
    push_unique("game.field.outdoor.height_cells");
    push_unique("game.field.row_span.count");
    push_unique("game.field.Game.dataCtx");
    push_unique("game.field.Unit.type");
    return names;
}

std::string hex(uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%" PRIx64, v);
    return buf;
}

bool pointer_like(uint64_t v) { return v >= kPtrLo && v <= kPtrHi; }

const Shadow::Region *Shadow::find(uint64_t rec) const {
    auto it = regions_.upper_bound(rec);
    if (it == regions_.begin()) return nullptr;
    --it;
    return rec - it->second.base < it->second.len ? &it->second : nullptr;
}

bool Shadow::covers(uint64_t rec, size_t n) const {
    const Region *r = find(rec);
    return r && n <= r->len - (rec - r->base);
}

size_t Shadow::span_from(uint64_t rec) const {
    const Region *r = find(rec);
    return r ? static_cast<size_t>(r->len - (rec - r->base)) : 0;
}

uint64_t Shadow::translate(uint64_t rec) const {
    const Region *r = find(rec);
    return r ? addr(r->buf.get()) + (rec - r->base) : 0;
}

Shadow::Region *Shadow::make(uint64_t p, size_t n) {
    auto it = regions_.find(p);
    if (it != regions_.end()) {
        if (it->second.len >= n) return &it->second;
        retired_.push_back(std::move(it->second.buf));
        regions_.erase(it);
    }
    Region r;
    r.base = p;
    r.len = n;
    r.buf = std::make_unique<uint8_t[]>(std::max(n, kMinRegion));
    return &regions_.emplace(p, std::move(r)).first->second;
}

uint64_t Shadow::reserve(uint64_t p, size_t n) {
    if (covers(p, n)) return translate(p);
    return addr(make(p, n)->buf.get());
}

uint64_t Shadow::load(const Dump &d) {
    uint64_t local = reserve(d.p, d.bytes.size());
    if (!d.bytes.empty()) std::memcpy(reinterpret_cast<void *>(local), d.bytes.data(), d.bytes.size());
    return local;
}

void Shadow::begin_call() {
    for (auto &[base, r] : regions_) retired_.push_back(std::move(r.buf));
    regions_.clear();
}

void Shadow::store(uint64_t rec, const std::vector<uint8_t> &bytes) {
    Dump d{rec, bytes};
    load(d);
}

Engine::Engine(const ol_cr_export_table_t *exports, std::map<uint32_t, std::string> forwarders, const Protos &protos)
    : exports_(exports), forwarders_(std::move(forwarders)), protos_(protos) {
    void *p = mmap(nullptr, kOpaqueHandles * kOpaqueStride, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p != MAP_FAILED) opaque_base_ = addr(p);
}

Engine::~Engine() {
    if (opaque_base_) munmap(reinterpret_cast<void *>(opaque_base_), kOpaqueHandles * kOpaqueStride);
}

bool Engine::has_export(uint32_t ord) const { return ol_cr_export_table_find_by_ordinal(exports_, ord) != nullptr; }

bool Engine::opaque_handle(uint64_t a) const {
    return opaque_base_ && a >= opaque_base_ && a < opaque_base_ + kOpaqueHandles * kOpaqueStride;
}

// What a passthrough slot hands back for a recorded rax: a known handle, dumped memory, or a fresh opaque token.
uint64_t Engine::slot_return(uint64_t rec, char ret, bool *fresh) const {
    *fresh = false;
    if (!pointer_like(rec) || !(ret == 'p' || ret == 'q')) return rec;
    if (auto it = rec_to_ours_.find(rec); it != rec_to_ours_.end()) return it->second;
    if (uint64_t local = shadow_.translate(rec)) return local;
    if (!opaque_base_ || opaque_used_ >= kOpaqueHandles) return 0;
    *fresh = true;
    return opaque_base_ + opaque_used_ * kOpaqueStride;
}

Outcome Engine::judge_forward(const Call &c, const Proto *proto, char ret, const Packed &packed, const InvokeResult &r,
                              uint64_t slot_ret, bool fresh) {
    const Forwarded &fw = fake_game_forwarded();
    std::string slot = fw.slot;
    if (slot_ret == 0 && c.rax != 0)
        return {kUnreplayable, with_context(c, "forwarded to " + slot + "; no opaque handle left for the recorded return")};
    std::string args;
    size_t ni = 0, nf = 0, k = 0;
    for (const char *cls = fw.classes; *cls; ++cls, ++k) {
        const bool is_float = *cls == 'f';
        if (is_float && !proto) return {kUnreplayable, with_context(c, slot + " takes a float and there is no prototype to place one")};
        const uint64_t mask = *cls == 'b' ? 0xffULL
                            : *cls == 'h' ? 0xffffULL
                            : (*cls == 'i' || is_float) ? 0xffffffffULL
                                                        : ~0ULL;
        const uint64_t want = (is_float ? packed.floats[nf] : packed.ints[ni]) & mask;
        const uint64_t got = (is_float ? fw.floats[nf] : fw.args[ni]) & mask;
        (is_float ? nf : ni)++;
        if (want != got)
            args += (args.empty() ? "" : ", ") + std::string(is_float ? "float" : "arg") + std::to_string(k) + " core got " +
                    hex(want) + ", slot got " + hex(got);
    }
    if (fw.count > 1) args += (args.empty() ? "" : ", ") + std::string("called ") + std::to_string(fw.count) + " times";
    if (!args.empty()) return {kForwardArgsDiffer, with_context(c, slot + ": " + args)};

    const uint64_t mask = ret == 'b' ? 0xff : ret == 'h' ? 0xffff : (ret == 'i' || ret == 'B') ? 0xffffffffULL : ~0ULL;
    if (ret != 'v' && (r.rax & mask) != (slot_ret & mask))
        return {kDiffer, with_context(c, "forwarded to " + slot + " but returned " + hex(r.rax & mask) +
                                             " instead of the slot's " + hex(slot_ret & mask))};
    if (fresh) {
        rec_to_ours_[c.rax] = slot_ret;
        ours_to_rec_[slot_ret] = c.rax;
        ++opaque_used_;
    }
    return {kForwarded, with_context(c, slot)};
}

uint64_t Engine::resolve(uint64_t v) const {
    if (v == 0) return 0;
    if (uint64_t local = shadow_.translate(v)) return local;
    auto it = rec_to_ours_.find(v);
    return it == rec_to_ours_.end() ? 0 : it->second;
}

uint64_t Engine::resolve_embedded(uint64_t v) const { return pointer_like(v) ? resolve(v) : 0; }

std::optional<intptr_t> Engine::field_offset(const char *name) const {
    if (!name) return std::nullopt;
    if (auto it = fields_.find(name); it != fields_.end()) return it->second;
    for (const StatField &f : stat_fields_)
        if (std::strcmp(f.name, name) == 0) return f.offset;
    return std::nullopt;
}

void Engine::relocate_bytes(uint8_t *dst, const uint8_t *src, size_t n) const {
    for (size_t off = 0; off + 8 <= n; off += 8) {
        uint64_t rec = 0;
        std::memcpy(&rec, src + off, sizeof rec);
        if (uint64_t local = resolve_embedded(rec)) std::memcpy(dst + off, &local, sizeof local);
    }
}

void Engine::relocate_known_unaligned(uint32_t ord, int arg, uint8_t *dst, const uint8_t *src, size_t n) const {
    for (const EmbeddedPtr &e : kEmbeddedPtrs) {
        if (!((e.ord == 0 && stat_ords_.count(ord)) || e.ord == ord)) continue;
        if (e.arg >= 0 && arg >= 0 && e.arg != arg) continue;
        intptr_t off = e.fixed_offset;
        if (off < 0) continue;
        if (e.base_field) {
            auto bo = field_offset(e.base_field);
            if (!bo || *bo < 0 || off > INTPTR_MAX - *bo) continue;
            off += *bo;
        }
        if (e.field) {
            auto fo = field_offset(e.field);
            if (!fo || *fo < 0 || off > INTPTR_MAX - *fo) continue;
            off += *fo;
        }
        const size_t at = static_cast<size_t>(off);
        if (at % 8 == 0 || at > n || n - at < 8) continue;
        uint64_t rec = 0;
        std::memcpy(&rec, src + at, sizeof rec);
        if (uint64_t local = resolve_embedded(rec)) std::memcpy(dst + at, &local, sizeof local);
    }
}

void Engine::relocate_embedded_in_sub(const Dump &d, uint32_t ord) const {
    if (d.bytes.size() < 8) return;
    const uint64_t local_base = shadow_.translate(d.p);
    if (!local_base) return;
    auto *dst = reinterpret_cast<uint8_t *>(local_base);
    for (const EmbeddedPtr &e : kEmbeddedPtrs) {
        if (e.ord != ord || e.arg != -1) continue;
        intptr_t off = e.fixed_offset;
        if (off < 0) continue;
        if (e.base_field) {
            auto bo = field_offset(e.base_field);
            if (!bo || *bo < 0 || off > INTPTR_MAX - *bo) continue;
            off += *bo;
        }
        if (e.field) {
            auto fo = field_offset(e.field);
            if (!fo || *fo < 0 || off > INTPTR_MAX - *fo) continue;
            off += *fo;
        }
        const size_t at = static_cast<size_t>(off);
        if (at > d.bytes.size() || d.bytes.size() - at < 8) continue;
        uint64_t rec = 0;
        std::memcpy(&rec, d.bytes.data() + at, sizeof rec);
        if (uint64_t local = resolve_embedded(rec)) std::memcpy(dst + at, &local, sizeof local);
    }
}

void Engine::evict_freed_handles() {
    const auto freed = fake_game_take_freed();
    if (freed.empty() || ours_to_rec_.empty()) return;
    for (auto it = ours_to_rec_.begin(); it != ours_to_rec_.end();) {
        const uint64_t ours = it->first;
        bool evicted = false;
        for (const auto &[base, len] : freed) {
            if (ours >= base && ours - base < len) {
                evicted = true;
                break;
            }
        }
        if (evicted) {
            auto rit = rec_to_ours_.find(it->second);
            if (rit != rec_to_ours_.end() && rit->second == ours) rec_to_ours_.erase(rit);
            it = ours_to_rec_.erase(it);
        } else {
            ++it;
        }
    }
}

void Engine::capture(const Call &c) {
    shadow_.begin_call();
    std::vector<std::pair<uint64_t, uint64_t>> spans;
    auto add_span = [&](uint64_t p, size_t n) {
        if (n == 0 || p > ~uint64_t{0} - n) return;
        spans.emplace_back(p, p + n);
    };
    for (const auto &d : c.sub) add_span(d.p, d.bytes.size());
    for (const auto &[k, d] : c.in) add_span(d.p, d.bytes.size());
    for (const auto &[k, d] : c.hidden) add_span(d.p, d.bytes.size());
    for (const auto &[k, d] : c.out) add_span(d.p, d.bytes.size());
    for (const auto &[k, d] : c.hidden_out) add_span(d.p, d.bytes.size());

    // Ordinal 1344 computes (cursor - reader->base) inside one TXT buffer, so coalesce both into one region when base is dumped.
    bool txt_reader_contig = false;
    uint64_t txt_base = 0, txt_size = 0;
    bool txt_in_bounds = false;
    if (c.ord == 1344) {
        auto it_rsi = c.hidden.find("rsi");
        if (it_rsi != c.hidden.end() && it_rsi->second.bytes.size() >= kTxtReaderSize) {
            std::memcpy(&txt_base, it_rsi->second.bytes.data(), sizeof txt_base);
            std::memcpy(&txt_size, it_rsi->second.bytes.data() + 8, sizeof txt_size);
            auto covers_base = [&](const Dump &d) {
                return !d.bytes.empty() && d.p <= txt_base && txt_base - d.p < d.bytes.size();
            };
            bool has_base = false;
            for (const auto &d : c.sub) has_base = has_base || covers_base(d);
            for (const auto &[k, d] : c.in) has_base = has_base || covers_base(d);
            if (txt_base != 0 && has_base) {
                txt_reader_contig = true;
                auto it_cur = c.in.find(0);
                if (it_cur != c.in.end() && !it_cur->second.bytes.empty() && c.a[0] >= txt_base) {
                    const uint64_t off = c.a[0] - txt_base;
                    if (off < txt_size && off <= kMaxContiguousSpan &&
                        it_cur->second.bytes.size() <= kMaxContiguousSpan - off) {
                        add_span(txt_base, static_cast<size_t>(off + it_cur->second.bytes.size()));
                        txt_in_bounds = true;
                    }
                }
            }
        }
    }

    std::sort(spans.begin(), spans.end());
    for (size_t i = 0; i < spans.size();) {
        uint64_t lo = spans[i].first, hi = spans[i].second;
        size_t j = i + 1;
        while (j < spans.size() && spans[j].first <= hi) {
            if (spans[j].second > hi) hi = spans[j].second;
            ++j;
        }
        shadow_.reserve(lo, static_cast<size_t>(hi - lo));
        i = j;
    }

    auto copy_dump = [&](const Dump &d) {
        if (d.bytes.empty()) return;
        if (uint64_t local = shadow_.translate(d.p))
            std::memcpy(reinterpret_cast<void *>(local), d.bytes.data(), d.bytes.size());
    };
    for (const auto &d : c.sub) copy_dump(d);
    for (const auto &[k, d] : c.in) copy_dump(d);
    for (const auto &[k, d] : c.hidden) copy_dump(d);

    auto relocate_dump = [&](const Dump &d, int arg) {
        if (d.bytes.size() < 8) return;
        if (uint64_t local = shadow_.translate(d.p)) {
            auto *dst = reinterpret_cast<uint8_t *>(local);
            relocate_bytes(dst, d.bytes.data(), d.bytes.size());
            relocate_known_unaligned(c.ord, arg, dst, d.bytes.data(), d.bytes.size());
        }
    };
    // Stat lists relocate all sub pointers; other ordinals relocate only declared depth-2 fields so sub scalars stay intact.
    if (stat_ords_.count(c.ord))
        for (const auto &d : c.sub) relocate_dump(d, -1);
    else
        for (const auto &d : c.sub) relocate_embedded_in_sub(d, c.ord);
    for (const auto &[k, d] : c.in) relocate_dump(d, k);
    for (const auto &[k, d] : c.hidden) relocate_dump(d, -1);

    if (txt_reader_contig) {
        auto it_rsi = c.hidden.find("rsi");
        if (uint64_t local_rsi = shadow_.translate(it_rsi->second.p)) {
            const uint64_t clamped = txt_in_bounds ? std::min<uint64_t>(txt_size, shadow_.span_from(txt_base)) : 0;
            std::memcpy(reinterpret_cast<uint8_t *>(local_rsi) + 8, &clamped, sizeof clamped);
        }
    }
}

void Engine::note_unrecorded(const Call &c, RawPointers *raw) const {
    if (!raw) return;
    raw->unrecorded = 0;
    auto add = [&](uint64_t v, const char *name) {
        if (!pointer_like(v) || resolve(v) || raw->unrecorded == kUnrecordedPointers) return;
        for (uint32_t i = 0; i < raw->unrecorded; ++i)
            if (raw->unrecorded_value[i] == v) return;
        raw->unrecorded_value[raw->unrecorded] = v;
        raw->unrecorded_name[raw->unrecorded++] = name;
    };
    auto scan_at = [&](const Dump &d, intptr_t off, const char *name) {
        if (off < 0) return;
        const size_t at = static_cast<size_t>(off);
        if (at > d.bytes.size() || d.bytes.size() - at < 8) return;
        uint64_t v = 0;
        std::memcpy(&v, d.bytes.data() + at, sizeof v);
        add(v, name);
    };
    if (stat_ords_.count(c.ord)) {
        for (const StatField &f : stat_fields_) {
            if (!f.pointer) continue;
            for (const auto &[k, d] : c.in) scan_at(d, f.offset, f.name);
            for (const auto &d : c.sub) scan_at(d, f.offset, f.name);
        }
    }
    for (const EmbeddedPtr &e : kEmbeddedPtrs) {
        if (!((e.ord == 0 && stat_ords_.count(c.ord)) || e.ord == c.ord)) continue;
        intptr_t off = e.fixed_offset;
        if (off < 0) continue;
        if (e.base_field) {
            auto bo = field_offset(e.base_field);
            if (!bo || *bo < 0 || off > INTPTR_MAX - *bo) continue;
            off += *bo;
        }
        if (e.field) {
            auto fo = field_offset(e.field);
            if (!fo || *fo < 0 || off > INTPTR_MAX - *fo) continue;
            off += *fo;
        }
        const char *label = e.label ? e.label : e.field;
        if (e.arg >= 0) {
            if (auto it = c.in.find(e.arg); it != c.in.end()) scan_at(it->second, off, label);
        } else {
            for (const auto &[k, d] : c.in) scan_at(d, off, label);
            for (const auto &d : c.sub) scan_at(d, off, label);
        }
    }
}

// A grown array is a new block on both sides, so a replaced pointer matches one the core allocated; contents are not compared.
bool Engine::accept_allocated(const Dump &in, const std::vector<uint8_t> &recorded, std::vector<uint8_t> &want,
                              const uint8_t *ours) const {
    bool accepted = false;
    for (size_t off = 0; off + 8 <= want.size(); off += 8) {
        uint64_t got = 0, now = 0, before = 0;
        std::memcpy(&got, ours + off, sizeof got);
        if (!fake_game_allocated(got)) continue;
        std::memcpy(&now, recorded.data() + off, sizeof now);
        if (off + 8 <= in.bytes.size()) std::memcpy(&before, in.bytes.data() + off, sizeof before);
        if (!pointer_like(now) || now == before) continue;
        std::memcpy(want.data() + off, &got, sizeof got);
        accepted = true;
    }
    return accepted;
}

Engine::Prepared Engine::prepare(const Call &c, const Proto *proto, RawPointers *raw) {
    Prepared p;
    p.args = c.a;
    if (proto && proto->args.size() > c.recorded_args) {
        p.blocked = "prototype takes " + std::to_string(proto->args.size()) + " args; trace recorded " +
                    std::to_string(c.recorded_args);
        return p;
    }
    const OrdinalRule *rule = ordinal_rule(c.ord);
    std::string unresolved;
    for (int k = 0; k < kArgSlots; ++k) {
        if (rule && rule->hidden_reg && rule->hidden_arg == k) {
            auto it = c.hidden.find(rule->hidden_reg);
            if (it == c.hidden.end()) {
                p.blocked = rule->unreplayable ? rule->unreplayable : "missing hidden register dump";
                return p;
            }
            uint64_t local = resolve(it->second.p);
            if (local) {
                p.args[static_cast<size_t>(k)] = local;
                p.in_shadow[static_cast<size_t>(k)] = local == shadow_.translate(it->second.p);
            } else if (it->second.p != 0) {
                unresolved += (unresolved.empty() ? "" : ",") + std::string("hidden ") + rule->hidden_reg;
            }
            continue;
        }
        uint64_t v = c.a[static_cast<size_t>(k)];
        char cls = proto ? (static_cast<size_t>(k) < proto->args.size() ? proto->args[static_cast<size_t>(k)] : 0) : '?';
        if (cls == 'r') {
            p.blocked = "struct arg" + std::to_string(k) + " by hidden pointer (host ABI passes it by value)";
            return p;
        }
        // An argument the released spec documents as a pointer, though the capture typed it as an integer, is passed as it is;
        // a fault near it is then the game memory the trace did not dump, not a crash of the core. No other value gets this.
        const bool documented_ptr = rule && (rule->ptr_args >> k & 1u) && (cls == 'q' || cls == '?');
        if (documented_ptr && raw && pointer_like(v)) {
            raw->mask |= 1u << k;
            raw->value[static_cast<size_t>(k)] = v;
        }
        if (cls == 0 || cls == 'f' || cls == 'd' || cls == 'i' || cls == 'h' || cls == 'b' || cls == 'q') continue;
        bool dumped = c.in.count(k) || c.out.count(k);
        if (cls == '?' && !dumped && !(k < 4 && pointer_like(v))) continue;
        uint64_t local = resolve(v);
        if (local) {
            p.args[static_cast<size_t>(k)] = local;
            p.in_shadow[static_cast<size_t>(k)] = local == shadow_.translate(v);
        } else if (v != 0 && cls == 'p' && !pointer_unread(c, proto, k)) {
            unresolved += (unresolved.empty() ? "" : ",") + std::string("arg") + std::to_string(k);
        }
    }
    if (!unresolved.empty()) p.blocked = "ptr " + unresolved + " (no dump, not a known handle)";
    if (p.blocked.empty() && c.ord == 1344) {
        auto it_rsi = c.hidden.find("rsi");
        if (it_rsi == c.hidden.end() || it_rsi->second.bytes.size() < kTxtReaderSize) {
            p.blocked = "hidden rsi dump shorter than TxtRowReader";
            return p;
        }
        uint64_t txt_base = 0, txt_size = 0;
        std::memcpy(&txt_base, it_rsi->second.bytes.data(), sizeof txt_base);
        std::memcpy(&txt_size, it_rsi->second.bytes.data() + 8, sizeof txt_size);
        if (txt_base != 0 && !shadow_.translate(txt_base)) {
            p.blocked = "hidden rsi reader->base (no dump)";
            return p;
        }
        auto it_cur = c.in.find(0);
        if (txt_base != 0 && it_cur != c.in.end() && !it_cur->second.bytes.empty() && c.a[0] >= txt_base) {
            const uint64_t off = c.a[0] - txt_base;
            if (off < txt_size &&
                (off > kMaxContiguousSpan || it_cur->second.bytes.size() > kMaxContiguousSpan - off)) {
                p.blocked = "hidden rsi cursor offset exceeds contiguous shadow cap";
                return p;
            }
        }
    }
    if (p.blocked.empty()) p.blocked = deep_read_gap(c);
    if (p.blocked.empty()) p.blocked = pointer_arithmetic_gap(c, p);
    // A byte buffer the signature table calls a string was dumped up to its first NUL; the core may read past it. A
    // packet decoder the spec describes is judged by what it reads (packet_gap); any other such buffer has no known layout.
    for (int k = 0; p.blocked.empty() && k < kArgSlots; ++k) {
        auto dump = c.in.find(k);
        if (dump == c.in.end() || dump->second.bytes.empty()) continue;
        if (const PacketRule *packet = packet_rule(c.ord); packet && packet->arg == k) {
            p.blocked = packet_gap(*packet, dump->second);
        } else if (const SizedBuffer *sized = proto && (proto->byte_string_args >> k & 1u) ? sized_buffer(c.ord, k) : nullptr;
                   sized && sized_arg_value(c, *proto, sized->size)) {
            // The size argument says how much is read, so the dump is judged against it, NUL or not.
            p.blocked = sized_gap(*sized, c, *proto, dump->second);
        } else if (proto && (proto->byte_string_args >> k & 1u) && dump->second.bytes.back() == 0) {
            p.blocked = "arg" + std::to_string(k) + " is a byte buffer typed as a string; its dump stops at the first NUL";
        }
    }
    return p;
}

std::string Engine::deep_read_gap(const Call &c) const {
    for (const DeepRead &read : kDeepReads) {
        if (read.ord != c.ord) continue;
        if (read.arg < 0 || read.arg >= kArgSlots || c.a[static_cast<size_t>(read.arg)] == 0) continue;
        auto dump = c.in.find(read.arg);
        if (dump == c.in.end() || dump->second.bytes.empty()) continue;
        auto off = field_offset(read.field);
        if (!off || *off < 0) continue;
        size_t need = read.width;
        if (read.extent_const) {
            int extra = 0;
            if (bound_value({-1, read.extent_const}, &extra)) need += static_cast<size_t>(extra);
        }
        const size_t at = static_cast<size_t>(*off);
        const size_t len = dump->second.bytes.size();
        if (at >= len || len - at < need)
            return "arg" + std::to_string(read.arg) + " is dumped " + std::to_string(len) +
                   " bytes; the call reads " + read.field + " past them";
    }
    auto check_field_fit = [&](int arg, const char *field, size_t width) -> std::string {
        if (arg < 0 || arg >= kArgSlots || c.a[static_cast<size_t>(arg)] == 0) return "";
        auto dump = c.in.find(arg);
        if (dump == c.in.end() || dump->second.bytes.empty()) return "";
        auto off = field_offset(field);
        if (!off || *off < 0) return "";
        const size_t at = static_cast<size_t>(*off);
        const size_t len = dump->second.bytes.size();
        if (at >= len || len - at < width)
            return "arg" + std::to_string(arg) + " is dumped " + std::to_string(len) +
                   " bytes; the call reads " + field + " past them";
        return "";
    };
    if (c.ord == 1328 && c.a[0] != 0 && c.a[1] != 0) {
        if (std::string why = check_field_fit(0, "game.field.Game.dataCtx", 1); !why.empty()) return why;
    }
    if (c.ord == 1332 && c.a[0] != 0 && c.a[2] != 0) {
        if (std::string why = check_field_fit(2, "game.field.Unit.type", 4); !why.empty()) return why;
        auto ut_off = field_offset("game.field.Unit.type");
        auto read_unit_type = [&](int arg, int32_t *out) -> bool {
            if (!ut_off || *ut_off < 0) return false;
            auto it = c.in.find(arg);
            if (it == c.in.end()) return false;
            const size_t at = static_cast<size_t>(*ut_off);
            if (at > it->second.bytes.size() || it->second.bytes.size() - at < sizeof(*out)) return false;
            std::memcpy(out, it->second.bytes.data() + at, sizeof(*out));
            return true;
        };
        int item_kind = 0, player_kind = 0;
        int32_t itype = 0, utype = 0;
        const bool item_not_item = bound_value({-1, "game.const.UnitTypeItem"}, &item_kind) &&
                                   read_unit_type(2, &itype) && itype != item_kind;
        if (!item_not_item) {
            if (c.a[1] != 0) {
                if (std::string why = check_field_fit(1, "game.field.Unit.type", 4); !why.empty()) return why;
                const bool non_player = bound_value({-1, "game.const.UnitTypePlayer"}, &player_kind) &&
                                        read_unit_type(1, &utype) && utype != player_kind;
                if (!non_player) return "";
            }
            if (std::string why = check_field_fit(0, "game.field.Game.dataCtx", 1); !why.empty()) return why;
        }
    }
    if (c.ord == 1038) {
        auto d_name = c.in.find(1);
        auto d_fields = c.in.find(4);
        if (d_name != c.in.end() && d_fields != c.in.end() && !d_fields->second.bytes.empty() &&
            (iequals_dump_cstr(d_name->second.bytes, "cubemain") || iequals_dump_cstr(d_name->second.bytes, "cubeserver"))) {
            int stride = 0, end_val = 0;
            auto type_off = field_offset("game.field.excel_field.type");
            if (type_off && *type_off >= 0 && bound_value({-1, "game.const.excel_field_stride"}, &stride) && stride > 0 &&
                bound_value({-1, "game.const.excel_field_end"}, &end_val)) {
                const auto &b = d_fields->second.bytes;
                const size_t toff = static_cast<size_t>(*type_off);
                bool found_end = false;
                for (size_t pos = 0; pos <= b.size() && b.size() - pos >= toff + 4; pos += static_cast<size_t>(stride)) {
                    int32_t kind = 0;
                    std::memcpy(&kind, b.data() + pos + toff, sizeof kind);
                    if (kind == end_val) {
                        found_end = true;
                        break;
                    }
                }
                if (!found_end)
                    return "arg4 is dumped " + std::to_string(b.size()) +
                           " bytes; the cube field list end entry lies past them";
            }
        }
    }
    return "";
}

std::string Engine::pointer_arithmetic_gap(const Call &c, const Prepared &p) const {
    auto read_u64 = [](const std::vector<uint8_t> &b, intptr_t off, uint64_t *out) {
        if (off < 0) return false;
        const size_t at = static_cast<size_t>(off);
        if (at > b.size() || b.size() - at < 8) return false;
        std::memcpy(out, b.data() + at, sizeof *out);
        return true;
    };
    if (c.ord == 4 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        if (it0 != c.in.end() && !it0->second.bytes.empty()) {
            const auto &b = it0->second.bytes;
            if (b.size() < 4)
                return "arg0 is dumped " + std::to_string(b.size()) + " bytes; CommandRegistration.structSize lies past them";
            uint32_t struct_size = 0;
            std::memcpy(&struct_size, b.data(), sizeof struct_size);
            if (struct_size >= 40) {
                if (b.size() < 40)
                    return "arg0 is dumped " + std::to_string(b.size()) + " bytes; CommandRegistration needs 40";
                uint64_t callback = 0, name_p = 0;
                if (read_u64(b, 24, &callback) && callback != 0 && read_u64(b, 8, &name_p) && name_p != 0) {
                    const uint32_t need = std::min<uint32_t>(struct_size, 72);
                    if (b.size() < need)
                        return "arg0 is dumped " + std::to_string(b.size()) + " bytes; CommandRegistration needs " +
                               std::to_string(need);
                    const struct {
                        uint32_t min_size;
                        intptr_t off;
                        const char *label;
                    } cmd_fields[] = {
                        {40, 8, "arg0 CommandRegistration.name"},
                        {40, 16, "arg0 CommandRegistration.description"},
                        {48, 40, "arg0 CommandRegistration.usage"},
                        {56, 48, "arg0 CommandRegistration.aliases"},
                        {64, 56, "arg0 CommandRegistration.source"},
                    };
                    for (const auto &f : cmd_fields) {
                        uint64_t ptr = 0;
                        if (struct_size >= f.min_size && read_u64(b, f.off, &ptr) && pointer_like(ptr) && !resolve(ptr))
                            return std::string("read game memory the trace did not dump, through ") + f.label;
                    }
                }
            }
        }
    }
    if (c.ord == 1044 && c.a[2] != 0) {
        auto it2 = c.in.find(2);
        if (it2 != c.in.end()) {
            uint64_t item = 0;
            if (read_u64(it2->second.bytes, 0, &item) && pointer_like(item) && !resolve(item))
                return "read game memory the trace did not dump, through arg2 *item";
        }
    }
    if ((c.ord == 1207 || c.ord == 1209 || c.ord == 1229 || c.ord == 1237 || c.ord == 1238) && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto fb = field_offset("game.field.BitStream.buffer");
        if (it0 != c.in.end() && fb) {
            uint64_t buf = 0;
            if (read_u64(it0->second.bytes, *fb, &buf) && pointer_like(buf) && !resolve(buf))
                return "read game memory the trace did not dump, through game.field.BitStream.buffer";
        }
    }
    if (c.ord == 1176 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto ev = field_offset("game.field.tc.entries");
        auto dd = field_offset("game.field.vector.data");
        if (it0 != c.in.end() && ev && dd && *ev >= 0 && *dd >= 0 && *ev <= INTPTR_MAX - *dd) {
            uint64_t rec_data = 0;
            if (read_u64(it0->second.bytes, *ev + *dd, &rec_data) && rec_data != 0 && !shadow_.translate(rec_data))
                return "read game memory the trace did not dump, through game.field.tc.entries+vector.data";
        }
    }
    if (c.ord == 1177 && c.a[0] != 0 && c.a[1] != 0) {
        auto it0 = c.in.find(0);
        auto ev = field_offset("game.field.tc.entries");
        auto dd = field_offset("game.field.vector.data");
        auto cc = field_offset("game.field.vector.count");
        if (it0 != c.in.end() && !it0->second.bytes.empty() && ev && dd && cc && *ev >= 0 && *dd >= 0 && *cc >= 0 &&
            *ev <= INTPTR_MAX - *dd && *ev <= INTPTR_MAX - *cc) {
            const size_t data_off = static_cast<size_t>(*ev + *dd);
            const size_t cnt_off = static_cast<size_t>(*ev + *cc);
            const auto &b = it0->second.bytes;
            if (data_off > b.size() || b.size() - data_off < 8)
                return "arg0 is dumped " + std::to_string(b.size()) + " bytes; tc.entries.data lies past them";
            if (cnt_off > b.size() || b.size() - cnt_off < 8)
                return "arg0 is dumped " + std::to_string(b.size()) + " bytes; tc.entries.count lies past them";
            uint64_t rec_data = 0;
            int64_t cnt = 0;
            std::memcpy(&rec_data, b.data() + data_off, sizeof rec_data);
            std::memcpy(&cnt, b.data() + cnt_off, sizeof cnt);
            if (rec_data != 0) {
                const uint64_t local_data = shadow_.translate(rec_data);
                if (!local_data) return "arg0 tc.entries.data (no dump; needed for entry offset)";
                const uint64_t local_e = p.args[1];
                if (c.a[1] >= rec_data) {
                    const uint64_t delta = c.a[1] - rec_data;
                    if (local_e < local_data || (local_e - local_data) != delta)
                        return "arg0 tc.entries.data and arg1 are not in one contiguous shadow dump";
                    int es = 0;
                    if (cnt > 0 && bound_value({-1, "game.const.tc_entry_element_size"}, &es) && es > 0) {
                        const uint64_t ucnt = static_cast<uint64_t>(cnt);
                        const uint64_t ues = static_cast<uint64_t>(es);
                        if (ucnt > ~size_t{0} / ues || !shadow_.covers(rec_data, static_cast<size_t>(ucnt * ues)))
                            return "arg0 tc.entries array is only partially dumped";
                    }
                }
            }
        }
    }
    if ((c.ord == 1201 || c.ord == 1204) && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto fd = field_offset("game.field.str_view.data");
        auto fl = field_offset("game.field.str_view.length");
        if (it0 != c.in.end() && fd && fl) {
            uint64_t kd = 0, kl = 0;
            if (read_u64(it0->second.bytes, *fd, &kd) && read_u64(it0->second.bytes, *fl, &kl) &&
                pointer_like(kd) && kl > 0 && !resolve(kd))
                return "read game memory the trace did not dump, through game.field.str_view.data";
        }
    }
    if (c.ord == 1158 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto fd = field_offset("game.field.unit.data");
        if (it0 != c.in.end() && fd && field_offset("game.field.object_data.interact_type") &&
            field_offset("game.field.object_data.interact_type_high")) {
            uint64_t data = 0;
            if (read_u64(it0->second.bytes, *fd, &data) && pointer_like(data) && !resolve(data))
                return "read game memory the trace did not dump, through game.field.unit.data";
        }
    }
    if (c.ord == 1174 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto fr = field_offset("game.field.cube_rows_holder.rows");
        if (it0 != c.in.end() && fr) {
            uint64_t rows = 0;
            if (read_u64(it0->second.bytes, *fr, &rows) && pointer_like(rows) && !resolve(rows))
                return "read game memory the trace did not dump, through game.field.cube_rows_holder.rows";
        }
    }
    if ((c.ord == 1183 || c.ord == 1239) && c.a[1] != 0) {
        auto it1 = c.in.find(1);
        auto ff = field_offset("game.field.row_span.first");
        auto fc = field_offset("game.field.row_span.count");
        if (it1 != c.in.end() && ff && fc) {
            uint64_t first = 0, count = 0;
            if (read_u64(it1->second.bytes, *ff, &first) && read_u64(it1->second.bytes, *fc, &count) &&
                pointer_like(first) && static_cast<int64_t>(count) > 0 && !resolve(first))
                return "read game memory the trace did not dump, through game.field.row_span.first";
        }
    }
    if (c.ord == 1223 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto fd = field_offset("game.field.tables.item_stat_cost_data");
        auto fc = field_offset("game.field.tables.item_stat_cost_count");
        if (it0 != c.in.end() && fd && fc) {
            uint64_t base = 0, rows = 0;
            if (read_u64(it0->second.bytes, *fd, &base) && read_u64(it0->second.bytes, *fc, &rows) &&
                pointer_like(base) && rows > 0 && rows <= 32768 && !resolve(base))
                return "read game memory the trace did not dump, through game.field.tables.item_stat_cost_data";
        }
    }
    if ((c.ord == 1351 || c.ord == 1352 || c.ord == 1353 || c.ord == 1354) && field_offset("game.field.outdoor.height_cells")) {
        const int arg = c.ord == 1351 ? 0 : 1;
        auto it = c.in.find(arg);
        auto fo = field_offset("game.field.level.outdoor");
        if (c.a[static_cast<size_t>(arg)] != 0 && it != c.in.end() && fo) {
            uint64_t outdoor = 0;
            if (read_u64(it->second.bytes, *fo, &outdoor) && pointer_like(outdoor) && !resolve(outdoor))
                return "read game memory the trace did not dump, through game.field.level.outdoor";
        }
    }
    if (c.ord == 1355 && c.a[1] != 0 && c.a[2] != 0 && c.a[3] != 0) {
        auto it1 = c.in.find(1);
        auto fl = field_offset("game.field.outdoor_ctx.level");
        auto fg = field_offset("game.field.outdoor_ctx.grid");
        if (it1 != c.in.end() && fl && fg) {
            uint64_t level = 0, grid = 0;
            if (read_u64(it1->second.bytes, *fl, &level) && read_u64(it1->second.bytes, *fg, &grid) &&
                level != 0 && grid != 0) {
                if (pointer_like(level) && !resolve(level))
                    return "read game memory the trace did not dump, through game.field.outdoor_ctx.level";
                if (pointer_like(grid) && !resolve(grid))
                    return "read game memory the trace did not dump, through game.field.outdoor_ctx.grid";
            }
        }
    }
    for (const CursorSpan &span : kCursorSpans) {
        if (span.ord != c.ord) continue;
        auto it = c.in.find(span.cursor_arg);
        const uint64_t rec_end = c.a[static_cast<size_t>(span.end_arg)];
        if (it == c.in.end() || it->second.bytes.size() < 8 || rec_end == 0) continue;
        uint64_t rec_cur = 0;
        std::memcpy(&rec_cur, it->second.bytes.data(), sizeof rec_cur);
        if (rec_cur == 0 || rec_end < rec_cur) continue;
        const uint64_t len = rec_end - rec_cur;
        const uint64_t local_cur = shadow_.translate(rec_cur);
        if (!local_cur)
            return "arg" + std::to_string(span.cursor_arg) + " *cursor (no dump; needed for cursor..end range)";
        const uint64_t local_end = p.args[static_cast<size_t>(span.end_arg)];
        if ((len > 0 && (len > ~size_t{0} || !shadow_.covers(rec_cur, static_cast<size_t>(len)))) ||
            local_end < local_cur || (local_end - local_cur) != len)
            return "arg" + std::to_string(span.cursor_arg) + " *cursor..end span is not contiguously dumped";
    }
    if (c.ord == 192 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        if (it0 != c.in.end() && it0->second.bytes.size() >= 16) {
            uint64_t rec_begin = 0, rec_end = 0;
            std::memcpy(&rec_begin, it0->second.bytes.data(), sizeof rec_begin);
            std::memcpy(&rec_end, it0->second.bytes.data() + 8, sizeof rec_end);
            if (rec_begin != 0 && rec_end > rec_begin) {
                const uint64_t len = rec_end - rec_begin;
                const uint64_t local_begin = shadow_.translate(rec_begin);
                if (!local_begin) return "arg0 frame->begin (no dump; needed for packet span)";
                const uint64_t local_end = resolve_embedded(rec_end);
                if (len > ~size_t{0} || !shadow_.covers(rec_begin, static_cast<size_t>(len)) ||
                    local_end < local_begin || (local_end - local_begin) != len)
                    return "arg0 frame begin..end is not contiguously dumped";
            }
        }
    }
    if (c.ord == 1031 && c.a[0] != 0) {
        auto it0 = c.in.find(0);
        auto fb = field_offset("game.field.byte_span.begin");
        auto fe = field_offset("game.field.byte_span.end");
        if (it0 != c.in.end() && fb && fe && *fb >= 0 && *fe >= 0) {
            const auto &b = it0->second.bytes;
            const size_t ob = static_cast<size_t>(*fb);
            const size_t oe = static_cast<size_t>(*fe);
            if (ob <= b.size() && b.size() - ob >= 8 && oe <= b.size() && b.size() - oe >= 8) {
                uint64_t rec_begin = 0, rec_end = 0;
                std::memcpy(&rec_begin, b.data() + ob, sizeof rec_begin);
                std::memcpy(&rec_end, b.data() + oe, sizeof rec_end);
                if (rec_begin != 0 && rec_end > rec_begin) {
                    const uint64_t len = rec_end - rec_begin;
                    const uint64_t local_begin = shadow_.translate(rec_begin);
                    if (!local_begin) return "arg0 byte_span.begin (no dump; needed for packet span)";
                    const uint64_t local_end = resolve_embedded(rec_end);
                    if (len > ~size_t{0} || !shadow_.covers(rec_begin, static_cast<size_t>(len)) ||
                        local_end < local_begin || (local_end - local_begin) != len)
                        return "arg0 byte_span begin..end is not contiguously dumped";
                }
            }
        }
    }
    return "";
}

// True when the call reads none of the pointer argument `arg`: it returns on a null guard argument first, its size argument is 0,
// or its size is at or below the bound minimum the decoder rejects on before it touches the buffer.
bool Engine::pointer_unread(const Call &c, const Proto *proto, int arg) const {
    if (const OrdinalRule *rule = ordinal_rule(c.ord); rule && rule->null_guard >= 0 && rule->null_guard != arg &&
                                                      c.a[static_cast<size_t>(rule->null_guard)] == 0)
        return true;
    const SizedBuffer *sized = proto ? sized_buffer(c.ord, arg) : nullptr;
    if (!sized) return false;
    const std::optional<uint64_t> size = sized_arg_value(c, *proto, sized->size);
    if (!size) return false;
    int bound = 0;
    return *size == 0 || (bound_value(sized->min_size, &bound) && *size <= static_cast<uint64_t>(bound));
}

// The number a bound stands for: its fixed value, or its game constant when the bindings supplied one.
bool Engine::bound_value(const Bound &b, int *out) const {
    if (b.fixed >= 0) return *out = b.fixed, true;
    if (b.constant) {
        if (auto it = constants_.find(b.constant); it != constants_.end() && it->second >= 0 && it->second < (1 << 20))
            return *out = static_cast<int>(it->second), true;
    }
    return false;
}

// "" when every byte the decoder reads for this packet is in the dump, else what lies beyond it.
std::string Engine::packet_gap(const PacketRule &rule, const Dump &dump) const {
    const std::vector<uint8_t> &d = dump.bytes;
    const std::string where = "arg" + std::to_string(rule.arg) + " is a packet and its dump holds " + std::to_string(d.size()) +
                              " byte" + (d.size() == 1 ? "" : "s") + "; ";
    auto value = [&](const Bound &b, int *out, std::string *missing) {
        if (bound_value(b, out)) return true;
        if (b.constant) *missing += (missing->empty() ? "" : ", ") + std::string(b.constant);
        return false;
    };
    std::string missing;
    int opcode = 0, len_at = 0, min_len = 0, max_len = 0;
    const bool have_opcode = value(rule.opcode, &opcode, &missing);
    const bool have_len_at = value(rule.length_offset, &len_at, &missing);
    // A missing minimum or maximum leaves that side of the length check open; the opcode and the offset are needed.
    std::string ignored;
    const bool have_min = value(rule.min_length, &min_len, &ignored);
    const bool have_max = value(rule.max_length, &max_len, &ignored);
    auto needs_layout = [&] { return where + "its layout needs " + missing + ", which no bindings table supplied"; };
    if (!have_opcode) return needs_layout();
    if (d.empty()) return where + "the opcode byte was not captured";
    // A decoder that checks the opcode first rejects a wrong one from byte 0 alone, whatever the layout constants are.
    if (!rule.length_first && d[0] != opcode) return "";
    if (!have_len_at) return needs_layout();
    auto length_byte_missing = [&] {
        return where + "the length byte at +" + std::to_string(len_at) + " lies beyond the dump";
    };
    // The decoder that reads the length before the opcode needs that byte whatever the opcode is.
    if (rule.length_first && d.size() <= static_cast<size_t>(len_at)) return length_byte_missing();
    if (d[0] != opcode) return "";
    if (d.size() <= static_cast<size_t>(len_at)) return length_byte_missing();
    const int length = d[static_cast<size_t>(len_at)];
    if ((have_min && length < min_len) || (have_max && length > max_len)) return "";
    const size_t need = std::max<size_t>(static_cast<size_t>(length), static_cast<size_t>(len_at) + 1);
    if (d.size() < need)
        return where + "the packet declares " + std::to_string(length) + " bytes, past the dump";
    return "";
}

// "" when the dump covers the bytes the call is told to read, else how far its size argument reaches past the dump.
std::string Engine::sized_gap(const SizedBuffer &rule, const Call &c, const Proto &proto, const Dump &dump) const {
    const uint64_t size = *sized_arg_value(c, proto, rule.size);
    if (size <= dump.bytes.size()) return "";
    // A documented early exit decides the call before the declared size is read: a size at or below the minimum touches none
    // of the buffer, and a wrong opcode is rejected from byte 0 alone, so the missing payload cannot matter.
    int bound = 0;
    if (bound_value(rule.min_size, &bound) && size <= static_cast<uint64_t>(bound)) return "";
    if (!dump.bytes.empty() && bound_value(rule.opcode, &bound) && dump.bytes[0] != static_cast<uint8_t>(bound)) return "";
    return "arg" + std::to_string(rule.buf) + " is a byte buffer typed as a string whose dump holds " +
           std::to_string(dump.bytes.size()) + " byte" + (dump.bytes.size() == 1 ? "" : "s") + ", and its size argument (arg" +
           std::to_string(rule.size) + ") reads " + std::to_string(size);
}

std::string Engine::compare_ptr(uint64_t rec, uint64_t ours) {
    if (rec == 0 || ours == 0)
        return rec == ours ? "" : (rec == 0 ? "ptr: recorded null, replay non-null" : "ptr: recorded non-null, replay null");
    if (uint64_t local = shadow_.translate(rec))
        return local == ours ? "" : "ptr: recorded points into dumped game memory, replay returned another object";
    if (auto it = rec_to_ours_.find(rec); it != rec_to_ours_.end()) {
        if (it->second == ours) return "";
        if (fake_game_allocated_this_call(ours) && !ours_to_rec_.count(ours)) {
            ours_to_rec_.erase(it->second);
            it->second = ours;
            ours_to_rec_[ours] = rec;
            return "";
        }
        return "ptr: recorded handle maps to a different replay object";
    }
    if (auto it = ours_to_rec_.find(ours); it != ours_to_rec_.end())
        return "ptr: replay returned an object already mapped to another recorded handle";
    rec_to_ours_[rec] = ours;
    ours_to_rec_[ours] = rec;
    return "";
}

std::string Engine::compare_ret(const Call &c, char ret, const InvokeResult &r) {
    auto masked = [&](uint64_t mask, const char *what) -> std::string {
        if ((c.rax & mask) == (r.rax & mask)) return "";
        return std::string(what) + ": want " + hex(c.rax & mask) + " got " + hex(r.rax & mask);
    };
    switch (ret) {
    case 'v': return "";
    case 'b': return masked(0xff, "ret8");
    case 'B': {
        const uint32_t got32 = static_cast<uint32_t>(r.rax);
        if ((got32 & 0xffffff00u) != 0) return "ret32: upper bits nonzero (got " + hex(got32) + ")";
        if (got32 > 1u) return "ret32: non-bool value (got " + hex(got32) + ")";
        return masked(0xff, "ret8");
    }
    case 'h': return masked(0xffff, "ret16");
    case 'i': return masked(0xffffffffULL, "ret32");
    case 'q': return masked(~0ULL, "rax");
    case 'p':
        // Correspondence is for pointers; a value that cannot be one must match exactly.
        if (c.rax == 0 || r.rax == 0 || (pointer_like(c.rax) && pointer_like(r.rax))) return compare_ptr(c.rax, r.rax);
        return masked(~0ULL, "ptr");
    case 'f':
    case 'd': {
        uint64_t mask = ret == 'f' ? 0xffffffffULL : ~0ULL;
        if ((c.x0 & mask) == (r.x0 & mask)) return "";
        return std::string("x0: want ") + hex(c.x0 & mask) + " got " + hex(r.x0 & mask);
    }
    default:
        break;
    }
    if (c.rax == r.rax) return "";
    std::string d = "rax: want " + hex(c.rax) + " got " + hex(r.rax);
    if ((c.rax & 0xffffffffULL) == (r.rax & 0xffffffffULL)) d += " (low 32 bits match; no prototype)";
    return d;
}

std::string with_context(const Call &c, std::string detail) {
    if (c.depth <= 0) return detail;
    std::string s = "reentrant depth " + std::to_string(c.depth);
    if (c.parent_seq) s += " in seq " + std::to_string(*c.parent_seq);
    return detail.empty() ? s : s + "; " + detail;
}

std::optional<Outcome> Engine::preflight(const Call &c) const {
    auto out = [&](std::string_view status, std::string detail) {
        return Outcome{status, with_context(c, std::move(detail))};
    };
    if (auto f = forwarders_.find(c.ord); f != forwarders_.end())
        return out(kUnreplayable, "forwarder " + f->second);
    if (!ol_cr_export_table_find_by_ordinal(exports_, c.ord)) return out(kUnimplemented, "no export in the open core");
    const OrdinalRule *rule = ordinal_rule(c.ord);
    if (rule && rule->hidden_reg) {
        if (!c.hidden.count(rule->hidden_reg)) return out(kUnreplayable, rule->unreplayable);
    } else if (rule && rule->unreplayable) {
        return out(kUnreplayable, rule->unreplayable);
    }
    if (rule && rule->unreplayable_if_true && (c.rax & 0xff) != 0) return out(kUnreplayable, rule->unreplayable_if_true);
    if (const Proto *given = rule && rule->args ? protos_.find(c.ord) : nullptr;
        given && (given->args != rule->args || given->ret != rule->ret))
        return out(kUnreplayable, "prototype mismatch: the trace's " + given->args + "->" + std::string(1, given->ret) +
                                      " is not the known " + rule->args + "->" + std::string(1, rule->ret));
    if (!c.ret_error.empty()) return out(kUnreplayable, c.ret_error + " (call not run)");
    return std::nullopt;
}

std::optional<Outcome> Engine::settle(const Call &c) {
    auto pre = preflight(c);
    // A call that returned (no unwind) with a success, or whose return record is malformed (success unknown), prepared the game.
    if (pre) {
        const OrdinalRule *rule = ordinal_rule(c.ord);
        if (rule && rule->prepares_game && c.unwind.empty() && (!c.ret_error.empty() || (c.has_ret && (c.rax & 0xff) != 0)))
            prepare_unreplayed_ = true;
    }
    return pre;
}

const std::string *Engine::registration_miss(uint32_t ord) const {
    auto it = registration_misses_.find(ord);
    return it == registration_misses_.end() ? nullptr : &it->second;
}

Outcome Engine::step(const Call &c, RawPointers *raw) {
    Outcome o = step_call(c, raw);
    const OrdinalRule *rule = ordinal_rule(c.ord);
    // Only an agreement is in doubt: a difference is real whatever state the replay lacks.
    if (!rule || !rule->needs_prepared_game || !prepare_unreplayed_ || (o.status != kMatch && o.status != kFakeAgrees)) return o;
    std::string detail = "needs_game_registration: the recording had a PrepareGame success the replay cannot reproduce, so this call ran"
                         " an unprepared core (then " + std::string(o.status);
    if (!o.detail.empty()) detail += ": " + o.detail;
    o.status = kNeedsGameRegistration;
    o.detail = detail + ")";
    return o;
}

// The pass rule for a recorded graph: return value, reached lists, flags, base and full arrays, and callback sequence.
Outcome Engine::step_graph(const Call &c, const Graph &in, const GraphExport &graph, RawPointers *raw) {
    size_t stat_gains = 0;
    auto out = [&](std::string_view status, std::string detail) {
        Outcome o{status, with_context(c, std::move(detail))};
        o.stat_gains = stat_gains;
        return o;
    };
    if (!c.unwind.empty()) return out(kUnreplayable, "recorded call unwound (" + c.unwind + "); no return graph to judge");
    if (!c.has_ret) return out(kUnreplayable, "no ret record");
    auto after = graphs_->out.find(c.seq);
    if (after == graphs_->out.end()) return out(kUnreplayable, "no return graph");
    if (std::string why = graph_memory_.build(in, after->second, graph_layout_, callback_forwards_); !why.empty()) return out(kUnreplayable, why);

    const Proto proto{graph.args, graph.ret};
    if (proto.args.size() > c.recorded_args) return out(kUnreplayable, "the trace recorded too few args");
    std::array<uint64_t, kArgSlots> args = c.a;
    for (auto [arg, local] : {std::pair{graph.unit_arg, &GraphMemory::unit}, std::pair{graph.list_arg, &GraphMemory::list}}) {
        if (arg < 0) continue;
        const auto k = static_cast<size_t>(arg);
        args[k] = (graph_memory_.*local)(c.a[k]);
        if (c.a[k] && !args[k]) return out(kUnreplayable, "arg" + std::to_string(arg) + " is not in the entry graph");
    }

    const std::vector<CallbackCall> expected = recorded_callbacks(*graphs_, in, c.seq);
    const bool changed = !expected.empty() || graph_changed(in, after->second, graph_layout_);
    void *fn = ol_cr_export_table_find_by_ordinal(exports_, c.ord);
    fake_game_begin_call(0);
    // A refused decrease is the only unchanged, false-returning outcome the game's block check explains.
    fake_game_begin_graph_call({!changed && (c.rax & 0xff) == 0, time_of_day_answers(*graphs_, in, c.seq, graph_memory_),
                                graph_memory_.callback_forwards()});
    if (raw) {
        raw->unrecorded = 0;
        for (const auto &[token, field] : graph_memory_.guards()) {
            if (raw->unrecorded == kUnrecordedPointers) break;
            raw->unrecorded_value[raw->unrecorded] = token;
            raw->unrecorded_name[raw->unrecorded++] = field;
        }
    }
    const InvokeResult r = invoke(fn, pack_args(&proto, args, c.x), proto.ret);
    if (raw) raw->mask = raw->unrecorded = 0;
    evict_freed_handles();
    stat_gains = fake_game_stat_gains().size();
    if (!fake_game_fatal().empty())
        return out(kDiffer, "core called game.fn.fatal_error(\"" + fake_game_fatal() + "\"); the recorded call returned");

    std::vector<std::string> diffs;
    if (std::string d = compare_ret(c, proto.ret, r); !d.empty()) diffs.push_back(std::move(d));
    std::vector<uint64_t> roots;
    if (graph.unit_arg >= 0 && !in.start.empty()) roots.push_back(graph_memory_.list(in.start[0]));
    if (graph.list_arg >= 0) roots.push_back(args[static_cast<size_t>(graph.list_arg)]);
    for (std::string &d : graph_memory_.compare(after->second, roots)) diffs.push_back(std::move(d));

    std::vector<CallbackCall> made;
    for (const StatCallback &seen : fake_game_stat_callbacks()) {
        const CallbackCall call = graph_memory_.callback(seen, *graphs_);
        if (graphs_->watched.count(call.rva)) made.push_back(call);
    }
    if (made != expected) {
        size_t k = 0;
        while (k < made.size() && k < expected.size() && made[k] == expected[k]) ++k;
        diffs.push_back("statChangeCallback: " + std::to_string(made.size()) + " calls, recorded " +
                        std::to_string(expected.size()) + ", first difference at " + std::to_string(k));
    }

    std::string detail;
    for (const std::string &d : diffs) detail += (detail.empty() ? "" : "; ") + d;
    if (!detail.empty() && !changed) detail += " (the recorded graph did not change)";
    if (const size_t n = fake_game_remove_callbacks(); n && !detail.empty())
        detail += "; ran " + std::to_string(n) + " remove callbacks the recording does not hold";
    if (const std::string &fake = fake_game_fake_data(); !fake.empty())
        return out(detail.empty() ? kFakeAgrees : kFakeDiffers, "fake data: " + fake + (detail.empty() ? "" : "; " + detail));
    if (!detail.empty()) return out(kDiffer, detail);
    if (!changed) return out(kNoComparison, std::string(kGraphNoOp) + ": the recorded graph did not change");
    if (const std::string why = unwatched_callbacks(*graphs_, in); !why.empty())
        return out(kNoComparison, std::string(kGraphCallbacksUnrecorded) + ": return and lists agree; " + why);
    return out(kMatch, "");
}

Outcome Engine::step_call(const Call &c, RawPointers *raw) {
    auto out = [&](std::string_view status, std::string detail) {
        return Outcome{status, with_context(c, std::move(detail))};
    };

    if (auto pre = settle(c)) return *pre;
    if (graphs_)
        if (auto skipped = graphs_->skipped.find(c.seq); skipped != graphs_->skipped.end())
            return out(kUnreplayable, "graph skipped (" + skipped->second + "): no entry or return graph to judge");
    if (const GraphExport *graph = graphs_ ? graph_export(c.ord) : nullptr) {
        if (auto in = graphs_->in.find(c.seq); in != graphs_->in.end()) return step_graph(c, in->second, *graph, raw);
    }
    void *fn = ol_cr_export_table_find_by_ordinal(exports_, c.ord);
    const OrdinalRule *rule = ordinal_rule(c.ord);
    const Proto *proto = protos_.find(c.ord);
    std::optional<Proto> known;
    if (rule && rule->args) proto = &known.emplace(Proto{rule->args, rule->ret});
    const char ret = return_class(c.ord, proto);
    const char host_ret = ret == '?' ? 'q' : ret;
    evict_freed_handles();
    capture(c);
    Prepared p = prepare(c, proto, raw);
    if (!p.blocked.empty()) return out(kUnreplayable, p.blocked);
    note_unrecorded(c, raw);

    bool fresh = false;
    const uint64_t slot_ret = slot_return(c.rax, host_ret, &fresh);
    const Packed packed = pack_args(proto, p.args, c.x);
    fake_game_begin_call(slot_ret);
    InvokeResult r = invoke(fn, packed, host_ret);
    if (raw) raw->mask = raw->unrecorded = 0;
    evict_freed_handles();

    if (!c.unwind.empty()) return out(kDiffer, "recorded call unwound (" + c.unwind + "); replay returned");
    if (!c.has_ret) return out(kUnreplayable, "no ret record (call ran for state only)");
    if (!fake_game_fatal().empty())
        return out(kDiffer, "core called game.fn.fatal_error(\"" + fake_game_fatal() + "\"); the recorded call returned");
    if (fake_game_forwarded().count) return judge_forward(c, proto, host_ret, packed, r, slot_ret, fresh);

    bool compared = ret != 'v';
    bool allocated = false;
    std::string diffs = compare_ret(c, ret, r);
    std::vector<const Dump *> to_store;
    for (const auto &[k, dump] : c.out) {
        size_t idx = static_cast<size_t>(k);
        if (!p.in_shadow[idx] || dump.p != c.a[idx] || dump.bytes.empty()) continue;
        compared = true;
        if (!shadow_.covers(dump.p, dump.bytes.size())) {
            diffs += std::string(diffs.empty() ? "" : "; ") + "out arg" + std::to_string(k) + " not compared (past dumped memory)";
            continue;
        }
        const auto *ours = reinterpret_cast<const uint8_t *>(p.args[idx]);
        std::vector<uint8_t> want = dump.bytes;
        relocate_bytes(want.data(), dump.bytes.data(), want.size());
        relocate_known_unaligned(c.ord, k, want.data(), dump.bytes.data(), want.size());
        if (auto in = c.in.find(k); in != c.in.end()) allocated |= accept_allocated(in->second, dump.bytes, want, ours);
        auto mismatch = std::mismatch(want.begin(), want.end(), ours);
        if (mismatch.first != want.end()) {
            if (!diffs.empty()) diffs += "; ";
            diffs += "out arg" + std::to_string(k) + " differs at +" +
                     std::to_string(mismatch.first - want.begin()) + " of " + std::to_string(want.size());
        }
        to_store.push_back(&dump);
    }
    for (const Dump *dump : to_store) shadow_.store(dump->p, dump->bytes);
    if (diffs.empty() && !compared)
        return out(kNoComparison,
                   (proto && proto->args.empty()) ? "void(void): nothing to compare" : "void return, no out buffers to compare");
    std::string fake = fake_game_fake_data();
    if (rule && rule->fake_data) fake += (fake.empty() ? "" : ", ") + std::string(rule->fake_data);
    if (!fake.empty()) {
        std::string detail = "fake data: " + fake;
        if (!diffs.empty()) detail += "; " + diffs;
        return out(diffs.empty() ? kFakeAgrees : kFakeDiffers, detail);
    }
    if (ret == '?' && diffs.empty()) return out(kMatch, "no prototype");
    return diffs.empty() ? out(kMatch, allocated ? "contents of newly allocated arrays not compared" : "") : out(kDiffer, diffs);
}

} // namespace oracle
