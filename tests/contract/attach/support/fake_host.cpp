#include "doubles.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace contract {

void Events::add(std::string text) {
    NoFailScope scope;
    std::lock_guard<std::mutex> lock(mutex_);
    list_.push_back(std::move(text));
}
void Events::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    list_.clear();
}
std::vector<std::string> Events::all() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return list_;
}
int Events::find(const std::string& prefix, int from) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = static_cast<size_t>(std::max(from, 0)); i < list_.size(); ++i) {
        if (list_[i].rfind(prefix, 0) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}
int Events::count(const std::string& prefix) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<int>(std::count_if(list_.begin(), list_.end(), [&](const std::string& e) { return e.rfind(prefix, 0) == 0; }));
}
std::string Events::first(const std::string& prefix) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const std::string& e : list_) {
        if (e.rfind(prefix, 0) == 0) {
            return e;
        }
    }
    return {};
}

Events& events() {
    static Events instance;
    return instance;
}


namespace {

void OL_CALL hostLog(int32_t level, const char* subsystem, const char* message, void* userData) {
    NoFailScope scope;
    auto* host = static_cast<FakeHost*>(userData);
    host->sinkActive.fetch_add(1);
    if (host->sinkDelayMs.load() > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(host->sinkDelayMs.load()));
    }
    host->logCalls.fetch_add(1);
    {
        std::lock_guard<std::mutex> lock(host->mutex);
        host->logLines.push_back(std::string("[") + std::to_string(level) + "][" + subsystem + "] " + message);
    }
    events().add(std::string("log:") + message);
    host->sinkActive.fetch_sub(1);
}

int32_t OL_CALL hostPost(ol_task_fn task, void* context, void* userData) {
    NoFailScope scope;
    auto* host = static_cast<FakeHost*>(userData);
    std::lock_guard<std::mutex> lock(host->mutex);
    host->posted.emplace_back(task, context);
    return OL_OK;
}

int32_t OL_CALL hostVfs(const char* path, void* buffer, size_t capacity, size_t* outBytesRead, void*) {
    static constexpr char kPayload[] = "fakehost-vfs-ok";
    if (std::strcmp(path, "virtual/probe.txt") != 0) {
        return OL_ERR_NOT_FOUND;
    }
    *outBytesRead = sizeof(kPayload) - 1;
    if (capacity < sizeof(kPayload) - 1) {
        return OL_ERR_BUFFER_TOO_SMALL;
    }
    std::memcpy(buffer, kPayload, sizeof(kPayload) - 1);
    return OL_OK;
}

} // namespace

FakeHost::FakeHost() {
    // Reserved but never committed: any read by the core through moduleBase faults.
    moduleBase = VirtualAlloc(nullptr, moduleSize, MEM_RESERVE, PAGE_NOACCESS);
    refresh();
}

FakeHost::~FakeHost() {
    // The host detaches before its service state goes away: the core calls userData until detach returns.
    (void)ol_host_detach();
    if (moduleBase != nullptr) {
        VirtualFree(moduleBase, 0, MEM_RELEASE);
    }
}

void FakeHost::refresh() {
    info = {};
    info.structSize = sizeof(ol_host_attach_info);
    info.interfaceVersion = OL_HOST_ATTACH_INTERFACE_VERSION;
    info.moduleBase = moduleBase;
    info.moduleSize = moduleSize;
    info.imageKey = imageKey.c_str();
    info.manifestPath = manifestPath.c_str();
    info.configPath = configPath.empty() ? nullptr : configPath.c_str();
    info.pluginDir = pluginDir.c_str();
    info.imageHash = imageHash.empty() ? nullptr : imageHash.c_str();
    services = {};
    services.structSize = sizeof(ol_host_services);
    services.userData = this;
    services.logSink = &hostLog;
    services.postToGameThread = &hostPost;
    services.vfsRead = &hostVfs;
    callbacks = {};
    callbacks.structSize = sizeof(ol_core_callbacks);
}

int32_t FakeHost::attach() {
    refresh();
    return ol_host_attach(&info, &services, &callbacks);
}

void FakeHost::runPosted() {
    std::vector<std::pair<ol_task_fn, void*>> batch;
    {
        std::lock_guard<std::mutex> lock(mutex);
        batch.swap(posted);
    }
    for (const auto& [task, context] : batch) {
        task(context);
    }
}

std::vector<std::string> FakeHost::lines() const {
    std::lock_guard<std::mutex> lock(mutex);
    return logLines;
}

} // namespace contract
