/* SPDX-License-Identifier: MIT
 * Contract test: D2EM v3 manifest, fragment transport and handshake flows.
 * Build:
 *   g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined \
 *       -I sdk/include -I services/net/src handshake_contract_test.cpp -o handshake_test
 */
#include <openloader/net.h>
#include "olw_wire.h"

#include <algorithm>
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

/* ---- Helper: build a D2EM v3 manifest ----------------------------------- */

struct ManifestBuilder {
    std::vector<uint8_t> data;

    ManifestBuilder() {
        data.resize(D2EM_HDR, 0);
        std::memcpy(data.data(), D2EM_MAGIC, 4);
        olw_write_u16(data.data() + 4, D2EM_VERSION);
    }

    void addTlv(uint16_t tag, const uint8_t* value, uint32_t length) {
        size_t pos = data.size();
        data.resize(pos + D2EM_TLV_HDR + length);
        olw_write_u16(data.data() + pos, tag);
        olw_write_u32(data.data() + pos + 2, length);
        if (length > 0) std::memcpy(data.data() + pos + D2EM_TLV_HDR, value, length);
    }

    void addVersionTlv(uint32_t major, uint32_t minor, uint32_t build) {
        uint8_t val[12];
        olw_write_u32(val, major);
        olw_write_u32(val + 4, minor);
        olw_write_u32(val + 8, build);
        addTlv(D2EM_TAG_VERSION, val, 12);
    }

    void addEnvironmentTlv(const uint8_t hash[32]) {
        addTlv(D2EM_TAG_ENV, hash, 32);
    }

    void addGroupsBegin() { groupsStart_ = data.size(); addTlv(D2EM_TAG_GROUPS, nullptr, 0); }

    void addGroup(uint8_t gid, const char* name, const uint8_t digest[32]) {
        uint8_t nameLen = (uint8_t)std::strlen(name);
        size_t pos = data.size();
        data.resize(pos + 2 + nameLen + 32);
        data[pos] = gid;
        data[pos + 1] = nameLen;
        std::memcpy(data.data() + pos + 2, name, nameLen);
        std::memcpy(data.data() + pos + 2 + nameLen, digest, 32);
    }

    void addGroupsEnd() {
        uint32_t groupsValueLen = (uint32_t)(data.size() - groupsStart_ - D2EM_TLV_HDR);
        olw_write_u32(data.data() + groupsStart_ + 2, groupsValueLen);
    }

    std::vector<uint8_t> finish() {
        uint32_t recLen = (uint32_t)(data.size() - D2EM_HDR);
        olw_write_u32(data.data() + 6, recLen);
        return data;
    }

private:
    size_t groupsStart_ = 0;
};

/* ---- Fragment roundtrip ------------------------------------------------- */

void test_fragment_roundtrip() {
    uint8_t srcData[] = {0x10, 0x20, 0x30, 0x40, 0x50};
    uint8_t buf[64];
    size_t n = olw_fragment_encode(100, 20, srcData, 5, buf, sizeof(buf));
    CHECK_EQ(n, OLW_FRAGMENT_HDR + 5);

    olw_fragment frag {};
    CHECK_EQ(olw_fragment_parse(buf, (uint16_t)n, &frag), 0);
    CHECK_EQ(frag.total, 100u);
    CHECK_EQ(frag.offset, 20u);
    CHECK_EQ(frag.dataLen, 5);
    CHECK(std::memcmp(frag.data, srcData, 5) == 0);
}

void test_fragment_too_large_total() {
    uint8_t buf[16] = {};
    olw_write_u32(buf, D2EM_MAX + 1); /* total > max */
    olw_write_u32(buf + 4, 0);
    olw_fragment frag {};
    CHECK_EQ(olw_fragment_parse(buf, 8, &frag), -2);
}

void test_fragment_offset_overflow() {
    uint8_t buf[32] = {};
    olw_write_u32(buf, 10); /* total = 10 */
    olw_write_u32(buf + 4, 8); /* offset = 8 */
    buf[12] = 0xAA;
    buf[13] = 0xBB;
    buf[14] = 0xCC; /* 3 data bytes: offset(8) + 3 > total(10) */
    olw_fragment frag {};
    CHECK_EQ(olw_fragment_parse(buf, 11, &frag), -3);
}

