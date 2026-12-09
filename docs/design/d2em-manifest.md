# D2EM v3 join manifest

The join handshake sends a client manifest so the server can verify that the
client's environment (game version, mod, tables, plugins, settings, memory
patches) matches its own. The manifest is encoded in `D2EM` format version 3
and transported as 0xd0 envelope type 7 fragments
([d2rl-envelope.md](d2rl-envelope.md)).

## Manifest byte layout

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | magic: ASCII `D2EM` (`0x44 0x32 0x45 0x4d`) |
| 4 | 2 | version: `3` (little-endian) |
| 6 | 4 | recordsLength: total bytes of TLV records that follow |
| 10 | recordsLength | TLV records |

Maximum manifest size: **65 536 bytes** (`OL_NET_MANIFEST_MAX`).

## TLV records

Each record is a tag-length-value triple. Tags are `uint16_t` (little-endian),
lengths are `uint32_t` (little-endian). Each tag appears at most once.

| Offset | Size | Field |
|--------|------|-------|
| 0 | 2 | tag |
| 2 | 4 | length (of value only) |
| 6 | length | value |

### Defined tags

| Tag | Hex | Meaning | Value format |
|-----|-----|---------|--------------|
| VERSION | `0x0010` | Game version and build | 4-byte major, 4-byte minor, 4-byte build (all LE) |
| MOD | `0x0011` | Mod name and id | NUL-terminated UTF-8 name, then 4-byte mod id (LE) |
| CLIENT_CAPS | `0x0020` | Client capability flags | Reserved; not sent by v1 clients |
| ENVIRONMENT | `0x8002` | Aggregate environment hash | 32-byte SHA-256 |
| GROUPS | `0x8003` | Per-group digests | Sequence of group records (see below) |

### Group records (tag 0x8003)

Each group record inside the GROUPS value:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 1 | groupId |
| 1 | 1 | nameLength |
| 2 | nameLength | group name (UTF-8, no NUL) |
| 2 + nameLength | 32 | SHA-256 digest of this group |

### Group ids

| Id | Name | Contents hashed |
|----|------|-----------------|
| 1 | `contract` | Wire profile selection and core protocol version; see [wire-profiles.md](wire-profiles.md) |
| 2 | `excel_code` | Digest of the executable table code |
| 3 | `excel_table` | Digest of data-table contents |
| 4 | `mod` | Mod identity and version |
| 5 | `setting` | Must-match configuration keys declared by plugins |
| 6 | `shared_plugin` | Shared plugin manifests |
| 7 | `memory_patch` | Active memory patches (may be empty) |

The aggregate ENVIRONMENT hash is the SHA-256 of all group digests in id order.
An empty group contributes 32 zero bytes to the aggregate.

## Fragment transport (envelope type 7)

The manifest may exceed a single envelope body. The sender splits it into
fragments, each carried in a type 7 envelope:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | total: total manifest size (LE) |
| 4 | 4 | offset: byte offset of this fragment's data (LE) |
| 8 | varies | data |

Fragment data maximum: **216 bytes** (`OL_NET_FRAGMENT_DATA_MAX`).
Fragment header: **8 bytes** (`OL_NET_FRAGMENT_HEADER_SIZE`).

The receiver reassembles fragments by offset, discards duplicates and
validates the complete manifest once all bytes have arrived. A total that
exceeds `OL_NET_MANIFEST_MAX` (65 536) is rejected immediately.

## Handshake sequence

1. **Client sends** its manifest in type 7 fragments.
2. **Server reassembles**, compares each group digest against its own.
3. On match: server sends **type 8** (accept, empty body).
   On mismatch: server sends **type 9** (refuse, naming the first mismatched
   group, the expected and actual digests).
4. After type 8, the wire profile is selected and traffic in the joined state
   may begin (types 1..5, 10, 17, 18).
