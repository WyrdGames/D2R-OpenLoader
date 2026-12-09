#include "boot.hpp"

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <fstream>

namespace openloader::boot {

namespace {

BootState g_boot{};

std::string trim(const std::string& input) {
    size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
        ++start;
    }
    size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
    }
    return input.substr(start, end - start);
}

std::string unquote(const std::string& value) {
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        return value.substr(1, value.size() - 2);
    }
    return value;
}

int32_t parseLogLevel(const std::string& raw) {
    std::string lower = raw;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (lower == "trace") return OL_LOG_TRACE;
    if (lower == "debug") return OL_LOG_DEBUG;
    if (lower == "info") return OL_LOG_INFO;
    if (lower == "warn") return OL_LOG_WARN;
    if (lower == "error") return OL_LOG_ERROR;
    return OL_LOG_INFO;
}

const char* levelLabel(int32_t level) {
    switch (level) {
        case OL_LOG_TRACE: return "TRACE";
        case OL_LOG_DEBUG: return "DEBUG";
        case OL_LOG_INFO:  return "INFO";
        case OL_LOG_WARN:  return "WARN";
        case OL_LOG_ERROR: return "ERROR";
        default:           return "LOG";
    }
}

void loadConfigFile(const std::string& path, BootConfig& outConfig) {
    if (path.empty()) {
        return;
    }
    std::ifstream in(path);
    if (!in.is_open()) {
        return;
    }
    std::string line;
    std::string section;
    while (std::getline(in, line)) {
        const size_t hashPos = line.find('#');
        if (hashPos != std::string::npos) {
            line.erase(hashPos);
        }
        line = trim(line);
        if (line.empty()) {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = trim(line.substr(0, eq));
        const std::string val = unquote(trim(line.substr(eq + 1)));
        if (section.empty() || section == "core") {
            if (key == "log_level") {
                outConfig.minLogLevel = parseLogLevel(val);
            } else if (key == "enable_hooks") {
                outConfig.enableHooks = (val != "false" && val != "0");
            }
        }
    }
}

}

void init(const ol_host_attach_info& info, const ol_host_services& services) {
    g_boot = BootState{};
    g_boot.services = services;
    g_boot.configPath = info.configPath ? info.configPath : "";
    g_boot.pluginDir = info.pluginDir ? info.pluginDir : "";
    loadConfigFile(g_boot.configPath, g_boot.config);
    g_boot.initialized = true;

    log(OL_LOG_INFO, "boot", "stage-1 initialized (config=%s, pluginDir=%s, logSink=%s, post=%s, vfs=%s)",
        g_boot.configPath.empty() ? "<none>" : g_boot.configPath.c_str(),
        g_boot.pluginDir.empty() ? "<none>" : g_boot.pluginDir.c_str(),
        g_boot.services.logSink ? "yes" : "no",
        g_boot.services.postToGameThread ? "yes" : "no",
        g_boot.services.vfsRead ? "yes" : "no");
}

void shutdown() {
    if (g_boot.initialized) {
        log(OL_LOG_INFO, "boot", "stage-1 shutdown");
    }
    g_boot = BootState{};
}

bool isInitialized() {
    return g_boot.initialized;
}

const BootConfig& config() {
    return g_boot.config;
}

void log(int32_t level, const char* subsystem, const char* fmt, ...) {
    if (level < g_boot.config.minLogLevel && level < OL_LOG_ERROR) {
        return;
    }

    char message[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    const char* sub = subsystem ? subsystem : "core";
    if (g_boot.initialized && g_boot.services.logSink != nullptr) {
        g_boot.services.logSink(level, sub, message, g_boot.services.userData);
    } else {
        std::fprintf(stderr, "[OpenLoaderCore][%s][%s] %s\n", levelLabel(level), sub, message);
        std::fflush(stderr);
    }
}

bool hasPostToGameThread() {
    return g_boot.initialized && g_boot.services.postToGameThread != nullptr;
}

bool tryPostToGameThread(ol_task_fn task, void* taskContext) {
    if (!hasPostToGameThread() || task == nullptr) {
        return false;
    }
    return g_boot.services.postToGameThread(task, taskContext, g_boot.services.userData) == OL_OK;
}

bool hasVfsRead() {
    return g_boot.initialized && g_boot.services.vfsRead != nullptr;
}

bool tryVfsRead(const char* virtualPath, void* buffer, size_t capacity, size_t* outBytesRead) {
    if (!hasVfsRead() || virtualPath == nullptr) {
        return false;
    }
    return g_boot.services.vfsRead(virtualPath, buffer, capacity, outBytesRead, g_boot.services.userData) == OL_OK;
}

}
