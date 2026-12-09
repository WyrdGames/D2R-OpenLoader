#pragma once

#include <atomic>
#include <cstdint>

namespace openloader::boot {

// Diagnostic counters behind ol_host_get_stats. One block per process: reset when a session
// attaches, kept readable after detach until the next attach.
struct SessionStats {
    std::atomic<uint32_t> attached{0};
    std::atomic<uint32_t> manifestVerified{0};
    std::atomic<uint32_t> sitesChecked{0};
    std::atomic<uint32_t> sitesMatched{0};
    std::atomic<uint32_t> hooksInstalled{0};
    std::atomic<uint64_t> hookHits{0};
    std::atomic<uint64_t> frames{0};
    std::atomic<uint64_t> uiFrames{0};
    std::atomic<uint64_t> gameCreates{0};
    std::atomic<uint64_t> gameDestroys{0};
    std::atomic<uint64_t> shutdowns{0};
    std::atomic<uint32_t> postedTasks{0};
    std::atomic<uint32_t> vfsReads{0};

    void reset() noexcept {
        attached.store(0);
        manifestVerified.store(0);
        sitesChecked.store(0);
        sitesMatched.store(0);
        hooksInstalled.store(0);
        hookHits.store(0);
        frames.store(0);
        uiFrames.store(0);
        gameCreates.store(0);
        gameDestroys.store(0);
        shutdowns.store(0);
        postedTasks.store(0);
        vfsReads.store(0);
    }
};

[[nodiscard]] inline SessionStats& sessionStats() noexcept {
    static SessionStats stats;
    return stats;
}

} // namespace openloader::boot
