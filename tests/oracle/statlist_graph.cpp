// SPDX-License-Identifier: LGPL-3.0-or-later
#include "statlist_graph.hpp"

#include "json.hpp"

#include <algorithm>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sys/mman.h>

namespace oracle {

namespace {

constexpr int64_t kGraphVersion = 1;
constexpr size_t kEntrySize = 16;
constexpr size_t kVecSize = 24;
constexpr size_t kMinObject = 4096;
constexpr size_t kGuardStride = 2u << 20;
constexpr size_t kGuards = 512;
constexpr int kMaxParents = 64;
constexpr int kMaxSiblings = 256;
constexpr int kModifierDepth = 3;
constexpr int64_t kMaxListSize = 1 << 16;

constexpr GraphExport kGraphExports[] = {
    {1246, "bpiii", 'b', -1, 1},
    {1249, "piii", 'b', 0, -1},
    {1254, "ppi", 'v', 0, 1},
};

bool to_u64(const json::Value *v, uint64_t *out) {
    if (!v) return false;
    if (v->is_int()) return *out = static_cast<uint64_t>(v->i), true;
    if (!v->is_string() || v->str.size() < 3 || v->str.compare(0, 2, "0x") != 0) return false;
    const char *end = v->str.data() + v->str.size();
    auto [at, ec] = std::from_chars(v->str.data() + 2, end, *out, 16);
    return ec == std::errc() && at == end;
}

bool hex_field(const json::Value &obj, const char *key, std::vector<uint8_t> *out) {
    const json::Value *v = obj.get(key);
    if (!v || !v->is_string() || v->str.size() % 2) return false;
    out->resize(v->str.size() / 2);
    for (size_t k = 0; k < out->size(); ++k) {
        const char *at = v->str.data() + 2 * k;
        auto [end, ec] = std::from_chars(at, at + 2, (*out)[k], 16);
        if (ec != std::errc() || end != at + 2) return false;
    }
    return true;
}

const std::vector<json::Value> *array_field(const json::Value &obj, const char *key) {
    const json::Value *v = obj.get(key);
    return v && v->is_array() ? &v->arr : nullptr;
}

bool array_of(const json::Value &list, const char *key, std::vector<uint8_t> *out) {
    const json::Value *v = list.get(key);
    return !v || (v->is_object() && hex_field(*v, "hex", out));
}

bool parse_list(const json::Value &v, GraphList *l) {
    if (!v.is_object() || !to_u64(v.get("p"), &l->p) || !hex_field(v, "hdr", &l->hdr)) return false;
    if (!array_of(v, "base", &l->base) || !array_of(v, "full", &l->full)) return false;
    if (const json::Value *sz = v.get("sz")) {
        if (!sz->is_int() || sz->i <= 0 || sz->i > kMaxListSize) return false;
        l->size = static_cast<size_t>(sz->i);
    }
    if (const auto *cb = array_field(v, "cb"))
        return cb->size() == 2 && to_u64(&(*cb)[0], &l->cb_fn) && to_u64(&(*cb)[1], &l->cb_ctx);
    return true;
}

bool parse_unit(const json::Value &v, GraphUnit *u) {
    if (!v.is_object() || !to_u64(v.get("p"), &u->p)) return false;
    if (v.get("bad")) return u->bad = true;
    uint64_t type = 0, cls = 0, ctx = 0;
    if (!to_u64(v.get("type"), &type) || !to_u64(v.get("classId"), &cls) || !to_u64(v.get("act"), &u->act) ||
        !to_u64(v.get("dataCtx"), &ctx))
        return false;
    u->type = static_cast<uint32_t>(type);
    u->class_id = static_cast<uint32_t>(cls);
    u->data_ctx = static_cast<uint8_t>(ctx);
    return true;
}

bool parse_graph(const json::Value &rec, GraphSet *set, std::string *why) {
    uint64_t seq = 0, ord = 0;
    const json::Value *phase = rec.get("phase");
    const json::Value *args = rec.get("args");
    const auto *start = array_field(rec, "start");
    const auto *lists = array_field(rec, "lists");
    const auto *units = array_field(rec, "units");
    const auto *trunc = array_field(rec, "trunc");
    if (!to_u64(rec.get("seq"), &seq) || !to_u64(rec.get("ord"), &ord) || !phase || !phase->is_string() ||
        (phase->str != "in" && phase->str != "out") || !args || !args->is_object() || !start || !lists || !units || !trunc)
        return *why = "graph without seq, ord, phase, args, start, lists, units or trunc", false;
    Graph g;
    g.ord = static_cast<uint32_t>(ord);
    for (const auto &[key, v] : args->obj) {
        int arg = -1;
        auto [end, ec] = std::from_chars(key.data(), key.data() + key.size(), arg);
        if (ec != std::errc() || !to_u64(&v, &g.args[arg])) return *why = "bad graph argument", false;
    }
    for (const auto &v : *start) {
        uint64_t p = 0;
        if (!to_u64(&v, &p)) return *why = "bad graph start", false;
        g.start.push_back(p);
    }
    for (const auto &v : *lists)
        if (!parse_list(v, &g.lists.emplace_back())) return *why = "bad graph list", false;
    for (const auto &v : *units)
        if (!parse_unit(v, &g.units.emplace_back())) return *why = "bad graph unit", false;
    for (const auto &v : *trunc) {
        const json::Value *what = v.get("what");
        if (!what || !what->is_string()) return *why = "bad graph trunc", false;
        if (g.truncated.find(what->str) == std::string::npos) g.truncated += (g.truncated.empty() ? "" : ", ") + what->str;
    }
    auto &side = phase->str == "in" ? set->in : set->out;
    if (!side.emplace(seq, std::move(g)).second) return *why = "second graph for one call and phase", false;
    return true;
}

// A table dump is named by up to two records; "mark" outranks "join", and the later of equal rank wins.
void note_tables(const json::Value &rec, GraphSet *set) {
    const json::Value *dir = rec.get("dir");
    if (!dir || !dir->is_string()) return;
    const json::Value *trigger = rec.get("trigger");
    const std::string name = trigger && trigger->is_string() ? trigger->str : "";
    auto rank = [](const std::string &t) { return t == "mark" ? 2 : t == "join" ? 1 : 0; };
    if (!set->tables_dir.empty() && rank(name) < rank(set->tables_trigger)) return;
    set->tables_dir = dir->str;
    set->tables_trigger = name;
}

bool parse_game_call(const json::Value &rec, GraphSet *set, std::string *why) {
    GameCall g;
    const json::Value *name = rec.get("name");
    const auto *a = array_field(rec, "a");
    if (!to_u64(rec.get("seq"), &g.seq) || !to_u64(rec.get("parent"), &g.parent) || !to_u64(rec.get("rva"), &g.rva) ||
        !to_u64(rec.get("rax"), &g.rax) || !name || !name->is_string() || !a || a->size() != g.a.size())
        return *why = "gbp without seq, parent, name, rva, a or rax", false;
    g.name = name->str;
    for (size_t k = 0; k < g.a.size(); ++k)
        if (!to_u64(&(*a)[k], &g.a[k])) return *why = "bad gbp register", false;
    if (const json::Value *out = rec.get("out"); out && out->is_object())
        for (const auto &[key, v] : out->obj) {
            Dump d;
            int arg = -1;
            auto [end, ec] = std::from_chars(key.data(), key.data() + key.size(), arg);
            if (ec != std::errc() || !to_u64(v.get("p"), &d.p) || !hex_field(v, "hex", &d.bytes))
                return *why = "bad gbp out dump", false;
            g.out[arg] = std::move(d);
        }
    set->watched.insert(g.rva);
    set->game_calls.push_back(std::move(g));
    return true;
}

template <class T>
T read_at(const void *base, intptr_t off) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t *>(base) + off, sizeof v);
    return v;
}

