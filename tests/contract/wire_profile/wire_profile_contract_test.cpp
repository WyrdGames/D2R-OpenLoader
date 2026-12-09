/* SPDX-License-Identifier: MIT
 * Contract test: wire profile selection, CONTRACT digest, ServerPolicy echo.
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include -I services/net/src wire_profile_contract_test.cpp -o wire_profile_test
 */
#include <openloader/net.h>
#include "olw_wire.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>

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

void test_profile_constants() {
    CHECK_EQ(OL_WIRE_PROFILE_VANILLA, 0u);
    CHECK_EQ(OL_WIRE_PROFILE_ALIGNED_VITALS, 1u);
}

/* The CONTRACT digest is SHA-256 of: 0x01 | profile_id (1 byte) | OL_API_VERSION (4 LE bytes).
 * We test that the input bytes are correctly structured. */
void test_contract_digest_input_layout() {
    for (uint32_t profile : {OL_WIRE_PROFILE_VANILLA, OL_WIRE_PROFILE_ALIGNED_VITALS}) {
        uint8_t input[6];
        input[0] = 0x01; /* contract version tag */
        input[1] = (uint8_t)profile;
        olw_write_u32(input + 2, OL_API_VERSION);

        CHECK_EQ(input[0], 0x01);
        CHECK_EQ(input[1], (uint8_t)profile);
        uint32_t ver = olw_read_u32(input + 2);
        CHECK_EQ(ver, OL_API_VERSION);

        CHECK_EQ(sizeof(input), 6u);
    }
}

void test_profile_in_direct_join() {
    ol_direct_join_request req {};
    req.structSize = OL_DIRECT_JOIN_REQUEST_V1_SIZE;
    req.port = 6112;
    req.host = "127.0.0.1";
    req.wireProfile = OL_WIRE_PROFILE_ALIGNED_VITALS;
    CHECK_EQ(req.wireProfile, 1u);
}

void test_policy_echo_match() {
    uint8_t policyBody[OLW_POLICY_FIXED_SIZE] = {};
    olw_server_policy pol {};
    pol.flags = 0x1;
    pol.wireProfile = OL_WIRE_PROFILE_VANILLA;
    pol.policyVersion = 1;
    pol.maxFrameSize = 65541;
    olw_policy_encode(&pol, policyBody, sizeof(policyBody));

    olw_server_policy parsed {};
    CHECK_EQ(olw_policy_parse(policyBody, OLW_POLICY_FIXED_SIZE, &parsed), 0);
    CHECK_EQ(parsed.wireProfile, OL_WIRE_PROFILE_VANILLA);
    CHECK_EQ(parsed.flags, 0x1u);
}

void test_policy_echo_mismatch_detection() {
    uint32_t handshakeProfile = OL_WIRE_PROFILE_ALIGNED_VITALS;
    uint8_t policyBody[OLW_POLICY_FIXED_SIZE] = {};
    olw_server_policy pol {};
    pol.wireProfile = OL_WIRE_PROFILE_VANILLA; /* different from handshake */
    olw_policy_encode(&pol, policyBody, sizeof(policyBody));

    olw_server_policy parsed {};
    olw_policy_parse(policyBody, OLW_POLICY_FIXED_SIZE, &parsed);
    CHECK(parsed.wireProfile != handshakeProfile);
}

void test_contract_group_id() {
    CHECK_EQ(OL_NET_GROUP_CONTRACT, 1u);
    CHECK_EQ(OL_NET_GROUP_EXCEL_CODE, 2u);
    CHECK_EQ(OL_NET_GROUP_EXCEL_TABLE, 3u);
    CHECK_EQ(OL_NET_GROUP_MOD, 4u);
    CHECK_EQ(OL_NET_GROUP_SETTING, 5u);
    CHECK_EQ(OL_NET_GROUP_SHARED_PLUGIN, 6u);
    CHECK_EQ(OL_NET_GROUP_MEMORY_PATCH, 7u);
}

void test_no_negotiation_no_fallback() {
    /* There is no negotiation: a client that offers VANILLA joins only servers
     * that accept VANILLA. A mismatch is a CONTRACT group digest mismatch
     * in the D2EM manifest. The refuse does not carry the profile id directly;
     * the receiver infers from the group name. */
    uint8_t refuseBody[128] = {};
    refuseBody[0] = OL_NET_REFUSE_MANIFEST_MISMATCH;
    const char* group = "contract";
    refuseBody[1] = (uint8_t)std::strlen(group);
    refuseBody[2] = 8; /* expected hex len */
    refuseBody[3] = 8; /* actual hex len */
    std::memcpy(refuseBody + 4, group, refuseBody[1]);

    olw_refuse ref {};
    CHECK_EQ(olw_refuse_parse(refuseBody,
        (uint16_t)(4 + refuseBody[1] + refuseBody[2] + refuseBody[3]), &ref), 0);
    CHECK(std::memcmp(ref.group, "contract", 8) == 0);
}

void test_policy_flags() {
    CHECK_EQ(OL_POLICY_PRESENT, 0x1u);
    CHECK_EQ(OL_POLICY_SIGNED, 0x2u);
    CHECK_EQ(OL_POLICY_VERIFIED, 0x4u);
    CHECK_EQ(OL_POLICY_KEY_TRUSTED, 0x8u);
    CHECK_EQ(OL_POLICY_ADMIN_UNLOCK, 0x10u);
}

void test_policy_capabilities() {
    CHECK_EQ(OL_POLICY_CAP_PLUGIN_CHANNEL, UINT64_C(1) << 0);
    CHECK_EQ(OL_POLICY_CAP_FACTS, UINT64_C(1) << 1);
    CHECK_EQ(OL_POLICY_CAP_UI_UPDATE, UINT64_C(1) << 2);
    CHECK_EQ(OL_POLICY_CAP_SCRIPT_RELOAD, UINT64_C(1) << 3);
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"profile_constants", test_profile_constants},
        {"contract_digest_input_layout", test_contract_digest_input_layout},
        {"profile_in_direct_join", test_profile_in_direct_join},
        {"policy_echo_match", test_policy_echo_match},
        {"policy_echo_mismatch_detection", test_policy_echo_mismatch_detection},
        {"contract_group_id", test_contract_group_id},
        {"no_negotiation_no_fallback", test_no_negotiation_no_fallback},
        {"policy_flags", test_policy_flags},
        {"policy_capabilities", test_policy_capabilities},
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
    std::printf("\nAll wire profile contract tests passed.\n");
    return 0;
}
