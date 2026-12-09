/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2026 WyrdGames / D2R-OpenLoader contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * <openloader/net.h> - Open API v1: network (OL_SERVICE_NET).
 *
 *  - The 0xd0 envelope ("D2RL" v1) and its FROZEN type table. The type table
 *    and the constants below are additive-only after D1-EXIT because game
 *    servers build against them. Byte-level rules: docs/design/d2rl-envelope.md
 *    and docs/design/d2em-manifest.md.
 *  - The plugin channel: typed plugin messages over envelope types 1..5.
 *  - Direct Join: a request to the host's net backend (the core never opens a
 *    socket of its own for it), with state events.
 *  - The join handshake ("D2EM" v3 manifest, accept or refuse) and its result.
 *  - ServerPolicy (envelope type 16) and the wire profile.
 *
 * Nothing here registers with a game browser, phones home, or listens on a
 * port. Every function is ANY unless it says otherwise; event payloads are
 * delivered on the thread the subscriber chose.
 */

#ifndef OPENLOADER_SDK_NET_H
#define OPENLOADER_SDK_NET_H

#include <openloader/api.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OL_NET_VERSION OL_MAKE_VERSION(1, 0)

/* ---- The 0xd0 envelope (frozen) ------------------------------------------ */

/* Layout, little-endian: u8 0xd0; u16 length of the rest; "D2RL"; u8 version
 * (1); u8 type; u8 reserved[10] (zero); u16 body length; body. */
#define OL_NET_ENVELOPE_MESSAGE_ID  0xd0u
#define OL_NET_ENVELOPE_MAGIC       "D2RL"
#define OL_NET_ENVELOPE_VERSION     1u
#define OL_NET_ENVELOPE_HEADER_SIZE 21u
#define OL_NET_ENVELOPE_BODY_MAX    65517u

/* Envelope types. Unlisted values are reserved and never reused. */
#define OL_NET_TYPE_PLUGIN_FIRST     1u  /* 1..5: plugin channel messages, joined state only;
                                            sub-assignment fixed by docs/design/d2rl-envelope.md */
#define OL_NET_TYPE_PLUGIN_LAST      5u
                                         /* 6: reserved, never assigned */
#define OL_NET_TYPE_MANIFEST         7u  /* C->S and S->C: a manifest fragment */
#define OL_NET_TYPE_ACCEPT           8u  /* S->C: handshake accepted (empty body) */
#define OL_NET_TYPE_REFUSE           9u  /* S->C: handshake refused, then close */
#define OL_NET_TYPE_SAVE_ENV_NOTICE  10u /* S->C: save environment notice */
                                         /* 11..15: reserved */
#define OL_NET_TYPE_SERVER_POLICY    16u /* S->C: ServerPolicy (C->S: client capabilities) */
#define OL_NET_TYPE_FACTS            17u /* S->C: declared-facts frames, joined state */
#define OL_NET_TYPE_UI_UPDATE        18u /* S->C: policy-gated UI script updates, joined state */
                                         /* 19..255: reserved */

/* Manifest fragments (type 7 body): u32 total; u32 offset; data. */
#define OL_NET_FRAGMENT_HEADER_SIZE 8u
#define OL_NET_FRAGMENT_DATA_MAX    216u
#define OL_NET_MANIFEST_MAX         65536u

/* The "D2EM" v3 manifest: "D2EM"; u16 version (3); u32 length of the records;
 * then TLV records (u16 tag; u32 length; value), each tag at most once. */
#define OL_NET_MANIFEST_MAGIC   "D2EM"
#define OL_NET_MANIFEST_VERSION 3u
#define OL_NET_TLV_VERSION      0x0010u /* game version and build */
#define OL_NET_TLV_MOD          0x0011u /* mod name and id */
#define OL_NET_TLV_CLIENT_CAPS  0x0020u /* reserved for client capability flags; not sent by v1 */
#define OL_NET_TLV_ENVIRONMENT  0x8002u /* aggregate environment hash */
#define OL_NET_TLV_GROUPS       0x8003u /* the seven digest groups below */

/* Digest groups in the 0x8003 record. */
#define OL_NET_GROUP_CONTRACT      1u
#define OL_NET_GROUP_EXCEL_CODE    2u
#define OL_NET_GROUP_EXCEL_TABLE   3u
#define OL_NET_GROUP_MOD           4u
#define OL_NET_GROUP_SETTING       5u
#define OL_NET_GROUP_SHARED_PLUGIN 6u
#define OL_NET_GROUP_MEMORY_PATCH  7u

/* Refusal (type 9 body): u8 code; u8 group length; u8 expected length; u8
 * actual length; group name; expected hex; actual hex (each <= 63 chars). */
#define OL_NET_REFUSE_MANIFEST_MISMATCH 0x12u

/* Plugin channel payload limits. */
#define OL_NET_PLUGIN_FRAME_ABI4_MAX 224u
#define OL_NET_CHANNEL_PAYLOAD_MAX   4096u /* the core splits and joins larger wire frames */

/* ---- Handles, events ----------------------------------------------------- */

