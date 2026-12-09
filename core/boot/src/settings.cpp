#include <toml++/toml.hpp>

#include "guard_settings.hpp"

#include <openloader_boot/fs_utf8.hpp>
#include <openloader_boot/settings.hpp>
#include <openloader_internal/hook_service.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cctype>

namespace openloader::boot {

namespace {

constexpr uint64_t kMaxConfigBytes = 1u << 20;
constexpr size_t kMaxReadyFileBytes = 1024;

std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool parseLogLevel(std::string_view text, int32_t& out) {
    const std::string name = lower(text);
    if (name == "trace") out = OL_LOG_TRACE;
    else if (name == "debug") out = OL_LOG_DEBUG;
    else if (name == "info") out = OL_LOG_INFO;
    else if (name == "warn") out = OL_LOG_WARN;
    else if (name == "error") out = OL_LOG_ERROR;
    else return false;
    return true;
}

void readSiteList(const toml::table& table, std::string_view key, std::vector<std::string>& out, ConfigReport& report) {
    const toml::node* node = table.get(key);
    if (node == nullptr) {
        return;
    }
    const toml::array* array = node->as_array();
    if (array == nullptr) {
        report.problems.push_back(std::string(key) + " must be an array of site names");
        return;
    }
    std::vector<std::string> names;
    for (const toml::node& element : *array) {
        const auto name = element.value<std::string>();
        if (!name || !internal::isValidEntryName(*name)) {
            report.problems.push_back(std::string(key) + " holds a value that is not a valid site name");
            continue;
        }
        if (std::find(names.begin(), names.end(), *name) != names.end()) {
            continue;
        }
        if (names.size() == Settings::kMaxHookSites) {
            report.problems.push_back(std::string(key) + " is limited to " + std::to_string(Settings::kMaxHookSites) + " sites");
            break;
        }
        names.push_back(*name);
    }
    out = std::move(names);
}

} // namespace

ConfigReport parseSettings(std::string_view tomlText, Settings& settings) {
    ConfigReport report;
    toml::table root;
    try {
        root = toml::parse(tomlText);
    } catch (const toml::parse_error& error) {
        report.status = ConfigStatus::Error;
        report.problems.push_back("not valid TOML at line " + std::to_string(error.source().begin.line) + ": " +
                                  std::string(error.description()));
        return report;
    }
    report.status = ConfigStatus::Loaded;

    if (const toml::table* core = root.get_as<toml::table>("core")) {
        if (const toml::node* node = core->get("log_level")) {
            const auto text = node->value<std::string>();
            int32_t level = settings.minLogLevel;
            if (text && parseLogLevel(*text, level)) {
                settings.minLogLevel = level;
            } else {
                report.problems.push_back("core.log_level must be one of trace, debug, info, warn, error");
            }
        }
        if (const toml::node* node = core->get("enable_hooks")) {
            if (const auto value = node->value<bool>()) {
                settings.enableHooks = *value;
            } else {
                report.problems.push_back("core.enable_hooks must be true or false");
            }
        }
        if (const toml::node* node = core->get("no_dialogs")) {
            if (const auto value = node->value<bool>()) {
                settings.noDialogs = *value;
                settings.noDialogsSource = *value ? NoDialogsSource::Config : NoDialogsSource::None;
            } else {
                report.problems.push_back("core.no_dialogs must be true or false");
            }
        }
    }
    if (const toml::table* boot = root.get_as<toml::table>("boot")) {
        readSiteList(*boot, "attach_hooks", settings.attachHooks, report);
        readSiteList(*boot, "dialog_sites", settings.dialogSites, report);
        if (const toml::node* node = boot->get("dialog_result")) {
            const auto value = node->value<int64_t>();
            if (value && *value >= 0) {
                settings.dialogResult = static_cast<uint64_t>(*value);
            } else {
                report.problems.push_back("boot.dialog_result must be a non-negative integer");
            }
        }
        if (const toml::node* node = boot->get("ready_file")) {
            const auto value = node->value<std::string>();
            if (value && !value->empty() && value->size() <= kMaxReadyFileBytes) {
                settings.readyFile = *value;
            } else {
                report.problems.push_back("boot.ready_file must be a non-empty path of at most 1024 bytes");
            }
        }
    }
    if (const toml::table* guardsTable = root.get_as<toml::table>("guards")) {
        parseGuardsTable(*guardsTable, settings.guardSettings, report.problems);
    }
    if (const toml::table* diagnostics = root.get_as<toml::table>("diagnostics")) {
        if (const toml::node* node = diagnostics->get("probes")) {
            if (const auto value = node->value<bool>()) {
                settings.probes = *value;
            } else {
                report.problems.push_back("diagnostics.probes must be true or false");
            }
        }
    }
    return report;
}

ConfigReport loadSettings(std::string_view configPath, Settings& settings) {
    ConfigReport report;
    if (configPath.empty()) {
        return report;
    }
    std::string text;
    switch (readFileUtf8(configPath, text, kMaxConfigBytes)) {
        case FileStatus::Ok:
            return parseSettings(text, settings);
        case FileStatus::Missing:
            report.status = ConfigStatus::Missing;
            return report;
        case FileStatus::Error:
            break;
    }
    report.status = ConfigStatus::Error;
    report.problems.push_back("the file cannot be read (unreadable, not UTF-8 path, or larger than 1 MiB)");
    return report;
}

void applyEnvironment(Settings& settings, std::string_view noDialogsEnv) {
    const std::string value = lower(noDialogsEnv);
    if (value == "1" || value == "true" || value == "yes" || value == "on") {
        settings.noDialogs = true;
        if (settings.noDialogsSource == NoDialogsSource::None) {
            settings.noDialogsSource = NoDialogsSource::Environment;
        }
    }
}

void applyEnvironment(Settings& settings) {
    char buffer[16]{};
    const DWORD length = GetEnvironmentVariableA("OPENLOADER_NO_DIALOGS", buffer, sizeof(buffer));
    if (length > 0 && length < sizeof(buffer)) {
        applyEnvironment(settings, std::string_view(buffer, length));
    }
}

const char* configStatusName(ConfigStatus status) noexcept {
    switch (status) {
        case ConfigStatus::None: return "none";
        case ConfigStatus::Loaded: return "loaded";
        case ConfigStatus::Missing: return "missing";
        case ConfigStatus::Error: return "error";
    }
    return "none";
}

const char* logLevelName(int32_t level) noexcept {
    switch (level) {
        case OL_LOG_TRACE: return "trace";
        case OL_LOG_DEBUG: return "debug";
        case OL_LOG_INFO: return "info";
        case OL_LOG_WARN: return "warn";
        default: return "error";
    }
}

} // namespace openloader::boot
