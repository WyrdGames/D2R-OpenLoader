// SPDX-License-Identifier: LGPL-3.0-or-later
#include "replay.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace oracle {

namespace {

constexpr uint64_t kPtrLo = 0x10000;
constexpr uint64_t kPtrHi = 0x7fffffffffffULL;
constexpr size_t kMinRegion = 64;

uint64_t addr(const void *p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

} // namespace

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
    return rec < it->second.base + it->second.len ? &it->second : nullptr;
}

bool Shadow::covers(uint64_t rec, size_t n) const {
    const Region *r = find(rec);
    return r && rec + n <= r->base + r->len;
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
    : exports_(exports), forwarders_(std::move(forwarders)), protos_(protos) {}

bool Engine::has_export(uint32_t ord) const { return ol_cr_export_table_find_by_ordinal(exports_, ord) != nullptr; }

uint64_t Engine::resolve(uint64_t v) {
    if (v == 0) return 0;
    if (auto it = rec_to_ours_.find(v); it != rec_to_ours_.end()) return it->second;
    return shadow_.translate(v);
}

void Engine::capture(const Call &c) {
    shadow_.begin_call();
    for (const auto &[k, d] : c.in)
        if (!d.bytes.empty()) shadow_.load(d);
    for (const auto &[k, d] : c.out)
        if (!d.bytes.empty() && !shadow_.covers(d.p, d.bytes.size())) shadow_.reserve(d.p, d.bytes.size());
}

Engine::Prepared Engine::prepare(const Call &c, const Proto *proto, RawPointers *raw) {
    Prepared p;
    p.args = c.a;
    std::string unresolved;
    for (int k = 0; k < kArgSlots; ++k) {
        uint64_t v = c.a[static_cast<size_t>(k)];
        char cls = proto ? (static_cast<size_t>(k) < proto->args.size() ? proto->args[static_cast<size_t>(k)] : 0) : '?';
        if (cls == 'r') {
            p.blocked = "struct arg" + std::to_string(k) + " by hidden pointer (host ABI passes it by value)";
            return p;
        }
        if (cls == 0 || cls == 'f' || cls == 'd' || cls == 'i' || cls == 'h' || cls == 'b' || cls == 'q') continue;
        bool dumped = c.in.count(k) || c.out.count(k);
        if (cls == '?' && !dumped && !(k < 4 && pointer_like(v))) continue;
        uint64_t local = resolve(v);
        if (local) {
            p.args[static_cast<size_t>(k)] = local;
            p.in_shadow[static_cast<size_t>(k)] = rec_to_ours_.find(v) == rec_to_ours_.end();
        } else if (v != 0 && cls == 'p') {
            unresolved += (unresolved.empty() ? "" : ",") + std::string("arg") + std::to_string(k);
        } else if (v != 0 && raw) {
            raw->mask |= 1u << k;
            raw->value[static_cast<size_t>(k)] = v;
        }
    }
    if (!unresolved.empty()) p.blocked = "ptr " + unresolved + " (no dump, not a known handle)";
    return p;
}

std::string Engine::compare_ptr(uint64_t rec, uint64_t ours) {
    if (rec == 0 || ours == 0)
        return rec == ours ? "" : (rec == 0 ? "ptr: recorded null, replay non-null" : "ptr: recorded non-null, replay null");
    if (uint64_t local = shadow_.translate(rec))
        return local == ours ? "" : "ptr: recorded points into dumped game memory, replay returned another object";
    if (auto it = rec_to_ours_.find(rec); it != rec_to_ours_.end())
        return it->second == ours ? "" : "ptr: recorded handle maps to a different replay object";
    if (auto it = ours_to_rec_.find(ours); it != ours_to_rec_.end())
        return "ptr: replay returned an object already mapped to another recorded handle";
    rec_to_ours_[rec] = ours;
    ours_to_rec_[ours] = rec;
    return "";
}

std::string Engine::compare_ret(const Call &c, const Proto *proto, const InvokeResult &r) {
    char ret = proto ? proto->ret : '?';
    auto masked = [&](uint64_t mask, const char *what) -> std::string {
        if ((c.rax & mask) == (r.rax & mask)) return "";
        return std::string(what) + ": want " + hex(c.rax & mask) + " got " + hex(r.rax & mask);
    };
    switch (ret) {
    case 'v': return "";
    case 'b': return masked(0xff, "ret8");
    case 'h': return masked(0xffff, "ret16");
    case 'i': return masked(0xffffffffULL, "ret32");
    case 'q': return masked(~0ULL, "rax");
    case 'p': return compare_ptr(c.rax, r.rax);
    case 'f':
    case 'd': {
        uint64_t mask = ret == 'f' ? 0xffffffffULL : ~0ULL;
        if ((c.x0 & mask) == (r.x0 & mask)) return "";
        return std::string("x0: want ") + hex(c.x0 & mask) + " got " + hex(r.x0 & mask);
    }
    default:
        break;
    }
    if (pointer_like(c.rax) && pointer_like(r.rax)) return compare_ptr(c.rax, r.rax);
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

Outcome Engine::step(const Call &c, RawPointers *raw) {
    auto out = [&](std::string_view status, std::string detail) {
        return Outcome{status, with_context(c, std::move(detail))};
    };

    if (auto f = forwarders_.find(c.ord); f != forwarders_.end())
        return out(kUnreplayable, "forwarder " + f->second);
    void *fn = ol_cr_export_table_find_by_ordinal(exports_, c.ord);
    if (!fn) return out(kUnimplemented, "no export in the open core");

    const Proto *proto = protos_.find(c.ord);
    capture(c);
    Prepared p = prepare(c, proto, raw);
    if (!p.blocked.empty()) return out(kUnreplayable, p.blocked);

    InvokeResult r = invoke(fn, pack_args(proto, p.args, c.x), proto ? proto->ret : 'q');
    if (raw) raw->mask = 0;

    if (!c.unwind.empty()) return out(kDiffer, "recorded call unwound (" + c.unwind + "); replay returned");
    if (!c.has_ret) return out(kUnreplayable, "no ret record (call ran for state only)");

    std::string diffs = compare_ret(c, proto, r);
    for (const auto &[k, dump] : c.out) {
        size_t idx = static_cast<size_t>(k);
        if (!p.in_shadow[idx] || dump.p != c.a[idx]) continue;
        if (!shadow_.covers(dump.p, dump.bytes.size())) {
            diffs += std::string(diffs.empty() ? "" : "; ") + "out arg" + std::to_string(k) + " not compared (past dumped memory)";
            continue;
        }
        const auto *ours = reinterpret_cast<const uint8_t *>(p.args[idx]);
        auto mismatch = std::mismatch(dump.bytes.begin(), dump.bytes.end(), ours);
        if (mismatch.first != dump.bytes.end()) {
            if (!diffs.empty()) diffs += "; ";
            diffs += "out arg" + std::to_string(k) + " differs at +" +
                     std::to_string(mismatch.first - dump.bytes.begin()) + " of " + std::to_string(dump.bytes.size());
        }
        shadow_.store(dump.p, dump.bytes);
    }
    if (proto == nullptr && diffs.empty()) return out(kMatch, "no prototype");
    return diffs.empty() ? out(kMatch, "") : out(kDiffer, diffs);
}

} // namespace oracle