template <class T>
void write_at(void *base, intptr_t off, T v) {
    std::memcpy(static_cast<uint8_t *>(base) + off, &v, sizeof v);
}

uint64_t addr(const void *p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

const uint8_t *bytes_at(uint64_t p) { return reinterpret_cast<const uint8_t *>(static_cast<uintptr_t>(p)); }

// True when the list has bytes [off, off+width): a sized (non-extended) list stops at its size.
bool list_has(const GraphList &l, intptr_t off, size_t width) {
    return off >= 0 && (!l.size || static_cast<size_t>(off) + width <= l.size);
}

bool extended(const GraphList &l, const GraphLayout &y) { return (read_at<uint32_t>(l.hdr.data(), y.flags) & y.extended) != 0; }

// The number of entries the header gives the array at `vec`.
int64_t entries(const GraphList &l, intptr_t vec) { return read_at<int64_t>(l.hdr.data(), vec + 8); }

std::string check_list(const GraphList &l, const GraphLayout &y) {
    if (l.size) {
        const std::string sized = "a list of " + std::to_string(l.size) + " bytes ";
        const std::pair<intptr_t, size_t> every[] = {{y.flags, 4}, {y.unit, 8}, {y.parent, 8},
                                                     {y.next, 8},  {y.prev, 8}, {y.base, kVecSize}};
        for (const auto &[off, width] : every)
            if (!list_has(l, off, width)) return sized + "cannot hold a field every list has";
        if (extended(l, y) || !l.full.empty() || l.cb_fn) return sized + "carries the extended flag, a full array or a callback";
    }
    size_t need = static_cast<size_t>(y.flags) + 4;
    for (intptr_t off : {y.unit, y.owner_unit, y.parent, y.next, y.prev, y.first_modifier, y.second_modifier})
        if (list_has(l, off, 8)) need = std::max(need, static_cast<size_t>(off) + 8);
    for (intptr_t off : {y.base, y.full})
        if (list_has(l, off, kVecSize)) need = std::max(need, static_cast<size_t>(off) + kVecSize);
    if (l.hdr.size() < need) return "a list header holds " + std::to_string(l.hdr.size()) + " bytes, the bound fields need " +
                                    std::to_string(need);
    auto holds = [&](const std::vector<uint8_t> &data, intptr_t vec) {
        const int64_t n = entries(l, vec);
        return n >= 0 && static_cast<uint64_t>(n) * kEntrySize == data.size();
    };
    if (!holds(l.base, y.base) || (extended(l, y) && !holds(l.full, y.full))) return "a list array does not hold its count";
    return "";
}

std::string entry_text(const uint8_t *e) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "key 0x%" PRIx64 " value %" PRId32, read_at<uint64_t>(e, 0), read_at<int32_t>(e, 8));
    return buf;
}

