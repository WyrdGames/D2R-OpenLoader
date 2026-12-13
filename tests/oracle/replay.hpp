// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include "protos.hpp"
#include "statlist_graph.hpp"
#include "trace.hpp"

#include "openloader/compat/d2rcore_seam.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace oracle {

inline constexpr std::string_view kMatch = "match";
inline constexpr std::string_view kDiffer = "differ";
inline constexpr std::string_view kCrash = "crash";
inline constexpr std::string_view kUnimplemented = "unimplemented";
inline constexpr std::string_view kUnreplayable = "unreplayable";
inline constexpr std::string_view kNoComparison = "no_comparison";
inline constexpr std::string_view kNeedsGame = "needs_game";
inline constexpr std::string_view kNeedsGameRegistration = "needs_game_registration";
inline constexpr std::string_view kForwarded = "forwarded";
inline constexpr std::string_view kForwardArgsDiffer = "forward_args_differ";
inline constexpr std::string_view kFakeAgrees = "fake_agrees";
inline constexpr std::string_view kFakeDiffers = "fake_differs";

// Leading detail text of the two no_comparison verdicts of a stat-list graph replay.
inline constexpr std::string_view kGraphNoOp = "no-op";
inline constexpr std::string_view kGraphCallbacksUnrecorded = "callbacks_unrecorded";

bool pointer_like(uint64_t v);

// Released per-ordinal rule applied after the signature: ret 'v' ignores rax, 'b' compares AL, 'B' requires clean 32-bit 0/1 on replay against recorded AL, 0 keeps the signature's; unreplayable says why a call cannot run.
struct OrdinalRule {
    uint32_t ord;
    char ret;
    const char *unreplayable;
    // The known argument classes (ret is the known return class); a prototype that disagrees makes the call unreplayable.
    const char *args = nullptr;
    // Bit k: arg k is documented as a pointer although the capture types it as an integer (or the call has no prototype). A fault
    // near such an argument is game memory the trace did not dump. A fault near any other value is a crash.
    uint32_t ptr_args = 0;
    // Why a call whose recorded return is true (AL nonzero) cannot run: its success path needs state the harness lacks. A
    // call that recorded false is replayed, since a failure before that state is reached needs none of it.
    const char *unreplayable_if_true = nullptr;
    // Names the fake data this ordinal's answer comes from when the core cached its binding at registration, where the per-call
    // lookup tag of the fake game cannot see it. The verdict then reads fake_agrees or fake_differs.
    const char *fake_data = nullptr;
    // Arg k (0 or more) that, when zero, ends the call before it reads any other pointer argument: those need no dump.
    int null_guard = -1;
    // The call's answer depends on state a recorded success of a `prepares_game` call left. When the replay could not reproduce
    // that success, an agreement of this call may be an early failure of a path the recording never took.
    bool needs_prepared_game = false;
    // A recorded success of this call leaves the game prepared for the `needs_prepared_game` calls after it.
    bool prepares_game = false;
    // Hidden register name (from "hidden") mapped onto hidden_arg when captured; absent stays unreplayable.
    const char *hidden_reg = nullptr;
    int hidden_arg = -1;
};

const OrdinalRule *ordinal_rule(uint32_t ord);

// A fixed number, or the name of a game constant a bindings table supplies.
struct Bound {
    int fixed = -1;
    const char *constant = nullptr;
};

// How the public spec reads a packet argument, so that a call is judged unreplayable only when the bytes it reads lie
// beyond the captured dump (the shim dumps a string-typed buffer up to its first NUL). The core first checks the opcode at
// byte 0, then reads the length byte at length_offset, rejects a length outside [min_length, max_length], and else reads the
// packet's length bytes. length_first marks a decoder that reads the length byte before it checks the opcode.
struct PacketRule {
    uint32_t ord;
    int arg;
    Bound opcode;
    Bound length_offset;
    Bound min_length;
    Bound max_length;
    bool length_first;
};

const PacketRule *packet_rule(uint32_t ord);

