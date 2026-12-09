/* SPDX-License-Identifier: MIT
 * Contract test: declared-facts wire frame validation and record parsing.
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include -I services/net/src facts_contract_test.cpp -o facts_test
 */
#include <openloader/net.h>
#include <openloader/client_world.h>
#include "olw_wire.h"

#include <cstdio>
#include <cstring>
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

namespace {

/* ---- Helper: build a facts frame ---------------------------------------- */

std::vector<uint8_t> buildFactsFrame(uint16_t version, uint32_t serverFrame,
                                      const std::vector<olw_fact_record>& records) {
    size_t size = OLW_FACTS_HDR + records.size() * OLW_FACT_RECORD;
    std::vector<uint8_t> buf(size);
    olw_facts_encode_header(version, serverFrame, (uint16_t)records.size(), buf.data(), buf.size());
    for (size_t i = 0; i < records.size(); ++i) {
        olw_fact_encode(&records[i], buf.data() + OLW_FACTS_HDR + i * OLW_FACT_RECORD);
    }
    return buf;
}

/* ---- Fact kind constants ------------------------------------------------ */

void test_fact_kind_constants() {
    CHECK_EQ(OL_FACT_STATE_END, 1u);
    CHECK_EQ(OL_FACT_COOLDOWN_END, 2u);
    CHECK_EQ(OL_FACT_STAT, 3u);
    CHECK_EQ(OL_FACT_SKILL_COST, 4u);
    CHECK_EQ(OL_FACT_HIT, 5u);
    CHECK_EQ(OL_FACT_DEATH, 6u);
}

void test_fact_struct_sizes() {
    CHECK_EQ(sizeof(ol_fact), 32u);
    CHECK_EQ(sizeof(ol_event_fact), 56u);
    CHECK_EQ(sizeof(ol_facts_status), 32u);
}

void test_fact_record_size() {
    CHECK_EQ(OLW_FACT_RECORD, 20u);
}

/* ---- Encode/decode roundtrip -------------------------------------------- */

void test_fact_encode_decode() {
    olw_fact_record rec {};
    rec.kind = 1; /* STATE_END */
    rec.unitType = 0; /* PLAYER */
    rec.unitId = 42;
    rec.key = 100;
    rec.layer = 0;
    rec.value = 500;
    rec.frame = 12345;

    uint8_t buf[OLW_FACT_RECORD];
    olw_fact_encode(&rec, buf);

    olw_fact_record decoded {};
    olw_fact_decode(buf, &decoded);

    CHECK_EQ(decoded.kind, 1);
    CHECK_EQ(decoded.unitType, 0);
    CHECK_EQ(decoded.unitId, 42u);
    CHECK_EQ(decoded.key, 100u);
    CHECK_EQ(decoded.layer, 0);
    CHECK_EQ(decoded.value, 500);
    CHECK_EQ(decoded.frame, 12345u);
}

void test_fact_negative_value() {
    olw_fact_record rec {};
    rec.kind = 5; /* HIT */
    rec.unitType = 1; /* MONSTER */
    rec.unitId = 7;
    rec.key = 50;
    rec.value = -12345;
    rec.frame = 999;

    uint8_t buf[OLW_FACT_RECORD];
    olw_fact_encode(&rec, buf);

    olw_fact_record decoded {};
    olw_fact_decode(buf, &decoded);
    CHECK_EQ(decoded.value, -12345);
}

/* ---- Frame parsing ------------------------------------------------------ */

void test_facts_frame_valid() {
    olw_fact_record r1 {};
    r1.kind = 1; r1.unitType = 0; r1.unitId = 1; r1.key = 10;
    r1.value = 100; r1.frame = 50;

    olw_fact_record r2 {};
    r2.kind = 2; r2.unitType = 0; r2.unitId = 1; r2.key = 20;
    r2.value = 0; r2.frame = 50;

    auto frame = buildFactsFrame(1, 50, {r1, r2});
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_OK);
    CHECK_EQ(parsed.version, 1);
    CHECK_EQ(parsed.serverFrame, 50u);
    CHECK_EQ(parsed.recordCount, 2);
}

