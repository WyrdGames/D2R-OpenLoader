/* SPDX-License-Identifier: MIT
 * Shared support of the world view and automap contract suites: an
 * always-active CHECK (no assert: the suites also run with -DNDEBUG), the
 * case runner, and recorders for the core's events and log lines.
 */
#pragma once

#include <openloader/world_view/world_view_service.h>
#include <openloader/units/register.h>
#include <openloader/units/unit_service.h>

#include "automap_site.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace contract {

inline int g_checks = 0;
inline int g_failures = 0;

inline void check(bool ok, const char* expr, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, expr);
    }
}

struct Case {
    const char* name;
    void (*fn)();
};

// Run every case, or only argv[1]. Exit 1 on any failure or unknown case.
inline int run(const char* suite, const Case* cases, size_t count, int argc, char** argv) {
    const char* only = argc > 1 ? argv[1] : nullptr;
    int ran = 0;
    for (size_t i = 0; i < count; ++i) {
        if (only != nullptr && std::strcmp(only, cases[i].name) != 0) continue;
        const int before = g_failures;
        cases[i].fn();
        ++ran;
        std::fprintf(stderr, "[%s] %s: %s\n", suite, cases[i].name, g_failures == before ? "ok" : "FAILED");
    }
    if (ran == 0) {
        std::fprintf(stderr, "[%s] no case named %s\n", suite, only != nullptr ? only : "(none)");
        return 1;
    }
    std::fprintf(stderr, "[%s] %d case(s), %d check(s), %d failure(s)\n", suite, ran, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

// Events and log lines the core sent.
struct Recorder {
    std::vector<uint32_t> events;
    std::vector<std::string> logs;
    void (*onEvent)(uint32_t eventId) = nullptr;

    static void Event(void* context, uint32_t eventId) noexcept {
        auto* self = static_cast<Recorder*>(context);
        self->events.push_back(eventId);
        if (self->onEvent != nullptr) self->onEvent(eventId);
    }
    static void Log(void* context, const char* line) noexcept {
        static_cast<Recorder*>(context)->logs.emplace_back(line);
    }
    size_t count(uint32_t eventId) const {
        size_t n = 0;
        for (uint32_t e : events) n += e == eventId ? 1u : 0u;
        return n;
    }
};

// A plugin-facing unit handle for a game unit (the units service's registry,
// which the world view resolves through by default).
inline ol_unit unitHandle(uint32_t type, uint32_t id) {
    return ol_unit{openloader::units::unit_service_instance().handles().acquire(type, id)};
}

inline constexpr ol_plugin kPluginA{0xA1};
inline constexpr ol_plugin kPluginB{0xB2};
inline constexpr ol_plugin kPluginC{0xC3};

} // namespace contract

#define CHECK(expr) ::contract::check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
