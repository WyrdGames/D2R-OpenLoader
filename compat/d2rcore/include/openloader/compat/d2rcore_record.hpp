// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_RECORD_HPP
#define OPENLOADER_COMPAT_D2RCORE_RECORD_HPP

#include "d2rcore_record.h"

#include <cstdint>
#include <tuple>
#include <type_traits>
#include <utility>

#if defined(_MSC_VER)
#include <intrin.h>
#define OL_CR_RETURN_ADDRESS() _ReturnAddress()
#else
#define OL_CR_RETURN_ADDRESS() __builtin_return_address(0)
#endif

// Expanded directly in an export body, so the return address is the game's call site.
#define OL_CR_RECORD_PLACEHOLDER(ordinal) \
    (void)ol_cr_record((ordinal), OL_CR_KIND_PLACEHOLDER, "", OL_CR_RETURN_ADDRESS())

namespace ol::cr::record {

// Thrown by fatal() to the innermost export guard.
struct Recover {};

void guard_enter() noexcept;
void guard_leave() noexcept;

// Records a fatal check; in record mode under an export guard it unwinds to that guard instead of returning.
void fatal(uint32_t ordinal, const char *detail);

// Records and flushes a memory-safety check that must still end the run; the caller aborts afterwards.
void fatal_hard(uint32_t ordinal, const char *detail);

// Checks that a record-mode entry forwards every argument and the result of its export; see check_forwarding.
using ForwardingCheck = bool (*)(void (*on)(void), void (*off)(void));
void register_forwarding_check(void (*entry)(void), ForwardingCheck check);
ForwardingCheck forwarding_check(void (*entry)(void));

namespace detail {

// Test hook: when set, a guard calls this instead of its export, with the same arguments.
template <auto Fn>
inline thread_local decltype(Fn) t_inner = nullptr;

template <typename T>
T probe_value(unsigned i) {
    if constexpr (std::is_same_v<T, bool>)
        return (i & 1u) != 0;
    else if constexpr (std::is_pointer_v<T>)
        return reinterpret_cast<T>(static_cast<uintptr_t>(0x7a5c0000u + i * 0x1011u));
    else if constexpr (std::is_enum_v<T>)
        return static_cast<T>(i);
    else if constexpr (std::is_integral_v<T>)
        return static_cast<T>(0xa5c3f00ddeadbeefull ^ (i * 0x0101010101010101ull));
    else if constexpr (std::is_floating_point_v<T>)
        return static_cast<T>(i) + static_cast<T>(0.25);
    else
        static_assert(sizeof(T) == 0, "add a probe value for this export parameter or result type");
}

template <typename Sig>
struct Probe;

template <typename R, typename... A>
struct Probe<R(A...)> {
    using Args = std::tuple<std::remove_cvref_t<A>...>;
    static inline thread_local Args got{};
    static inline thread_local bool called = false;
    static inline thread_local bool recover = false;
    static R fn(A... args) {
        called = true;
        got = Args{args...};
        if (recover) throw Recover{};
        if constexpr (!std::is_void_v<R>) return probe_value<R>(97);
    }
};

template <typename F>
struct Forwarding;

template <typename R, typename... A>
struct Forwarding<R (*)(A...)> {
    template <size_t... I>
    static std::tuple<std::remove_cvref_t<A>...> values(std::index_sequence<I...>) {
        return {probe_value<std::remove_cvref_t<A>>(static_cast<unsigned>(I) + 1)...};
    }

    template <auto Fn>
    static bool run(void (*on)(void), void (*off)(void)) {
        using P = Probe<R(A...)>;
        auto entry = reinterpret_cast<R (*)(A...)>(on);
        const typename P::Args want = values(std::index_sequence_for<A...>{});
        bool ok = off == reinterpret_cast<void (*)(void)>(Fn) && on != off;
        t_inner<Fn> = &P::fn;
        for (bool recover : {false, true}) {
            P::called = false;
            P::recover = recover;
            P::got = {};
            if constexpr (std::is_void_v<R>) {
                std::apply(entry, want);
            } else {
                R got = std::apply(entry, want);
                ok = ok && got == (recover ? R{} : probe_value<R>(97));
            }
            ok = ok && P::called && P::got == want;
        }
        P::recover = false;
        t_inner<Fn> = nullptr;
        return ok;
    }
};

// Calls the guard registered at on with distinct values of the export's own parameter types; the export's
// stand-in must receive exactly those values and its result must come back, and after a fatal its zero
// value. With record mode off the table holds the export itself, so off must be Fn.
template <auto Fn>
bool check_forwarding(void (*on)(void), void (*off)(void)) {
    return Forwarding<decltype(Fn)>::template run<Fn>(on, off);
}

} // namespace detail

template <auto Fn>
struct Guard;

template <typename R, typename... A, R (*Fn)(A...)>
struct Guard<Fn> {
    static R call(A... args) {
        struct Depth {
            Depth() noexcept { guard_enter(); }
            ~Depth() { guard_leave(); }
        } depth;
        try {
            auto inner = detail::t_inner<Fn>;
            return (inner ? inner : Fn)(args...);
        } catch (const Recover &) {
            if constexpr (!std::is_void_v<R>) return R{};
        }
    }
};

// The function to register for an export whose checks can call fatal(): guarded only in record mode.
template <auto Fn>
void (*export_fn())(void) {
    if (!ol_cr_record_enabled()) return reinterpret_cast<void (*)(void)>(Fn);
    auto entry = reinterpret_cast<void (*)(void)>(&Guard<Fn>::call);
    register_forwarding_check(entry, &detail::check_forwarding<Fn>);
    return entry;
}

} // namespace ol::cr::record

#endif
