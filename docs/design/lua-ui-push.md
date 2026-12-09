# Lua policy and server-pushed Lua UI (ServerPolicy extension, envelope type 18)

This document is the byte-level contract for two additions of client v1.1
([client-v1.1.md](client-v1.1.md)):

1. the **ServerPolicy extension block**: records appended to the type 16 body that
   carry the Lua policy, the signing key, an admin unlock, server endpoints and a
   signature over the whole body;
2. **envelope type 18** (`OL_NET_TYPE_UI_UPDATE`): read-only Lua UI modules and
   constants the server pushes to joined clients.

It is written so that `openloader-lua` (W2-L7, the client side) and `d2rgs` or
`server_ref` (W2-L8, the server side) can be built from this text alone. The
constants are in `sdk/include/openloader/net.h`. The envelope is
[d2rl-envelope.md](d2rl-envelope.md), and the v1 policy body is
[serverpolicy.md](serverpolicy.md). Both are unchanged.

All integers are little-endian. "Hex" means lowercase hexadecimal. Offsets are in
bytes from the start of the envelope **body**. Ed25519 is pure Ed25519 as in RFC 8032
§5.1 (SHA-512, no pre-hash, no context parameter). Monocypher's default
`crypto_eddsa_*` uses BLAKE2b and is **not** Ed25519. Use its optional
`crypto_ed25519_*` functions (`monocypher-ed25519.h`).

## 1. Roles

| Who | Does |
|---|---|
| Server (`d2rgs`, `server_ref`) | Builds the type 16 body with the extension block and signs it. Sends type 18 updates when the client opted in. |
| Client core (`services/net`, W2-L7 scope) | Parses and verifies the block and computes trust from local pins. Reassembles and admits type 18 updates. Answers `getLuaPolicy`, `checkLuaScript` and `getEndpoint`. Raises `OL_EVENT_UI_PUSH`. |
| `openloader-lua` (W2-L7) | Applies the policy to local scripts through `checkLuaScript`. Runs admitted pushed modules in the read-only sandbox (§5). |

Rule of thumb: **restrictions apply as sent, permissions need trust.** A record that
only restricts the client (whitelist, disable, signature required) is honoured even
when unverified; ignoring it would only loosen the client. Anything that grants
(admin unlock, running pushed code) needs a verified signature from a locally
pinned key.

## 2. The ServerPolicy extension block (type 16)

### 2.1 Where it sits

The v1 type 16 body ([serverpolicy.md](serverpolicy.md)) is:

```
[0, 108)                      fixed part (flags, capabilities, ..., keyFingerprint[72])
[108, 110 + sigLen)           only when flags has OL_POLICY_SIGNED (0x2): u16 sigLen, legacy signature
[S, S + 140 * scriptCount)    script entries (u32 flags, name[64], sha256 hex[72])
[E, bodyLength)               v1.1: the extension block (optional)
```

with `S = 108` when unsigned, `S = 110 + sigLen` when signed, and
`E = S + 140 * scriptCount`. Wave 1 receivers check only that the script entries
fit, so they ignore everything from `E` on. That is why the block is additive.

A v1.1 server that sends the block also sets `OL_POLICY_CAP_LUA` (bit 4) when the
block holds a `LUA` record, and `OL_POLICY_CAP_ENDPOINTS` (bit 5) when it holds an
`ENDPOINTS` record. It sends the client-computed flags `0x4`, `0x8`, `0x20` and
`0x40` as zero. A client clears them on receipt.

### 2.2 Block layout

| Offset (from E) | Size | Field |
|---|---|---|
| 0 | 4 | magic `OLPX` (`4f 4c 50 58`) |
| 4 | 2 | version = 1 (`OL_NET_POLICY_EXT_VERSION`) |
| 6 | 2 | reserved = 0 |
| 8 | 4 | recordsLength: bytes of records that follow |
| 12 | recordsLength | records |

`12 + recordsLength` must equal `bodyLength - E` (no trailing bytes), and must be
at most `OL_NET_POLICY_EXT_MAX` (8192).

Each record:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | tag |
| 2 | 4 | length of value |
| 6 | length | value |

Each tag appears at most once. A record with an unknown tag is skipped by its
length; tags 0x0100..0x01FF are reserved for this block. If present, `SIGNATURE`
is the **last** record, so it ends exactly at `bodyLength`.

