#pragma once

// Guard policy [LH-09]: assert policy per mod/site.  Determines what happens when
// a guard fires (detects an unsafe condition at a guarded hook point).

#include <cstdint>
#include <string_view>

namespace openloader::guards {

enum class GuardPolicy : uint8_t {
    Log = 0,    // log at WARN, return safe value (default)
    Abort = 1,  // log at ERROR, then std::abort()
    Ignore = 2, // silently return safe value, no log
};

enum class GuardKind : uint8_t {
    NullArg = 0,     // fire when arg[checkIndex] == 0
    RangeArg = 1,    // fire when arg[checkIndex] > threshold
    NullReturn = 2,  // fire when original() returns 0
    FailReturn = 3,  // fire when original() returns < 0 (signed)
};

[[nodiscard]] bool parseGuardPolicy(std::string_view text, GuardPolicy& out) noexcept;
[[nodiscard]] bool parseGuardKind(std::string_view text, GuardKind& out) noexcept;
[[nodiscard]] const char* guardPolicyName(GuardPolicy policy) noexcept;
[[nodiscard]] const char* guardKindName(GuardKind kind) noexcept;

} // namespace openloader::guards
