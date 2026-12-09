#pragma once

#include <openloader/host/attach.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace openloader::boot {

struct BootConfig {
    int32_t minLogLevel = OL_LOG_INFO;
    bool enableHooks = true;
};

struct BootState {
    bool initialized = false;
    ol_host_services services{};
    BootConfig config{};
    std::string configPath;
    std::string pluginDir;
};

void init(const ol_host_attach_info& info, const ol_host_services& services);
void shutdown();
bool isInitialized();
const BootConfig& config();

void log(int32_t level, const char* subsystem, const char* fmt, ...);

bool hasPostToGameThread();
bool tryPostToGameThread(ol_task_fn task, void* taskContext);

bool hasVfsRead();
bool tryVfsRead(const char* virtualPath, void* buffer, size_t capacity, size_t* outBytesRead);

}
