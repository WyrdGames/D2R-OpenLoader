#pragma once

// Guard policy [LH-09]: assert policy per mod/site.  Determines what happens when
// a guard fires (detects an unsafe condition at a guarded hook point).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::guards {

enum class GuardPolicy : uint8_t {
    Log = 0,    // log at WARN, return safe value (default)
    Abort = 1,  // log at ERROR, then std::abort(); with no_dialogs on, log at ERROR and return the safe value
    Ignore = 2, // silently return safe value, no log
};

enum class GuardKind : uint8_t {
    NullArg = 0,     // fire when arg[checkIndex] == 0
    RangeArg = 1,    // fire when arg[checkIndex] > threshold
    NullReturn = 2,  // fire when original() returns 0
    FailReturn = 3,  // fire when original() returns < 0, read as a signed value of returnBits width
};

inline constexpr size_t kMaxGuardSlots = 8;

struct GuardDesc {
    std::string site;
    GuardKind kind = GuardKind::NullArg;
    uint32_t checkIndex = 0;   // 0..3
    uint64_t threshold = 0;
    uint64_t safeReturn = 0;
    GuardPolicy policy = GuardPolicy::Log;
    // FailReturn only: width of the signed return value. 32 reads the low half of the return register as
    // int32_t (a C `int`: -1 arrives as 0x00000000FFFFFFFF); 64 reads the whole register as int64_t.
    uint32_t returnBits = 32;
};

struct GuardSettings {
    bool enable = true;
    GuardPolicy defaultPolicy = GuardPolicy::Log;
    // Mirrors [core] no_dialogs [SP-04] at install time: GuardPolicy::Abort then logs at ERROR and returns
    // the safe value instead of calling std::abort() (docs/design/no-dialog.md).
    bool noDialogs = false;
    std::vector<GuardDesc> guards;
};

[[nodiscard]] bool parseGuardPolicy(std::string_view text, GuardPolicy& out) noexcept;
[[nodiscard]] bool parseGuardKind(std::string_view text, GuardKind& out) noexcept;
[[nodiscard]] const char* guardPolicyName(GuardPolicy policy) noexcept;
[[nodiscard]] const char* guardKindName(GuardKind kind) noexcept;

} // namespace openloader::guards