// "" when the host array equals the recorded one.
std::string array_diff(const uint8_t *list, intptr_t vec, const std::vector<uint8_t> &want) {
    const int64_t have = read_at<int64_t>(list, vec + 8);
    const int64_t n = static_cast<int64_t>(want.size() / kEntrySize);
    const uint8_t *data = bytes_at(read_at<uint64_t>(list, vec));
    for (int64_t k = 0; k < std::min(have, n); ++k) {
        const uint8_t *ours = data + static_cast<size_t>(k) * kEntrySize;
        const uint8_t *theirs = want.data() + static_cast<size_t>(k) * kEntrySize;
        if (std::memcmp(ours, theirs, kEntrySize) != 0)
            return "entry " + std::to_string(k) + " is " + entry_text(ours) + ", recorded " + entry_text(theirs);
    }
    if (have != n) return std::to_string(have) + " entries, recorded " + std::to_string(n);
    return "";
}

} // namespace

const GraphList *Graph::list(uint64_t p) const {
    for (const GraphList &l : lists)
        if (l.p == p) return &l;
    return nullptr;
}

const GraphUnit *Graph::unit(uint64_t p) const {
    for (const GraphUnit &u : units)
        if (u.p == p) return &u;
    return nullptr;
}

bool load_graphs(const std::string &trace_path, GraphSet *out, std::string *error) {
    std::ifstream in(trace_path, std::ios::binary);
    if (!in) return *error = trace_path + ": cannot open", false;
    std::string line, why;
    size_t number = 0;
    auto fail = [&] { return *error = trace_path + ":" + std::to_string(number) + ": " + why, false; };
    while (std::getline(in, line)) {
        ++number;
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        auto rec = json::parse(line, &why);
        if (!rec) return fail();
        const json::Value *k = rec->get("k");
        if (!k || !k->is_string()) continue;
        if (k->str == "graphcfg") {
            const json::Value *v = rec->get("v");
            if (!v || !v->is_int() || v->i != kGraphVersion) return why = "unknown graph format version", fail();
            ++out->records;
        } else if (k->str == "graph") {
            if (!parse_graph(*rec, out, &why)) return fail();
            ++out->records;
        } else if (k->str == "gbp") {
            if (!parse_game_call(*rec, out, &why)) return fail();
            ++out->records;
        } else if (k->str == "graphskip") {
            uint64_t seq = 0;
            const json::Value *skip_why = rec->get("why");
            if (!to_u64(rec->get("seq"), &seq)) return why = "graphskip without seq", fail();
            out->skipped[seq] = skip_why && skip_why->is_string() ? skip_why->str : "unknown";
            ++out->records;
        } else if (k->str == "tables") {
            note_tables(*rec, out);
            ++out->records;
        } else if (k->str == "cb") {
            uint64_t fn = 0, rva = 0;
            if (to_u64(rec->get("fn"), &fn) && to_u64(rec->get("rva"), &rva)) out->callback_rva[fn] = rva;
        }
    }
    std::stable_sort(out->game_calls.begin(), out->game_calls.end(),
                     [](const GameCall &a, const GameCall &b) { return a.seq < b.seq; });
    return true;
}

