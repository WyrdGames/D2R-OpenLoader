// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "fake_game.hpp"
#include "trace.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace oracle {

// The stat-list graph records of a trace (README, "Stat-list graphs"). Every `p` is a recorded pointer, used as identity only.
struct GraphList {
    uint64_t p = 0;
    std::vector<uint8_t> hdr;
    std::vector<uint8_t> base;
    std::vector<uint8_t> full;
    uint64_t cb_fn = 0;
    uint64_t cb_ctx = 0;
    // The object's byte size when the recording gives one (a non-extended list); 0 for a list of the full layout.
    size_t size = 0;
};

struct GraphUnit {
    uint64_t p = 0;
    bool bad = false;
    uint32_t type = 0;
    uint32_t class_id = 0;
    uint64_t act = 0;
    uint8_t data_ctx = 0;
};

struct Graph {
    uint32_t ord = 0;
    std::map<int, uint64_t> args;
    std::vector<uint64_t> start;
    std::vector<GraphList> lists;
    std::vector<GraphUnit> units;
    std::string truncated;

    const GraphList *list(uint64_t p) const;
    const GraphUnit *unit(uint64_t p) const;
};

// A completed call of a game function the recorder watched.
struct GameCall {
    uint64_t seq = 0;
    uint64_t parent = 0;
    std::string name;
    uint64_t rva = 0;
    std::array<uint64_t, 4> a{};
    uint64_t rax = 0;
    std::map<int, Dump> out;
};

struct GraphSet {
    std::map<uint64_t, Graph> in;
    std::map<uint64_t, Graph> out;
    std::vector<GameCall> game_calls;
    // Callback address -> its offset in the game image, for callbacks that lie in it.
    std::map<uint64_t, uint64_t> callback_rva;
    // Image offsets the recording shows were watched.
    std::set<uint64_t> watched;
    // Calls whose graph the recorder skipped (rate limit): sequence number -> reason.
    std::map<uint64_t, std::string> skipped;
    // The table dump the trace names: the "mark" record, else "join", else the latest other one.
    std::string tables_dir;
    std::string tables_trigger;
    // Records the flat loader counts as skipped but this one reads.
    uint64_t records = 0;
};

bool load_graphs(const std::string &trace_path, GraphSet *out, std::string *error);

// Offsets from the bindings table; -1 marks an optional field it does not hold.
struct GraphLayout {
    intptr_t flags = -1, unit = -1, owner_unit = -1, parent = -1, next = -1, prev = -1, first_modifier = -1,
             second_modifier = -1, base = -1, full = -1;
    intptr_t changed_keys = -1, poison_sources = -1, stat_callback = -1, stat_callback_ctx = -1, remove_callback = -1,
             expire_callback = -1;
    intptr_t unit_type = -1, unit_class = -1, unit_data_ctx = -1, unit_stat_list = -1;
    intptr_t unit_id = -1, unit_act = -1;
    uint32_t extended = 0;
    // The first required name the bindings lack, or empty.
    std::string missing;
};

GraphLayout graph_layout(const ol_cr_bindings_t *bindings);

// By image offset: the compat export each game thunk named game.const.export_thunk.<export name> in the bindings jumps to.
std::map<uint64_t, StatCallbackFn> export_thunks(const ol_cr_bindings_t *bindings, const ol_cr_export_table_t *exports);

// The exports whose graphs are replayed: their argument classes, return class and which arguments are the roots.
struct GraphExport {
    uint32_t ord;
    const char *args;
    char ret;
    int unit_arg;
    int list_arg;
};

const GraphExport *graph_export(uint32_t ord);

// True when anything the replay compares differs between the two graphs.
bool graph_changed(const Graph &in, const Graph &out, const GraphLayout &layout);

// One statChangeCallback invocation in recorded identities; the recording holds no old and new value.
struct CallbackCall {
    uint64_t rva = 0, ctx = 0, owner = 0, source = 0, key = 0;
    bool operator==(const CallbackCall &) const = default;
};

// An entry graph rebuilt in host memory.
class GraphMemory {
public:
    GraphMemory() = default;
    ~GraphMemory();
    GraphMemory(const GraphMemory &) = delete;
    GraphMemory &operator=(const GraphMemory &) = delete;

    // "" on success, else why the call cannot be judged; `forwards` maps a recorded callback address to the export it wraps.
    std::string build(const Graph &in, const Graph &out, const GraphLayout &layout,
                      const std::map<uint64_t, StatCallbackFn> &forwards = {});

    uint64_t list(uint64_t recorded) const;
    // Bytes the rebuilt list occupies; 0 when the graph does not hold it.
    size_t list_size(uint64_t recorded) const;
    uint64_t unit(uint64_t recorded) const;
    // The recorded identity behind a host pointer the core was given; 0 for null, ~0 for any other value.
    uint64_t recorded(uint64_t local) const;
    // The host stand-in for a recorded act pointer, 0 when no unit holds it.
    uint64_t act_token(uint64_t recorded_act) const;
    // Inaccessible stand-ins for pointers the graph does not hold, each with the field that held it.
    const std::vector<std::pair<uint64_t, const char *>> &guards() const { return guards_; }

    // Differences between memory and the return graph: list set reached from the roots, flags, base and full arrays.
    std::vector<std::string> compare(const Graph &out, const std::vector<uint64_t> &roots) const;
    // The recorded identities the recorder's walk reaches from these host lists.
    std::set<uint64_t> reach(const std::vector<uint64_t> &roots) const;
    CallbackCall callback(const StatCallback &seen, const GraphSet &set) const;
    // By ctx stand-in, the compat export each forwarded callback of the last build runs.
    const std::map<uint64_t, StatCallbackFn> &callback_forwards() const { return forward_of_token_; }

private:
    uint64_t token(uint64_t recorded, const char *field);
    uint64_t new_token(const char *field);
    uint64_t list_ref(uint64_t recorded, const char *field);
    uint64_t unit_ref(uint64_t recorded, const char *field);
    // True when the host list at `local` has bytes [off, off+width): a sized list stops at its recorded size.
    bool has_field(uint64_t local, intptr_t off, size_t width) const;
    void clear();

    GraphLayout layout_;
    std::map<uint64_t, std::unique_ptr<uint8_t[]>> lists_;
    std::map<uint64_t, size_t> list_sizes_;
    std::map<uint64_t, std::unique_ptr<uint8_t[]>> units_;
    std::map<uint64_t, uint64_t> reverse_;
    std::map<uint64_t, uint64_t> tokens_;
    std::map<std::pair<uint64_t, uint64_t>, uint64_t> callback_tokens_;
    std::map<uint64_t, std::pair<uint64_t, uint64_t>> callback_of_token_;
    std::map<uint64_t, StatCallbackFn> forward_of_token_;
    std::vector<std::pair<uint64_t, const char *>> guards_;
    uint64_t guard_base_ = 0;
    size_t guard_used_ = 0;
};

// The watched callbacks the recording made during call `seq`, in order.
std::vector<CallbackCall> recorded_callbacks(const GraphSet &set, const Graph &in, uint64_t seq);

// Why a callback of this graph cannot be checked (not watched, or outside the game image), or empty.
std::string unwatched_callbacks(const GraphSet &set, const Graph &in);

// TimeOfDay answers for the acts of this graph, from the call's own records first.
std::vector<TimeAnswer> time_of_day_answers(const GraphSet &set, const Graph &in, uint64_t seq, const GraphMemory &memory);

} // namespace oracle