OL_DEFINE_HANDLE(ol_channel);

#define OL_EVENT_JOIN_STATE    400u /* ol_event_join_state */
#define OL_EVENT_HANDSHAKE     401u /* ol_event: the handshake finished; getHandshakeResult */
#define OL_EVENT_SERVER_POLICY 402u /* ol_event: a policy arrived or changed; getServerPolicy */
#define OL_EVENT_WIRE_PROFILE  403u /* ol_event: the wire profile changed; getWireProfile */

typedef enum ol_join_state {
    OL_JOIN_IDLE = 0,
    OL_JOIN_CONNECTING = 1,
    OL_JOIN_HANDSHAKE = 2, /* manifest sent, waiting for accept or refuse */
    OL_JOIN_ACCEPTED = 3,
    OL_JOIN_ENTERING = 4,  /* join message and character upload */
    OL_JOIN_IN_GAME = 5,
    OL_JOIN_LEAVING = 6,
    OL_JOIN_CLOSED = 7,    /* left normally */
    OL_JOIN_REFUSED = 8,   /* handshake refused */
    OL_JOIN_FAILED = 9     /* connect, protocol or timeout failure */
} ol_join_state_t;

typedef struct ol_event_join_state {
    ol_event header;
    uint32_t state;      /* OL_JOIN_* */
    ol_result result;    /* OL_OK, or why it failed */
} ol_event_join_state;

/* ---- Plugin channel ------------------------------------------------------ */

#define OL_NET_PEER_SERVER    0u          /* the server (or the host's game) */
#define OL_NET_PEER_BROADCAST 0xFFFFFFFFu /* server -> every client */

typedef void (OL_CALL *ol_channel_receive_fn)(ol_channel channel, uint32_t peer, const void* data, uint32_t size,
                                              void* userData) OL_NOEXCEPT_TYPE;

typedef struct ol_channel_desc {
    uint32_t structSize;
    uint32_t deliverOn;     /* OL_THREAD_* for receive */
    const char* name;       /* 1..63 of [A-Za-z0-9_.-]; both ends use the same name */
    uint32_t compatToken;   /* both ends must agree; a mismatch drops the message */
    uint32_t reserved;
    ol_channel_receive_fn receive;
    void* userData;
} ol_channel_desc;

/* ---- Direct Join, handshake, policy -------------------------------------- */

typedef struct ol_direct_join_request {
    uint32_t structSize;
    uint32_t port;          /* 1..65535 */
    const char* host;       /* host name or address literal */
    uint32_t flags;         /* 0 */
    uint32_t timeoutMs;     /* 0 = the core's default */
} ol_direct_join_request;

typedef struct ol_join_status {
    uint32_t structSize;
    uint32_t state;         /* OL_JOIN_* */
    ol_result lastResult;
    uint32_t port;
    char host[256];
} ol_join_status;

typedef enum ol_handshake_outcome {
    OL_HANDSHAKE_NONE = 0,
    OL_HANDSHAKE_ACCEPTED = 1,
    OL_HANDSHAKE_REFUSED = 2,
    OL_HANDSHAKE_FAILED = 3   /* malformed reply, timeout, closed early */
} ol_handshake_outcome_t;

typedef struct ol_handshake_result {
    uint32_t structSize;
    uint32_t outcome;       /* OL_HANDSHAKE_* */
    uint32_t refuseCode;    /* OL_NET_REFUSE_* when REFUSED */
    uint32_t group;         /* OL_NET_GROUP_*, or 0 when the server named none */
    char groupName[32];     /* as the server sent it ("environment", "version", ...) */
    char expected[64];      /* hex, as the server sent it (<= 63 chars) */
    char actual[64];
} ol_handshake_result;

typedef enum ol_wire_profile {
    OL_WIRE_PROFILE_VANILLA = 0,        /* the game's own message layouts */
    OL_WIRE_PROFILE_ALIGNED_VITALS = 1  /* byte-aligned 32-bit vitals messages */
} ol_wire_profile_t;

/* Policy flags. */
#define OL_POLICY_PRESENT       0x1u
#define OL_POLICY_SIGNED        0x2u  /* carries an Ed25519 signature */
#define OL_POLICY_VERIFIED      0x4u  /* the signature verified */
#define OL_POLICY_KEY_TRUSTED   0x8u  /* the signing key is pinned in the local configuration */
#define OL_POLICY_ADMIN_UNLOCK  0x10u /* the server admin unlocked scripts outside the list;
                                         honoured only with VERIFIED and KEY_TRUSTED */

/* Policy capabilities the server offers. */
#define OL_POLICY_CAP_PLUGIN_CHANNEL (UINT64_C(1) << 0)
#define OL_POLICY_CAP_FACTS          (UINT64_C(1) << 1)
#define OL_POLICY_CAP_UI_UPDATE      (UINT64_C(1) << 2)
#define OL_POLICY_CAP_SCRIPT_RELOAD  (UINT64_C(1) << 3)

