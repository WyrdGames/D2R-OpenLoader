/* SPDX-License-Identifier: MIT */
#pragma once

#include <openloader/host/backend/replication.h>

#include <atomic>
#include <cstdint>
#include <mutex>

namespace openloader::replication {

struct FactsStats {
    uint16_t version = 0;
    uint32_t flags = 0;
    uint32_t lastFrame = 0;
    uint64_t framesAccepted = 0;
    uint64_t framesRejected = 0;
};

class ReplicationService {
public:
    ReplicationService();
    ~ReplicationService();

    void setBackend(const ol_replication_backend* backend, void* userData) noexcept;
    void setFactsVersion(uint16_t version) noexcept;
    void setActive(bool active) noexcept;

    void onFactsFrame(const uint8_t* body, uint16_t bodyLen) noexcept;

    [[nodiscard]] FactsStats stats() const noexcept;

    void reset() noexcept;

private:
    mutable std::mutex mutex_;
    const ol_replication_backend* backend_ = nullptr;
    void* backendUserData_ = nullptr;
    std::atomic<uint16_t> factsVersion_ {0};
    std::atomic<bool> active_ {false};
    FactsStats stats_ {};
};

}