std::map<uint64_t, StatCallbackFn> export_thunks(const ol_cr_bindings_t *bindings, const ol_cr_export_table_t *exports) {
    std::map<uint64_t, StatCallbackFn> thunks;
    for (size_t k = 0; k < ol_cr_export_table_count(exports); ++k) {
        const char *name = nullptr;
        if (!ol_cr_export_table_entry_at(exports, k, nullptr, &name) || !name) continue;
        ol_cr_binding_kind_t kind;
        ol_cr_binding_value_t value{};
        const std::string binding = std::string("game.const.export_thunk.") + name;
        if (!ol_cr_bindings_get(bindings, binding.c_str(), &kind, &value) || kind != OL_CR_BIND_CONST) continue;
        thunks[static_cast<uint64_t>(value.constant)] =
            reinterpret_cast<StatCallbackFn>(ol_cr_export_table_find_by_name(exports, name));
    }
    return thunks;
}

GraphLayout graph_layout(const ol_cr_bindings_t *bindings) {
    GraphLayout y;
    struct Field {
        const char *name;
        intptr_t GraphLayout::*to;
        bool required;
    };
    static constexpr Field kFields[] = {
        {"game.field.StatList.flags", &GraphLayout::flags, true},
        {"game.field.StatList.unit", &GraphLayout::unit, true},
        {"game.field.StatList.ownerUnit", &GraphLayout::owner_unit, true},
        {"game.field.StatList.parent", &GraphLayout::parent, true},
        {"game.field.StatList.next", &GraphLayout::next, true},
        {"game.field.StatList.prev", &GraphLayout::prev, true},
        {"game.field.StatList.firstModifier", &GraphLayout::first_modifier, true},
        {"game.field.StatList.secondModifierHead", &GraphLayout::second_modifier, true},
        {"game.field.StatList.baseStats", &GraphLayout::base, true},
        {"game.field.StatList.fullStats", &GraphLayout::full, true},
        {"game.field.StatList.changedKeys", &GraphLayout::changed_keys, false},
        {"game.field.StatList.poisonSources", &GraphLayout::poison_sources, false},
        {"game.field.StatList.statChangeCallback", &GraphLayout::stat_callback, false},
        {"game.field.StatList.statChangeCallbackCtx", &GraphLayout::stat_callback_ctx, false},
        {"game.field.StatList.removeCallback", &GraphLayout::remove_callback, false},
        {"game.field.StatList.expireCallback", &GraphLayout::expire_callback, false},
        {"game.field.Unit.type", &GraphLayout::unit_type, true},
        {"game.field.Unit.classId", &GraphLayout::unit_class, true},
        {"game.field.Unit.dataCtx", &GraphLayout::unit_data_ctx, true},
        {"game.field.Unit.statList", &GraphLayout::unit_stat_list, true},
        {"game.field.Unit.id", &GraphLayout::unit_id, false},
        {"game.field.Unit.act", &GraphLayout::unit_act, false},
    };
    ol_cr_binding_kind_t kind;
    ol_cr_binding_value_t value{};
    for (const Field &f : kFields) {
        if (ol_cr_bindings_get(bindings, f.name, &kind, &value) && kind == OL_CR_BIND_FIELD)
            y.*f.to = value.field;
        else if (f.required && y.missing.empty())
            y.missing = f.name;
    }
    constexpr const char *kExtended = "game.const.StatListFlagExtended";
    if (ol_cr_bindings_get(bindings, kExtended, &kind, &value) && kind == OL_CR_BIND_CONST)
        y.extended = static_cast<uint32_t>(value.constant);
    else if (y.missing.empty())
        y.missing = kExtended;
    return y;
}