// A byte buffer argument the released spec gives a separate size argument: the call reads at most `size` bytes of it (none when
// the size is 0). The shim dumps a string-typed buffer only up to its first NUL, so a call is judged by whether the dump covers
// the size it was given, not by whether the dump ends in a NUL. A decoder whose spec rejects early, before it reads the payload,
// names the constants it checks: a size at or below min_size reads none of the buffer, and an opcode other than `opcode` at
// byte 0 is rejected from that byte alone, so the size then needs no cover. Both stay open when the bindings do not supply them.
struct SizedBuffer {
    uint32_t ord;
    int buf;
    int size;
    Bound min_size = {};
    Bound opcode = {};
};

const SizedBuffer *sized_buffer(uint32_t ord, int arg);

// Game constants read by packet, sized-buffer, deep-read, and pointer-arithmetic rules.
std::vector<const char *> packet_rule_constants();
std::vector<const char *> replay_constant_names();
std::vector<const char *> replay_field_names();

struct Outcome {
    Outcome(std::string_view s, std::string d, std::string miss = {})
        : status(s), detail(std::move(d)), registration_miss(std::move(miss)) {}
    std::string_view status;
    std::string detail;
    // Unbound game fields and constants the call's group looked up while registering; the verdict above stands.
    std::string registration_miss;
    // For a needs_game call that ran on past its unbound lookups: what the call returned or did, as a status. The binding
    // misses decide the verdict, and this keeps the outcome that came after them.
    std::string secondary;
    // Stat gains a graph replay pushed to the fake queue; counted only, never compared.
    size_t stat_gains = 0;
};

// A field of a game unit or stat list, by its bound offset.
struct StatField {
    intptr_t offset = 0;
    const char *name = "";
    bool pointer = true;
};

inline constexpr size_t kUnrecordedPointers = 256;

// Integer-typed documented pointers and undumped stat-structure pointers, kept for blaming a later fault.
struct RawPointers {
    uint32_t mask = 0;
    std::array<uint64_t, kArgSlots> value{};
    uint32_t unrecorded = 0;
    std::array<uint64_t, kUnrecordedPointers> unrecorded_value{};
    std::array<const char *, kUnrecordedPointers> unrecorded_name{};
};

// The current call's dumped game memory; earlier calls' buffers stay alive but are never looked up again.
class Shadow {
public:
    uint64_t translate(uint64_t rec) const;
    uint64_t load(const Dump &d);
    uint64_t reserve(uint64_t p, size_t n);
    void store(uint64_t rec, const std::vector<uint8_t> &bytes);
    bool covers(uint64_t rec, size_t n) const;
    size_t span_from(uint64_t rec) const;
    void begin_call();

private:
    struct Region {
        uint64_t base = 0;
        size_t len = 0;
        std::unique_ptr<uint8_t[]> buf;
    };
    const Region *find(uint64_t rec) const;
    Region *make(uint64_t p, size_t n);
    std::map<uint64_t, Region> regions_;
    std::vector<std::unique_ptr<uint8_t[]>> retired_;
};

class Engine {
public:
    // forwarders maps ordinals the core forwards to a system DLL onto their target names.
    Engine(const ol_cr_export_table_t *exports, std::map<uint32_t, std::string> forwarders, const Protos &protos);
    ~Engine();
    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    // The verdict of a call that cannot or must not run (forwarder, no export, unreplayable ordinal, malformed ret), else nothing.
    std::optional<Outcome> preflight(const Call &c) const;

    // preflight, and a call it settled is remembered when it was a recorded success of a game-preparing ordinal that the replay
    // therefore never ran: later calls that depend on that preparation cannot be judged on an early failure agreeing.
    std::optional<Outcome> settle(const Call &c);

    // Replays one call; a crash inside the core ends the process (the runner isolates it).
    Outcome step(const Call &c, RawPointers *raw);

    // Ordinals whose group looked up an unbound field or constant at registration, each mapped to the names missed.
    void set_registration_misses(std::map<uint32_t, std::string> misses) { registration_misses_ = std::move(misses); }
    const std::string *registration_miss(uint32_t ord) const;

    bool has_export(uint32_t ord) const;

    void set_constants(std::map<std::string, intptr_t> values) { constants_ = std::move(values); }
    void set_fields(std::map<std::string, intptr_t> values) { fields_ = std::move(values); }

