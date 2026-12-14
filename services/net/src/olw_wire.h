/* SPDX-License-Identifier: LGPL-3.0-or-later
 * Portable 0xd0 envelope, D2EM manifest, facts-frame and ServerPolicy codec.
 * No platform dependencies: stdint.h, stddef.h, string.h only. */
#ifndef OPENLOADER_OLW_WIRE_H
#define OPENLOADER_OLW_WIRE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Little-endian helpers ---------------------------------------------- */

static inline uint16_t olw_read_u16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t olw_read_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline int32_t olw_read_i32(const uint8_t* p) {
    uint32_t u = olw_read_u32(p);
    int32_t v;
    memcpy(&v, &u, 4);
    return v;
}
static inline uint64_t olw_read_u64(const uint8_t* p) {
    return (uint64_t)olw_read_u32(p) | ((uint64_t)olw_read_u32(p + 4) << 32);
}
static inline void olw_write_u16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
}
static inline void olw_write_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static inline void olw_write_i32(uint8_t* p, int32_t v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    olw_write_u32(p, u);
}
static inline void olw_write_u64(uint8_t* p, uint64_t v) {
    olw_write_u32(p, (uint32_t)v);
    olw_write_u32(p + 4, (uint32_t)(v >> 32));
}

/* ---- 0xd0 envelope ------------------------------------------------------ */

#define OLW_ENVELOPE_MSG_ID    0xd0u
#define OLW_ENVELOPE_MAGIC     "D2RL"
#define OLW_ENVELOPE_VERSION   1u
#define OLW_ENVELOPE_HDR       21u
#define OLW_ENVELOPE_BODY_MAX  65517u

typedef struct olw_envelope {
    uint8_t  type;
    uint16_t bodyLen;
    const uint8_t* body;
} olw_envelope;

typedef enum olw_parse_result {
    OLW_PARSE_OK = 0,
    OLW_PARSE_SHORT = -1,
    OLW_PARSE_BAD_ID = -2,
    OLW_PARSE_BAD_MAGIC = -3,
    OLW_PARSE_BAD_VERSION = -4,
    OLW_PARSE_BAD_RESERVED = -5,
    OLW_PARSE_LENGTH_MISMATCH = -6
} olw_parse_result;

static inline olw_parse_result olw_envelope_parse(const uint8_t* data, size_t size, olw_envelope* out) {
    if (data == NULL || out == NULL) return OLW_PARSE_SHORT;
    if (size < OLW_ENVELOPE_HDR) return OLW_PARSE_SHORT;
    if (data[0] != OLW_ENVELOPE_MSG_ID) return OLW_PARSE_BAD_ID;
    if (memcmp(data + 3, OLW_ENVELOPE_MAGIC, 4) != 0) return OLW_PARSE_BAD_MAGIC;
    if (data[7] != OLW_ENVELOPE_VERSION) return OLW_PARSE_BAD_VERSION;
    for (int i = 0; i < 10; ++i) {
        if (data[9 + i] != 0) return OLW_PARSE_BAD_RESERVED;
    }
    uint16_t bodyLen = olw_read_u16(data + 19);
    if (bodyLen > OLW_ENVELOPE_BODY_MAX) return OLW_PARSE_LENGTH_MISMATCH;
    size_t avail = size - OLW_ENVELOPE_HDR;
    if ((size_t)bodyLen > avail) return OLW_PARSE_SHORT;
    /* Exactly one envelope per buffer: trailing bytes after the body are rejected. */
    if ((size_t)bodyLen != avail) return OLW_PARSE_LENGTH_MISMATCH;
    /* outerLength is a game-protocol compat field; for bodies > 65516 it wraps.
     * Validate the relationship only when bodyLen fits without overflow. */
    uint16_t outerLen = olw_read_u16(data + 1);
    if (bodyLen <= 65516u && (uint16_t)(bodyLen + 19u) != outerLen) return OLW_PARSE_LENGTH_MISMATCH;
    out->type = data[8];
    out->bodyLen = bodyLen;
    out->body = data + OLW_ENVELOPE_HDR;
    return OLW_PARSE_OK;
}

