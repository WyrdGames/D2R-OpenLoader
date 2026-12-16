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
 *    servers build against them. Byte-level rules live in S1B's docs:
 *    docs/design/d2rl-envelope.md, docs/design/d2em-manifest.md,
 *    docs/design/facts-wire.md and docs/design/wire-profiles.md.
 *  - The plugin channel: typed plugin messages over envelope types 1..5.
 *  - Direct Join: a request to the host's net backend (the core never opens a
 *    socket of its own for it), with state events.
 *  - The join handshake ("D2EM" v3 manifest, accept or refuse) and its result.
 *  - ServerPolicy (envelope type 16) and the wire profile.
 *  - The declared-facts receiver (envelope type 17) [NW-01].
 *  - Must-match settings [NW-06] and the local join manifest (the same bytes
 *    the handshake sends, for tools that build a server's reference
 *    manifest).
 *  - v1.1 (client v1.1, additive): the ServerPolicy extension block (Lua
 *    policy, signing key, admin unlock, server endpoints, a signature over
 *    the whole body) and the type 18 server-pushed Lua UI update. Byte-level
 *    rules: docs/design/lua-ui-push.md. Wave 1 receivers ignore both.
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
/* The v1.1 table adds trailing functions (getServerPolicyBody .. getEndpoint).
 * A provider that fills them reports this version; callers still check
 * OL_STRUCT_HAS_FIELD. */
#define OL_NET_VERSION_1_1 OL_MAKE_VERSION(1, 1)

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
#define OL_EVENT_FACT          404u /* ol_event_fact: one declared fact received [NW-01] */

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
    uint32_t wireProfile;   /* OL_WIRE_PROFILE_* the client offers in the handshake */
    uint32_t reserved;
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

/* Wire profile selection (the ONLY way it is chosen). The client offers one
 * profile per handshake, encoded in the CONTRACT group (OL_NET_GROUP_CONTRACT)
 * of the D2EM manifest it sends in type 7 fragments. A type 8 accept selects
 * exactly that profile; a type 9 refusal naming the "contract" group rejects
 * it. Type 8 has no body and carries no selection of its own; a ServerPolicy
 * (type 16) only echoes the selected profile, and an echo that differs ends
 * the join. The encoding is in docs/design/wire-profiles.md (S1B). */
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
                                         honoured only with EXT_VERIFIED (v1.1), KEY_TRUSTED
                                         and an unexpired ADMIN_UNLOCK record whose scope
                                         names what is unlocked; checkScript needs scope
                                         OL_LUA_UNLOCK_LOCAL_SCRIPTS */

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
    uint32_t wireProfile;    /* echo of the handshake-selected OL_WIRE_PROFILE_* */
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

/* ---- Declared facts [NW-01] --------------------------------------------- */

/* The core's receiver validates type 17 frames (docs/design/facts-wire.md,
 * S1B), applies each record to the client world (client_world.h timers,
 * declared stats and costs, raising its events with the DECLARED flags) and
 * then raises OL_EVENT_FACT per record. A frame that fails validation is
 * dropped whole and counted; it never ends the join. */
typedef enum ol_fact_kind {
    OL_FACT_STATE_END = 1,    /* key = stateId, value = end frame (0 = cleared) */
    OL_FACT_COOLDOWN_END = 2, /* key = skillId, value = end frame (0 = ready) */
    OL_FACT_STAT = 3,         /* key = statId, layer, value = the stat */
    OL_FACT_SKILL_COST = 4,   /* key = skillId, value = mana cost, fixed point */
    OL_FACT_HIT = 5,          /* key = skillId, value = damage, fixed point */
    OL_FACT_DEATH = 6         /* value = killer unit id (layer = killer type) */
} ol_fact_kind_t;

typedef struct ol_fact {
    uint32_t structSize;
    uint32_t kind;        /* OL_FACT_* */
    uint32_t unitType;    /* OL_UNIT_* numbering (gameplay.h) */
    uint32_t unitId;
    uint32_t key;
    uint32_t layer;
    int32_t value;
    uint32_t frame;       /* the server frame the fact describes */
} ol_fact;