const GraphExport *graph_export(uint32_t ord) {
    for (const GraphExport &e : kGraphExports)
        if (e.ord == ord) return &e;
    return nullptr;
}

bool graph_changed(const Graph &in, const Graph &out, const GraphLayout &y) {
    if (in.lists.size() != out.lists.size()) return true;
    for (const GraphList &after : out.lists) {
        const GraphList *before = in.list(after.p);
        if (!before) return true;
        if (read_at<uint32_t>(before->hdr.data(), y.flags) != read_at<uint32_t>(after.hdr.data(), y.flags)) return true;
        if (before->base != after.base || (extended(after, y) && before->full != after.full)) return true;
    }
    return false;
}

GraphMemory::~GraphMemory() {
    clear();
    if (guard_base_) munmap(reinterpret_cast<void *>(guard_base_), kGuards * kGuardStride);
}

// Frees the arrays of the last graph, including any the core grew; borrowed storage has a negative capacity.
void GraphMemory::clear() {
    for (auto &[p, buf] : lists_)
        for (intptr_t vec : {layout_.base, layout_.full, layout_.changed_keys, layout_.poison_sources})
            if (vec >= 0 && static_cast<size_t>(vec) + kVecSize <= list_sizes_[p] && read_at<int64_t>(buf.get(), vec + 16) >= 0)
                fake_game_free(reinterpret_cast<void *>(static_cast<uintptr_t>(read_at<uint64_t>(buf.get(), vec))));
    lists_.clear();
    list_sizes_.clear();
    units_.clear();
    reverse_.clear();
    tokens_.clear();
    callback_tokens_.clear();
    callback_of_token_.clear();
    forward_of_token_.clear();
    guards_.clear();
    guard_used_ = 0;
}

uint64_t GraphMemory::new_token(const char *field) {
    if (!guard_base_) {
        void *p = mmap(nullptr, kGuards * kGuardStride, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) return 0;
        guard_base_ = addr(p);
    }
    if (guard_used_ >= kGuards) return 0;
    const uint64_t t = guard_base_ + guard_used_++ * kGuardStride + kGuardStride / 2;
    guards_.emplace_back(t, field);
    return t;
}

uint64_t GraphMemory::token(uint64_t rec, const char *field) {
    if (auto it = tokens_.find(rec); it != tokens_.end()) return it->second;
    const uint64_t t = new_token(field);
    tokens_[rec] = t;
    reverse_[t] = rec;
    return t;
}

uint64_t GraphMemory::list(uint64_t rec) const {
    auto it = lists_.find(rec);
    return it == lists_.end() ? 0 : addr(it->second.get());
}

size_t GraphMemory::list_size(uint64_t rec) const {
    auto it = list_sizes_.find(rec);
    return it == list_sizes_.end() ? 0 : it->second;
}

bool GraphMemory::has_field(uint64_t local, intptr_t off, size_t width) const {
    auto it = reverse_.find(local);
    if (off < 0 || it == reverse_.end()) return false;
    return static_cast<size_t>(off) + width <= list_size(it->second);
}

uint64_t GraphMemory::unit(uint64_t rec) const {
    auto it = units_.find(rec);
    return it == units_.end() ? 0 : addr(it->second.get());
}

uint64_t GraphMemory::list_ref(uint64_t rec, const char *field) {
    if (!rec) return 0;
    const uint64_t local = list(rec);
    return local ? local : token(rec, field);
}

uint64_t GraphMemory::unit_ref(uint64_t rec, const char *field) {
    if (!rec) return 0;
    const uint64_t local = unit(rec);
    return local ? local : token(rec, field);
}

uint64_t GraphMemory::recorded(uint64_t local) const {
    if (!local) return 0;
    auto it = reverse_.find(local);
    return it == reverse_.end() ? ~uint64_t{0} : it->second;
}