### 2.3 Parsing (client)

1. If `bodyLength == E`, there is no block. Set `OL_POLICY_EXT_PRESENT` clear and
   stop.
2. If `bodyLength - E < 12`, the magic is not `OLPX`, the version is not 1,
   reserved is non-zero, or step 3 fails, ignore the block. The v1 policy still
   applies. Count it, log one line, and leave `OL_POLICY_EXT_PRESENT` clear. A bad
   block never ends the join.
3. Walk the records with 64-bit arithmetic. Each record header (6 bytes) and value
   must fit inside `recordsLength`. Reject the block on:
   - a duplicate tag;
   - a known tag whose length is wrong (table in §2.4);
   - a `SIGNATURE` record that is not last.
4. On success, set `OL_POLICY_EXT_PRESENT`, then verify (§2.6).

### 2.4 Records

| Tag | Name | Length | Value |
|---|---|---|---|
| `0x0101` | `SIGNING_KEY` | 32 | Ed25519 public key |
| `0x0102` | `LUA` | 24 | Lua policy, below |
| `0x0103` | `ADMIN_UNLOCK` | 32 | below |
| `0x0104` | `ENDPOINTS` | 2..8192 | below |
| `0x01FF` | `SIGNATURE` | 64 | Ed25519 signature (§2.6) |

**`LUA` (24 bytes)**

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | flags: `OL_LUA_POLICY_WHITELIST` 0x1, `_SIGNATURE_REQUIRED` 0x2, `_UI_PUSH` 0x4, `_HOT_RELOAD` 0x8, `_DISABLE` 0x10; reserved bits: a sender MUST set them to 0; a receiver ignores bits it does not know (forward compatibility) |
| 4 | 4 | maxModuleBytes: largest pushed module; 0 = `OL_NET_UI_MODULE_MAX` (262 144); a larger value is clamped to it |
| 8 | 4 | maxTotalBytes: all pushed modules and constants together; 0 = `OL_NET_UI_TOTAL_MAX` (1 048 576); clamped the same way |
| 12 | 4 | instructionBudget: Lua VM instructions per sandbox callback; 0 = the client's default; the client may lower it, never raise it above its own maximum |
| 16 | 4 | memoryKiB: sandbox heap; 0 = the client's default; the same clamping |
| 20 | 4 | reserved = 0 |

**`ADMIN_UNLOCK` (32 bytes)**

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | scope: `OL_LUA_UNLOCK_LOCAL_SCRIPTS` 0x1, `OL_LUA_UNLOCK_UI_PUSH` 0x2 |
| 4 | 4 | reserved = 0 |
| 8 | 8 | notAfter: Unix seconds (UTC); the unlock lapses at this time |
| 16 | 16 | nonce: random bytes, so that two unlocks never sign the same body |

**`ENDPOINTS` (DC-1)**

```
u16 count (1..16)
count times:
    u8  nameLength (1..63)   name: [A-Za-z0-9_.-]
    u16 urlLength  (1..255)  url: UTF-8, scheme "wss://", no userinfo
```

The record must be exactly consumed. A name may appear once. A URL that is not
`wss://` makes the whole record invalid. These are the only remote endpoints a
plugin may reach through `OL_WS_ENDPOINT_SERVER` (chat.h), and only while this join
lasts. A server that announces nothing gives plugins no server endpoint. Nothing is
ever sent to a registry or browser.

### 2.5 Fingerprint

`fingerprint = hex(SHA-256(the 32 SIGNING_KEY bytes))`, which is 64 characters. The
fixed part's `keyFingerprint` (offset 36, 72 bytes) holds it, NUL-padded. A server
that sends a `SIGNING_KEY` must put this fingerprint there.

### 2.6 Signatures and trust (client)

Two signatures can be present. Both use the `SIGNING_KEY`, and both are optional.

| Signature | Message (bytes signed) | Where |
|---|---|---|
| legacy (v1) | body[0, 108) | after the fixed part, when `OL_POLICY_SIGNED` |
| extension | `"openloader.policy.v1"` (20 ASCII bytes, no NUL) ‖ body[0, P) | the `SIGNATURE` record value |

`P` is the body offset of the `SIGNATURE` record's tag. The signed bytes therefore
include the fixed part, the legacy signature, the script entries, the block header
(with the final `recordsLength`) and every record before the signature. The
extension signature is the only one that covers the script list and the records.