typedef struct ol_event_fact {
    ol_event header;
    ol_fact fact;
} ol_event_fact;

#define OL_FACTS_ACTIVE 0x1u /* the server sends facts for this join */

typedef struct ol_facts_status {
    uint32_t structSize;
    uint32_t version;       /* the facts frame version in use; 0 = none */
    uint32_t flags;         /* OL_FACTS_* */
    uint32_t lastFrame;     /* server frame of the newest accepted record */
    uint64_t framesAccepted;
    uint64_t framesRejected;
} ol_facts_status;

/* ---- Must-match settings [NW-06] ----------------------------------------- */

/* A configuration key whose value goes into the SETTING digest group of the
 * join manifest, so client and server must agree on it. */
typedef struct ol_must_match {
    uint32_t structSize;
    uint32_t flags;         /* 0 */
    char owner[64];         /* plugin id, or "loader" */
    char key[128];          /* dotted key inside the owner's table */
} ol_must_match;

/* ---- v1.1: ServerPolicy extension block (Lua policy) --------------------- */

/* Appended to the type 16 body after the script entries (Wave 1 receivers
 * stop reading there). Layout, little-endian: "OLPX"; u16 version (1); u16
 * reserved (0); u32 length of the records; then records (u16 tag; u32
 * length; value), each tag at most once, unknown tags skipped. SIGNATURE,
 * when present, is the last record. docs/design/lua-ui-push.md. */
#define OL_NET_POLICY_EXT_MAGIC        "OLPX"
#define OL_NET_POLICY_EXT_VERSION      1u
#define OL_NET_POLICY_EXT_HEADER_SIZE  12u
#define OL_NET_POLICY_TLV_HEADER_SIZE  6u
#define OL_NET_POLICY_EXT_MAX          8192u /* header + records */

#define OL_NET_POLICY_TLV_SIGNING_KEY  0x0101u /* 32 bytes: Ed25519 public key */
#define OL_NET_POLICY_TLV_LUA          0x0102u /* 24 bytes: the Lua policy record */
#define OL_NET_POLICY_TLV_ADMIN_UNLOCK 0x0103u /* 32 bytes: scope, expiry, nonce */
#define OL_NET_POLICY_TLV_ENDPOINTS    0x0104u /* named wss:// endpoints (DC-1) */
#define OL_NET_POLICY_TLV_SIGNATURE    0x01FFu /* 64 bytes: Ed25519 over context + body before it */

#define OL_NET_POLICY_KEY_SIZE         32u
#define OL_NET_POLICY_SIGNATURE_SIZE   64u
#define OL_NET_POLICY_LUA_RECORD_SIZE  24u
#define OL_NET_POLICY_UNLOCK_RECORD_SIZE 32u
#define OL_NET_POLICY_ENDPOINTS_MAX    16u
#define OL_NET_POLICY_SIG_CONTEXT      "openloader.policy.v1" /* 20 bytes, no NUL */
#define OL_NET_POLICY_SIG_CONTEXT_SIZE 20u

/* Server capability bits past v1's (bits 0..3). */
#define OL_POLICY_CAP_LUA       (UINT64_C(1) << 4) /* the block carries a LUA record */
#define OL_POLICY_CAP_ENDPOINTS (UINT64_C(1) << 5) /* the block carries an ENDPOINTS record */
#define OL_POLICY_CAP_DEV_TOOLS (UINT64_C(1) << 6) /* server operator explicitly enabled dev tools (default OFF) */

/* Client-computed policy flags past v1's; a server sends them as 0 and a
 * client clears them on receipt. */
#define OL_POLICY_EXT_PRESENT   0x20u /* an extension block parsed */
#define OL_POLICY_EXT_VERIFIED  0x40u /* its SIGNATURE verified with the SIGNING_KEY,
                                         whose SHA-256 equals keyFingerprint */

/* LUA record flags (the server's rules while this join lasts). */
#define OL_LUA_POLICY_WHITELIST          0x1u  /* local scripts run only when (name, sha256) is listed */
#define OL_LUA_POLICY_SIGNATURE_REQUIRED 0x2u  /* local scripts need a detached signature by the policy key */
#define OL_LUA_POLICY_UI_PUSH            0x4u  /* the server may send type 18 updates */
#define OL_LUA_POLICY_HOT_RELOAD         0x8u  /* local dev hot reload allowed while joined */
#define OL_LUA_POLICY_DISABLE            0x10u /* no local scripts while joined (pushed UI still per UI_PUSH) */