void test_facts_frame_version_zero() {
    auto frame = buildFactsFrame(0, 100, {});
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_VERSION_ZERO);
}

void test_facts_frame_version_mismatch() {
    olw_fact_record r {};
    r.kind = 1; r.unitType = 0; r.unitId = 1; r.key = 1; r.value = 1; r.frame = 1;
    auto frame = buildFactsFrame(2, 100, {r});
    olw_facts_frame parsed {};
    auto result = olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed);
    CHECK(result != OLW_FACTS_OK);
}

void test_facts_frame_bounds_check() {
    olw_fact_record r {};
    r.kind = 1; r.unitType = 0; r.unitId = 1; r.key = 1; r.value = 1; r.frame = 1;
    auto frame = buildFactsFrame(1, 50, {r});
    /* Truncate so the record doesn't fit */
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), OLW_FACTS_HDR + 10, 1, &parsed), OLW_FACTS_BOUNDS);
}

void test_facts_frame_bad_kind() {
    olw_fact_record r {};
    r.kind = 0; /* invalid: kinds start at 1 */
    r.unitType = 0; r.unitId = 1; r.key = 1; r.value = 1; r.frame = 1;
    auto frame = buildFactsFrame(1, 50, {r});
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_BAD_KIND);
}

void test_facts_frame_bad_kind_too_high() {
    olw_fact_record r {};
    r.kind = 7; /* invalid: max is 6 */
    r.unitType = 0; r.unitId = 1; r.key = 1; r.value = 1; r.frame = 1;
    auto frame = buildFactsFrame(1, 50, {r});
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_BAD_KIND);
}

void test_facts_frame_bad_unit_type() {
    olw_fact_record r {};
    r.kind = 1;
    r.unitType = 6; /* invalid: max is 5 */
    r.unitId = 1; r.key = 1; r.value = 1; r.frame = 1;
    auto frame = buildFactsFrame(1, 50, {r});
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_BAD_UNIT_TYPE);
}

void test_facts_frame_too_short() {
    uint8_t buf[4] = {};
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(buf, 4, 1, &parsed), OLW_FACTS_SHORT);
}

/* ---- All six fact kinds roundtrip --------------------------------------- */

void test_all_fact_kinds() {
    for (uint8_t kind = 1; kind <= 6; ++kind) {
        olw_fact_record rec {};
        rec.kind = kind;
        rec.unitType = 0;
        rec.unitId = kind * 10;
        rec.key = kind * 100;
        rec.layer = kind;
        rec.value = -(int32_t)kind * 1000;
        rec.frame = kind * 10000;

        auto frame = buildFactsFrame(1, 999, {rec});
        olw_facts_frame parsed {};
        CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_OK);

        olw_fact_record decoded {};
        olw_fact_decode(parsed.records, &decoded);
        CHECK_EQ(decoded.kind, kind);
        CHECK_EQ(decoded.unitId, kind * 10u);
        CHECK_EQ(decoded.key, kind * 100u);
        CHECK_EQ(decoded.layer, kind);
        CHECK_EQ(decoded.value, -(int32_t)kind * 1000);
        CHECK_EQ(decoded.frame, kind * 10000u);
    }
}

/* ---- Client-world event flag matching ----------------------------------- */

void test_timer_declared_flag() {
    CHECK_EQ(OL_TIMER_DECLARED, 0x1u);
    CHECK_EQ(OL_TIMER_INFINITE, 0x2u);
    CHECK_EQ(OL_TIMER_AURA, 0x4u);
}

void test_hit_declared_flag() {
    CHECK_EQ(OL_HIT_DECLARED, 0x40u);
}

void test_cost_declared_flag() {
    CHECK_EQ(OL_COST_DECLARED, 0x2u);
    CHECK_EQ(OL_COST_PREDICTION_OFF, 0x1u);
}

