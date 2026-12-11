// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_FALLBACK_HPP
#define OPENLOADER_COMPAT_D2RCORE_FALLBACK_HPP

#include "openloader/compat/d2rcore_record.h"
#include "openloader/compat/d2rcore_seam.h"

#include <atomic>
#include <cstdint>
#include <type_traits>

#define OL_CR_FAULT_IN_GAMEPLAY "core.fault.in_gameplay"
#define OL_CR_FAULT_END_PROCESS "core.fault.end_process"

// The two bindings of the fault ruling; every group's required array ends with them.
#define OL_CR_FALLBACK_REQUIRED \
    {OL_CR_FAULT_IN_GAMEPLAY, OL_CR_BIND_FN}, \
    {OL_CR_FAULT_END_PROCESS, OL_CR_BIND_FN},

namespace ol::cr::fallback {

struct SiteState;

// One per wrapper export, with static storage: holds the once-flags of the logged needs and the fault latch.
class Site {
public:
    constexpr Site(uint32_t ordinalValue, const char* nameValue) noexcept
        : ordinal(ordinalValue), name(nameValue) {}
    Site(const Site&)            = delete;
    Site& operator=(const Site&) = delete;

    const uint32_t ordinal;
    const char*    name;

    [[nodiscard]] bool switched_off() const noexcept { return off_.load(std::memory_order_relaxed); }

    static constexpr unsigned kMaxLogged = 16;

private:
    friend struct SiteState;

    std::atomic<uint32_t> epoch_ {0};
    std::atomic<bool>     off_ {false};
    std::atomic<bool>     ended_ {false};
    std::atomic<bool>     overflowed_ {false};
    std::atomic<uint64_t> logged_[kMaxLogged] {};
};

// A need and whether it is bound; ol::cr::Field has the same two members, so a field is a need as it is.
struct Need {
    bool        bound;
    const char* name;
};

// A need that is a named binding of the registry; another kind, or a null function or variable, is unbound.
inline Need need(const ol_cr_bindings_t* bindings, const char* name, ol_cr_binding_kind_t kind) noexcept {
    return {ol_cr_bindings_is_bound(bindings, name, kind), name};
}

// A need that is a value the group cached from a binding: bound when it is not null.
template <class P>
Need need(P cached, const char* name) noexcept {
    return {cached != nullptr, name};
}

// Reads core.log.* and core.fault.* from the registry and makes every site start again; null detaches.
void attach(const ol_cr_bindings_t* bindings) noexcept;

namespace detail {

bool site_ready(Site& site) noexcept;
bool need_bound(Site& site, const Need& candidate) noexcept;
bool site_ended(Site& site) noexcept;
bool record_original_unbound(Site& site) noexcept;
void end_process_original_unbound(Site& site) noexcept;

template <class R>
R neutral() noexcept {
    if constexpr (!std::is_void_v<R>) return R{};
}

} // namespace detail

// True when the added behaviour may run: the site is not switched off and every need is bound.
template <class... Needs>
[[nodiscard]] bool ready(Site& site, const Needs&... needs) noexcept {
    if (!detail::site_ready(site)) return false;
    return (detail::need_bound(site, Need{needs.bound, needs.name}) && ...);
}

// Logs a runtime need (spec section 3, items 2 and 3) once at WARN, records `unbound` on every call, and returns false.
bool missing(Site& site, const char* what) noexcept;

// Calls the original with exactly these arguments; a null original ends the process, or in record mode records and returns R{}.
template <class R, class... A>
R forward(Site& site, R (*original)(A...), std::type_identity_t<A>... args) {
    if (detail::site_ended(site)) return detail::neutral<R>();
    if (original != nullptr) return original(args...);
    if (!detail::record_original_unbound(site)) detail::end_process_original_unbound(site);
    return detail::neutral<R>();
}

// In gameplay ends the process through core.fault.end_process; outside gameplay switches the site off and logs once.
void fault(Site& site, const char* what) noexcept;

} // namespace ol::cr::fallback

#endif