static inline size_t olw_envelope_encode(uint8_t type, const uint8_t* body, uint16_t bodyLen, uint8_t* out, size_t capacity) {
    size_t total = OLW_ENVELOPE_HDR + (size_t)bodyLen;
    if (bodyLen > OLW_ENVELOPE_BODY_MAX) return 0;
    if (out == NULL || capacity < total) return 0;
    if (bodyLen > 0 && body == NULL) return 0;
    out[0] = OLW_ENVELOPE_MSG_ID;
    olw_write_u16(out + 1, (uint16_t)(19 + bodyLen));
    memcpy(out + 3, OLW_ENVELOPE_MAGIC, 4);
    out[7] = OLW_ENVELOPE_VERSION;
    out[8] = type;
    memset(out + 9, 0, 10);
    olw_write_u16(out + 19, bodyLen);
    if (bodyLen > 0 && body != NULL) memcpy(out + OLW_ENVELOPE_HDR, body, bodyLen);
    return total;
}

/* ---- D2EM v3 manifest --------------------------------------------------- */

#define D2EM_MAGIC         "D2EM"
#define D2EM_VERSION       3u
#define D2EM_HDR           10u
#define D2EM_TLV_HDR       6u
#define D2EM_MAX           65536u

#define D2EM_TAG_VERSION   0x0010u
#define D2EM_TAG_MOD       0x0011u
#define D2EM_TAG_CAPS      0x0020u
#define D2EM_TAG_ENV       0x8002u
#define D2EM_TAG_GROUPS    0x8003u

#define D2EM_GROUP_CONTRACT      1u
#define D2EM_GROUP_EXCEL_CODE    2u
#define D2EM_GROUP_EXCEL_TABLE   3u
#define D2EM_GROUP_MOD           4u
#define D2EM_GROUP_SETTING       5u
#define D2EM_GROUP_SHARED_PLUGIN 6u
#define D2EM_GROUP_MEMORY_PATCH  7u

typedef struct d2em_tlv {
    uint16_t tag;
    uint32_t length;
    const uint8_t* value;
} d2em_tlv;

typedef struct d2em_group {
    uint8_t groupId;
    uint8_t nameLen;
    const uint8_t* name;
    const uint8_t* digest; /* 32 bytes */
} d2em_group;

typedef enum d2em_parse_result {
    D2EM_PARSE_OK = 0,
    D2EM_PARSE_SHORT = -1,
    D2EM_PARSE_BAD_MAGIC = -2,
    D2EM_PARSE_BAD_VERSION = -3,
    D2EM_PARSE_BAD_RECORDS = -4,
    D2EM_PARSE_TOO_LARGE = -5,
    D2EM_PARSE_DUPLICATE_TAG = -6
} d2em_parse_result;

/* Validates the fixed header. The records length must cover exactly the rest
 * of the buffer (no short records, no trailing bytes). All arithmetic is done
 * in size_t / uint64_t so a hostile recLen near UINT32_MAX cannot wrap. */
static inline d2em_parse_result d2em_validate_header(const uint8_t* data, size_t size) {
    if (data == NULL || size < D2EM_HDR) return D2EM_PARSE_SHORT;
    if (size > D2EM_MAX) return D2EM_PARSE_TOO_LARGE;
    if (memcmp(data, D2EM_MAGIC, 4) != 0) return D2EM_PARSE_BAD_MAGIC;
    if (olw_read_u16(data + 4) != D2EM_VERSION) return D2EM_PARSE_BAD_VERSION;
    uint64_t recLen = olw_read_u32(data + 6);
    uint64_t avail = (uint64_t)(size - D2EM_HDR);
    if (recLen != avail) return D2EM_PARSE_BAD_RECORDS;
    return D2EM_PARSE_OK;
}