The client computes the flags in this order:

1. Clear `VERIFIED` (0x4), `KEY_TRUSTED` (0x8), `EXT_VERIFIED` (0x40).
2. If there is no `SIGNING_KEY`, stop. With no key there is nothing to verify.
3. If `hex(SHA-256(key)) != keyFingerprint` (the first 64 characters, the rest NUL),
   stop and log one line.
4. If `OL_POLICY_SIGNED` and the legacy signature verifies, set `VERIFIED`.
5. If a `SIGNATURE` record exists and verifies, set `EXT_VERIFIED`, and set
   `VERIFIED` as well. When the extension signature is present but fails, clear
   `VERIFIED` even if the legacy signature passed.
6. If `VERIFIED` and `keyFingerprint` is listed in the user's `OpenLoader.toml`
   `[server_policy] trusted_keys`, set `KEY_TRUSTED`. No key server, certificate
   authority or online lookup is ever used.

`getLuaPolicy().state`:

| state | when |
|---|---|
| `OL_LUA_POLICY_NONE` (0) | no policy, no block or no `LUA` record |
| `OL_LUA_POLICY_UNVERIFIED` (1) | a `LUA` record without `EXT_VERIFIED` |
| `OL_LUA_POLICY_VERIFIED` (2) | `EXT_VERIFIED`, key not pinned |
| `OL_LUA_POLICY_TRUSTED` (3) | `EXT_VERIFIED` and `KEY_TRUSTED` |

**Admin unlock** is honoured (and reported in `ol_lua_policy.unlockScope`) only when
all of these hold:

- the fixed part's flags have `OL_POLICY_ADMIN_UNLOCK` (0x10);
- the state is `TRUSTED`;
- an `ADMIN_UNLOCK` record exists;
- the client's clock is before `notAfter`.

The client re-checks `notAfter` at every use. The v1 `checkScript` (net.h) uses
the same rule: it answers OK for a script outside the list only when the unlock is
honoured **and** its scope includes `OL_LUA_UNLOCK_LOCAL_SCRIPTS`. v1.1 makes the v1
admin unlock actually reachable, because the key now travels in `SIGNING_KEY`. The
`OL_POLICY_ADMIN_UNLOCK` flag alone never unlocks anything.

### 2.7 Local script admission (`checkLuaScript`)

`openloader-lua` calls `checkLuaScript(name, sha256hex, signature)` before it
(re)loads any local script while joined. The client core decides in this order:

1. Not joined, or no `LUA` record: **OK** (local rules only).
2. `DISABLE`: **DENIED**, unless `LOCAL_SCRIPTS` unlock is honoured.
3. `WHITELIST`: **DENIED** unless (name, sha256) equals an entry of the type 16 script
   list (any `OL_SCRIPT_*` flags), or the `LOCAL_SCRIPTS` unlock is honoured.
4. `SIGNATURE_REQUIRED`: **DENIED** unless a `SIGNING_KEY` exists and `signature` is
   a valid Ed25519 signature by it over:

   ```
   "openloader.script.v1"  (20 bytes)  ‖  name NUL-padded to 64 bytes  ‖  SHA-256 of the script (32 raw bytes)
   ```

   The detached signature is 64 raw bytes. `openloader-lua` looks for it in
   `<script file>.sig` next to the script, or in the same plugin archive.
5. Otherwise **OK**.

Each DENIED records a detail line naming the rule, and `openloader-lua` logs exactly
one line per refused script. Hot reload while joined additionally needs
`OL_LUA_POLICY_HOT_RELOAD` and the script entry's `OL_SCRIPT_HOT_RELOAD`;
`openloader-lua` reads both through `getLuaPolicy` and `enumPolicyScripts`. A new
policy (a later type 16) replaces the old one at once. Scripts that are now denied
are unloaded, with rollback to the last allowed version where one exists.

## 3. Envelope type 18: pushed Lua UI updates

### 3.1 Opt-in and capability

Pushed code runs on the user's machine, so it is **off by default**:

- The user turns it on with the loader setting `[server_policy] allow_ui_push = true`.
- Only then does the client put `OL_NET_CLIENT_CAP_UI_PUSH` (0x4) into a
  `CLIENT_CAPS` record (`0x0020`, value u32) of its D2EM manifest, together with
  `OL_NET_CLIENT_CAP_POLICY_EXT` (0x1) and `OL_NET_CLIENT_CAP_LUA` (0x2).