void test_fragment_offset_wraparound() {
    /* offset 0xFFFFFFF0 + dataLen 32 wraps to 16 in 32 bits; must be rejected. */
    std::vector<uint8_t> buf(OLW_FRAGMENT_HDR + 32, 0x5A);
    olw_write_u32(buf.data(), 256);
    olw_write_u32(buf.data() + 4, 0xFFFFFFF0u);
    olw_fragment frag {};
    CHECK_EQ(olw_fragment_parse(buf.data(), (uint16_t)buf.size(), &frag), -3);
    /* offset == total with data is out of range; offset == total - dataLen is fine. */
    olw_write_u32(buf.data() + 4, 256);
    CHECK_EQ(olw_fragment_parse(buf.data(), (uint16_t)buf.size(), &frag), -3);
    olw_write_u32(buf.data() + 4, 224);
    CHECK_EQ(olw_fragment_parse(buf.data(), (uint16_t)buf.size(), &frag), 0);
}

void test_fragment_data_over_max() {
    std::vector<uint8_t> buf(OLW_FRAGMENT_HDR + OLW_FRAGMENT_DATA_MAX + 1, 0);
    olw_write_u32(buf.data(), 4096);
    olw_write_u32(buf.data() + 4, 0);
    olw_fragment frag {};
    CHECK_EQ(olw_fragment_parse(buf.data(), (uint16_t)buf.size(), &frag), -4);
}

void test_fragment_constants() {
    CHECK_EQ(OL_NET_FRAGMENT_HEADER_SIZE, 8u);
    CHECK_EQ(OL_NET_FRAGMENT_DATA_MAX, 216u);
    CHECK_EQ(OL_NET_MANIFEST_MAX, 65536u);
}

/* ---- Fragment reassembly simulation ------------------------------------- */

void test_fragment_reassembly() {
    ManifestBuilder mb;
    mb.addVersionTlv(1, 0, 100);
    uint8_t envHash[32] = {};
    envHash[0] = 0x42;
    mb.addEnvironmentTlv(envHash);
    auto manifest = mb.finish();

    uint32_t total = (uint32_t)manifest.size();
    CHECK(total <= OL_NET_MANIFEST_MAX);

    std::vector<std::vector<uint8_t>> fragments;
    uint32_t offset = 0;
    while (offset < total) {
        uint16_t chunkLen = (uint16_t)std::min((uint32_t)OL_NET_FRAGMENT_DATA_MAX, total - offset);
        std::vector<uint8_t> fBuf(OLW_FRAGMENT_HDR + chunkLen);
        olw_fragment_encode(total, offset, manifest.data() + offset, chunkLen, fBuf.data(), fBuf.size());
        fragments.push_back(std::move(fBuf));
        offset += chunkLen;
    }

    std::vector<uint8_t> reassembled(total, 0);
    for (auto& fBuf : fragments) {
        olw_fragment frag {};
        CHECK_EQ(olw_fragment_parse(fBuf.data(), (uint16_t)fBuf.size(), &frag), 0);
        CHECK_EQ(frag.total, total);
        std::memcpy(reassembled.data() + frag.offset, frag.data, frag.dataLen);
    }

    CHECK(reassembled == manifest);
}

/* ---- D2EM parse --------------------------------------------------------- */

void test_d2em_parse_valid() {
    ManifestBuilder mb;
    mb.addVersionTlv(2, 1, 500);
    uint8_t hash[32] = {};
    hash[31] = 0xFF;
    mb.addEnvironmentTlv(hash);
    auto m = mb.finish();

    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_OK);

    d2em_tlv tlvs[8];
    int count = d2em_iter_tlvs(m.data(), m.size(), tlvs, 8);
    CHECK_EQ(count, 2);
    CHECK_EQ(tlvs[0].tag, D2EM_TAG_VERSION);
    CHECK_EQ(tlvs[0].length, 12u);
    CHECK_EQ(olw_read_u32(tlvs[0].value), 2u);
    CHECK_EQ(olw_read_u32(tlvs[0].value + 4), 1u);
    CHECK_EQ(olw_read_u32(tlvs[0].value + 8), 500u);
    CHECK_EQ(tlvs[1].tag, D2EM_TAG_ENV);
    CHECK_EQ(tlvs[1].length, 32u);
    CHECK_EQ(tlvs[1].value[31], 0xFFu);
}

