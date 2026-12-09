#pragma once

// Loader settings the boot lane reads from OpenLoader.toml (keys and defaults: docs/integration/host-attach.md).

#include <openloader/host/attach.h>

#include <openloader_guards/guard_policy.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace openloader::boot {

enum class NoDialogsSource : uint8_t { None = 0, Config = 1, Environment = 2 };

struct Settings {
    static constexpr size_t kMaxHookSites = 8;

    int32_t minLogLevel = OL_LOG_INFO;       // [core] log_level
    bool enableHooks = true;                 // [core] enable_hooks
    bool noDialogs = false;                  // [core] no_dialogs [SP-04]; OPENLOADER_NO_DIALOGS=1 also turns it on
    NoDialogsSource noDialogsSource = NoDialogsSource::None;
    std::vector<std::string> attachHooks;    // [boot] attach_hooks: diagnostic counter links installed at attach
    std::vector<std::string> dialogSites;    // [boot] dialog_sites: sites replaced while no_dialogs is on
    uint64_t dialogResult = 0;               // [boot] dialog_result: what a suppressed dialog site returns
    std::string readyFile;                   // [boot] ready_file: written at ready, removed at detach [SP-01]
    bool probes = false;                     // [diagnostics] probes: first-frame task post, first-create VFS read

    // [guards] — safety guards on named hook points [LH-09..11, SP-03]
    guards::GuardSettings guardSettings;
};

enum class ConfigStatus : uint8_t { None = 0, Loaded = 1, Missing = 2, Error = 3 };

struct ConfigReport {
    ConfigStatus status = ConfigStatus::None;
    std::vector<std::string> problems; // one text per rejected key or a parse error; settings keep their defaults
};

// Applies the TOML text onto `settings`. Unknown keys are ignored (other lanes own their tables).
[[nodiscard]] ConfigReport parseSettings(std::string_view tomlText, Settings& settings);

// Reads the file at `configPath` (empty = no file). A missing file is not an error.
[[nodiscard]] ConfigReport loadSettings(std::string_view configPath, Settings& settings);

// OPENLOADER_NO_DIALOGS (1/true/yes/on, any case) can only turn no_dialogs on.
void applyEnvironment(Settings& settings, std::string_view noDialogsEnv);
void applyEnvironment(Settings& settings);

[[nodiscard]] const char* configStatusName(ConfigStatus status) noexcept;
[[nodiscard]] const char* logLevelName(int32_t level) noexcept;

} // namespace openloader::boot