uint64_t GraphMemory::act_token(uint64_t rec) const {
    auto it = tokens_.find(rec);
    return it == tokens_.end() ? 0 : it->second;
}

std::string GraphMemory::build(const Graph &in, const Graph &out, const GraphLayout &y,
                               const std::map<uint64_t, StatCallbackFn> &forwards) {
    clear();
    layout_ = y;
    if (!y.missing.empty()) return "stat-list graphs need " + y.missing + " (--bindings)";
    for (const Graph *g : {&in, &out}) {
        if (!g->truncated.empty()) return "graph truncated (" + g->truncated + ")";
        for (const GraphList &l : g->lists)
            if (std::string why = check_list(l, y); !why.empty()) return why;
    }
    for (const GraphList &l : out.lists)
        if (!in.list(l.p)) return "the return graph holds a list the entry graph does not";

    size_t list_size = kMinObject;
    for (intptr_t off : {y.flags, y.unit, y.owner_unit, y.parent, y.next, y.prev, y.first_modifier, y.second_modifier, y.base,
                         y.full, y.changed_keys, y.poison_sources, y.stat_callback, y.stat_callback_ctx, y.remove_callback,
                         y.expire_callback})
        list_size = std::max(list_size, static_cast<size_t>(std::max<intptr_t>(off, 0)) + kVecSize);
    size_t unit_size = kMinObject;
    for (intptr_t off : {y.unit_type, y.unit_class, y.unit_data_ctx, y.unit_stat_list, y.unit_id, y.unit_act})
        unit_size = std::max(unit_size, static_cast<size_t>(std::max<intptr_t>(off, 0)) + 8);

    for (const GraphUnit &u : in.units) {
        if (u.bad) continue;
        auto &buf = units_[u.p] = std::make_unique<uint8_t[]>(unit_size);
        reverse_[addr(buf.get())] = u.p;
    }
    for (const GraphList &l : in.lists) {
        const size_t size = l.size ? l.size : list_size;
        auto &buf = lists_[l.p] = std::make_unique<uint8_t[]>(size);
        list_sizes_[l.p] = size;
        reverse_[addr(buf.get())] = l.p;
    }
    for (const GraphUnit &u : in.units) {
        if (u.bad) continue;
        uint8_t *at = units_[u.p].get();
        write_at(at, y.unit_type, u.type);
        write_at(at, y.unit_class, u.class_id);
        write_at(at, y.unit_data_ctx, u.data_ctx);
        write_at(at, y.unit_stat_list, new_token("game.field.Unit.statList"));
        if (y.unit_act >= 0) write_at(at, y.unit_act, u.act ? token(u.act, "game.field.Unit.act") : 0);
    }

    for (const GraphList &l : in.lists) {
        uint8_t *at = lists_[l.p].get();
        std::memcpy(at, l.hdr.data(), std::min(l.hdr.size(), list_sizes_[l.p]));
        // A field past a sized list's end does not exist: it is neither read from the header nor written.
        auto present = [&](intptr_t off) { return list_has(l, off, 8) && static_cast<size_t>(off) + 8 <= l.hdr.size(); };
        auto recorded_ptr = [&](intptr_t off) { return present(off) ? read_at<uint64_t>(l.hdr.data(), off) : uint64_t{0}; };
        write_at(at, y.unit, unit_ref(recorded_ptr(y.unit), "game.field.StatList.unit"));
        if (present(y.owner_unit))
            write_at(at, y.owner_unit, unit_ref(recorded_ptr(y.owner_unit), "game.field.StatList.ownerUnit"));
        const std::pair<intptr_t, const char *> links[] = {
            {y.parent, "game.field.StatList.parent"},
            {y.next, "game.field.StatList.next"},
            {y.prev, "game.field.StatList.prev"},
            {y.first_modifier, "game.field.StatList.firstModifier"},
            {y.second_modifier, "game.field.StatList.secondModifierHead"},
        };
        for (const auto &[off, name] : links)
            if (present(off)) write_at(at, off, list_ref(recorded_ptr(off), name));

        // These hold the core's own bookkeeping, which the graph does not record: each starts empty.
        for (intptr_t vec : {y.changed_keys, y.poison_sources})
            if (list_has(l, vec, kVecSize)) std::memset(at + vec, 0, kVecSize);

        const std::pair<intptr_t, const std::vector<uint8_t> *> arrays[] = {{y.base, &l.base}, {y.full, &l.full}};
        for (const auto &[vec, data] : arrays) {
            if (!list_has(l, vec, kVecSize)) continue;
            std::memset(at + vec, 0, kVecSize);
            const int64_t n = vec == y.full && !extended(l, y) ? 0 : static_cast<int64_t>(data->size() / kEntrySize);
            if (!n) continue;
            void *block = fake_game_alloc(data->size());
            if (!block) return "out of memory";
            std::memcpy(block, data->data(), data->size());
            write_at(at, vec, addr(block));
            write_at(at, vec + 8, n);
            write_at(at, vec + 16, n);
        }

        for (intptr_t off : {y.remove_callback, y.expire_callback})
            if (recorded_ptr(off)) write_at(at, off, fake_game_remove_callback_address());
        if (l.cb_fn) {
            if (y.stat_callback < 0 || y.stat_callback_ctx < 0)
                return "a list has a statChangeCallback and the bindings lack game.field.StatList.statChangeCallback(Ctx)";
            uint64_t &ctx = callback_tokens_[{l.cb_fn, l.cb_ctx}];
            if (!ctx) {
                ctx = new_token("game.field.StatList.statChangeCallbackCtx");
                callback_of_token_[ctx] = {l.cb_fn, l.cb_ctx};
                if (auto fwd = forwards.find(l.cb_fn); fwd != forwards.end()) forward_of_token_[ctx] = fwd->second;
            }
            write_at(at, y.stat_callback, fake_game_stat_callback_address());
            write_at(at, y.stat_callback_ctx, ctx);
        } else if (list_has(l, y.stat_callback, 8)) {
            write_at<uint64_t>(at, y.stat_callback, 0);
        }
    }

    const GraphExport *e = graph_export(in.ord);
    if (!e) return "no graph replay for this ordinal";
    if (auto arg = in.args.find(e->unit_arg); arg != in.args.end() && arg->second) {
        if (!unit(arg->second)) return "the unit argument was not readable";
        // The recorder gives the unit's own stat list as the first root.
        const uint64_t own = in.start.empty() ? 0 : in.start[0];
        if (own && !list(own)) return "the unit's stat list is not in the graph";
        write_at(units_[arg->second].get(), y.unit_stat_list, list(own));
    }
    if (guards_.size() >= kGuards) return "more unrecorded pointers than the harness can stand in for";
    return "";
}