void test_d2em_bad_magic() {
    uint8_t data[16] = {};
    std::memcpy(data, "D2EX", 4);
    olw_write_u16(data + 4, D2EM_VERSION);
    olw_write_u32(data + 6, 0);
    CHECK_EQ(d2em_validate_header(data, 10), D2EM_PARSE_BAD_MAGIC);
}

void test_d2em_bad_version() {
    uint8_t data[16] = {};
    std::memcpy(data, D2EM_MAGIC, 4);
    olw_write_u16(data + 4, 99);
    olw_write_u32(data + 6, 0);
    CHECK_EQ(d2em_validate_header(data, 10), D2EM_PARSE_BAD_VERSION);
}

void test_d2em_too_short() {
    uint8_t data[8] = {};
    CHECK_EQ(d2em_validate_header(data, 8), D2EM_PARSE_SHORT);
}

void test_d2em_groups() {
    ManifestBuilder mb;
    uint8_t digest1[32] = {}; digest1[0] = 0x11;
    uint8_t digest2[32] = {}; digest2[0] = 0x22;
    mb.addGroupsBegin();
    mb.addGroup(D2EM_GROUP_CONTRACT, "contract", digest1);
    mb.addGroup(D2EM_GROUP_EXCEL_CODE, "excel_code", digest2);
    mb.addGroupsEnd();
    auto m = mb.finish();

    d2em_tlv tlvs[4];
    int count = d2em_iter_tlvs(m.data(), m.size(), tlvs, 4);
    CHECK_EQ(count, 1);
    CHECK_EQ(tlvs[0].tag, D2EM_TAG_GROUPS);

    d2em_group groups[4];
    int gcount = d2em_iter_groups(tlvs[0].value, tlvs[0].length, groups, 4);
    CHECK_EQ(gcount, 2);

    CHECK_EQ(groups[0].groupId, D2EM_GROUP_CONTRACT);
    CHECK_EQ(groups[0].nameLen, 8);
    CHECK(std::memcmp(groups[0].name, "contract", 8) == 0);
    CHECK_EQ(groups[0].digest[0], 0x11u);

    CHECK_EQ(groups[1].groupId, D2EM_GROUP_EXCEL_CODE);
    CHECK_EQ(groups[1].nameLen, 10);
    CHECK(std::memcmp(groups[1].name, "excel_code", 10) == 0);
    CHECK_EQ(groups[1].digest[0], 0x22u);
}

void test_d2em_reclen_wraparound() {
    /* recLen 0xFFFFFFF8: D2EM_HDR + recLen wraps to 2 in 32 bits. The buffer is
     * exactly the header on the heap so ASan catches any read past it. */
    std::vector<uint8_t> m(D2EM_HDR);
    std::memcpy(m.data(), D2EM_MAGIC, 4);
    olw_write_u16(m.data() + 4, D2EM_VERSION);
    olw_write_u32(m.data() + 6, 0xFFFFFFF8u);
    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_BAD_RECORDS);
    d2em_tlv tlvs[4];
    CHECK_EQ(d2em_iter_tlvs(m.data(), m.size(), tlvs, 4), -1);

    /* Same with a TLV header present after the fixed header. */
    std::vector<uint8_t> m2(D2EM_HDR + D2EM_TLV_HDR, 0);
    std::memcpy(m2.data(), D2EM_MAGIC, 4);
    olw_write_u16(m2.data() + 4, D2EM_VERSION);
    olw_write_u32(m2.data() + 6, 0xFFFFFFF8u);
    olw_write_u16(m2.data() + D2EM_HDR, D2EM_TAG_VERSION);
    olw_write_u32(m2.data() + D2EM_HDR + 2, 0xFFFFFFF0u);
    CHECK_EQ(d2em_iter_tlvs(m2.data(), m2.size(), tlvs, 4), -1);
}

void test_d2em_reclen_must_match_size() {
    ManifestBuilder mb;
    mb.addVersionTlv(1, 2, 3);
    std::vector<uint8_t> m = mb.finish();
    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_OK);
    /* Trailing byte after the records. */
    m.push_back(0);
    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_BAD_RECORDS);
    CHECK_EQ(d2em_iter_tlvs(m.data(), m.size(), nullptr, 0), -1);
    /* Truncated records. */
    m.pop_back();
    m.pop_back();
    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_BAD_RECORDS);
}

