// SPDX-License-Identifier: LGPL-3.0-or-later
#include "binding_hook.hpp"
#include "fake_game.hpp"
#include "json.hpp"
#include "kernel32.h"
#include "replay.hpp"
#include "runner.hpp"
#include "statlist_graph.hpp"
#include "table_rows.hpp"
#include "trace.hpp"
#include "value_bindings.hpp"

#include "openloader/compat/d2rcore_compose.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(__SANITIZE_ADDRESS__)
extern "C" const char *__asan_default_options() {
    return "detect_leaks=0:handle_segv=0:handle_sigbus=0:handle_abort=0:allow_user_segv_handler=1";
}
#endif

namespace {

constexpr int kExitOk = 0;
constexpr int kExitUsage = 2;
constexpr int kExitInternal = 3;
constexpr int kExitSkip = 77;

int usage() {
    std::fprintf(stderr,
                 "usage: ol_oracle_replay (--trace PATH | --from-env VAR) [--out DIR] [--batch N] [--timeout SECONDS]\n"
                 "                        [--sigtable FILE | --no-sigtable]\n"
                 "                        [--bindings FILE] [--tables DIR]\n"
                 "  PATH is a run directory holding trace.jsonl (and marks.jsonl), or a trace.jsonl file.\n"
                 "  --from-env VAR reads PATH from the environment and exits 77 (skip) when it is unset or missing.\n"
                 "  A run directory without trace.jsonl also exits 77 (skip).\n"
                 "  --out defaults to <run dir>/replay; it receives results.jsonl and replay.stderr.log.\n"
                 "  Prototypes come from --sigtable, else $ORACLE_SIGTABLE, else <run dir>/../../d2rcore-sigtable.json\n"
                 "  when present, else the built-in table; --no-sigtable forces the built-in table.\n"
                 "  --bindings FILE (else $ORACLE_BINDINGS) binds the game.const.* and game.field.* values of a private\n"
                 "  bindings table that the fake game does not bind itself; no function, variable or address is read. A recorded\n"
                 "  statChangeCallback at the offset game.const.export_thunk.<export> names also runs that compat export.\n"
                 "  --tables DIR serves the ItemStatCost and CharStats rows of a private table dump (manifest.jsonl and the\n"
                 "  row files). A trace with stat-list graphs is replayed on them; they need --bindings and --tables.\n");
    return kExitUsage;
}

// A directory that holds neither trace.jsonl nor trace.jsonl.zst: nothing was recorded there yet.
bool is_empty_run_dir(const std::string &arg) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir(arg);
    return fs::is_directory(dir, ec) && !fs::exists(dir / "trace.jsonl", ec) && !fs::exists(dir / "trace.jsonl.zst", ec);
}

struct Summary {
    std::map<std::string, std::map<std::string, size_t>> by_phase;
    std::map<std::string, size_t> total;
    std::map<std::string, size_t> unjudged_reasons;
    std::vector<std::string> order;
    uint64_t stat_gains = 0;
};

bool is_unjudged(std::string_view status) {
    return status == oracle::kUnreplayable || status == oracle::kNoComparison || status == oracle::kNeedsGame ||
           status == oracle::kNeedsGameRegistration;
}

std::string normalize_unjudged_reason(std::string_view status, std::string_view detail) {
    auto trim = [](std::string_view sv) {
        size_t a = sv.find_first_not_of(" \t\r\n");
        if (a == std::string_view::npos) return std::string_view{};
        size_t b = sv.find_last_not_of(" \t\r\n");
        return sv.substr(a, b - a + 1);
    };
    std::string_view s = trim(detail);
    constexpr std::string_view kPrefix = "reentrant depth ";
    if (s.rfind(kPrefix, 0) == 0) {
        size_t p = kPrefix.size();
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') ++p;
        if (p > kPrefix.size()) {
            constexpr std::string_view kInSeq = " in seq ";
            if (s.substr(p).rfind(kInSeq, 0) == 0) {
                size_t q = p + kInSeq.size();
                while (q < s.size() && s[q] >= '0' && s[q] <= '9') ++q;
                if (q > p + kInSeq.size()) p = q;
            }
            if (p == s.size()) s = {};
            else if (s.substr(p).rfind("; ", 0) == 0) s = trim(s.substr(p + 2));
        }
    }
    if (size_t then_at = s.find(" (then "); then_at != std::string_view::npos) s = trim(s.substr(0, then_at));
    if (s.empty()) return std::string(status);
    std::string tag = std::string(status) + ":";
    if (s.rfind(tag, 0) == 0) return std::string(s);
    return tag + " " + std::string(s);
}

