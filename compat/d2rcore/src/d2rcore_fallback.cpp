// SPDX-License-Identifier: LGPL-3.0-or-later

#include "openloader/compat/d2rcore_fallback.hpp"

#include "openloader/compat/d2rcore_record.hpp"

#include <cstdio>
#include <cstdlib>

namespace ol::cr::fallback {

// Gives the helper's functions the private state of a site.
struct SiteState {
    static std::atomic<uint32_t>& epoch(Site& s) noexcept { return s.epoch_; }
    static std::atomic<bool>& off(Site& s) noexcept { return s.off_; }
    static std::atomic<bool>& ended(Site& s) noexcept { return s.ended_; }
    static std::atomic<bool>& overflowed(Site& s) noexcept { return s.overflowed_; }
    static std::atomic<uint64_t>* logged(Site& s) noexcept { return s.logged_; }
};

namespace {

using LogFn        = void (*)(const char*);
using GameplayFn   = bool (*)();
using EndProcessFn = void (*)(const char*);

std::atomic<LogFn>        g_error {nullptr};
std::atomic<LogFn>        g_warn {nullptr};
std::atomic<GameplayFn>   g_gameplay {nullptr};
std::atomic<EndProcessFn> g_end_process {nullptr};
// Sites start at epoch 0, so a site's first call starts clean.
std::atomic<uint32_t>     g_epoch {1};

void emit(std::atomic<LogFn>& sink, const char* line) noexcept {
    if (LogFn fn = sink.load(std::memory_order_acquire)) fn(line);
    else std::fprintf(stderr, "%s\n", line);
}

void sync(Site& site) noexcept {
    const uint32_t now = g_epoch.load(std::memory_order_acquire);
    uint32_t seen      = SiteState::epoch(site).load(std::memory_order_relaxed);
    if (seen == now) return;
    if (!SiteState::epoch(site).compare_exchange_strong(seen, now, std::memory_order_acq_rel)) return;
    SiteState::off(site).store(false, std::memory_order_relaxed);
    SiteState::ended(site).store(false, std::memory_order_relaxed);
    SiteState::overflowed(site).store(false, std::memory_order_relaxed);
    for (unsigned i = 0; i < Site::kMaxLogged; ++i) SiteState::logged(site)[i].store(0, std::memory_order_relaxed);
}

uint64_t hash_need(const char* text) noexcept {
    uint64_t h = 1469598103934665603ull;
    for (; *text; ++text) h = (h ^ static_cast<unsigned char>(*text)) * 1099511628211ull;
    return h | 1u;
}

// True the first time a need is seen on the site; past kMaxLogged needs it reports one more, then stays quiet.
bool first_report(Site& site, const char* text) noexcept {
    const uint64_t h = hash_need(text);
    std::atomic<uint64_t>* slots = SiteState::logged(site);
    for (unsigned i = 0; i < Site::kMaxLogged; ++i) {
        uint64_t v = slots[i].load(std::memory_order_relaxed);
        if (v == h) return false;
        if (v == 0 && slots[i].compare_exchange_strong(v, h, std::memory_order_relaxed)) return true;
        if (v == h) return false;
    }
    return !SiteState::overflowed(site).exchange(true, std::memory_order_relaxed);
}

void report(Site& site, const char* text, bool unboundBinding) noexcept {
    if (!text) text = "?";
    (void)ol_cr_record(site.ordinal, OL_CR_KIND_UNBOUND, text, nullptr);
    if (!first_report(site, text)) return;
    char line[256];
    if (unboundBinding)
        std::snprintf(line, sizeof(line), "%s: %s is unbound; the added behaviour is skipped.", site.name, text);
    else
        std::snprintf(line, sizeof(line), "%s: %s is missing; the added behaviour is skipped.", site.name, text);
    emit(unboundBinding ? g_error : g_warn, line);
}

// Last resort when the host has no core.fault.end_process, which is a host defect.
[[noreturn]] void abort_without_host(Site& site) noexcept {
    std::fprintf(stderr, "%s: core.fault.end_process is unbound; aborting.\n", site.name);
    record::fatal_hard(site.ordinal, "core.fault.end_process is unbound");
    std::abort();
}

// Only a host double returns from the host's end_process; the site is then ended.
void end_process(Site& site) noexcept {
    EndProcessFn fn = g_end_process.load(std::memory_order_acquire);
    if (!fn) abort_without_host(site);
    SiteState::ended(site).store(true, std::memory_order_release);
    fn(site.name);
}

bool in_gameplay() noexcept {
    GameplayFn fn = g_gameplay.load(std::memory_order_acquire);
    return fn && fn();
}

} // namespace

void attach(const ol_cr_bindings_t* bindings) noexcept {
    auto fn = [&](const char* name) { return bindings ? ol_cr_bindings_get_fn(bindings, name) : nullptr; };
    g_error.store(reinterpret_cast<LogFn>(fn("core.log.error")), std::memory_order_release);
    g_warn.store(reinterpret_cast<LogFn>(fn("core.log.warn")), std::memory_order_release);
    g_gameplay.store(reinterpret_cast<GameplayFn>(fn(OL_CR_FAULT_IN_GAMEPLAY)), std::memory_order_release);
    g_end_process.store(reinterpret_cast<EndProcessFn>(fn(OL_CR_FAULT_END_PROCESS)), std::memory_order_release);
    g_epoch.fetch_add(1, std::memory_order_acq_rel);
}

bool missing(Site& site, const char* what) noexcept {
    sync(site);
    report(site, what, false);
    return false;
}

void fault(Site& site, const char* what) noexcept {
    sync(site);
    if (!what) what = "a fault";
    char line[256];
    if (in_gameplay()) {
        std::snprintf(line, sizeof(line), "%s: its added behaviour raised %s; writing a local crash dump and ending the process.",
                      site.name, what);
        emit(g_error, line);
        end_process(site);
        return;
    }
    if (SiteState::off(site).exchange(true, std::memory_order_relaxed)) return;
    std::snprintf(line, sizeof(line), "%s: its added behaviour raised %s; it is switched off and the game's original runs.",
                  site.name, what);
    emit(g_error, line);
}

namespace detail {

bool site_ready(Site& site) noexcept {
    sync(site);
    return !SiteState::off(site).load(std::memory_order_relaxed) && !SiteState::ended(site).load(std::memory_order_relaxed);
}

bool need_bound(Site& site, const Need& candidate) noexcept {
    if (candidate.bound) return true;
    report(site, candidate.name, true);
    return false;
}

bool site_ended(Site& site) noexcept {
    sync(site);
    return SiteState::ended(site).load(std::memory_order_acquire);
}

bool record_original_unbound(Site& site) noexcept {
    return ol_cr_record(site.ordinal, OL_CR_KIND_UNBOUND, "original unbound", nullptr);
}

void end_process_original_unbound(Site& site) noexcept {
    char line[256];
    std::snprintf(line, sizeof(line), "%s: the game's original is unbound; writing a local crash dump and ending the process.",
                  site.name);
    emit(g_error, line);
    end_process(site);
}

} // namespace detail

} // namespace ol::cr::fallback
