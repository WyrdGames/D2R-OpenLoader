// SPDX-License-Identifier: LGPL-3.0-or-later
#include "trace.hpp"

#include "json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace oracle {

bool phase_before(std::string_view a, std::string_view b, const std::vector<std::string_view> &seen) {
    auto rank = [&](std::string_view p) -> size_t {
        for (size_t k = 0; k < kPhases.size(); ++k)
            if (kPhases[k] == p) return k;
        auto it = std::find(seen.begin(), seen.end(), p);
        return kPhases.size() + static_cast<size_t>(it - seen.begin());
    };
    return rank(a) < rank(b);
}

bool resolve_paths(const std::string &arg, TracePaths *out, std::string *error) {
    std::error_code ec;
    fs::path p(arg);
    fs::path trace;
    if (fs::is_directory(p, ec)) {
        trace = p / "trace.jsonl";
        if (!fs::exists(trace, ec) && fs::exists(p / "trace.jsonl.zst", ec)) {
            *error = (p / "trace.jsonl.zst").string() +
                     ": compressed traces are not read; run `zstd -d` on it first";
            return false;
        }
    } else {
        trace = p;
        if (trace.extension() == ".zst") {
            *error = arg + ": compressed traces are not read; run `zstd -d` on it first";
            return false;
        }
    }
    if (!fs::is_regular_file(trace, ec)) {
        *error = trace.string() + ": no trace file";
        return false;
    }
    out->trace = trace.string();
    out->run_dir = trace.parent_path().string();
    fs::path marks = trace.parent_path() / "marks.jsonl";
    out->marks = fs::exists(marks, ec) ? marks.string() : std::string();
    return true;
}

namespace {

bool to_u64(const json::Value *v, uint64_t *out) {
    if (!v) return false;
    if (v->is_int()) {
        *out = static_cast<uint64_t>(v->i);
        return true;
    }
    if (!v->is_string()) return false;
    const std::string &s = v->str;
    if (s.size() < 3 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X') || s.size() > 18) return false;
    uint64_t r = 0;
    for (size_t k = 2; k < s.size(); ++k) {
        char c = s[k];
        r <<= 4;
        if (c >= '0' && c <= '9') r |= static_cast<uint64_t>(c - '0');
        else if (c >= 'a' && c <= 'f') r |= static_cast<uint64_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') r |= static_cast<uint64_t>(c - 'A' + 10);
        else return false;
    }
    *out = r;
    return true;
}

bool to_i64(const json::Value *v, int64_t *out) {
    if (!v || !v->is_int()) return false;
    *out = v->i;
    return true;
}

bool hex_bytes(const std::string &s, std::vector<uint8_t> *out) {
    if (s.size() % 2) return false;
    out->resize(s.size() / 2);
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t k = 0; k < out->size(); ++k) {
        int hi = nib(s[2 * k]), lo = nib(s[2 * k + 1]);
        if (hi < 0 || lo < 0) return false;
        (*out)[k] = static_cast<uint8_t>(hi << 4 | lo);
    }
    return true;
}

bool parse_dump(const json::Value &d, Dump *dump) {
    if (!d.is_object()) return false;
    int64_t n = 0;
    const json::Value *hex = d.get("hex");
    return to_u64(d.get("p"), &dump->p) && to_i64(d.get("n"), &n) && hex && hex->is_string() &&
           hex_bytes(hex->str, &dump->bytes) && static_cast<int64_t>(dump->bytes.size()) == n;
}

bool dumps(const json::Value *v, std::map<int, Dump> *out, std::string *why) {
    if (!v) return true;
    if (!v->is_object()) return *why = "dump map is not an object", false;
    for (const auto &[key, d] : v->obj) {
        char *end = nullptr;
        long idx = std::strtol(key.c_str(), &end, 10);
        if (key.empty() || *end || idx < 0 || idx >= kArgSlots)
            return *why = "bad arg index " + key, false;
        Dump dump;
        if (!parse_dump(d, &dump)) return *why = "bad dump for arg " + key, false;
        (*out)[static_cast<int>(idx)] = std::move(dump);
    }
    return true;
}

bool named_dumps(const json::Value *v, std::map<std::string, Dump> *out, std::string *why) {
    if (!v) return true;
    if (!v->is_object()) return *why = "hidden dump map is not an object", false;
    for (const auto &[key, d] : v->obj) {
        if (key.empty()) return *why = "empty hidden register name", false;
        Dump dump;
        if (!parse_dump(d, &dump)) return *why = "bad dump for hidden " + key, false;
        (*out)[key] = std::move(dump);
    }
    return true;
}

bool sub_dumps(const json::Value *v, std::vector<Dump> *out, std::string *why) {
    if (!v) return true;
    if (v->is_array()) {
        for (const auto &d : v->arr) {
            Dump dump;
            if (!parse_dump(d, &dump)) return *why = "bad secondary dump entry", false;
            out->push_back(std::move(dump));
        }
        return true;
    }
    if (v->is_object()) {
        for (const auto &[key, d] : v->obj) {
            Dump dump;
            if (!parse_dump(d, &dump)) return *why = "bad secondary dump " + key, false;
            out->push_back(std::move(dump));
        }
        return true;
    }
    return *why = "secondary dumps must be an array or object", false;
}

bool regs(const json::Value *v, uint64_t *dst, size_t max, bool required, std::string *why,
          const char *name) {
    if (!v) return !required || (*why = std::string("missing ") + name, false);
    if (!v->is_array() || v->arr.size() > max) return *why = std::string("bad ") + name, false;
    for (size_t k = 0; k < v->arr.size(); ++k)
        if (!to_u64(&v->arr[k], &dst[k])) return *why = std::string("bad ") + name, false;
    return true;
}

struct RawMark {
    bool shim_clock = false;
    int64_t when = 0;
    std::string_view phase;
};

bool read_mark(const json::Value &rec, RawMark *m, std::set<std::string, std::less<>> &names, std::string *why) {
    const json::Value *ph = rec.get("phase");
    if (!ph || !ph->is_string() || ph->str.empty()) return *why = "mark without a phase name", false;
    m->phase = *names.insert(ph->str).first;
    if (to_i64(rec.get("t"), &m->when)) {
        m->shim_clock = true;
        return true;
    }
    if (to_i64(rec.get("unix_ns"), &m->when)) return true;
    return *why = "mark without t or unix_ns", false;
}

constexpr uint64_t kGbpOrdinalBase = 60000;

bool parse_unwind_ordinal(std::string_view note, uint64_t *ord) {
    constexpr std::string_view kPrefix = "unwind: ordinal ";
    if (note.rfind(kPrefix, 0) != 0) return false;
    note.remove_prefix(kPrefix.size());
    if (note.empty() || note[0] < '0' || note[0] > '9') return false;
    uint64_t v = 0;
    size_t i = 0;
    while (i < note.size() && note[i] >= '0' && note[i] <= '9') {
        const uint64_t d = static_cast<uint64_t>(note[i] - '0');
        if (v > (~uint64_t{0} - d) / 10) return false;
        v = v * 10 + d;
        ++i;
    }
    if (i < note.size() && note[i] != ' ') return false;
    *ord = v;
    return true;
}

template <class Fn>
bool each_line(const std::string &path, std::string *error, Fn &&fn) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return *error = path + ": cannot open", false;
    std::string line;
    size_t number = 0;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::string why;
        auto rec = json::parse(line, &why);
        if (rec && !rec->is_object()) why = "not a JSON object";
        if (!rec || !rec->is_object() || !fn(*rec, &why)) {
            *error = path + ":" + std::to_string(number) + ": " + why;
            return false;
        }
    }
    return true;
}

} // namespace

