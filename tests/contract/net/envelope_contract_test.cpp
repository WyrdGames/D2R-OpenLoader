/* SPDX-License-Identifier: MIT
 * Contract test: 0xd0 envelope byte layout and validation rules.
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include -I services/net/src envelope_contract_test.cpp -o envelope_test
 */
#include <openloader/net.h>
#include "olw_wire.h"

#include <cstdio>
#include <cstdlib>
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

void test_header_constants() {
    CHECK_EQ(OL_NET_ENVELOPE_MESSAGE_ID, 0xd0u);
    CHECK_EQ(OL_NET_ENVELOPE_VERSION, 1u);
    CHECK_EQ(OL_NET_ENVELOPE_HEADER_SIZE, 21u);
    CHECK_EQ(OL_NET_ENVELOPE_BODY_MAX, 65517u);
    CHECK(std::strcmp(OL_NET_ENVELOPE_MAGIC, "D2RL") == 0);
}

void test_encode_decode_roundtrip() {
    uint8_t body[] = {0x01, 0x02, 0x03, 0x04};
    uint8_t buf[64] = {};
    size_t n = olw_envelope_encode(7, body, 4, buf, sizeof(buf));
    CHECK_EQ(n, 25u);

    CHECK_EQ(buf[0], 0xd0);
    CHECK_EQ(olw_read_u16(buf + 1), 23u); /* outerLength = 19 + 4 */
    CHECK(std::memcmp(buf + 3, "D2RL", 4) == 0);
    CHECK_EQ(buf[7], 1); /* version */
    CHECK_EQ(buf[8], 7); /* type */
    for (int i = 0; i < 10; ++i) CHECK_EQ(buf[9 + i], 0);
    CHECK_EQ(olw_read_u16(buf + 19), 4u); /* bodyLength */
    CHECK(std::memcmp(buf + 21, body, 4) == 0);

    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, n, &env), OLW_PARSE_OK);
    CHECK_EQ(env.type, 7);
    CHECK_EQ(env.bodyLen, 4);
    CHECK(std::memcmp(env.body, body, 4) == 0);
}

void test_empty_body() {
    uint8_t buf[32] = {};
    size_t n = olw_envelope_encode(8, nullptr, 0, buf, sizeof(buf));
    CHECK_EQ(n, 21u);
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, n, &env), OLW_PARSE_OK);
    CHECK_EQ(env.type, 8);
    CHECK_EQ(env.bodyLen, 0);
}

void test_parse_too_short() {
    uint8_t buf[20] = {};
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, 20, &env), OLW_PARSE_SHORT);
}

void test_parse_bad_msg_id() {
    uint8_t buf[32] = {};
    olw_envelope_encode(7, nullptr, 0, buf, sizeof(buf));
    buf[0] = 0xd1;
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, 21, &env), OLW_PARSE_BAD_ID);
}

void test_parse_bad_magic() {
    uint8_t buf[32] = {};
    olw_envelope_encode(7, nullptr, 0, buf, sizeof(buf));
    buf[3] = 'X';
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, 21, &env), OLW_PARSE_BAD_MAGIC);
}

void test_parse_bad_version() {
    uint8_t buf[32] = {};
    olw_envelope_encode(7, nullptr, 0, buf, sizeof(buf));
    buf[7] = 2;
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, 21, &env), OLW_PARSE_BAD_VERSION);
}

void test_parse_nonzero_reserved() {
    uint8_t buf[32] = {};
    olw_envelope_encode(7, nullptr, 0, buf, sizeof(buf));
    buf[14] = 1; /* reserved byte */
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, 21, &env), OLW_PARSE_BAD_RESERVED);
}

void test_parse_length_mismatch() {
    uint8_t buf[32] = {};
    olw_envelope_encode(7, nullptr, 0, buf, sizeof(buf));
    olw_write_u16(buf + 19, 5); /* bodyLength says 5 but outerLength says 19 */
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, 26, &env), OLW_PARSE_LENGTH_MISMATCH);
}