    // For these ordinals, a fault near an undumped pointer held by one of these fields is game memory the trace lacks.
    void set_stat_layout(std::set<uint32_t> ords, std::vector<StatField> fields) {
        stat_ords_ = std::move(ords);
        stat_fields_ = std::move(fields);
    }

    // Calls with an entry graph in `graphs` are replayed on it; a callback at an `export_thunks` offset also runs its export.
    void set_graphs(const GraphSet *graphs, GraphLayout layout, const std::map<uint64_t, StatCallbackFn> &export_thunks = {}) {
        graphs_ = graphs;
        graph_layout_ = std::move(layout);
        callback_forwards_.clear();
        for (const auto &[fn, rva] : graphs ? graphs->callback_rva : std::map<uint64_t, uint64_t>{})
            if (auto thunk = export_thunks.find(rva); thunk != export_thunks.end()) callback_forwards_[fn] = thunk->second;
    }

    // True when addr lies in the inaccessible range that stands in for game handles first seen through a passthrough slot.
    bool opaque_handle(uint64_t addr) const;

private:
    struct Prepared {
        std::array<uint64_t, kArgSlots> args{};
        std::array<bool, kArgSlots> in_shadow{};
        std::string blocked;
    };
    Outcome step_call(const Call &c, RawPointers *raw);
    Outcome step_graph(const Call &c, const Graph &in, const GraphExport &graph, RawPointers *raw);
    Prepared prepare(const Call &c, const Proto *proto, RawPointers *raw);
    uint64_t resolve(uint64_t v) const;
    uint64_t resolve_embedded(uint64_t v) const;
    std::optional<intptr_t> field_offset(const char *name) const;
    void relocate_bytes(uint8_t *dst, const uint8_t *src, size_t n) const;
    void relocate_known_unaligned(uint32_t ord, int arg, uint8_t *dst, const uint8_t *src, size_t n) const;
    void relocate_embedded_in_sub(const Dump &d, uint32_t ord) const;
    void evict_freed_handles();
    std::string packet_gap(const PacketRule &rule, const Dump &dump) const;
    std::string sized_gap(const SizedBuffer &rule, const Call &c, const Proto &proto, const Dump &dump) const;
    std::string pointer_arithmetic_gap(const Call &c, const Prepared &p) const;
    std::string deep_read_gap(const Call &c) const;
    bool bound_value(const Bound &b, int *out) const;
    bool pointer_unread(const Call &c, const Proto *proto, int arg) const;
    void capture(const Call &c);
    void note_unrecorded(const Call &c, RawPointers *raw) const;
    bool accept_allocated(const Dump &in, const std::vector<uint8_t> &recorded, std::vector<uint8_t> &want,
                          const uint8_t *ours) const;
    std::string compare_ptr(uint64_t rec, uint64_t ours);
    std::string compare_ret(const Call &c, char ret, const InvokeResult &r);
    uint64_t slot_return(uint64_t rec, char ret, bool *fresh) const;
    Outcome judge_forward(const Call &c, const Proto *proto, char ret, const Packed &packed, const InvokeResult &r, uint64_t slot_ret,
                          bool fresh);

    const ol_cr_export_table_t *exports_;
    std::map<uint32_t, std::string> forwarders_;
    std::map<uint32_t, std::string> registration_misses_;
    std::map<std::string, intptr_t> constants_;
    std::map<std::string, intptr_t> fields_;
    std::set<uint32_t> stat_ords_;
    std::vector<StatField> stat_fields_;
    const Protos &protos_;
    const GraphSet *graphs_ = nullptr;
    GraphLayout graph_layout_;
    std::map<uint64_t, StatCallbackFn> callback_forwards_;
    GraphMemory graph_memory_;
    Shadow shadow_;
    std::unordered_map<uint64_t, uint64_t> rec_to_ours_;
    std::unordered_map<uint64_t, uint64_t> ours_to_rec_;
    uint64_t opaque_base_ = 0;
    size_t opaque_used_ = 0;
    bool prepare_unreplayed_ = false;
};

std::string hex(uint64_t v);

// Prefixes detail with "reentrant depth D in seq P" for a nested call.
std::string with_context(const Call &c, std::string detail);

} // namespace oracle