std::set<uint64_t> GraphMemory::reach(const std::vector<uint64_t> &roots) const {
    std::set<uint64_t> found, expanded;
    auto is_list = [&](uint64_t p) {
        auto it = reverse_.find(p);
        return it != reverse_.end() && lists_.count(it->second) && addr(lists_.at(it->second).get()) == p;
    };
    auto link = [&](uint64_t list_at, intptr_t off) {
        return has_field(list_at, off, 8) ? read_at<uint64_t>(bytes_at(list_at), off) : uint64_t{0};
    };
    auto expand = [&](auto &&self, uint64_t at, int level) -> void {
        if (level >= kModifierDepth || !expanded.insert(at).second) return;
        for (intptr_t head : {layout_.first_modifier, layout_.second_modifier}) {
            uint64_t cur = link(at, head);
            for (int k = 0; k < kMaxSiblings && is_list(cur); ++k, cur = link(cur, layout_.next)) {
                found.insert(cur);
                self(self, cur, level + 1);
            }
        }
    };
    for (uint64_t s : roots) {
        if (!is_list(s)) continue;
        found.insert(s);
        uint64_t root = s;
        for (int k = 0; k < kMaxParents; ++k) {
            const uint64_t up = link(root, layout_.parent);
            if (!is_list(up)) break;
            found.insert(root = up);
        }
        expanded.clear();
        expand(expand, root, 0);
        if (!expanded.count(s)) expand(expand, s, 0);
    }
    std::set<uint64_t> ids;
    for (uint64_t local : found) ids.insert(recorded(local));
    return ids;
}

