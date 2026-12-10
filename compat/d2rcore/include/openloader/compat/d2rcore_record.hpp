// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef OPENLOADER_COMPAT_D2RCORE_RECORD_HPP
#define OPENLOADER_COMPAT_D2RCORE_RECORD_HPP

#include "d2rcore_record.h"

#include <type_traits>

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
            return Fn(args...);
        } catch (const Recover &) {
            if constexpr (!std::is_void_v<R>) return R{};
        }
    }
};

// The function to register for an export whose checks can call fatal(): guarded only in record mode.
template <auto Fn>
void (*export_fn())(void) {
    if (ol_cr_record_enabled())
        return reinterpret_cast<void (*)(void)>(&Guard<Fn>::call);
    return reinterpret_cast<void (*)(void)>(Fn);
}

} // namespace ol::cr::record

#endif