void test_d2em_tlv_len_wraparound() {
    /* A TLV whose length would wrap a 32-bit pointer/offset sum. */
    std::vector<uint8_t> m(D2EM_HDR + D2EM_TLV_HDR + 4, 0);
    std::memcpy(m.data(), D2EM_MAGIC, 4);
    olw_write_u16(m.data() + 4, D2EM_VERSION);
    olw_write_u32(m.data() + 6, D2EM_TLV_HDR + 4);
    olw_write_u16(m.data() + D2EM_HDR, D2EM_TAG_MOD);
    olw_write_u32(m.data() + D2EM_HDR + 2, 0xFFFFFFFCu);
    CHECK_EQ(d2em_iter_tlvs(m.data(), m.size(), nullptr, 0), -1);
}

void test_d2em_duplicate_tag_rejected() {
    ManifestBuilder mb;
    mb.addVersionTlv(1, 2, 3);
    mb.addVersionTlv(1, 2, 4);
    mb.finish();
    d2em_tlv tlvs[4];
    CHECK_EQ(d2em_iter_tlvs(mb.data.data(), mb.data.size(), tlvs, 4), -1);
}

void test_d2em_partial_tlv_header_rejected() {
    ManifestBuilder mb;
    mb.addVersionTlv(1, 2, 3);
    mb.data.push_back(0x10);
    mb.data.push_back(0x00); /* 2 stray bytes: less than a TLV header */
    mb.finish();
    CHECK_EQ(d2em_validate_header(mb.data.data(), mb.data.size()), D2EM_PARSE_OK);
    CHECK_EQ(d2em_iter_tlvs(mb.data.data(), mb.data.size(), nullptr, 0), -1);
}

void test_d2em_groups_truncated() {
    uint8_t value[2 + 3 + 31] = {};
    value[0] = 1;
    value[1] = 3; /* name + 32-byte digest does not fit (31 left) */
    d2em_group g[2];
    CHECK_EQ(d2em_iter_groups(value, sizeof(value), g, 2), -1);
    value[1] = 255; /* nameLen far past the end */
    CHECK_EQ(d2em_iter_groups(value, sizeof(value), g, 2), -1);
}

void test_d2em_too_large() {
    std::vector<uint8_t> m(D2EM_MAX + 1, 0);
    std::memcpy(m.data(), D2EM_MAGIC, 4);
    olw_write_u16(m.data() + 4, D2EM_VERSION);
    olw_write_u32(m.data() + 6, (uint32_t)(m.size() - D2EM_HDR));
    CHECK_EQ(d2em_validate_header(m.data(), m.size()), D2EM_PARSE_TOO_LARGE);
}

void test_d2em_tag_uniqueness() {
    CHECK(D2EM_TAG_VERSION != D2EM_TAG_MOD);
    CHECK(D2EM_TAG_VERSION != D2EM_TAG_CAPS);
    CHECK(D2EM_TAG_VERSION != D2EM_TAG_ENV);
    CHECK(D2EM_TAG_VERSION != D2EM_TAG_GROUPS);
    CHECK(D2EM_TAG_MOD != D2EM_TAG_CAPS);
    CHECK(D2EM_TAG_MOD != D2EM_TAG_ENV);
    CHECK(D2EM_TAG_MOD != D2EM_TAG_GROUPS);
    CHECK(D2EM_TAG_ENV != D2EM_TAG_GROUPS);
}

void test_d2em_group_id_uniqueness() {
    uint8_t ids[] = {
        D2EM_GROUP_CONTRACT, D2EM_GROUP_EXCEL_CODE, D2EM_GROUP_EXCEL_TABLE,
        D2EM_GROUP_MOD, D2EM_GROUP_SETTING, D2EM_GROUP_SHARED_PLUGIN,
        D2EM_GROUP_MEMORY_PATCH
    };
    for (size_t i = 0; i < sizeof(ids); ++i)
        for (size_t j = i + 1; j < sizeof(ids); ++j)
            CHECK(ids[i] != ids[j]);
}

/* ---- Refuse body -------------------------------------------------------- */

void test_refuse_parse() {
    uint8_t body[128] = {};
    body[0] = OL_NET_REFUSE_MANIFEST_MISMATCH;
    body[1] = 8; /* groupLength */
    body[2] = 4; /* expectedLength */
    body[3] = 4; /* actualLength */
    std::memcpy(body + 4, "contract", 8);
    std::memcpy(body + 12, "abcd", 4);
    std::memcpy(body + 16, "1234", 4);

    olw_refuse ref {};
    CHECK_EQ(olw_refuse_parse(body, 20, &ref), 0);
    CHECK_EQ(ref.code, 0x12u);
    CHECK_EQ(ref.groupLen, 8);
    CHECK_EQ(ref.expectedLen, 4);
    CHECK_EQ(ref.actualLen, 4);
    CHECK(std::memcmp(ref.group, "contract", 8) == 0);
    CHECK(std::memcmp(ref.expected, "abcd", 4) == 0);
    CHECK(std::memcmp(ref.actual, "1234", 4) == 0);
}

