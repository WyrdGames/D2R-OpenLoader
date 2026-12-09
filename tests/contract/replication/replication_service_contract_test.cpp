/* SPDX-License-Identifier: MIT
 * Contract test: ReplicationService (declared-facts application through the
 * replication backend, validation, counters, callback re-entrancy).
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include -I services/replication/include -I services/net/src \
 *       replication_service_contract_test.cpp services/replication/src/replication_service.cpp \
 *       -o replication_service_test
 */
#include <openloader/net.h>
#include <openloader/replication/replication_service.h>
#include "olw_wire.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s(%d): FAIL: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                           \
        }                                                                           \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

using openloader::replication::ReplicationService;

namespace {

struct Call {
    std::string fn;
    uint32_t a, b, c;
    int64_t d;
};

struct Recorder {
    std::vector<Call> calls;
    ReplicationService* service = nullptr; /* when set, every apply reads stats() */
    uint64_t statsReads = 0;
    void touch() {
        if (service) {
            (void)service->stats();
            ++statsReads;
        }
    }
};

int32_t OL_CALL applyState(uint32_t t, uint32_t id, uint32_t s, uint32_t end, void* ud) noexcept {
    auto* r = static_cast<Recorder*>(ud);
    r->calls.push_back({"state", t, id, s, end});
    r->touch();
    return OL_OK;
}
int32_t OL_CALL applyCooldown(uint32_t t, uint32_t id, uint32_t s, uint32_t end, void* ud) noexcept {
    auto* r = static_cast<Recorder*>(ud);
    r->calls.push_back({"cooldown", t, id, s, end});
    r->touch();
    return OL_OK;
}
int32_t OL_CALL applyStat(uint32_t t, uint32_t id, uint32_t s, uint32_t layer, int32_t v, void* ud) noexcept {
    auto* r = static_cast<Recorder*>(ud);
    r->calls.push_back({"stat", t, id, s, (int64_t)layer * 1000000 + v});
    r->touch();
    return OL_OK;
}
int32_t OL_CALL applyHit(uint32_t t, uint32_t id, uint32_t s, int32_t dmg, void* ud) noexcept {
    auto* r = static_cast<Recorder*>(ud);
    r->calls.push_back({"hit", t, id, s, dmg});
    r->touch();
    return OL_OK;
}
int32_t OL_CALL applyDeath(uint32_t t, uint32_t id, uint32_t kt, uint32_t kid, void* ud) noexcept {
    auto* r = static_cast<Recorder*>(ud);
    r->calls.push_back({"death", t, id, kt, kid});
    r->touch();
    return OL_OK;
}

ol_replication_backend makeBackend() {
    ol_replication_backend b {};
    b.structSize = OL_REPLICATION_BACKEND_V1_SIZE;
    b.applyState = applyState;
    b.applyCooldown = applyCooldown;
    b.applyStat = applyStat;
    b.applyHit = applyHit;
    b.applyDeath = applyDeath;
    return b;
}

const ol_replication_backend kBackend = makeBackend();

std::vector<uint8_t> frame(uint16_t version, uint32_t serverFrame, const std::vector<olw_fact_record>& recs) {
    std::vector<uint8_t> body(OLW_FACTS_HDR + recs.size() * OLW_FACT_RECORD);
    olw_facts_encode_header(version, serverFrame, (uint16_t)recs.size(), body.data(), body.size());
    for (size_t i = 0; i < recs.size(); ++i) olw_fact_encode(&recs[i], body.data() + OLW_FACTS_HDR + i * OLW_FACT_RECORD);
    return body;
}

void feed(ReplicationService& s, const std::vector<uint8_t>& body) {
    s.onFactsFrame(body.data(), (uint16_t)body.size());
}

void test_applies_every_kind() {
    ReplicationService s;
    Recorder rec;
    s.setBackend(&kBackend, &rec);
    s.setFactsVersion(1);
    s.setActive(true);
    feed(s, frame(1, 500, {
                              {OL_FACT_STATE_END, 1, 10, 55, 0, 900, 1},
                              {OL_FACT_COOLDOWN_END, 1, 10, 66, 0, 950, 1},
                              {OL_FACT_STAT, 1, 10, 7, 2, -40, 1},
                              {OL_FACT_SKILL_COST, 1, 10, 66, 0, 256, 1},
                              {OL_FACT_HIT, 2, 20, 66, 0, 1234, 1},
                              {OL_FACT_DEATH, 2, 20, 0, 1, 10, 1},
                          }));
    CHECK_EQ(rec.calls.size(), 5u); /* SKILL_COST has no backend slot */
    if (rec.calls.size() == 5) {
        CHECK(rec.calls[0].fn == "state" && rec.calls[0].c == 55u && rec.calls[0].d == 900);
        CHECK(rec.calls[1].fn == "cooldown" && rec.calls[1].c == 66u && rec.calls[1].d == 950);
        CHECK(rec.calls[2].fn == "stat" && rec.calls[2].c == 7u && rec.calls[2].d == 2 * 1000000 - 40);
        CHECK(rec.calls[3].fn == "hit" && rec.calls[3].a == 2u && rec.calls[3].b == 20u && rec.calls[3].d == 1234);
        CHECK(rec.calls[4].fn == "death" && rec.calls[4].c == 1u && rec.calls[4].d == 10);
    }
    auto st = s.stats();
    CHECK_EQ(st.framesAccepted, 1u);
    CHECK_EQ(st.framesRejected, 0u);
    CHECK_EQ(st.lastFrame, 500u);
    CHECK_EQ(st.version, 1u);
    CHECK_EQ(st.flags, OL_FACTS_ACTIVE);
}

void test_bad_frame_applies_nothing() {
    ReplicationService s;
    Recorder rec;
    s.setBackend(&kBackend, &rec);
    s.setFactsVersion(1);
    s.setActive(true);
    olw_fact_record good {OL_FACT_STAT, 1, 1, 2, 0, 3, 4};
    olw_fact_record badKind {0, 1, 1, 2, 0, 3, 4};
    olw_fact_record badUnit {OL_FACT_STAT, 6, 1, 2, 0, 3, 4};
    feed(s, frame(1, 1, {good, badKind}));
    feed(s, frame(1, 2, {good, badUnit}));
    feed(s, frame(2, 3, {good}));
    feed(s, frame(0, 4, {good}));
    auto truncated = frame(1, 5, {good, good});
    truncated.resize(truncated.size() - 5);
    feed(s, truncated);
    s.onFactsFrame(nullptr, 0);
    CHECK(rec.calls.empty());
    auto st = s.stats();
    CHECK_EQ(st.framesRejected, 6u);
    CHECK_EQ(st.framesAccepted, 0u);
}

void test_inactive_and_version_zero() {
    ReplicationService s;
    Recorder rec;
    s.setBackend(&kBackend, &rec);
    olw_fact_record good {OL_FACT_STAT, 1, 1, 2, 0, 3, 4};
    s.setFactsVersion(1);
    feed(s, frame(1, 1, {good})); /* not active: ignored, not counted */
    CHECK(rec.calls.empty());
    CHECK_EQ(s.stats().framesRejected, 0u);

    s.setActive(true);
    s.setFactsVersion(0);
    feed(s, frame(1, 1, {good})); /* active but no facts version: counted */
    CHECK(rec.calls.empty());
    CHECK_EQ(s.stats().framesRejected, 1u);
}

void test_full_width_version() {
    ReplicationService s;
    Recorder rec;
    s.setBackend(&kBackend, &rec);
    s.setActive(true);
    s.setFactsVersion(0x10001u);
    olw_fact_record good {OL_FACT_STAT, 1, 1, 2, 0, 3, 4};
    feed(s, frame(1, 1, {good})); /* would match a 16-bit truncation */
    CHECK(rec.calls.empty());
    CHECK_EQ(s.stats().framesRejected, 1u);
}

void test_no_backend_still_counts() {
    ReplicationService s;
    s.setFactsVersion(1);
    s.setActive(true);
    olw_fact_record good {OL_FACT_HIT, 1, 1, 2, 0, 3, 4};
    feed(s, frame(1, 9, {good}));
    CHECK_EQ(s.stats().framesAccepted, 1u);
    CHECK_EQ(s.stats().lastFrame, 9u);
}

void test_backend_may_read_stats() {
    /* Apply callbacks run without the service lock held. */
    ReplicationService s;
    Recorder rec;
    rec.service = &s;
    s.setBackend(&kBackend, &rec);
    s.setFactsVersion(1);
    s.setActive(true);
    olw_fact_record a {OL_FACT_STATE_END, 1, 1, 2, 0, 3, 4};
    olw_fact_record b {OL_FACT_DEATH, 1, 1, 0, 2, 3, 4};
    feed(s, frame(1, 1, {a, b}));
    CHECK_EQ(rec.statsReads, 2u);
    CHECK_EQ(s.stats().framesAccepted, 1u);
}

void test_reset() {
    ReplicationService s;
    s.setFactsVersion(1);
    s.setActive(true);
    olw_fact_record good {OL_FACT_STAT, 1, 1, 2, 0, 3, 4};
    feed(s, frame(1, 1, {good}));
    s.reset();
    auto st = s.stats();
    CHECK_EQ(st.framesAccepted, 0u);
    CHECK_EQ(st.version, 0u);
    feed(s, frame(1, 2, {good})); /* inactive after reset */
    CHECK_EQ(s.stats().framesAccepted, 0u);
    CHECK_EQ(s.stats().framesRejected, 0u);
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"applies_every_kind", test_applies_every_kind},
        {"bad_frame_applies_nothing", test_bad_frame_applies_nothing},
        {"inactive_and_version_zero", test_inactive_and_version_zero},
        {"full_width_version", test_full_width_version},
        {"no_backend_still_counts", test_no_backend_still_counts},
        {"backend_may_read_stats", test_backend_may_read_stats},
        {"reset", test_reset},
    };

    int ran = 0;
    for (auto& t : tests) {
        if (filter && std::strcmp(filter, t.name) != 0) continue;
        std::printf("  %s ... ", t.name);
        int before = g_failures;
        t.fn();
        ++ran;
        std::printf("%s\n", g_failures == before ? "ok" : "FAILED");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "\n%d check(s) failed.\n", g_failures);
        return 1;
    }
    std::printf("\nAll %d replication service contract tests passed.\n", ran);
    return 0;
}
