/* SPDX-License-Identifier: LGPL-3.0-or-later */
#ifndef OL_MAPPER_CLI_H
#define OL_MAPPER_CLI_H

#include <optional>
#include <string>
#include <vector>

namespace ol::mapper {

struct CliArgs {
    std::string imagePath;
    std::string manifestPath;
    std::string configPath;
    std::string pluginDir;
    std::string modName;
    std::string logPath;
    std::string profileName;
    std::string gameDir;         // install root holding .build.info and Data/; enables the game-data preflight
    std::string dataPolicyPath;  // owner data-build policy (TOML); needs --game-dir
    bool        strictDataBuild{false};  // refuse a data build the policy does not list; needs --game-dir
    std::optional<bool> debugMode;
    bool        noDialogs{false};
    bool        dryRun{false};
    bool        helpRequested{false};  // --help / -h: print cliUsage() and exit 0; no other field is meaningful
    bool        valid{false};
    std::string errorMsg;
    std::vector<std::string> gameArgs; // forwarded to mapped game: -txt and everything after --
};

struct CliLogPreScan {
    std::string logPath;
    bool        noDialogs{false};
};

// Scans argv[1..argc-1] stopping at "--" so CLI usage failures honour --log and --no-dialogs.
CliLogPreScan preScanCliLogging(int argc, const char* const* argv);

// Arguments are UTF-8. --mod also accepts the single-dash -mod spelling D2RLoader users know.
CliArgs parseCli(int argc, const char* const* argv);

const char* cliUsage();

} // namespace ol::mapper

#endif
