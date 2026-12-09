/* SPDX-License-Identifier: LGPL-3.0-or-later */
#include <openloader/replication/replication_service.h>
#include "../../net/src/olw_wire.h"

#include <cstring>

namespace openloader::replication {

ReplicationService::ReplicationService() = default;
ReplicationService::~ReplicationService() = default;

void ReplicationService::setBackend(const ol_replication_backend* backend, void* userData) noexcept {
    std::lock_guard lock(mutex_);
    backend_ = backend;
    backendUserData_ = userData;
}

void ReplicationService::setFactsVersion(uint32_t version) noexcept {
    factsVersion_.store(version);
}

void ReplicationService::setActive(bool active) noexcept {
    active_.store(active);
}

void ReplicationService::onFactsFrame(const uint8_t* body, uint16_t bodyLen) noexcept {
    if (!active_.load()) return;

    uint32_t expectedVersion = factsVersion_.load();
    olw_facts_frame frame {};
    olw_facts_parse_result r = expectedVersion == 0 ? OLW_FACTS_VERSION_ZERO
                                                    : olw_facts_parse(body, bodyLen, expectedVersion, &frame);

    const ol_replication_backend* backend = nullptr;
    void* userData = nullptr;
    {
        std::lock_guard lock(mutex_);
        if (r != OLW_FACTS_OK) {
            ++stats_.framesRejected;
            return;
        }
        backend = backend_;
        userData = backendUserData_;
    }

    /* Backend calls run without the lock held. */
    if (backend != nullptr) {
        for (uint16_t i = 0; i < frame.recordCount; ++i) {
            olw_fact_record rec {};
            olw_fact_decode(frame.records + (size_t)i * OLW_FACT_RECORD, &rec);
            switch (rec.kind) {
            case 1: /* STATE_END */
                if (backend->applyState)
                    backend->applyState(rec.unitType, rec.unitId, rec.key, (uint32_t)rec.value, userData);
                break;
            case 2: /* COOLDOWN_END */
                if (backend->applyCooldown)
                    backend->applyCooldown(rec.unitType, rec.unitId, rec.key, (uint32_t)rec.value, userData);
                break;
            case 3: /* STAT */
                if (backend->applyStat)
                    backend->applyStat(rec.unitType, rec.unitId, rec.key, rec.layer, rec.value, userData);
                break;
            case 5: /* HIT */
                if (backend->applyHit)
                    backend->applyHit(rec.unitType, rec.unitId, rec.key, rec.value, userData);
                break;
            case 6: /* DEATH */
                if (backend->applyDeath)
                    backend->applyDeath(rec.unitType, rec.unitId, rec.layer, (uint32_t)rec.value, userData);
                break;
            default: /* 4 SKILL_COST: no backend slot in v1 */
                break;
            }
        }
    }

    std::lock_guard lock(mutex_);
    stats_.lastFrame = frame.serverFrame;
    ++stats_.framesAccepted;
    stats_.version = frame.version;
    stats_.flags = 0x1; /* OL_FACTS_ACTIVE */
}

FactsStats ReplicationService::stats() const noexcept {
    std::lock_guard lock(mutex_);
    return stats_;
}

void ReplicationService::reset() noexcept {
    std::lock_guard lock(mutex_);
    stats_ = {};
    active_.store(false);
    factsVersion_.store(0);
}

}