/* Iterate TLV records. Returns the number of TLVs parsed, or -1 on error
 * (bad header, truncated or trailing record bytes, duplicate tag). Each tag
 * may appear at most once. Offsets are used instead of pointer arithmetic so
 * nothing is ever formed past the end of the buffer. */
static inline int d2em_iter_tlvs(const uint8_t* data, size_t size, d2em_tlv* out, int capacity) {
    if (d2em_validate_header(data, size) != D2EM_PARSE_OK) return -1;
    uint8_t seen[65536u / 8u];
    memset(seen, 0, sizeof(seen));
    size_t pos = D2EM_HDR;
    int count = 0;
    while (pos < size) {
        if (size - pos < D2EM_TLV_HDR) return -1;
        uint16_t tag = olw_read_u16(data + pos);
        uint32_t len = olw_read_u32(data + pos + 2);
        size_t valuePos = pos + D2EM_TLV_HDR;
        if ((uint64_t)len > (uint64_t)(size - valuePos)) return -1;
        uint8_t bit = (uint8_t)(1u << (tag & 7u));
        if (seen[tag >> 3] & bit) return -1;
        seen[tag >> 3] |= bit;
        if (out != NULL && count < capacity) {
            out[count].tag = tag;
            out[count].length = len;
            out[count].value = data + valuePos;
        }
        ++count;
        pos = valuePos + (size_t)len;
    }
    return count;
}

/* Parse group records from a GROUPS TLV value. */
static inline int d2em_iter_groups(const uint8_t* value, uint32_t length, d2em_group* out, int capacity) {
    if (value == NULL && length != 0) return -1;
    size_t pos = 0;
    size_t end = (size_t)length;
    int count = 0;
    while (pos < end) {
        if (end - pos < 2) return -1;
        uint8_t gid = value[pos];
        uint8_t nameLen = value[pos + 1];
        if (end - pos - 2 < (size_t)nameLen + 32u) return -1;
        if (out != NULL && count < capacity) {
            out[count].groupId = gid;
            out[count].nameLen = nameLen;
            out[count].name = value + pos + 2;
            out[count].digest = value + pos + 2 + nameLen;
        }
        ++count;
        pos += 2u + (size_t)nameLen + 32u;
    }
    return count;
}

/* ---- Manifest fragment (type 7) ----------------------------------------- */

#define OLW_FRAGMENT_HDR       8u
#define OLW_FRAGMENT_DATA_MAX  216u

typedef struct olw_fragment {
    uint32_t total;
    uint32_t offset;
    const uint8_t* data;
    uint16_t dataLen;
} olw_fragment;

/* Returns 0, -1 short, -2 total over D2EM_MAX, -3 range outside total,
 * -4 data longer than OLW_FRAGMENT_DATA_MAX. The range check is written so
 * a hostile offset near UINT32_MAX cannot wrap. */
static inline int olw_fragment_parse(const uint8_t* body, uint16_t bodyLen, olw_fragment* out) {
    if (body == NULL || out == NULL || bodyLen < OLW_FRAGMENT_HDR) return -1;
    out->total = olw_read_u32(body);
    out->offset = olw_read_u32(body + 4);
    out->dataLen = bodyLen - OLW_FRAGMENT_HDR;
    out->data = body + OLW_FRAGMENT_HDR;
    if (out->total > D2EM_MAX) return -2;
    if (out->offset > out->total || (uint32_t)out->dataLen > out->total - out->offset) return -3;
    if (out->dataLen > OLW_FRAGMENT_DATA_MAX) return -4;
    return 0;
}

static inline size_t olw_fragment_encode(uint32_t total, uint32_t offset, const uint8_t* data, uint16_t dataLen,
                                           uint8_t* out, size_t capacity) {
    size_t need = OLW_FRAGMENT_HDR + dataLen;
    if (capacity < need) return 0;
    olw_write_u32(out, total);
    olw_write_u32(out + 4, offset);
    if (dataLen > 0) memcpy(out + OLW_FRAGMENT_HDR, data, dataLen);
    return need;
}

/* ---- Refuse (type 9) body ----------------------------------------------- */

