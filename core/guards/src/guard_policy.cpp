#include <openloader_guards/guard_policy.hpp>

#include <algorithm>
#include <cctype>
#include <string>

namespace openloader::guards {

namespace {

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

bool parseGuardPolicy(std::string_view text, GuardPolicy& out) noexcept {
    try {
        const std::string name = lower(text);
        if (name == "log") { out = GuardPolicy::Log; return true; }
        if (name == "abort") { out = GuardPolicy::Abort; return true; }
        if (name == "ignore") { out = GuardPolicy::Ignore; return true; }
    } catch (...) {}
    return false;
}

bool parseGuardKind(std::string_view text, GuardKind& out) noexcept {
    try {
        const std::string name = lower(text);
        if (name == "null_arg") { out = GuardKind::NullArg; return true; }
        if (name == "range_arg") { out = GuardKind::RangeArg; return true; }
        if (name == "null_return") { out = GuardKind::NullReturn; return true; }
        if (name == "fail_return") { out = GuardKind::FailReturn; return true; }
    } catch (...) {}
    return false;
}

const char* guardPolicyName(GuardPolicy policy) noexcept {
    switch (policy) {
        case GuardPolicy::Log: return "log";
        case GuardPolicy::Abort: return "abort";
        case GuardPolicy::Ignore: return "ignore";
    }
    return "log";
}

const char* guardKindName(GuardKind kind) noexcept {
    switch (kind) {
        case GuardKind::NullArg: return "null_arg";
        case GuardKind::RangeArg: return "range_arg";
        case GuardKind::NullReturn: return "null_return";
        case GuardKind::FailReturn: return "fail_return";
    }
    return "null_arg";
}

} // namespace openloader::guards