/* ADMIN_UNLOCK scopes. Honoured only with OL_POLICY_ADMIN_UNLOCK set,
 * OL_POLICY_EXT_VERIFIED, OL_POLICY_KEY_TRUSTED and an unexpired record. */
#define OL_LUA_UNLOCK_LOCAL_SCRIPTS 0x1u /* local scripts outside the list may run */
#define OL_LUA_UNLOCK_UI_PUSH       0x2u /* signed pushes outside the list may run */

#define OL_LUA_SCRIPT_SIG_CONTEXT      "openloader.script.v1" /* 20 bytes, no NUL */

typedef enum ol_lua_policy_state {
    OL_LUA_POLICY_NONE = 0,       /* no policy, or no LUA record: local rules only */
    OL_LUA_POLICY_UNVERIFIED = 1, /* a LUA record without a verified signature */
    OL_LUA_POLICY_VERIFIED = 2,   /* signature verified; key not pinned locally */
    OL_LUA_POLICY_TRUSTED = 3     /* signature verified and the key pinned locally */
} ol_lua_policy_state_t;

/* The client's view of the LUA record and its trust. */
typedef struct ol_lua_policy {
    uint32_t structSize;
    uint32_t state;              /* OL_LUA_POLICY_* state */
    uint32_t flags;              /* OL_LUA_POLICY_* flags as sent */
    uint32_t unlockScope;        /* OL_LUA_UNLOCK_* honoured now; 0 = none */
    uint64_t unlockNotAfter;     /* Unix seconds; 0 = no unlock record */
    uint32_t maxModuleBytes;     /* largest pushed module (<= OL_NET_UI_MODULE_MAX) */
    uint32_t maxTotalBytes;      /* all pushed modules and constants together */
    uint32_t instructionBudget;  /* per sandbox callback; 0 = the client's default */
    uint32_t memoryKiB;          /* sandbox heap; 0 = the client's default */
    uint8_t signingKey[32];      /* the SIGNING_KEY record; zero when none */
} ol_lua_policy;

/* ---- v1.1: type 18, server-pushed Lua UI updates ------------------------- */

/* Body: a 184-byte header, then a fragment of the update's payload.
 *   0 "OLUP"  4 u8 version (1)  5 u8 op  6 u16 flags  8 u32 policyVersion
 *  12 u32 updateId  16 u32 totalLength  20 u32 offset  24 name[64]
 *  88 sha256[32] of the whole payload  120 signature[64] (zero = unsigned)
 * docs/design/lua-ui-push.md has the signed message and the admission rules. */
#define OL_NET_UI_PUSH_MAGIC        "OLUP"
#define OL_NET_UI_PUSH_VERSION      1u
#define OL_NET_UI_PUSH_HEADER_SIZE  184u
#define OL_NET_UI_PUSH_DATA_MAX     (OL_NET_ENVELOPE_BODY_MAX - OL_NET_UI_PUSH_HEADER_SIZE)
#define OL_NET_UI_PUSH_NAME_MAX     63u
#define OL_NET_UI_MODULE_MAX        262144u  /* largest pushed module, bytes */
#define OL_NET_UI_TOTAL_MAX         1048576u /* all pushed modules and constants, bytes */
#define OL_NET_UI_MAX_CONSTANTS_BYTES 65536u /* largest CONSTANTS payload, bytes */
#define OL_NET_UI_PUSH_SIG_CONTEXT  "openloader.uipush.v1" /* 20 bytes, no NUL */

#define OL_NET_UI_OP_MODULE    1u /* payload: Lua 5.4 source text (never bytecode) */
#define OL_NET_UI_OP_CONSTANTS 2u /* payload: a constants table (below) */
#define OL_NET_UI_OP_UNLOAD    3u /* no payload: unload module `name` */
#define OL_NET_UI_OP_RESET     4u /* no payload: unload every pushed module and constant */