#define OLW_REFUSE_MANIFEST_MISMATCH 0x12u

typedef struct olw_refuse {
    uint8_t code;
    uint8_t groupLen;
    uint8_t expectedLen;
    uint8_t actualLen;
    const uint8_t* group;
    const uint8_t* expected;
    const uint8_t* actual;
} olw_refuse;

static inline int olw_refuse_parse(const uint8_t* body, uint16_t bodyLen, olw_refuse* out) {
    if (bodyLen < 4) return -1;
    out->code = body[0];
    out->groupLen = body[1];
    out->expectedLen = body[2];
    out->actualLen = body[3];
    size_t need = 4 + out->groupLen + out->expectedLen + out->actualLen;
    if (bodyLen < need) return -1;
    out->group = body + 4;
    out->expected = body + 4 + out->groupLen;
    out->actual = body + 4 + out->groupLen + out->expectedLen;
    return 0;
}

/* Returns the body size, or 0 when it does not fit or a non-empty string is NULL. */
static inline size_t olw_refuse_encode(const olw_refuse* in, uint8_t* out, size_t capacity) {
    if (in == NULL || out == NULL) return 0;
    size_t need = 4u + (size_t)in->groupLen + in->expectedLen + in->actualLen;
    if (capacity < need) return 0;
    if ((in->groupLen && !in->group) || (in->expectedLen && !in->expected) || (in->actualLen && !in->actual)) return 0;
    out[0] = in->code;
    out[1] = in->groupLen;
    out[2] = in->expectedLen;
    out[3] = in->actualLen;
    uint8_t* p = out + 4;
    if (in->groupLen) memcpy(p, in->group, in->groupLen);
    p += in->groupLen;
    if (in->expectedLen) memcpy(p, in->expected, in->expectedLen);
    p += in->expectedLen;
    if (in->actualLen) memcpy(p, in->actual, in->actualLen);
    return need;
}

/* ---- Facts frame (type 17) ---------------------------------------------- */

#define OLW_FACTS_HDR     8u
#define OLW_FACT_RECORD   20u
#define OLW_FACT_KIND_MIN 1u
#define OLW_FACT_KIND_MAX 6u
#define OLW_UNIT_TYPE_MAX 5u

typedef struct olw_fact_record {
    uint8_t  kind;
    uint8_t  unitType;
    uint32_t unitId;
    uint32_t key;
    uint16_t layer;
    int32_t  value;
    uint32_t frame;
} olw_fact_record;

typedef struct olw_facts_frame {
    uint16_t version;
    uint32_t serverFrame;
    uint16_t recordCount;
    const uint8_t* records; /* raw record bytes */
} olw_facts_frame;

typedef enum olw_facts_parse_result {
    OLW_FACTS_OK = 0,
    OLW_FACTS_SHORT = -1,
    OLW_FACTS_VERSION_ZERO = -2,
    OLW_FACTS_BOUNDS = -3,
    OLW_FACTS_BAD_KIND = -4,
    OLW_FACTS_BAD_UNIT_TYPE = -5
} olw_facts_parse_result;

static inline olw_facts_parse_result olw_facts_parse(const uint8_t* body, uint16_t bodyLen,
                                                         uint32_t expectedVersion,
                                                         olw_facts_frame* out) {
    if (body == NULL || out == NULL || bodyLen < OLW_FACTS_HDR) return OLW_FACTS_SHORT;
    out->version = olw_read_u16(body);
    out->serverFrame = olw_read_u32(body + 2);
    out->recordCount = olw_read_u16(body + 6);
    out->records = body + OLW_FACTS_HDR;
    if (out->version == 0) return OLW_FACTS_VERSION_ZERO;
    if ((uint32_t)out->version != expectedVersion) return OLW_FACTS_SHORT; /* version mismatch -> drop */
    if (OLW_FACTS_HDR + (size_t)out->recordCount * OLW_FACT_RECORD > bodyLen) return OLW_FACTS_BOUNDS;
    /* Validate every record */
    for (uint16_t i = 0; i < out->recordCount; ++i) {
        const uint8_t* r = out->records + (size_t)i * OLW_FACT_RECORD;
        uint8_t kind = r[0];
        uint8_t unitType = r[1];
        if (kind < OLW_FACT_KIND_MIN || kind > OLW_FACT_KIND_MAX) return OLW_FACTS_BAD_KIND;
        if (unitType > OLW_UNIT_TYPE_MAX) return OLW_FACTS_BAD_UNIT_TYPE;
    }
    return OLW_FACTS_OK;
}

