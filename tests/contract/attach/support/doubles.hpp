#pragma once

// Test doubles for the lanes the Boot lane composes with (Runtime, Host, Compat) and a fake host that
// fills the attach structs. The doubles implement the seam interfaces of core/include/openloader_internal.

#include <openloader/host/attach.h>
#include <openloader/host/diagnostics.h>
#include <openloader_internal/hook_service.h>
#include <openloader_internal/plugin_host.h>
#include <openloader_internal/thread_queue.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace contract {

// Everything the doubles and the fake host observe, in order.
class Events {
public:
    void add(std::string text);
    void clear();
    [[nodiscard]] std::vector<std::string> all() const;
    // Index of the first event starting with `prefix`, or -1.
    [[nodiscard]] int find(const std::string& prefix, int from = 0) const;
    [[nodiscard]] int count(const std::string& prefix) const;
    // First event with the prefix, or "".
    [[nodiscard]] std::string first(const std::string& prefix) const;

private:
    mutable std::mutex mutex_;
    std::vector<std::string> list_;
};

Events& events();

struct HookCall {
    std::string site;
    openloader::internal::HookPlacement placement = openloader::internal::HookPlacement::Before;
    void* detour = nullptr;
    void** next = nullptr;
    bool attachPhaseOpen = false;
    std::string ownerName;
    openloader::internal::HookLinkId id = 0;
};

// While nonzero on a thread, the allocation-failure injector of attach_tests.cpp leaves that thread's allocations alone.
inline thread_local int g_noFail = 0;
struct NoFailScope {
    NoFailScope() { ++g_noFail; }
    ~NoFailScope() { --g_noFail; }
};

struct DoubleConfig {
    int failComposeAt = -1; // 0 boot is real; 1 runtime, 2 host, 3 compat
    int failLinkAt = -1;
    openloader::internal::ManifestState manifestState = openloader::internal::ManifestState::Verified;
    size_t manifestSites = 4;
    int32_t pluginLoadStatus = OL_OK;
    size_t pluginCount = 0;
    std::vector<std::string> knownSites{"site_a", "site_b"};
    openloader::internal::HookStatus installStatus = openloader::internal::HookStatus::Ok;
};

DoubleConfig& cfg();
std::vector<HookCall>& hookCalls();
void resetDoubles();

// Interfaces published by the real Boot lane, captured at the double lanes' link step.
openloader::internal::HostServices* capturedServices();
openloader::internal::LifecycleHub* capturedHub();
openloader::internal::Registry* capturedRegistry();
const openloader::internal::AttachSnapshot* capturedSnapshot();
openloader::internal::ThreadQueues* capturedQueues();
void setAttachPhaseOpen(bool open);

// A host with every service; fields are public so a case can change them before attach.
struct FakeHost {
    FakeHost();
    ~FakeHost();
    FakeHost(const FakeHost&) = delete;

    std::string imageKey = "fakegame-test-x64";
    std::string manifestPath = "manifest-dir";
    std::string configPath;
    std::string pluginDir = "plugins";
    std::string imageHash;
    void* moduleBase = nullptr;
    size_t moduleSize = 0x10000;

    ol_host_attach_info info{};
    ol_host_services services{};
    ol_core_callbacks callbacks{};

    std::atomic<int> logCalls{0};
    std::atomic<int> sinkActive{0};
    std::atomic<int> sinkDelayMs{0};
    int minLogLevelSeen = OL_LOG_TRACE;
    std::vector<std::string> logLines;
    mutable std::mutex mutex;
    std::vector<std::pair<ol_task_fn, void*>> posted;

    // Rebuilds info/services/callbacks from the fields above.
    void refresh();
    int32_t attach();
    // Runs the tasks the core posted (the fake host's game thread).
    void runPosted();
    [[nodiscard]] std::vector<std::string> lines() const;
};

} // namespace contract