#define OL_NET_UI_FLAG_REPLACE 0x1u /* MODULE: replaces a loaded module of the same name */

/* CONSTANTS payload: u32 count; then per entry u8 type; u8 keyLength; u16
 * reserved (0); u32 valueLength; key; value. */
#define OL_NET_UI_CONST_BOOL   1u /* 1 byte, 0 or 1 */
#define OL_NET_UI_CONST_INT    2u /* 8 bytes, int64 LE */
#define OL_NET_UI_CONST_NUMBER 3u /* 8 bytes, IEEE 754 binary64 LE */
#define OL_NET_UI_CONST_STRING 4u /* UTF-8, <= 4096 bytes */
#define OL_NET_UI_CONST_COLOR  5u /* 4 bytes, 0xAARRGGBB LE */
#define OL_NET_UI_CONST_MAX    1024u /* entries */

/* CLIENT_CAPS (OL_NET_TLV_CLIENT_CAPS, u32 LE) bits a v1.1 client may send. */
#define OL_NET_CLIENT_CAP_POLICY_EXT 0x1u /* reads the policy extension block */
#define OL_NET_CLIENT_CAP_LUA        0x2u /* runs openloader-lua */
#define OL_NET_CLIENT_CAP_UI_PUSH    0x4u /* the user allowed server-pushed UI */

#define OL_EVENT_UI_PUSH 405u /* ol_event_ui_push: an admitted, complete type 18 update */

#define OL_UI_PUSH_LISTED 0x1u /* (name, sha256) is in the policy's script list with OL_SCRIPT_UI_SANDBOX */
#define OL_UI_PUSH_SIGNED 0x2u /* the push signature verified with the policy key */
#define OL_UI_PUSH_REPLACE 0x4u /* OL_NET_UI_FLAG_REPLACE was set */

typedef struct ol_event_ui_push {
    ol_event header;
    uint32_t op;             /* OL_NET_UI_OP_* */
    uint32_t updateId;
    uint32_t flags;          /* OL_UI_PUSH_* */
    uint32_t size;           /* payload bytes */
    const void* payload;     /* the reassembled, hash-checked payload; valid during the callback */
    char name[64];
    uint8_t sha256[32];
} ol_event_ui_push;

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
     * SHA-256 (64 lowercase hex): it is in the script list, or an honoured
     * admin unlock (OL_POLICY_ADMIN_UNLOCK) has scope
     * OL_LUA_UNLOCK_LOCAL_SCRIPTS (docs/design/lua-ui-push.md 2.6);
     * OL_ERR_DENIED otherwise. */
    ol_result (OL_CALL *checkScript)(ol_plugin self, const char* name, const char* sha256) OL_NOEXCEPT_TYPE;
    /* OL_WIRE_PROFILE_*. Only the handshake selects it; values are never
     * clamped to fit a profile: a message that does not fit the selected
     * profile is a protocol error that ends the join. */
    ol_result (OL_CALL *getWireProfile)(ol_plugin self, uint32_t* outProfile) OL_NOEXCEPT_TYPE;

    /* -- declared facts [NW-01] -------------------------------------------- */

    ol_result (OL_CALL *getFactsStatus)(ol_plugin self, ol_facts_status* out) OL_NOEXCEPT_TYPE;

    /* -- must-match settings and the local manifest [NW-06] ---------------- */

    /* During ol_plugin_load only (the manifest is fixed afterwards, else
     * OL_ERR_WRONG_PHASE): add a key of the plugin's own configuration table
     * to the SETTING group. */
    ol_result (OL_CALL *declareMustMatch)(ol_plugin self, const char* configKey) OL_NOEXCEPT_TYPE;
    ol_result (OL_CALL *enumMustMatch)(ol_plugin self, ol_must_match* out, uint32_t capacity,
                                       uint32_t* outCount) OL_NOEXCEPT_TYPE;
    /* The D2EM v3 manifest bytes the handshake would send now (byte copy-out
     * with vfsRead semantics: size query with capacity 0, then
     * OL_ERR_BUFFER_TOO_SMALL / OL_OK). Never more than OL_NET_MANIFEST_MAX. */
    ol_result (OL_CALL *buildManifest)(ol_plugin self, void* buffer, size_t capacity, size_t* outSize) OL_NOEXCEPT_TYPE;
    /* The aggregate environment hash (the OL_NET_TLV_ENVIRONMENT record). */
    ol_result (OL_CALL *getEnvironmentHash)(ol_plugin self, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE;
    /* One digest group (OL_NET_GROUP_*); OL_ERR_NOT_FOUND when the group is
     * empty (the memory-patch group may be). */
    ol_result (OL_CALL *getGroupDigest)(ol_plugin self, uint32_t group, uint8_t outSha256[32]) OL_NOEXCEPT_TYPE;

    /* -- v1.1: policy extension and Lua (OL_NET_VERSION_1_1) -------------- */

    /* The raw type 16 body of the policy in effect (byte copy-out as
     * buildManifest). OL_ERR_NOT_FOUND when the server sent none. */
    ol_result (OL_CALL *getServerPolicyBody)(ol_plugin self, void* buffer, size_t capacity, size_t* outSize) OL_NOEXCEPT_TYPE;
    /* The LUA record and its trust; state OL_LUA_POLICY_NONE when absent. */
    ol_result (OL_CALL *getLuaPolicy)(ol_plugin self, ol_lua_policy* out) OL_NOEXCEPT_TYPE;
    /* OL_OK when the Lua policy lets a LOCAL script (name, sha256 as 64
     * lowercase hex) run now; signature = its detached 64-byte signature or
     * NULL. OL_ERR_DENIED otherwise (with a detail line naming the rule). */
    ol_result (OL_CALL *checkLuaScript)(ol_plugin self, const char* name, const char* sha256,
                                        const uint8_t* signature) OL_NOEXCEPT_TYPE;
    /* The URL of a named ENDPOINTS entry of the joined server (text
     * copy-out); OL_ERR_NOT_FOUND when not announced. */
    ol_result (OL_CALL *getEndpoint)(ol_plugin self, const char* name, char* buffer, size_t capacity,
                                     size_t* outLength) OL_NOEXCEPT_TYPE;
} ol_net_api;

