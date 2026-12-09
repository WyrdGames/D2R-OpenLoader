/* SPDX-License-Identifier: LGPL-3.0-or-later */
#pragma once

#include <openloader/host/backend/replication.h>

#include <atomic>
#include <cstdint>
#include <mutex>

namespace openloader::replication {

struct FactsStats {
    uint32_t version = 0;
    uint32_t flags = 0;
    uint32_t lastFrame = 0;
    uint64_t framesAccepted = 0;
    uint64_t framesRejected = 0;
};

/* Threading: backend apply calls run without mutex_ held, so a backend may
 * call stats() from inside an apply callback. A frame is validated whole
 * before any record is applied; a bad frame is dropped and counted. */
class ReplicationService {
public:
    ReplicationService();
    ~ReplicationService();

    void setBackend(const ol_replication_backend* backend, void* userData) noexcept;
    void setFactsVersion(uint32_t version) noexcept;
    void setActive(bool active) noexcept;

    void onFactsFrame(const uint8_t* body, uint16_t bodyLen) noexcept;

    [[nodiscard]] FactsStats stats() const noexcept;

    void reset() noexcept;

private:
    mutable std::mutex mutex_;
    const ol_replication_backend* backend_ = nullptr;
    void* backendUserData_ = nullptr;
    std::atomic<uint32_t> factsVersion_ {0};
    std::atomic<bool> active_ {false};
    FactsStats stats_ {};
};

}
