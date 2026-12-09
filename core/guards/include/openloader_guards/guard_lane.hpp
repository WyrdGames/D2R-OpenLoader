#pragma once

// Guard lane: installs safety guards on named hook points during the attach phase.
//
// Each guard is a REPLACE hook that validates arguments or return values before
// forwarding to the original function.  When a guard fires it applies the
// configured policy [LH-09]: log + safe return, abort, or silently safe return.
//
// Gap IDs:
//   [LH-09]  assert policy per mod/site
//   [LH-10]  guards for empty function-table slots, out-of-range sound ids, stale unit events
//   [LH-11]  could-not-get-act guard
//   [SP-03]  table-load failure guard

#include <openloader_guards/guard_policy.hpp>
#include <openloader_internal/hook_service.h>

#include <string>
#include <vector>

namespace openloader::guards {

inline constexpr size_t kMaxGuardSlots = 8;

struct GuardDesc {
    std::string site;
    GuardKind kind = GuardKind::NullArg;
    uint32_t checkIndex = 0;
    uint64_t threshold = 0;
    uint64_t safeReturn = 0;
    GuardPolicy policy = GuardPolicy::Log;
};

struct GuardSettings {
    bool enable = true;
    GuardPolicy defaultPolicy = GuardPolicy::Log;
    std::vector<GuardDesc> guards;
};

class GuardLane {
public:
    struct Counts {
        uint32_t installed = 0;
        uint32_t failed = 0;
    };

    Counts install(internal::HookService& hooks, internal::HostServices& services,
                   const GuardSettings& settings) noexcept;
    void remove(internal::HookService& hooks, internal::HostServices& services) noexcept;

    [[nodiscard]] uint32_t installed() const noexcept { return static_cast<uint32_t>(links_.size()); }

    // Returns the total number of times any guard has fired across all slots.
    [[nodiscard]] uint64_t totalFired() const noexcept;

private:
    struct Link {
        internal::HookLinkId id = 0;
        std::string site;
    };
    std::vector<Link> links_;
};

} // namespace openloader::guards
