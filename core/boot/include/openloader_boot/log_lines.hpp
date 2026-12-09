#pragma once

// The stable log-line contract [SP-06]. Grammar, quoting and the catalogue of the lines this lane
// writes: docs/integration/log-lines.md. A contract line is `OL-<TOKEN>`, optional positional words,
// then `key=value` pairs separated by single spaces. Tests compare these lines byte for byte.

#include <cstdint>
#include <string>
#include <string_view>

namespace openloader::boot::lines {

inline constexpr std::string_view kBoot = "OL-BOOT";
inline constexpr std::string_view kConfig = "OL-CONFIG";
inline constexpr std::string_view kConfigProblem = "OL-CONFIG-PROBLEM";
inline constexpr std::string_view kNoDialogs = "OL-NO-DIALOGS";
inline constexpr std::string_view kDialogSuppressed = "OL-DIALOG-SUPPRESSED";
inline constexpr std::string_view kHooksDisabled = "OL-HOOKS-DISABLED";
inline constexpr std::string_view kAttachHook = "OL-ATTACH-HOOK";
inline constexpr std::string_view kAttachHookFailed = "OL-ATTACH-HOOK-FAILED";
inline constexpr std::string_view kManifest = "OL-MANIFEST";
inline constexpr std::string_view kReady = "OL-READY";
inline constexpr std::string_view kReadyFile = "OL-READY-FILE";
inline constexpr std::string_view kShutdown = "OL-SHUTDOWN";
inline constexpr std::string_view kDetached = "OL-DETACHED";
inline constexpr std::string_view kThreadViolation = "OL-THREAD-VIOLATION";
inline constexpr std::string_view kAttachFailed = "OL-ATTACH-FAILED";

// Guard log lines [LH-09..11, SP-03]
inline constexpr std::string_view kGuardInstalled = "OL-GUARD-INSTALLED";
inline constexpr std::string_view kGuardFired = "OL-GUARD";
inline constexpr std::string_view kGuardFailed = "OL-GUARD-FAILED";
inline constexpr std::string_view kGuardsDisabled = "OL-GUARDS-DISABLED";
inline constexpr std::string_view kGuardsSummary = "OL-GUARDS";

// Subsystem names the lane passes to the host's log sink.
inline constexpr const char* kSubsystemBoot = "boot";
inline constexpr const char* kSubsystemAttach = "attach";
inline constexpr const char* kSubsystemGuards = "guards";

class Line {
public:
    explicit Line(std::string_view token) : text_(token) {}

    // A bare word after the token (`OL-THREAD-VIOLATION game`). Same quoting as values.
    Line& word(std::string_view value);
    Line& kv(std::string_view key, std::string_view value);
    Line& kv(std::string_view key, const char* value) { return kv(key, std::string_view(value == nullptr ? "" : value)); }
    Line& kv(std::string_view key, uint64_t value);
    Line& kv(std::string_view key, int64_t value);
    Line& kv(std::string_view key, uint32_t value) { return kv(key, static_cast<uint64_t>(value)); }
    Line& kv(std::string_view key, int32_t value) { return kv(key, static_cast<int64_t>(value)); }
    Line& flag(std::string_view key, bool value) { return kv(key, value ? "yes" : "no"); }

    [[nodiscard]] const std::string& str() const noexcept { return text_; }
    [[nodiscard]] const char* c_str() const noexcept { return text_.c_str(); }

private:
    std::string text_;
};

// A value is bare when it is non-empty and uses only [A-Za-z0-9_.:/\+-]; anything else is wrapped
// in double quotes with \" \\ \n \r \t and \xHH escapes for the characters that need them.
[[nodiscard]] std::string quoteValue(std::string_view value);

// Returns the message text of a decimal number, for lines built by hand.
[[nodiscard]] std::string decimal(uint64_t value);

} // namespace openloader::boot::lines