void test_type_constants() {
    CHECK_EQ(OL_NET_TYPE_PLUGIN_FIRST, 1u);
    CHECK_EQ(OL_NET_TYPE_PLUGIN_LAST, 5u);
    CHECK_EQ(OL_NET_TYPE_MANIFEST, 7u);
    CHECK_EQ(OL_NET_TYPE_ACCEPT, 8u);
    CHECK_EQ(OL_NET_TYPE_REFUSE, 9u);
    CHECK_EQ(OL_NET_TYPE_SAVE_ENV_NOTICE, 10u);
    CHECK_EQ(OL_NET_TYPE_SERVER_POLICY, 16u);
    CHECK_EQ(OL_NET_TYPE_FACTS, 17u);
    CHECK_EQ(OL_NET_TYPE_UI_UPDATE, 18u);
}

void test_plugin_channel_limits() {
    CHECK_EQ(OL_NET_PLUGIN_FRAME_ABI4_MAX, 224u);
    CHECK_EQ(OL_NET_CHANNEL_PAYLOAD_MAX, 4096u);
}

void test_all_envelope_types() {
    for (uint8_t t = 0; t <= 20; ++t) {
        uint8_t buf[32] = {};
        olw_envelope_encode(t, nullptr, 0, buf, sizeof(buf));
        olw_envelope env {};
        CHECK_EQ(olw_envelope_parse(buf, 21, &env), OLW_PARSE_OK);
        CHECK_EQ(env.type, t);
    }
}

void test_max_body() {
    std::vector<uint8_t> body(OL_NET_ENVELOPE_BODY_MAX, 0xAA);
    std::vector<uint8_t> buf(OLW_ENVELOPE_HDR + OL_NET_ENVELOPE_BODY_MAX);
    size_t n = olw_envelope_encode(7, body.data(), (uint16_t)body.size(), buf.data(), buf.size());
    CHECK_EQ(n, OLW_ENVELOPE_HDR + OL_NET_ENVELOPE_BODY_MAX);
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf.data(), n, &env), OLW_PARSE_OK);
    CHECK_EQ(env.bodyLen, OL_NET_ENVELOPE_BODY_MAX);
}

void test_parse_body_over_max() {
    /* bodyLen 65518..65535 is over BODY_MAX and must be rejected. */
    std::vector<uint8_t> buf(OLW_ENVELOPE_HDR + 65535u, 0);
    olw_envelope_encode(7, nullptr, 0, buf.data(), buf.size());
    olw_write_u16(buf.data() + 19, 65535u);
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf.data(), buf.size(), &env), OLW_PARSE_LENGTH_MISMATCH);
    olw_write_u16(buf.data() + 19, (uint16_t)(OL_NET_ENVELOPE_BODY_MAX + 1u));
    CHECK_EQ(olw_envelope_parse(buf.data(), OLW_ENVELOPE_HDR + OL_NET_ENVELOPE_BODY_MAX + 1u, &env),
             OLW_PARSE_LENGTH_MISMATCH);
    /* The encoder refuses it too. */
    CHECK_EQ(olw_envelope_encode(7, buf.data(), 65535u, buf.data(), buf.size()), 0u);
}

void test_parse_trailing_bytes() {
    uint8_t body[] = {0x01, 0x02};
    uint8_t buf[64] = {};
    size_t n = olw_envelope_encode(9, body, 2, buf, sizeof(buf));
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, n, &env), OLW_PARSE_OK);
    CHECK_EQ(olw_envelope_parse(buf, n + 1, &env), OLW_PARSE_LENGTH_MISMATCH);
    CHECK_EQ(olw_envelope_parse(buf, n + 10, &env), OLW_PARSE_LENGTH_MISMATCH);
    CHECK_EQ(olw_envelope_parse(buf, n - 1, &env), OLW_PARSE_SHORT);
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"header_constants", test_header_constants},
        {"encode_decode_roundtrip", test_encode_decode_roundtrip},
        {"empty_body", test_empty_body},
        {"parse_too_short", test_parse_too_short},
        {"parse_bad_msg_id", test_parse_bad_msg_id},
        {"parse_bad_magic", test_parse_bad_magic},
        {"parse_bad_version", test_parse_bad_version},
        {"parse_nonzero_reserved", test_parse_nonzero_reserved},
        {"parse_length_mismatch", test_parse_length_mismatch},
        {"type_constants", test_type_constants},
        {"plugin_channel_limits", test_plugin_channel_limits},
        {"all_envelope_types", test_all_envelope_types},
        {"max_body", test_max_body},
        {"parse_body_over_max", test_parse_body_over_max},
        {"parse_trailing_bytes", test_parse_trailing_bytes},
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
    std::printf("\nAll envelope contract tests passed.\n");
    return 0;
}