#define OL_CHANNEL_DESC_V1_SIZE \
    ((uint32_t)(offsetof(ol_channel_desc, userData) + sizeof(void*)))
#define OL_DIRECT_JOIN_REQUEST_V1_SIZE \
    ((uint32_t)(offsetof(ol_direct_join_request, reserved) + sizeof(uint32_t)))
#define OL_NET_API_V1_SIZE \
    ((uint32_t)(offsetof(ol_net_api, getGroupDigest) + sizeof(void (*)(void))))
#define OL_NET_API_V1_1_SIZE \
    ((uint32_t)(offsetof(ol_net_api, getEndpoint) + sizeof(void (*)(void))))

#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
OL_STATIC_ASSERT(sizeof(ol_event_join_state) == 32u, "ol_event_join_state v1 layout changed");
OL_STATIC_ASSERT(OL_CHANNEL_DESC_V1_SIZE == 40u, "ol_channel_desc v1 layout changed");
OL_STATIC_ASSERT(OL_DIRECT_JOIN_REQUEST_V1_SIZE == 32u, "ol_direct_join_request v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_join_status) == 272u, "ol_join_status v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_handshake_result) == 176u, "ol_handshake_result v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_server_policy) == 112u, "ol_server_policy v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_policy_script) == 144u, "ol_policy_script v1 layout changed");
OL_STATIC_ASSERT(OL_NET_API_V1_SIZE == 144u, "ol_net_api v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_fact) == 32u, "ol_fact v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_fact) == 56u, "ol_event_fact v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_facts_status) == 32u, "ol_facts_status v1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_must_match) == 200u, "ol_must_match v1 layout changed");
OL_STATIC_ASSERT(OL_NET_API_V1_1_SIZE == 176u, "ol_net_api v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_lua_policy) == 72u, "ol_lua_policy v1.1 layout changed");
OL_STATIC_ASSERT(sizeof(ol_event_ui_push) == 144u, "ol_event_ui_push v1.1 layout changed");
#endif

#ifdef __cplusplus
}
#endif

#endif /* OPENLOADER_SDK_NET_H */