void test_refuse_too_short() {
    uint8_t body[4] = {0x12, 10, 10, 10};
    olw_refuse ref {};
    CHECK_EQ(olw_refuse_parse(body, 4, &ref), -1);
}

/* ---- Accept (type 8) ---------------------------------------------------- */

void test_accept_empty_body() {
    uint8_t buf[32] = {};
    size_t n = olw_envelope_encode(OL_NET_TYPE_ACCEPT, nullptr, 0, buf, sizeof(buf));
    olw_envelope env {};
    CHECK_EQ(olw_envelope_parse(buf, n, &env), OLW_PARSE_OK);
    CHECK_EQ(env.type, OL_NET_TYPE_ACCEPT);
    CHECK_EQ(env.bodyLen, 0);
}

/* ---- Handshake sequence semantics --------------------------------------- */

void test_handshake_outcome_constants() {
    CHECK_EQ(OL_HANDSHAKE_NONE, 0u);
    CHECK_EQ(OL_HANDSHAKE_ACCEPTED, 1u);
    CHECK_EQ(OL_HANDSHAKE_REFUSED, 2u);
    CHECK_EQ(OL_HANDSHAKE_FAILED, 3u);
}

void test_join_state_enum() {
    CHECK_EQ(OL_JOIN_IDLE, 0u);
    CHECK_EQ(OL_JOIN_CONNECTING, 1u);
    CHECK_EQ(OL_JOIN_HANDSHAKE, 2u);
    CHECK_EQ(OL_JOIN_ACCEPTED, 3u);
    CHECK_EQ(OL_JOIN_ENTERING, 4u);
    CHECK_EQ(OL_JOIN_IN_GAME, 5u);
    CHECK_EQ(OL_JOIN_LEAVING, 6u);
    CHECK_EQ(OL_JOIN_CLOSED, 7u);
    CHECK_EQ(OL_JOIN_REFUSED, 8u);
    CHECK_EQ(OL_JOIN_FAILED, 9u);
}

} // namespace

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;

    struct { const char* name; void (*fn)(); } tests[] = {
        {"fragment_roundtrip", test_fragment_roundtrip},
        {"fragment_too_large_total", test_fragment_too_large_total},
        {"fragment_offset_overflow", test_fragment_offset_overflow},
        {"fragment_offset_wraparound", test_fragment_offset_wraparound},
        {"fragment_data_over_max", test_fragment_data_over_max},
        {"fragment_constants", test_fragment_constants},
        {"fragment_reassembly", test_fragment_reassembly},
        {"d2em_parse_valid", test_d2em_parse_valid},
        {"d2em_bad_magic", test_d2em_bad_magic},
        {"d2em_bad_version", test_d2em_bad_version},
        {"d2em_too_short", test_d2em_too_short},
        {"d2em_groups", test_d2em_groups},
        {"d2em_tag_uniqueness", test_d2em_tag_uniqueness},
        {"d2em_reclen_wraparound", test_d2em_reclen_wraparound},
        {"d2em_reclen_must_match_size", test_d2em_reclen_must_match_size},
        {"d2em_tlv_len_wraparound", test_d2em_tlv_len_wraparound},
        {"d2em_duplicate_tag_rejected", test_d2em_duplicate_tag_rejected},
        {"d2em_partial_tlv_header_rejected", test_d2em_partial_tlv_header_rejected},
        {"d2em_groups_truncated", test_d2em_groups_truncated},
        {"d2em_too_large", test_d2em_too_large},
        {"d2em_group_id_uniqueness", test_d2em_group_id_uniqueness},
        {"refuse_parse", test_refuse_parse},
        {"refuse_too_short", test_refuse_too_short},
        {"accept_empty_body", test_accept_empty_body},
        {"handshake_outcome_constants", test_handshake_outcome_constants},
        {"join_state_enum", test_join_state_enum},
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
    std::printf("\nAll handshake contract tests passed.\n");
    return 0;
}