std::vector<std::string> GraphMemory::compare(const Graph &out, const std::vector<uint64_t> &roots) const {
    std::vector<std::string> diffs;
    const std::set<uint64_t> ours = reach(roots);
    size_t shared = 0;
    for (const GraphList &l : out.lists) shared += ours.count(l.p);
    if (shared != out.lists.size() || ours.size() != out.lists.size())
        diffs.push_back("reaches " + std::to_string(ours.size()) + " lists, recorded " + std::to_string(out.lists.size()) +
                        " (" + std::to_string(shared) + " shared)");
    for (size_t k = 0; k < out.lists.size(); ++k) {
        const GraphList &want = out.lists[k];
        const uint8_t *at = bytes_at(list(want.p));
        const std::string where = "list " + std::to_string(k);
        const uint32_t have = read_at<uint32_t>(at, layout_.flags);
        const uint32_t flags = read_at<uint32_t>(want.hdr.data(), layout_.flags);
        if (have != flags) {
            char buf[64];
            std::snprintf(buf, sizeof buf, " flags 0x%" PRIx32 ", recorded 0x%" PRIx32, have, flags);
            diffs.push_back(where + buf);
        }
        if (std::string d = array_diff(at, layout_.base, want.base); !d.empty()) diffs.push_back(where + " base: " + d);
        if (extended(want, layout_))
            if (std::string d = array_diff(at, layout_.full, want.full); !d.empty()) diffs.push_back(where + " full: " + d);
    }
    return diffs;
}

CallbackCall GraphMemory::callback(const StatCallback &seen, const GraphSet &set) const {
    CallbackCall c;
    c.key = seen.key;
    c.owner = recorded(seen.owner);
    c.source = recorded(seen.source);
    if (auto it = callback_of_token_.find(seen.ctx); it != callback_of_token_.end()) {
        c.ctx = it->second.second;
        if (auto rva = set.callback_rva.find(it->second.first); rva != set.callback_rva.end()) c.rva = rva->second;
    }
    return c;
}

std::vector<CallbackCall> recorded_callbacks(const GraphSet &set, const Graph &in, uint64_t seq) {
    std::set<uint64_t> rvas;
    for (const GraphList &l : in.lists)
        if (auto it = set.callback_rva.find(l.cb_fn); l.cb_fn && it != set.callback_rva.end()) rvas.insert(it->second);
    std::vector<CallbackCall> calls;
    for (const GameCall &g : set.game_calls)
        if (g.parent == seq && rvas.count(g.rva)) calls.push_back({g.rva, g.a[0], g.a[1], g.a[2], g.a[3]});
    return calls;
}

std::string unwatched_callbacks(const GraphSet &set, const Graph &in) {
    std::set<std::string> why;
    for (const GraphList &l : in.lists) {
        if (!l.cb_fn) continue;
        auto it = set.callback_rva.find(l.cb_fn);
        if (it == set.callback_rva.end()) {
            why.insert("a callback outside the game image");
        } else if (!set.watched.count(it->second)) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "image offset 0x%" PRIx64 " was not watched", it->second);
            why.insert(buf);
        }
    }
    std::string joined;
    for (const std::string &w : why) joined += (joined.empty() ? "" : ", ") + w;
    return joined;
}

std::vector<TimeAnswer> time_of_day_answers(const GraphSet &set, const Graph &in, uint64_t seq, const GraphMemory &memory) {
    std::set<uint64_t> acts{0};
    for (const GraphUnit &u : in.units)
        if (!u.bad) acts.insert(u.act);
    std::vector<TimeAnswer> answers;
    for (uint64_t act : acts) {
        const GameCall *own = nullptr, *other = nullptr;
        for (const GameCall &g : set.game_calls) {
            if (g.name != "TimeOfDay" || g.a[0] != act) continue;
            auto out = g.out.find(1);
            if (out == g.out.end() || out->second.bytes.size() != 4) continue;
            if (g.parent == seq) {
                own = &g;
                break;
            }
            // The nearest record of this act: the last one before the call, else the first one after it.
            if (!other || g.seq < seq) other = &g;
        }
        const GameCall *use = own ? own : other;
        if (!use) continue;
        answers.push_back({memory.act_token(act), static_cast<int32_t>(use->rax),
                           read_at<int32_t>(use->out.at(1).bytes.data(), 0), !own});
    }
    return answers;
}

} // namespace oracle
