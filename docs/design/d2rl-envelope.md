# The 0xd0 envelope ("D2RL" v1)

The plugin channel and all handshake, policy and facts traffic ride inside a single
envelope format on game-message id `0xd0` (decimal 208). The envelope is defined here;
individual payload types are in their own documents:
[d2em-manifest.md](d2em-manifest.md), [facts-wire.md](facts-wire.md),
[serverpolicy.md](serverpolicy.md), [wire-profiles.md](wire-profiles.md).

## Byte layout (little-endian)

| Offset | Size | Field | Value |
|--------|------|-------|-------|
| 0 | 1 | messageId | `0xd0` |
| 1 | 2 | outerLength | size of everything after this field (19 + bodyLength) |
| 3 | 4 | magic | ASCII `D2RL` (`0x44 0x32 0x52 0x4c`) |
| 7 | 1 | version | `1` |
| 8 | 1 | type | envelope type (see below) |
| 9 | 10 | reserved | all zero; a receiver that sees a non-zero byte here drops the envelope |
| 19 | 2 | bodyLength | size of body in bytes |
| 21 | bodyLength | body | type-specific payload |

Total header size: **21 bytes** (`OL_NET_ENVELOPE_HEADER_SIZE`).
Maximum body: **65 517 bytes** (`OL_NET_ENVELOPE_BODY_MAX` = 65 538 - 21).
Maximum wire frame: 1 + 2 + 65 538 = **65 541 bytes**.

A receiver validates the envelope before reading the body:
1. `messageId` must be `0xd0`.
2. `magic` must be `D2RL`.
3. `version` must be `1` (unknown versions are dropped, never fatal).
4. All 10 reserved bytes must be zero.
5. `bodyLength` must equal `outerLength - 19`.

A malformed envelope is dropped and counted. It never ends a join.

## Envelope types (frozen after D1-EXIT)

| Type | Direction | Joined | Meaning | Body document |
|------|-----------|--------|---------|---------------|
| 1 | both | yes | Plugin channel: reliable ordered | — |
| 2 | both | yes | Plugin channel: reliable unordered | — |
| 3 | both | yes | Plugin channel: unreliable | — |
| 4 | both | yes | Plugin channel: broadcast (server to all) | — |
| 5 | both | yes | Plugin channel: reserved | — |
| 6 | — | — | Reserved, never assigned | — |
| 7 | both | no | D2EM v3 manifest fragment | [d2em-manifest.md](d2em-manifest.md) |
| 8 | S to C | no | Handshake accepted (empty body) | below |
| 9 | S to C | no | Handshake refused | below |
| 10 | S to C | yes | Save-environment notice | — |
| 11..15 | — | — | Reserved | — |
| 16 | S to C | no | ServerPolicy (C to S: client capabilities) | [serverpolicy.md](serverpolicy.md) |
| 17 | S to C | yes | Declared-facts frames | [facts-wire.md](facts-wire.md) |
| 18 | S to C | yes | Policy-gated UI script updates | — |
| 19..255 | — | — | Reserved | — |

Values are never reused.

### Plugin channel (types 1..5)

Each plugin channel is identified by a name (1..63 characters of `[A-Za-z0-9_.-]`)
and a compatibility token (`uint32_t`). Both ends must agree on both; a mismatch
drops the message silently. The body layout within each type is:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | channel name hash (FNV-1a of the UTF-8 name) |
| 4 | 4 | compatibility token |
| 8 | varies | plugin data |

Maximum plugin data per frame: 224 bytes for ABI 4 interop
(`OL_NET_PLUGIN_FRAME_ABI4_MAX`), 4 096 bytes for ABI 5 and native channels
(`OL_NET_CHANNEL_PAYLOAD_MAX`). The core splits and joins larger payloads
transparently.

### Accept (type 8)

Body is empty (bodyLength = 0). Receipt selects the wire profile the client
offered in the CONTRACT group of its type 7 manifest
([wire-profiles.md](wire-profiles.md)).

### Refuse (type 9)

Body layout:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 1 | code (`0x12` = manifest mismatch; other codes reserved) |
| 1 | 1 | groupLength |
| 2 | 1 | expectedLength |
| 3 | 1 | actualLength |
| 4 | groupLength | group name (UTF-8, no NUL, at most 63 bytes) |
| 4 + groupLength | expectedLength | expected digest (lowercase hex, at most 63) |
| 4 + groupLength + expectedLength | actualLength | actual digest (lowercase hex, at most 63) |

The connection is closed after the refuse is sent.