- The record belongs to no digest group, so it never changes the environment hash.
- A D2EM parser skips tags it does not know, so a Wave 1 server ignores it.
- A server sends type 18 only to a client that advertised `UI_PUSH`, and only after
  type 8 accept and its type 16 policy.

### 3.2 Body layout

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `OLUP` (`4f 4c 55 50`) |
| 4 | 1 | version = 1 |
| 5 | 1 | op: `MODULE` 1, `CONSTANTS` 2, `UNLOAD` 3, `RESET` 4 |
| 6 | 2 | flags: `OL_NET_UI_FLAG_REPLACE` 0x1; other bits 0 |
| 8 | 4 | policyVersion: equals the policy in effect |
| 12 | 4 | updateId: same in every fragment of one update |
| 16 | 4 | totalLength: payload bytes of the whole update |
| 20 | 4 | offset: where this fragment's data goes in the payload |
| 24 | 64 | name: module name, NUL-padded; 1..63 of `[A-Za-z0-9_.]`, not starting with `.`; all zero for `RESET` |
| 88 | 32 | sha256: SHA-256 of the whole payload (raw bytes); all zero when totalLength is 0 |
| 120 | 64 | signature: Ed25519 (§3.4); all zero = unsigned; identical in every fragment |
| 184 | bodyLength − 184 | data: payload bytes [offset, offset + bodyLength − 184) |

`OL_NET_UI_PUSH_HEADER_SIZE` = 184. At most `OL_NET_UI_PUSH_DATA_MAX` = 65 333 data
bytes fit in one envelope.

Op rules:

- `UNLOAD` and `RESET` carry `totalLength = 0`, `offset = 0` and no data.
- `MODULE` payload: Lua 5.4 **source text**, UTF-8. A payload that starts with the
  Lua binary chunk signature `1b 4c 75 61` is rejected.
- `CONSTANTS` payload (§3.5): it replaces the whole constants table of the named
  group.

### 3.3 Reassembly (client)

The client keeps at most **one** update in flight per join.

1. Validate the header. On any failure, drop the envelope, count it and log one
   line. A bad type 18 never ends the join. The checks:
   - magic, version, op 1..4, flags ⊆ 0x1;
   - `policyVersion` equals the policy in effect;
   - the name rule;
   - `totalLength` within limits (§3.6);
   - `offset + dataLength ≤ totalLength`, in 64-bit arithmetic.
2. A fragment with `offset = 0` starts a new update. Its `updateId` must be greater
   than the last **admitted** update's id (§3.6); otherwise drop it as a replay.
   Starting a new update discards any unfinished one. The replay mark starts at 0
   for each join (each type 8 accept) and advances only when an update is
   admitted: an update that is discarded during reassembly or refused by §3.6
   does not advance it, so the server may resend the same `updateId`.
3. Every next fragment must have the same `updateId`, op, flags, policyVersion,
   totalLength, name, sha256 and signature, and `offset` = bytes received so far:
   fragments are contiguous and in order. Anything else discards the update.
4. The update is complete when the bytes received equal `totalLength`. A
   zero-length update is complete with its first fragment. The client then checks
   `SHA-256(payload) == sha256`; a mismatch discards the update.
5. An update not completed within 30 seconds of its first fragment is discarded.
   Leaving the join discards it too.

### 3.4 Push signature

```
message = "openloader.uipush.v1"  (20 bytes)
        ‖ u8 version ‖ u8 op ‖ u16 flags ‖ u32 policyVersion ‖ u32 updateId ‖ u32 totalLength
        ‖ name[64] ‖ sha256[32]                                    = 132 bytes
```

The fields are as in the header, little-endian. `offset` is not signed, because it
differs per fragment and the payload is bound by its SHA-256. The signature is
valid when it verifies with the policy's `SIGNING_KEY` and the policy's state
(§2.6) is at least `VERIFIED`. Then the client sets `OL_UI_PUSH_SIGNED`.

### 3.5 Constants payload