bool summarize(const std::string &path, Summary *s, std::string *error) {
    std::ifstream in(path);
    std::string line;
    size_t number = 0;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line.find("\"kind\"") != std::string::npos) continue;
        auto rec = oracle::json::parse(line, error);
        const oracle::json::Value *phase = rec ? rec->get("phase") : nullptr;
        const oracle::json::Value *status = rec ? rec->get("status") : nullptr;
        const oracle::json::Value *detail = rec ? rec->get("detail") : nullptr;
        if (!phase || !status || !phase->is_string() || !status->is_string()) {
            *error = path + ":" + std::to_string(number) + ": bad result line";
            return false;
        }
        if (!s->by_phase.count(phase->str)) s->order.push_back(phase->str);
        ++s->by_phase[phase->str][status->str];
        ++s->total[status->str];
        if (const oracle::json::Value *pushed = rec->get("stat_gains"); pushed && pushed->is_int())
            s->stat_gains += static_cast<uint64_t>(pushed->i);
        if (is_unjudged(status->str)) {
            std::string_view d = (detail && detail->is_string()) ? std::string_view(detail->str) : std::string_view{};
            ++s->unjudged_reasons[normalize_unjudged_reason(status->str, d)];
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    std::string trace_arg, out_dir, env_name, sigtable, bindings_file, tables_dir;
    bool no_sigtable = false;
    size_t batch = 4096;
    unsigned timeout_s = 10;
    for (int k = 1; k < argc; ++k) {
        std::string a = argv[k];
        auto value = [&]() -> const char * { return k + 1 < argc ? argv[++k] : nullptr; };
        const char *v = nullptr;
        if (a == "--trace" && (v = value())) trace_arg = v;
        else if (a == "--from-env" && (v = value())) env_name = v;
        else if (a == "--out" && (v = value())) out_dir = v;
        else if (a == "--sigtable" && (v = value())) sigtable = v;
        else if (a == "--no-sigtable") no_sigtable = true;
        else if (a == "--bindings" && (v = value())) bindings_file = v;
        else if (a == "--tables" && (v = value())) tables_dir = v;
        else if (a == "--batch" && (v = value())) batch = std::strtoul(v, nullptr, 10);
        else if (a == "--timeout" && (v = value())) timeout_s = static_cast<unsigned>(std::strtoul(v, nullptr, 10));
        else return usage();
    }
    if (!env_name.empty()) {
        const char *env = std::getenv(env_name.c_str());
        std::error_code ec;
        if (!env || !*env || !std::filesystem::exists(env, ec)) {
            std::printf("SKIP: %s is unset or names a missing path\n", env_name.c_str());
            return kExitSkip;
        }
        trace_arg = env;
    }
    if (trace_arg.empty() || batch == 0 || timeout_s == 0) return usage();
    if (is_empty_run_dir(trace_arg)) {
        std::printf("SKIP: %s holds no trace.jsonl\n", trace_arg.c_str());
        return kExitSkip;
    }

    oracle::TracePaths paths;
    oracle::Trace trace;
    std::string error;
    if (!oracle::resolve_paths(trace_arg, &paths, &error) || !oracle::load_trace(paths, &trace, &error)) {
        std::fprintf(stderr, "ol_oracle_replay: %s\n", error.c_str());
        return kExitUsage;
    }
    oracle::GraphSet graphs;
    if (!oracle::load_graphs(paths.trace, &graphs, &error)) {
        std::fprintf(stderr, "ol_oracle_replay: %s\n", error.c_str());
        return kExitUsage;
    }
    oracle::Protos protos = oracle::Protos::builtin();
    if (!no_sigtable) {
        std::error_code sec;
        const char *env_sig = std::getenv("ORACLE_SIGTABLE");
        if (sigtable.empty() && env_sig && *env_sig) sigtable = env_sig;
        if (sigtable.empty()) {
            auto guess = std::filesystem::path(paths.run_dir) / ".." / ".." / "d2rcore-sigtable.json";
            if (std::filesystem::is_regular_file(guess, sec)) sigtable = guess.lexically_normal().string();
        }
        if (!sigtable.empty() && !protos.load_sigtable(sigtable, &error)) {
            std::fprintf(stderr, "ol_oracle_replay: signature table: %s\n", error.c_str());
            return kExitUsage;
        }
    }
    if (out_dir.empty()) out_dir = (std::filesystem::path(paths.run_dir) / "replay").string();
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    ol_cr_bindings_t *bindings = ol_cr_bindings_create();
    ol_cr_export_table_t *exports = ol_cr_export_table_create();
    if (!oracle::hook::install()) {
        std::fprintf(stderr, "ol_oracle_replay: cannot reserve the binding stand-in region\n");
        return kExitInternal;
    }
    oracle::fake_game_install(bindings);
    oracle::ValueBindingStats value_stats;
    if (bindings_file.empty()) {
        const char *env_bindings = std::getenv("ORACLE_BINDINGS");
        if (env_bindings && *env_bindings) bindings_file = env_bindings;
    }
    if (!bindings_file.empty() && !oracle::load_value_bindings(bindings_file, bindings, &value_stats, &error)) {
        std::fprintf(stderr, "ol_oracle_replay: bindings: %s\n", error.c_str());
        return kExitUsage;
    }
    if (tables_dir.empty() && !graphs.tables_dir.empty()) {
        const std::filesystem::path named(graphs.tables_dir);
        const std::filesystem::path dump = std::filesystem::path(paths.run_dir) / named;
        std::error_code dump_ec;
        const bool inside = named.is_relative() && std::none_of(named.begin(), named.end(), [](const auto &part) { return part == ".."; });
        if (inside && std::filesystem::is_regular_file(dump / "manifest.jsonl", dump_ec)) tables_dir = dump.string();
    }
    oracle::TableContexts table_contexts;
    if (!tables_dir.empty() && !oracle::bind_table_rows(tables_dir, bindings, &table_contexts, &error)) {
        std::fprintf(stderr, "ol_oracle_replay: tables: %s\n", error.c_str());
        return kExitUsage;
    }
    std::map<uint32_t, std::string> registration_misses;
    std::set<uint32_t> stat_ords;
    size_t group_count = 0;
    const ol_cr_group_desc_t *groups = ol_cr_groups(&group_count);
    for (size_t g = 0; g < group_count; ++g) {
        const size_t first = ol_cr_export_table_count(exports);
        oracle::hook::begin_registration();
        groups[g].reg(exports, bindings);
        const std::string missed = oracle::hook::end_registration();
        for (size_t k = first; std::string_view(groups[g].name) == "widestats" && k < ol_cr_export_table_count(exports); ++k) {
            uint32_t ord = 0;
            if (ol_cr_export_table_entry_at(exports, k, &ord, nullptr)) stat_ords.insert(ord);
        }
        for (size_t k = first; !missed.empty() && k < ol_cr_export_table_count(exports); ++k) {
            uint32_t ord = 0;
            if (ol_cr_export_table_entry_at(exports, k, &ord, nullptr)) registration_misses[ord] = missed;
        }
    }

    std::map<uint32_t, std::string> forwarders;
    const ol_cr_k32_fwd_t *fwd = ol_cr_kernel32_fwd_table();
    for (size_t k = 0; k < ol_cr_kernel32_fwd_count(); ++k) forwarders[fwd[k].ordinal] = fwd[k].target;

    const size_t registration_missed = registration_misses.size();
    oracle::Engine engine(exports, std::move(forwarders), protos);
    {
        // The few game constants the packet rules read, when the fake game or the bindings table binds them.
        std::map<std::string, intptr_t> packet_constants;
        for (const char *name : oracle::packet_rule_constants()) {
            ol_cr_binding_kind_t kind;
            ol_cr_binding_value_t value{};
            if (ol_cr_bindings_get(bindings, name, &kind, &value) && kind == OL_CR_BIND_CONST)
                packet_constants[name] = value.constant;
        }
        engine.set_constants(std::move(packet_constants));
    }
    {
        std::vector<oracle::StatField> fields;
        for (const char *name : {"game.field.Unit.statList", "game.field.StatList.unit", "game.field.StatList.ownerUnit",
                                 "game.field.StatList.parent", "game.field.StatList.firstModifier",
                                 "game.field.StatList.secondModifierHead", "game.field.StatList.next",
                                 "game.field.StatList.prev", "game.field.StatList.baseStats",
                                 "game.field.StatList.fullStats", "game.field.StatList.changedKeys",
                                 "game.field.StatList.poisonSources"}) {
            ol_cr_binding_kind_t kind;
            ol_cr_binding_value_t value{};
            if (ol_cr_bindings_get(bindings, name, &kind, &value) && kind == OL_CR_BIND_FIELD)
                fields.push_back({value.field, name});
        }
        {
            ol_cr_binding_kind_t kind;
            ol_cr_binding_value_t value{};
            if (ol_cr_bindings_get(bindings, "game.field.Unit.dataCtx", &kind, &value) && kind == OL_CR_BIND_FIELD)
                fields.push_back({value.field, "game.field.Unit.dataCtx", false});
        }
        engine.set_stat_layout(std::move(stat_ords), std::move(fields));
    }
    engine.set_registration_misses(std::move(registration_misses));
    const oracle::GraphLayout graph_fields = oracle::graph_layout(bindings);
    const std::map<uint64_t, oracle::StatCallbackFn> export_thunks = oracle::export_thunks(bindings, exports);
    engine.set_graphs(&graphs, graph_fields, export_thunks);
    oracle::RunOptions opt;
    opt.results_path = (std::filesystem::path(out_dir) / "results.jsonl").string();
    opt.stderr_path = (std::filesystem::path(out_dir) / "replay.stderr.log").string();
    opt.batch = batch;
    opt.timeout_s = timeout_s;
    if (!oracle::run_isolated(trace, engine, opt, &error)) {
        std::fprintf(stderr, "ol_oracle_replay: %s\n", error.c_str());
        return kExitInternal;
    }

    std::vector<uint32_t> never;
    for (size_t k = 0; k < ol_cr_export_table_count(exports); ++k) {
        uint32_t ord = 0;
        if (ol_cr_export_table_entry_at(exports, k, &ord, nullptr) && !trace.called_ords.count(ord) &&
            !trace.data_ords.count(ord))
            never.push_back(ord);
    }
    std::sort(never.begin(), never.end());
    {
        std::ofstream res(opt.results_path, std::ios::app);
        for (uint32_t ord : never) res << "{\"kind\":\"never_called\",\"ord\":" << ord << "}\n";
        if (!res) {
            std::fprintf(stderr, "ol_oracle_replay: %s: write failed\n", opt.results_path.c_str());
            return kExitInternal;
        }
    }

    Summary sum;
    if (!summarize(opt.results_path, &sum, &error)) {
        std::fprintf(stderr, "ol_oracle_replay: %s\n", error.c_str());
        return kExitInternal;
    }
    std::printf("oracle replay: %zu calls from %s\n", trace.calls.size(), paths.trace.c_str());
    std::printf("  prototypes: %zu from %s\n", protos.size(), protos.source().c_str());
    if (!bindings_file.empty())
        std::printf("  private values: %zu constants and %zu fields bound (%zu names keep the fake game's value)\n",
                    value_stats.consts, value_stats.fields, value_stats.kept_fake);
    if (!export_thunks.empty())
        std::printf("  export thunks: %zu recorded callback offsets forward to their compat export\n", export_thunks.size());
    if (!tables_dir.empty())
        std::printf("  table rows: ItemStatCost for %zu data contexts, CharStats for %zu\n", table_contexts.item_stat_cost,
                    table_contexts.char_stats);
    std::vector<std::string_view> seen(sum.order.begin(), sum.order.end());
    std::vector<std::string_view> phases = seen;
    std::stable_sort(phases.begin(), phases.end(),
                     [&](std::string_view a, std::string_view b) { return oracle::phase_before(a, b, seen); });
    for (std::string_view phase : phases) {
        auto it = sum.by_phase.find(std::string(phase));
        std::printf("  %-10.*s", static_cast<int>(phase.size()), phase.data());
        for (const auto &[status, n] : it->second) std::printf(" %s=%zu", status.c_str(), n);
        std::printf("\n");
    }
    std::printf("  ordinals whose group missed a game field or constant at registration: %zu\n", registration_missed);
    std::printf("  total     ");
    for (const auto &[status, n] : sum.total) std::printf(" %s=%zu", status.c_str(), n);
    auto count_of = [&](std::string_view key) -> size_t {
        auto it = sum.total.find(std::string(key));
        return it == sum.total.end() ? 0 : it->second;
    };
    const size_t n_match = count_of(oracle::kMatch);
    const size_t n_differ = count_of(oracle::kDiffer);
    const size_t n_crash = count_of(oracle::kCrash);
    const size_t n_unimpl = count_of(oracle::kUnimplemented);
    const size_t n_fake_ok = count_of(oracle::kFakeAgrees);
    const size_t n_fake_diff = count_of(oracle::kFakeDiffers);
    const size_t n_no_cmp = count_of(oracle::kNoComparison);
    const size_t n_strict = n_match + n_differ + n_crash + n_unimpl;
    const size_t n_raw = n_strict + n_fake_ok + n_fake_diff;
    const size_t n_fwd = count_of(oracle::kForwarded) + count_of(oracle::kForwardArgsDiffer);
    const size_t n_unjudged = count_of(oracle::kUnreplayable) + n_no_cmp + count_of(oracle::kNeedsGame) +
                              count_of(oracle::kNeedsGameRegistration);
    const size_t n_total = n_raw + n_fwd + n_unjudged;
    const size_t n_judged = n_total - n_unjudged;
    std::printf("\n  parity    strict=");
    if (n_strict) std::printf("%.2f%% (%zu/%zu)", 100.0 * static_cast<double>(n_match) / static_cast<double>(n_strict), n_match, n_strict);
    else std::printf("- (0/0)");
    std::printf(" raw=");
    if (n_raw) std::printf("%.2f%% (%zu/%zu)", 100.0 * static_cast<double>(n_match + n_fake_ok) / static_cast<double>(n_raw), n_match + n_fake_ok, n_raw);
    else std::printf("- (0/0)");
    std::printf(" no_comparison=%zu", n_no_cmp);
    std::printf("\n  judged    ");
    if (n_total)
        std::printf("%.2f%% (%zu/%zu)", 100.0 * static_cast<double>(n_judged) / static_cast<double>(n_total), n_judged, n_total);
    else
        std::printf("- (0/0)");
    std::printf(" [strict=%zu fake=%zu forwarded=%zu unjudged=%zu]", n_strict, n_fake_ok + n_fake_diff, n_fwd, n_unjudged);
    if (!sum.unjudged_reasons.empty()) {
        std::vector<std::pair<std::string, size_t>> reasons(sum.unjudged_reasons.begin(), sum.unjudged_reasons.end());
        std::sort(reasons.begin(), reasons.end(), [](const auto &a, const auto &b) {
            return a.second != b.second ? a.second > b.second : a.first < b.first;
        });
        std::printf("\n  top unjudged reasons:");
        for (size_t i = 0; i < reasons.size() && i < 20; ++i)
            std::printf("\n    %6zu  %s", reasons[i].second, reasons[i].first.c_str());
    }
    if (!graphs.in.empty() || !graphs.skipped.empty()) {
        auto tagged = [&](std::string_view tag) {
            const std::string key = std::string(oracle::kNoComparison) + ": " + std::string(tag);
            size_t n = 0;
            for (const auto &[reason, count] : sum.unjudged_reasons)
                if (reason.rfind(key, 0) == 0) n += count;
            return n;
        };
        std::printf("\n  graphs    entry=%zu return=%zu no-op=%zu callbacks_unrecorded=%zu", graphs.in.size(), graphs.out.size(),
                    tagged(oracle::kGraphNoOp), tagged(oracle::kGraphCallbacksUnrecorded));
        std::printf(" graphskip=%zu", graphs.skipped.size());
        std::printf(" stat_gains=%llu (not compared)", static_cast<unsigned long long>(sum.stat_gains));
        std::map<std::string, size_t> why;
        for (const auto &[seq, reason] : graphs.skipped) ++why[reason];
        for (const auto &[reason, count] : why) std::printf(" %s=%zu", reason.c_str(), count);
        if (!graphs.tables_trigger.empty()) std::printf(" tables=%s", graphs.tables_trigger.c_str());
        if (!graph_fields.missing.empty()) std::printf(" (bindings lack %s)", graph_fields.missing.c_str());
    }
    std::printf("\n  never_called=%zu dropped_by_cap=%llu skipped_records=%llu\n", never.size(),
                static_cast<unsigned long long>(trace.dropped_calls),
                static_cast<unsigned long long>(trace.skipped_records - graphs.records));
    if (const char *unbound = ol_cr_first_unbound_required(bindings))
        std::printf("  note: the fake game leaves required binding %s unbound\n", unbound);
    std::printf("  results: %s\n", opt.results_path.c_str());
    return kExitOk;
}