void test_facts_active_flag() {
    CHECK_EQ(OL_FACTS_ACTIVE, 0x1u);
}

/* ---- Death fact: killer is in layer + value ----------------------------- */

void test_death_fact_encoding() {
    olw_fact_record rec {};
    rec.kind = 6; /* DEATH */
    rec.unitType = 0; /* dying unit: PLAYER */
    rec.unitId = 42;
    rec.key = 0;
    rec.layer = 1; /* killer type: MONSTER */
    rec.value = 777; /* killer id */
    rec.frame = 5000;

    uint8_t buf[OLW_FACT_RECORD];
    olw_fact_encode(&rec, buf);

    olw_fact_record decoded {};
    olw_fact_decode(buf, &decoded);
    CHECK_EQ(decoded.kind, 6);
    CHECK_EQ(decoded.unitType, 0); /* dying player */
    CHECK_EQ(decoded.unitId, 42u);
    CHECK_EQ(decoded.key, 0u);
    CHECK_EQ(decoded.layer, 1); /* killer is a monster */
    CHECK_EQ(decoded.value, 777); /* killer unit id */
}

/* ---- Hit fact: target in unitType/unitId -------------------------------- */

void test_hit_fact_target_is_unitid() {
    olw_fact_record rec {};
    rec.kind = 5; /* HIT */
    rec.unitType = 1; /* target: MONSTER */
    rec.unitId = 99;
    rec.key = 50; /* skillId */
    rec.layer = 0;
    rec.value = -2560; /* -10.0 in fixed point x256 */
    rec.frame = 3000;

    auto frame = buildFactsFrame(1, 3000, {rec});
    olw_facts_frame parsed {};
    CHECK_EQ(olw_facts_parse(frame.data(), (uint16_t)frame.size(), 1, &parsed), OLW_FACTS_OK);

    olw_fact_record decoded {};
    olw_fact_decode(parsed.records, &decoded);
    CHECK_EQ(decoded.unitType, 1); /* target is a monster */
    CHECK_EQ(decoded.unitId, 99u);
    CHECK_EQ(decoded.value, -2560);
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"fact_kind_constants", test_fact_kind_constants},
        {"fact_struct_sizes", test_fact_struct_sizes},
        {"fact_record_size", test_fact_record_size},
        {"fact_encode_decode", test_fact_encode_decode},
        {"fact_negative_value", test_fact_negative_value},
        {"facts_frame_valid", test_facts_frame_valid},
        {"facts_frame_version_zero", test_facts_frame_version_zero},
        {"facts_frame_version_mismatch", test_facts_frame_version_mismatch},
        {"facts_frame_bounds_check", test_facts_frame_bounds_check},
        {"facts_frame_bad_kind", test_facts_frame_bad_kind},
        {"facts_frame_bad_kind_too_high", test_facts_frame_bad_kind_too_high},
        {"facts_frame_bad_unit_type", test_facts_frame_bad_unit_type},
        {"facts_frame_too_short", test_facts_frame_too_short},
        {"all_fact_kinds", test_all_fact_kinds},
        {"timer_declared_flag", test_timer_declared_flag},
        {"hit_declared_flag", test_hit_declared_flag},
        {"cost_declared_flag", test_cost_declared_flag},
        {"facts_active_flag", test_facts_active_flag},
        {"death_fact_encoding", test_death_fact_encoding},
        {"hit_fact_target_is_unitid", test_hit_fact_target_is_unitid},
    };

    for (auto& t : tests) {
        if (filter && std::strcmp(filter, t.name) != 0) continue;
        std::printf("  %s ... ", t.name);
        int before = g_failures;
        t.fn();
        std::printf("%s\n", g_failures == before ? "ok" : "FAILED");
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "\n%d check(s) failed.\n", g_failures);
        return 1;
    }
    std::printf("\nAll facts contract tests passed.\n");
    return 0;
}
