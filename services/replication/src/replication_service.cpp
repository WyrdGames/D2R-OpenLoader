/* SPDX-License-Identifier: MIT */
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

void ReplicationService::setFactsVersion(uint16_t version) noexcept {
    factsVersion_.store(version);
}

void ReplicationService::setActive(bool active) noexcept {
    active_.store(active);
}

void ReplicationService::onFactsFrame(const uint8_t* body, uint16_t bodyLen) noexcept {
    if (!active_.load()) return;

    uint16_t expectedVersion = factsVersion_.load();
    if (expectedVersion == 0) return;

    olw_facts_frame frame {};
    olw_facts_parse_result r = olw_facts_parse(body, bodyLen, expectedVersion, &frame);

    std::lock_guard lock(mutex_);

    if (r != OLW_FACTS_OK) {
        ++stats_.framesRejected;
        return;
    }

    for (uint16_t i = 0; i < frame.recordCount; ++i) {
        olw_fact_record rec {};
        olw_fact_decode(frame.records + (size_t)i * OLW_FACT_RECORD, &rec);

        if (backend_ != nullptr) {
            switch (rec.kind) {
            case 1: /* STATE_END */
                if (backend_->applyState)
                    backend_->applyState(rec.unitType, rec.unitId, rec.key, (uint32_t)rec.value, backendUserData_);
                break;
            case 2: /* COOLDOWN_END */
                if (backend_->applyCooldown)
                    backend_->applyCooldown(rec.unitType, rec.unitId, rec.key, (uint32_t)rec.value, backendUserData_);
                break;
            case 3: /* STAT */
                if (backend_->applyStat)
                    backend_->applyStat(rec.unitType, rec.unitId, rec.key, rec.layer, rec.value, backendUserData_);
                break;
            case 5: /* HIT */
                if (backend_->applyHit)
                    backend_->applyHit(rec.unitType, rec.unitId, rec.key, rec.value, backendUserData_);
                break;
            case 6: /* DEATH */
                if (backend_->applyDeath)
                    backend_->applyDeath(rec.unitType, rec.unitId, rec.layer, (uint32_t)rec.value, backendUserData_);
                break;
            default:
                break;
            }
        }
    }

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