static inline void olw_fact_decode(const uint8_t* rec, olw_fact_record* out) {
    out->kind = rec[0];
    out->unitType = rec[1];
    out->unitId = olw_read_u32(rec + 2);
    out->key = olw_read_u32(rec + 6);
    out->layer = olw_read_u16(rec + 10);
    out->value = olw_read_i32(rec + 12);
    out->frame = olw_read_u32(rec + 16);
}

static inline void olw_fact_encode(const olw_fact_record* in, uint8_t* out) {
    out[0] = in->kind;
    out[1] = in->unitType;
    olw_write_u32(out + 2, in->unitId);
    olw_write_u32(out + 6, in->key);
    olw_write_u16(out + 10, in->layer);
    olw_write_i32(out + 12, in->value);
    olw_write_u32(out + 16, in->frame);
}

/* Encode a facts frame header. */
static inline size_t olw_facts_encode_header(uint16_t version, uint32_t serverFrame, uint16_t recordCount,
                                               uint8_t* out, size_t capacity) {
    if (capacity < OLW_FACTS_HDR) return 0;
    olw_write_u16(out, version);
    olw_write_u32(out + 2, serverFrame);
    olw_write_u16(out + 6, recordCount);
    return OLW_FACTS_HDR;
}

/* ---- ServerPolicy (type 16) body ---------------------------------------- */

#define OLW_POLICY_FIXED_SIZE 108u
#define OLW_POLICY_SCRIPT_ENTRY 140u

typedef struct olw_server_policy {
    uint32_t flags;
    uint64_t capabilities;
    uint32_t policyVersion;
    uint32_t factsVersion;
    uint32_t maxFrameSize;
    uint32_t wireProfile;
    uint32_t scriptCount;
    uint32_t reserved;
    char     keyFingerprint[72];
} olw_server_policy;

typedef struct olw_policy_script {
    uint32_t flags;
    char     name[64];
    char     sha256[72];
} olw_policy_script;

static inline int olw_policy_parse(const uint8_t* body, uint16_t bodyLen, olw_server_policy* out) {
    if (bodyLen < OLW_POLICY_FIXED_SIZE) return -1;
    out->flags = olw_read_u32(body);
    out->capabilities = olw_read_u64(body + 4);
    out->policyVersion = olw_read_u32(body + 12);
    out->factsVersion = olw_read_u32(body + 16);
    out->maxFrameSize = olw_read_u32(body + 20);
    out->wireProfile = olw_read_u32(body + 24);
    out->scriptCount = olw_read_u32(body + 28);
    out->reserved = olw_read_u32(body + 32);
    memcpy(out->keyFingerprint, body + 36, 72);
    return 0;
}

static inline size_t olw_policy_encode(const olw_server_policy* in, uint8_t* out, size_t capacity) {
    if (capacity < OLW_POLICY_FIXED_SIZE) return 0;
    olw_write_u32(out, in->flags);
    olw_write_u64(out + 4, in->capabilities);
    olw_write_u32(out + 12, in->policyVersion);
    olw_write_u32(out + 16, in->factsVersion);
    olw_write_u32(out + 20, in->maxFrameSize);
    olw_write_u32(out + 24, in->wireProfile);
    olw_write_u32(out + 28, in->scriptCount);
    olw_write_u32(out + 32, in->reserved);
    memcpy(out + 36, in->keyFingerprint, 72);
    return OLW_POLICY_FIXED_SIZE;
}

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_OLW_WIRE_H */