typedef struct ol_server_policy {
    uint32_t structSize;
    uint32_t flags;          /* OL_POLICY_* */
    uint64_t capabilities;   /* OL_POLICY_CAP_* */
    uint32_t policyVersion;
    uint32_t factsVersion;   /* declared-facts frame version; 0 = none */
    uint32_t maxFrameSize;   /* largest envelope the server accepts */
    uint32_t wireProfile;    /* OL_WIRE_PROFILE_* the server selected */
    uint32_t scriptCount;    /* entries for enumPolicyScripts */
    uint32_t reserved;
    char keyFingerprint[72]; /* SHA-256 hex of the signing key, "" when unsigned */
} ol_server_policy;

#define OL_SCRIPT_HOT_RELOAD 0x1u /* may be replaced while joined */
#define OL_SCRIPT_UI_SANDBOX 0x2u /* runs in the read-only UI sandbox */

typedef struct ol_policy_script {
    uint32_t structSize;
    uint32_t flags;          /* OL_SCRIPT_* */
    char name[64];           /* module name */
    char sha256[72];         /* 64 lowercase hex digits */
} ol_policy_script;

/* ---- The net table ------------------------------------------------------- */

typedef struct ol_net_api {
    uint32_t structSize;
    uint32_t version; /* OL_NET_VERSION */

    /* -- plugin channel ---------------------------------------------------- */

    ol_result (OL_CALL *openChannel)(ol_plugin self, const ol_channel_desc* desc, ol_channel* outChannel) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *closeChannel)(ol_plugin self, ol_channel channel) OL_NOEXCEPT_TYPE;
    /* Up to OL_NET_CHANNEL_PAYLOAD_MAX bytes (copied). OL_ERR_UNAVAILABLE
     * when not joined or the peer side has no such channel. No ordering
     * guarantee against game messages. */
    ol_result (OL_CALL *send)(ol_plugin self, ol_channel channel, uint32_t peer, const void* data,
                              uint32_t size) OL_NOEXCEPT_TYPE;

    /* -- Direct Join ------------------------------------------------------- */

    /* Ask the host's net backend to join host:port (OL_ERR_UNSUPPORTED
     * without one, OL_ERR_BUSY while a join is in progress). Progress comes
     * as OL_EVENT_JOIN_STATE. */
    ol_result (OL_CALL *requestDirectJoin)(ol_plugin self, const ol_direct_join_request* request) OL_NOEXCEPT_TYPE;
    /* Leave or abort the current join. */
    ol_result (OL_CALL *leave)(ol_plugin self) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *getJoinStatus)(ol_plugin self, ol_join_status* out) OL_NOEXCEPT_TYPE;

    /* -- handshake, policy, wire profile ----------------------------------- */

    ol_result (OL_CALL *getHandshakeResult)(ol_plugin self, ol_handshake_result* out) OL_NOEXCEPT_TYPE;
    /* OL_ERR_NOT_FOUND when the server sent none. Trust is local only: a key
     * is trusted when its fingerprint is pinned in OpenLoader.toml; no key
     * server is ever contacted. */
    ol_result (OL_CALL *getServerPolicy)(ol_plugin self, ol_server_policy* out) OL_NOEXCEPT_TYPE;
    /* The per-script hot-reload list of the policy. */
    ol_result (OL_CALL *enumPolicyScripts)(ol_plugin self, ol_policy_script* out, uint32_t capacity,
                                           uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* OL_OK when the policy allows (re)loading the script name with this
     * SHA-256 (64 lowercase hex); OL_ERR_DENIED otherwise. */
    ol_result (OL_CALL *checkScript)(ol_plugin self, const char* name, const char* sha256) OL_NOEXCEPT_TYPE;
    /* OL_WIRE_PROFILE_*. Only the handshake selects it; values are never
     * clamped to fit a profile: a message that does not fit the selected
     * profile is a protocol error that ends the join. */
    ol_result (OL_CALL *getWireProfile)(ol_plugin self, uint32_t* outProfile) OL_NOEXCEPT_TYPE;
} ol_net_api;

#define OL_CHANNEL_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_channel_desc, userData) + sizeof(void*)))
#define OL_DIRECT_JOIN_REQUEST_V1_SIZE \
    ((uint32_t)(offsetof(ol_direct_join_request, timeoutMs) + sizeof(uint32_t)))
#define OL_NET_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_net_api, getWireProfile) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_event_join_state) == 32u, "ol_event_join_state v1 layout changed");
OL_STATIC_ASSERT(OL_CHANNEL_DESC_V1_SIZE == 40u, "ol_channel_desc v1 layout changed");
OL_STATIC_ASSERT(OL_DIRECT_JOIN_REQUEST_V1_SIZE == 24u, "ol_direct_join_request v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_join_status) == 272u, "ol_join_status v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_handshake_result) == 176u, "ol_handshake_result v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_server_policy) == 112u, "ol_server_policy v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_policy_script) == 144u, "ol_policy_script v1 layout changed");
OL_STATIC_ASSERT(OL_NET_API_V1_SIZE == 96u, "ol_net_api v1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_NET_H */