```
u32 count (0..OL_NET_UI_CONST_MAX = 1024)
count times:
    u8  type         1 BOOL, 2 INT, 3 NUMBER, 4 STRING, 5 COLOR
    u8  keyLength    1..63, key: [A-Za-z0-9_]
    u16 reserved     0
    u32 valueLength  BOOL 1 (0 or 1), INT 8 (int64), NUMBER 8 (IEEE 754 binary64), STRING 0..4096 (UTF-8), COLOR 4 (0xAARRGGBB)
    key bytes, then value bytes
```

The payload must be consumed exactly. Keys are unique. The sandbox exposes the table
read-only as `server.constants[name][key]`, where `name` is the update's name. A NaN
or infinite NUMBER is rejected.

### 3.6 Admission (client core)

The client raises `OL_EVENT_UI_PUSH` for a completed update only when **all** of these
hold. Otherwise it drops the update, counts it and logs one line:

1. `[server_policy] allow_ui_push = true`;
2. the join is accepted and a policy is in effect with `OL_POLICY_CAP_UI_UPDATE`
   (bit 2) and a `LUA` record with `OL_LUA_POLICY_UI_PUSH`;
3. for `MODULE` and `CONSTANTS` (pushed code and data), **always**:
   `OL_UI_PUSH_SIGNED` (the push signature verified, §3.4) **and** Lua policy
   state `TRUSTED` (the policy's `EXT_VERIFIED` signature is by a key pinned in
   the user's `[server_policy] trusted_keys`). This applies §1's rule: running
   pushed code is a permission, so it always needs trust. Then, additionally,
   either:
   - **(a) listed:** (name, hex(sha256)) equals a type 16 script entry that has
     `OL_SCRIPT_UI_SANDBOX` (0x2). This sets `OL_UI_PUSH_LISTED`; or
   - **(b) unlocked:** an honoured unlock (§2.6) with scope
     `OL_LUA_UNLOCK_UI_PUSH`.

   An unsigned push, or any push under a policy that is only `UNVERIFIED` or
   `VERIFIED`, is never admitted, whatever the list says. `SIGNATURE_REQUIRED`
   adds nothing here (pushes always need it); it governs local scripts (§2.7);
4. sizes:
   - `totalLength ≤` the `LUA` record's `maxModuleBytes` (after clamping) for
     `MODULE`;
   - `≤ OL_NET_UI_MAX_CONSTANTS_BYTES` (65 536) for `CONSTANTS`;
   - all held modules and constants together after the update stay
     `≤ maxTotalBytes`;
5. `MODULE` without `OL_NET_UI_FLAG_REPLACE` must not name a module already held.

`UNLOAD` and `RESET` are admitted on 1 and 2 alone, because they only remove. When
the join ends, everything pushed is unloaded. The event carries the reassembled
payload, valid during the callback, plus the op, updateId, name, sha256 and
`OL_UI_PUSH_*` flags. `openloader-lua` copies what it keeps.

### 3.7 Order with the policy

A new type 16 (a later `policyVersion`) discards any unfinished update. Held modules
whose admission no longer holds under the new policy are unloaded. `openloader-lua`
re-runs §3.6 rules 3 and 4 against the new policy for every held module.

## 4. Server guide (`d2rgs`, `server_ref`)

1. Build the v1 fixed part. Put `hex(SHA-256(publicKey))` in `keyFingerprint`, and
   leave `reserved` and the client-computed flags at 0. Set capabilities
   `OL_POLICY_CAP_UI_UPDATE` if you will push, `OL_POLICY_CAP_LUA` if you send a
   `LUA` record, and `OL_POLICY_CAP_ENDPOINTS` if you send `ENDPOINTS`.
2. Optionally set `OL_POLICY_SIGNED` and append `u16 64` plus the legacy signature
   over bytes 0..107, for Wave 1 clients.
3. Append the script entries. Pushed modules you want admitted as "listed" carry
   `OL_SCRIPT_UI_SANDBOX`.
4. Append the block header with `recordsLength` = the bytes of every record
   **including** the 70-byte `SIGNATURE` record. Then append the records in any
   order, with `SIGNATURE` last.
5. Sign `"openloader.policy.v1" ‖ body[0, P)` and write the signature as the last
   record's value.
6. Keep the whole body within `OL_NET_ENVELOPE_BODY_MAX` (65 517) and the block
   within 8 192 bytes.
7. To push, send type 18 fragments in order, each at most 65 333 data bytes, with
   a fresh, increasing `updateId` per update. Sign each update (§3.4) when you rely
   on rule 3(b) or `SIGNATURE_REQUIRED`.
8. The signing secret key stays on the server. The client never receives a secret,
   and no key server exists.

## 5. The read-only sandbox (`openloader-lua`)

Pushed modules never run in the plugin's own Lua state. Each join gets a separate
`lua_State` with these limits:

- **Loading.** `load` in text mode (`"t"`) only. Bytecode is refused.
- **Standard library.** Only `base` (without `dofile`, `loadfile`, `load`,
  `require`, `collectgarbage` except `"count"`, `rawset` on protected tables,
  `getmetatable`/`setmetatable` on protected tables), `string` (without `dump`),
  `table`, `math` and `utf8`. No `io`, `os`, `package`, `debug` or `coroutine` that
  crosses a callback.
- **Modules.** A module reaches another pushed module only through the sandbox's
  `require(name)`, which returns held modules by name.
- **Bindings: read and draw only.**
  - Queries of `client_world.h`, `world_view.h`, `strings_ui.h` formatting and
    `ui_ext.h` reads.
  - Drawing into overlays and panels **the sandbox created**.
  - Automap markers and labels of the sandbox's own layer.
  - Observe-only listeners.
- **Never bound.**
  - Chat send.
  - Net channels, WebSockets and HTTP.
  - Config or file writes.
  - Input decisions that consume or rewrite.
  - Item actions, `hooks.h` and `research.h`.
  - Any other plugin's objects.
- **Limits.** An instruction budget per callback (`debug.sethook` count hook, set
  from the host side) and a heap cap (a counting `lua_Alloc`), both from the
  `LUA` record within the client's own maxima. A module that exceeds either is
  disabled until its next update, with one log line.
- **Constants.** `server.constants` is read-only; writes raise a Lua error inside
  the sandbox.
- **Lifetime.** Everything the sandbox created is removed when a module unloads, on
  `RESET` and when the join ends.

## 6. Test vectors

These use the RFC 8032 §7.1 "TEST 1" key, which is public test data:

- secret key `9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60`
- public key `d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a`

Its fingerprint, `hex(SHA-256(publicKey))`, is
`21fe31dfa154a261626bf854046fd2271b7bed4b6abe45aa58877ef47f9721b9`.

### 6.1 A type 16 body with the extension (464 bytes)

- **Fixed part:**
  - flags = `0x2` (`SIGNED`);
  - capabilities = `0x14` (`UI_UPDATE`, `LUA`);
  - policyVersion = 7, factsVersion = 0, maxFrameSize = 4096;
  - wireProfile = 0, scriptCount = 1, reserved = 0;
  - keyFingerprint = the fingerprint above.
- **Legacy signature**, at body offset 108 after `u16 64`:
  `e8e2b7518d949ce0f0adfe158eb5083c0b8205e405aeedb8a958cb44325eb407aea59a05248453a79d610af33dbbff15ccebb29061e105fb9dc910ca136c810a`.
- **One script entry:** flags = `0x3`, name = `hud_main`, sha256 =
  `0bbea37bd61c7f0870d517cc23673dff8433cb3ab4f90dda96052cede35d18e1`. That is the
  SHA-256 of `return { title = "HUD" }\n` (25 bytes).
- **Extension at E = 314**, with recordsLength = 138:
  - `SIGNING_KEY`;
  - `LUA`: flags `0x5` (`WHITELIST`, `UI_PUSH`), maxModuleBytes 65 536,
    maxTotalBytes 262 144, the rest 0;
  - `SIGNATURE` at P = 394.
- **Extension signature:**
  `386e3358f90176161b2247ee2cb9589ddfbb7bdd6e281fc739994d019e3555380bcbb4a1666b1f1d71de3990168d0782f1258eeb6b83f5326c73515c43cebb0e`.

```
0000  0200000014000000000000000700000000000000001000000000000001000000
0020  0000000032316665333164666131353461323631363236626638353430343666
0040  6432323731623762656434623661626534356161353838373765663437663937
0060  3231623900000000000000004000e8e2b7518d949ce0f0adfe158eb5083c0b82
0080  05e405aeedb8a958cb44325eb407aea59a05248453a79d610af33dbbff15cceb
00a0  b29061e105fb9dc910ca136c810a030000006875645f6d61696e000000000000
00c0  0000000000000000000000000000000000000000000000000000000000000000
00e0  0000000000000000000000000000000000003062626561333762643631633766
0100  3038373064353137636332333637336466663834333363623361623466393064
0120  64613936303532636564653335643138653100000000000000004f4c50580100
0140  00008a000000010120000000d75a980182b10ab7d54bfed3c964073a0ee172f3
0160  daa62325af021a68f707511a0201180000000500000000000100000004000000
0180  00000000000000000000ff0140000000386e3358f90176161b2247ee2cb9589d
01a0  dfbb7bdd6e281fc739994d019e3555380bcbb4a1666b1f1d71de3990168d0782
01c0  f1258eeb6b83f5326c73515c43cebb0e
```

Expected client result:

- **Without the key pinned:** `VERIFIED`, `EXT_PRESENT` and `EXT_VERIFIED` are set,
  and the Lua state is `VERIFIED`. `checkLuaScript("hud_main", "0bbea3…18e1", NULL)`
  is OK; any other script is DENIED (`WHITELIST`).
- **With the fingerprint in `trusted_keys`:** `KEY_TRUSTED` is set as well, and the
  state is `TRUSTED`.

### 6.2 A type 18 update (209 bytes, one fragment)

The update is op `MODULE`, flags 0, policyVersion 7, updateId 1, totalLength 25,
offset 0, name `hud_main`, with the payload above. The push signature, over the
132-byte message of §3.4, is
`1af1c33947f578fd5e8962de0e6d780978d151cae94f2a61bce01b1ace199beb5dd42e643334cb9d9b06f9fc6b9436aafb94f9d769417c683561a6dac4a4ef0b`.

```
0000  4f4c555001010000070000000100000019000000000000006875645f6d61696e
0020  0000000000000000000000000000000000000000000000000000000000000000
0040  0000000000000000000000000000000000000000000000000bbea37bd61c7f08
0060  70d517cc23673dff8433cb3ab4f90dda96052cede35d18e11af1c33947f578fd
0080  5e8962de0e6d780978d151cae94f2a61bce01b1ace199beb5dd42e643334cb9d
00a0  9b06f9fc6b9436aafb94f9d769417c683561a6dac4a4ef0b72657475726e207b
00c0  207469746c65203d202248554422207d0a
```

Expected results with the policy of §6.1:

- **Admitted** with `OL_UI_PUSH_LISTED | OL_UI_PUSH_SIGNED` when the user's
  `OpenLoader.toml` has both settings below. The push signature verifies, the
  policy state is `TRUSTED` (the key is pinned), and `hud_main` is listed with
  `OL_SCRIPT_UI_SANDBOX`.

  ```toml
  [server_policy]
  allow_ui_push = true
  trusted_keys = [
      "21fe31dfa154a261626bf854046fd2271b7bed4b6abe45aa58877ef47f9721b9",
  ]
  ```

- **Dropped**, with one log line, when `trusted_keys` lacks the fingerprint (state
  `VERIFIED` only), when `allow_ui_push` is not `true`, or when the 64 signature
  bytes at offset 120 are zeroed (unsigned), even though `hud_main` is listed.

### 6.3 A detached local-script signature

Signing `"openloader.script.v1" ‖ "hud_main"` (NUL-padded to 64) `‖ SHA-256` (raw)
with the same key gives:
`dcd6a60d32e6fa9b9a3fb5eb5a58952dc5ba07644ee6f0da6b21bd0b9d28b4f760bf3df760066f7271db88ece93b41da86c71c9c58d7aa90ece1a50a8455f709`.

## 7. Compatibility summary

- **Wave 1 clients** ignore the block and type 18 (type 18 is joined-state and
  unknown to them, so it is dropped and counted). They still read the v1 fixed part,
  legacy signature and script list exactly as before.
- **Wave 1 servers** never send the block or type 18, and ignore `CLIENT_CAPS`.
- **v1.1 clients** without a block behave exactly like Wave 1 for the policy, and
  report Lua state `NONE`.
- **`net.h` ABI.** No v1 field, value or size changes. The four new table functions
  are trailing (`OL_NET_API_V1_1_SIZE` = 176 on 64-bit), and `ol_lua_policy` (72)
  and `ol_event_ui_push` (144) are new.