bool load_trace(const TracePaths &paths, Trace *out, std::string *error) {
    Trace &tr = *out;
    std::vector<RawMark> raw_marks;
    std::unordered_map<uint64_t, size_t> by_seq;
    std::optional<std::pair<int64_t, int64_t>> clock;
    struct Ret {
        uint64_t seq = 0, rax = 0, x0 = 0;
        std::string error;
        std::map<int, Dump> out;
        std::map<std::string, Dump> hidden_out;
        std::vector<Dump> sub_out;
    };
    std::vector<Ret> rets;
    std::vector<std::pair<uint64_t, std::string>> unwinds;

    auto on_record = [&](const json::Value &rec, std::string *why) -> bool {
        const json::Value *k = rec.get("k");
        if (!k || !k->is_string()) return *why = "record without k", false;
        const std::string &kind = k->str;
        if (kind == "call") {
            Call c;
            int64_t depth = 0;
            uint64_t ord = 0;
            if (!to_u64(rec.get("seq"), &c.seq) || !to_u64(rec.get("ord"), &ord) ||
                !to_u64(rec.get("tid"), &c.tid) || !to_i64(rec.get("t"), &c.t))
                return *why = "call without seq, ord, tid or t", false;
            to_i64(rec.get("depth"), &depth);
            c.ord = static_cast<uint32_t>(ord);
            c.depth = static_cast<int>(depth);
            const json::Value *s_val = rec.get("s");
            if (!regs(rec.get("a"), c.a.data(), 4, true, why, "a") ||
                !regs(s_val, c.a.data() + 4, kArgSlots - 4, false, why, "s") ||
                !regs(rec.get("x"), c.x.data(), 4, false, why, "x") || !dumps(rec.get("in"), &c.in, why) ||
                !named_dumps(rec.get("hidden"), &c.hidden, why) || !sub_dumps(rec.get("sub"), &c.sub, why))
                return false;
            c.recorded_args = 4 + (s_val ? s_val->arr.size() : 0);
            if (by_seq.count(c.seq)) return *why = "duplicate call seq " + std::to_string(c.seq), false;
            by_seq[c.seq] = tr.calls.size();
            tr.called_ords.insert(c.ord);
            tr.calls.push_back(std::move(c));
        } else if (kind == "ret") {
            Ret r;
            if (!to_u64(rec.get("seq"), &r.seq)) return *why = "ret without seq", false;
            if (!to_u64(rec.get("rax"), &r.rax)) r.error = "ret record has a missing or malformed rax";
            else if (!to_u64(rec.get("x0"), &r.x0)) r.error = "ret record has a missing or malformed x0";
            if (!dumps(rec.get("out"), &r.out, why) || !named_dumps(rec.get("hidden_out"), &r.hidden_out, why) ||
                !sub_dumps(rec.get("sub_out"), &r.sub_out, why))
                return false;
            rets.push_back(std::move(r));
        } else if (kind == "cb") {
            const json::Value *note = rec.get("note");
            uint64_t seq = 0;
            if (note && note->is_string() && note->str.rfind("unwind", 0) == 0 && to_u64(rec.get("seq"), &seq))
                unwinds.emplace_back(seq, note->str);
        } else if (kind == "mark") {
            RawMark m;
            if (!read_mark(rec, &m, tr.phase_names, why)) return false;
            raw_marks.push_back(m);
        } else if (kind == "clock") {
            int64_t t = 0, unix_ns = 0;
            if (!to_i64(rec.get("t"), &t) || !to_i64(rec.get("unix_ns"), &unix_ns))
                return *why = "clock without t or unix_ns", false;
            clock = {t, unix_ns};
        } else if (kind == "header") {
            const json::Value *ex = rec.get("exports");
            if (ex && ex->is_array())
                for (const auto &e : ex->arr) {
                    uint64_t ord = 0;
                    const json::Value *exec = e.get("exec");
                    if (to_u64(e.get("ord"), &ord) && exec && exec->kind == json::Value::Kind::Bool && !exec->b)
                        tr.data_ords.insert(static_cast<uint32_t>(ord));
                }
        } else if (kind == "drop") {
            uint64_t ord = 0, count = 0;
            if (!to_u64(rec.get("ord"), &ord)) return *why = "drop without ord", false;
            to_u64(rec.get("count"), &count);
            tr.called_ords.insert(static_cast<uint32_t>(ord));
            tr.dropped_calls += count;
        } else {
            ++tr.skipped_records;
        }
        return true;
    };

    if (!each_line(paths.trace, error, on_record)) return false;
    for (Ret &r : rets) {
        auto it = by_seq.find(r.seq);
        if (it == by_seq.end()) return *error = paths.trace + ": ret for unknown seq " + std::to_string(r.seq), false;
        Call &c = tr.calls[it->second];
        c.has_ret = true;
        c.rax = r.rax;
        c.x0 = r.x0;
        c.ret_error = std::move(r.error);
        c.out = std::move(r.out);
        c.hidden_out = std::move(r.hidden_out);
        c.sub_out = std::move(r.sub_out);
    }
    for (auto &[seq, note] : unwinds) {
        auto it = by_seq.find(seq);
        if (it == by_seq.end()) {
            uint64_t ord = 0;
            if (parse_unwind_ordinal(note, &ord) && ord >= kGbpOrdinalBase) {
                ++tr.skipped_records;
                continue;
            }
            return *error = paths.trace + ": unwind for unknown seq " + std::to_string(seq), false;
        }
        tr.calls[it->second].unwind = std::move(note);
    }
    if (!paths.marks.empty() &&
        !each_line(paths.marks, error, [&](const json::Value &rec, std::string *why) {
            const json::Value *k = rec.get("k");
            if (k && k->is_string() && k->str != "mark") return *why = "marks.jsonl holds a non-mark record", false;
            RawMark m;
            if (!read_mark(rec, &m, tr.phase_names, why)) return false;
            raw_marks.push_back(m);
            return true;
        }))
        return false;

    for (const RawMark &m : raw_marks) {
        if (!m.shim_clock && !clock) {
            *error = "a mark carries unix_ns but the trace has no clock record";
            return false;
        }
        int64_t t = m.shim_clock ? m.when : m.when - clock->second + clock->first;
        tr.marks.push_back({t, m.phase});
    }
    std::stable_sort(tr.marks.begin(), tr.marks.end(),
                     [](const Mark &x, const Mark &y) { return x.t < y.t; });
    std::sort(tr.calls.begin(), tr.calls.end(),
              [](const Call &x, const Call &y) { return x.seq < y.seq; });

    std::unordered_map<uint64_t, std::vector<uint64_t>> open_by_tid;
    for (Call &c : tr.calls) {
        auto it = std::upper_bound(tr.marks.begin(), tr.marks.end(), c.t,
                                   [](int64_t t, const Mark &m) { return t < m.t; });
        c.phase = it == tr.marks.begin() ? kPhases[0] : std::prev(it)->phase;
        auto &at_depth = open_by_tid[c.tid];
        if (c.depth < 0) c.depth = 0;
        if (at_depth.size() <= static_cast<size_t>(c.depth)) at_depth.resize(static_cast<size_t>(c.depth) + 1);
        at_depth[static_cast<size_t>(c.depth)] = c.seq;
        if (c.depth > 0) c.parent_seq = at_depth[static_cast<size_t>(c.depth) - 1];
    }
    return true;
}

} // namespace oracle
