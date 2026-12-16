# d2rgs integration guide

This guide is for d2rgs maintainers. OpenLoader clients need four server-side
changes, and this guide walks through each one:

1. [The 0xd0 handshake](#1-the-0xd0-handshake): reassemble the client's
   manifest, compare it with the server's own, then accept or refuse.
2. [Declared facts](#2-declared-facts): send timers, stats, costs, hits and
   deaths as the server computed them (envelope type 17).
3. [ServerPolicy and the Lua TLVs](#3-serverpolicy-and-the-lua-tlvs): tell the
   client what this server allows, signed with the server's key (type 16 and
   its `OLPX` extension block).
4. [Pushed UI](#4-pushed-ui-type-18): send Lua UI modules and constants to
   clients that opted in (type 18).

A server can adopt them in this order, and each step works without the later
ones. A server with none of them still plays with OpenLoader clients, which
then show what they see locally. Unchanged clients never see a 0xd0 message
they did not ask for.

The byte layouts are specified in the design docs. This guide does not
restate them:

| Topic | Spec |
|---|---|
| Envelope | [d2rl-envelope.md](../design/d2rl-envelope.md) |
| Manifest and groups | [d2em-manifest.md](../design/d2em-manifest.md) |
| Wire profiles and the CONTRACT group | [wire-profiles.md](../design/wire-profiles.md) |
| Facts | [facts-wire.md](../design/facts-wire.md) |
| Policy | [serverpolicy.md](../design/serverpolicy.md) |
| Policy extension and type 18 | [lua-ui-push.md](../design/lua-ui-push.md) |

The reference implementation is `backend/server_ref`, header
`<openloader/server_ref/d2rgs.h>`. Its encoders produce the byte-exact test
vectors of lua-ui-push.md §6. The conformance suite feeds their output to the
real client receivers. A d2rgs port can link the library, or reimplement it
and test against the same vectors and round trips (see [Testing](#testing)).

## 0. Plumbing: game message 0xd0

All OpenLoader traffic rides on one game message id, **`0xd0`**. Each message
carries one D2RL envelope: a 21-byte header and a body of up to 65 517 bytes.
The server needs two things:

- **Receive.** Hand every 0xd0 message from a client to that client's session
  object, as is. Do not interpret anything else as OpenLoader traffic.
- **Send.** Write the session's frames to that client as 0xd0 messages, in the
  order the session produced them. The frames already start with the `0xd0`
  byte.

In `server_ref`, `ServerSession` is the session object. Its `Sink` callback is
where the server writes:

```cpp
using namespace openloader::server_ref;

d2rgs::ServerSession session(config, [&](const d2rgs::Bytes& frame) {
    connection.sendRaw(frame.data(), frame.size());  // the server's own socket path
});
// For every 0xd0 message from this client:
session.onFrame(message, messageLength);
```

A malformed envelope is dropped and counted (`framesDropped()`), and it never
ends a join. The session is not thread-safe: use one session per client, on
the thread that owns that client's connection.

## 1. The 0xd0 handshake

**What changes.** When a client joins, it sends its D2EM v3 manifest in
type 7 fragments before it enters the game. The server reassembles the
manifest and compares each group digest with its own. It then sends type 8
(accept, empty body) or type 9 (refuse). The refuse body names the first
mismatched group, with the expected and actual digests in hex. After a
refuse, close the connection.

**Expected groups.** The server computes its digests the same way the
client does, from its own environment. The `contract` group (id 1) is
required. Its digest is `SHA-256(0x01, wireProfile, u32 LE apiVersion)`
(`d2rgs::contractDigest`). The other groups (`excel_code`, `excel_table`,
`mod`, `setting`, `shared_plugin`, `memory_patch`) are optional per server:
the server lists only the groups it enforces, and the client's other groups
are not compared.

```cpp
d2rgs::SessionConfig config;
config.expected[1] = {"contract", d2rgs::contractDigest(OL_WIRE_PROFILE_VANILLA)};
config.expected[4] = {"mod", modDigest};  // only if this server enforces it
```

**Rules the session applies.**

- Fragments carry `total` and `offset`. Duplicate bytes are discarded. A
  fragment with a different `total` starts a new manifest. A `total` above
  65 536 is dropped.
- A manifest that does not parse is dropped and counted. The client times
  out by its own rules.
- `CLIENT_CAPS` (TLV `0x0020`, u32 LE) comes from v1.1 clients. Keep the
  value (`clientCaps()`), because pushed UI (§4) depends on
  `OL_NET_CLIENT_CAP_UI_PUSH`. A Wave 1 client sends no `CLIENT_CAPS`, which
  counts as 0.
- On accept, the session sends the policy right away, if the server has one
  (§3).
- The client's own type 16 (client capabilities) is not read by this layer.
  It is dropped and counted.

**The wire profile.** The policy echoes the profile the CONTRACT digest
selected (`wireProfile`). A client whose echo does not match leaves the join.
See wire-profiles.md.

## 2. Declared facts

**What changes.** The server tells each joined client about things only the
server knows exactly, at the frame it knows them:

| Kind | `key` | `value` |
|---|---|---|
| `OL_FACT_STATE_END` (1) | stateId | end frame, or 0 when the state was cleared; a state with no end frame (an aura, a passive) is not declared when set |
| `OL_FACT_COOLDOWN_END` (2) | skillId | end frame, or 0 when the skill is ready |
| `OL_FACT_STAT` (3) | statId (`layer` = stat layer) | the stat |
| `OL_FACT_SKILL_COST` (4) | skillId | mana cost, fixed point |
| `OL_FACT_HIT` (5) | skillId | damage, fixed point |
| `OL_FACT_DEATH` (6) | 0 | killer unit id (`layer` = killer type) |

Every record names the unit it is about (`unitType` 0..5, `unitId`) and the
server frame it describes. The client applies the records to its world view:
buff timers, cooldowns, tooltips and damage numbers then show the server's
values. Each value it changes carries the `DECLARED` flag.

**When to send.** Send facts only after the accept, and only when the
policy says so (`factsVersion` ≠ 0, `OL_POLICY_CAP_FACTS`). Send one type 17
frame per game frame and client, holding that frame's records in the order
they happened. A frame holds at most `(65 517 − 8) / 20` = 3 275 records.
`encodeFactsBodies` splits a larger set.

**Where the facts come from.** Raise a fact where the server already applies
the change: a state set or expired, a cooldown started or ended, a stat
written, a skill cost paid, a hit's damage settled, a unit's death. In
`server_ref`, each of those code paths calls `Observer::onFact`.
`FactsRelay` collects one game's facts during the frame and sends them to
every attached session at `onFrameEnd`:

```cpp
d2rgs::FactsRelay relay(game);
server.addObserver(&relay);
relay.attach(&session);  // after the session accepted the client
// ... server.stepFrame(game) raises facts, and the relay sends one frame per session
```

**Which clients get what.** By default, send a client the facts about the
units it can see. A server that wants to hide information sends fewer facts.
The client falls back to what it sees, so fewer facts never break anything.

**Validation on the client** (facts-wire.md): a wrong version, a record past
the body, an unknown kind or a bad unit type drops the whole frame and counts
it. A bad frame never ends the join.

## 3. ServerPolicy and the Lua TLVs

**What changes.** Right after the accept, the server sends one type 16 body.
The body states:

- what the server does (`capabilities`: plugin channel, facts, UI update,
  Lua, endpoints, dev tools);
- the facts version and the largest frame it accepts;
- the wire profile echo;
- the scripts it lists, as `(name, sha256, flags)` entries;
- in the v1.1 `OLPX` extension block, these records:
  - `SIGNING_KEY`: the Ed25519 public key that signs this block and the
    pushes;
  - `LUA`: the Lua policy. Its flags are `WHITELIST`, `SIGNATURE_REQUIRED`,
    `UI_PUSH`, `HOT_RELOAD` and `DISABLE`, plus size, instruction and memory
    budgets;
  - `ADMIN_UNLOCK`: optional. It lets local scripts or signed pushes outside
    the list run, until `notAfter`;
  - `ENDPOINTS`: the named `wss://` endpoints that plugins may connect to
    through `chat.h` WebSockets (the DC-1 rule: no other remote host is
    allowed);
  - `SIGNATURE`: always last. It signs `"openloader.policy.v1" ‖ body[0, P)`.

A later type 16 replaces the policy for the rest of the join
(`ServerSession::sendPolicy`).

```cpp
d2rgs::PolicyConfig policy;
policy.capabilities = OL_POLICY_CAP_FACTS | OL_POLICY_CAP_UI_UPDATE;
policy.factsVersion = 1;
policy.wireProfile = OL_WIRE_PROFILE_VANILLA;
policy.scripts.push_back({OL_SCRIPT_UI_SANDBOX, "hud_theme", hudThemeSha256Hex});
policy.extension = true;
policy.lua = d2rgs::LuaPolicy {OL_LUA_POLICY_WHITELIST | OL_LUA_POLICY_UI_PUSH, 65536, 262144, 1000000, 4096};
policy.endpoints.push_back({"events", "wss://events.example.invalid/feed"});

config.policy = policy;
config.signingSeed = serverSecretSeed;  // 32 bytes, kept on the server
```

`buildPolicyBody` does the following:

- it clears the bits only the client may set (`PRESENT`, `VERIFIED`,
  `KEY_TRUSTED`, `EXT_*`);
- it adds `OL_POLICY_CAP_LUA` and `OL_POLICY_CAP_ENDPOINTS` from the records
  present, and `OL_POLICY_CAP_DEV_TOOLS` (`1ULL << 6`) when
  `d2rgs::PolicyConfig::allowDevTools` is `true`;
- it writes the key fingerprint, `hex(SHA-256(publicKey))`;
- it orders the records with `SIGNATURE` last, and signs.

Without a key, it sends no `SIGNING_KEY` and no `SIGNATURE`. Asking for
`OL_POLICY_SIGNED` without a key is `OL_ERR_INVALID_ARG`.

**Dev tools (`OL_POLICY_CAP_DEV_TOOLS`).**

- `OL_POLICY_CAP_DEV_TOOLS` (`1ULL << 6`) in `ServerPolicy.capabilities` is the
  server-operator switch for client-side dev tools (console execution, debug
  mode, and `OL_PLUGIN_FLAG_DEV_TOOL` plugins).
- `d2rgs::PolicyConfig::allowDevTools` defaults to `false` so production
  `ServerManaged` servers keep dev tools off by default. Dev or staging servers
  opt in explicitly by setting `policy.allowDevTools = true`.
- On the client, `JoinSession::serverAllowsDevTools()` reflects this bit and
  fails closed (`false`) whenever the client is disconnected, has not received
  a `ServerPolicy`, or `OL_POLICY_CAP_DEV_TOOLS` is clear. Calling
  `Core::BindJoinSession(session)` (or registering
  `JoinSession::setDevToolsPolicyCallback(...)` directly) propagates join,
  policy-update, and leave transitions straight to
  `Core::SetServerPolicyOverride(...)`. Because offline `OL_SERVICE_NET` serves
  `OfflineNetTable()`, hosts using `olnet::JoinSession` bind it with
  `Core::BindJoinSession`.
- `OL_PLUGIN_FLAG_DEV_TOOL` skipping runs at plugin activation/load time (when
  `allowDevTools == 0` or `OL_POLICY_ALLOW_DEV_PLUGINS` is clear).
  Server-managed realms should pass `ol_host_attach_info::sessionPolicy`
  (`OL_SESSION_MODE_SERVER_MANAGED`, `allowDevTools = 0`) at attach time so dev
  plugins never load, while a mid-session `d2rgs` join immediately locks down
  `isDebugModeEnabled` and `executeConsoleCommand` for the duration of the
  joined session (already-loaded plugins remain loaded until restart/unload).
- Local client configuration (`OpenLoader.toml`) is strictly tighten-only: a
  client may further restrict or disable dev tools locally, but can never
  weaken a server operator's OFF setting.

**Keys and trust.**

- The secret seed never leaves the server.
- There is no key server. The client verifies the block with the key the
  block carries (`VERIFIED`). It trusts the policy only when the user pinned
  that key in the local configuration (`KEY_TRUSTED`, Lua state `TRUSTED`;
  lua-ui-push.md §2.6). Lua permissions, pushed UI among them, need a trusted
  policy, so publish the fingerprint where players can check it.
- Rotating the key means sending a policy with the new key. Users who pinned
  the old key must pin the new one.
- With `OL_LUA_POLICY_SIGNATURE_REQUIRED`, local scripts need a detached
  signature by the policy key. The server operator signs each approved
  script, `scriptSignedMessage(name, sha256)`, and ships the `.sig` files.

**Wave 1 clients** ignore the extension block. If the server also wants them
to verify the fixed part, it sets `OL_POLICY_SIGNED`, and the legacy
signature over bytes 0..107 is appended before the scripts.

**Limits.** The whole body is at most 65 517 bytes, and the block at most
8 192 bytes.

## 4. Pushed UI (type 18)

**What changes.** A server can push Lua UI modules and constants to a
client. The client runs them in the read-only UI sandbox of `openloader-lua`:
they can draw and read, but not act on the game. Each update is one of four
operations:

| Op | Payload |
|---|---|
| `MODULE` (1) | Lua 5.4 source text, never bytecode; `REPLACE` swaps a loaded module of the same name |
| `CONSTANTS` (2) | a typed key/value table (`ConstantsBuilder`: bool, int, number, string, colour) |
| `UNLOAD` (3) | none; unloads module `name` |
| `RESET` (4) | none; unloads every pushed module and constant |

**Gates.** All of these must hold, or the server must not push:

1. The client advertised `OL_NET_CLIENT_CAP_UI_PUSH` in `CLIENT_CAPS`. This
   means the user allowed pushed UI (`[server_policy] allow_ui_push`).
2. The policy has `OL_POLICY_CAP_UI_UPDATE`, and its `LUA` record has
   `OL_LUA_POLICY_UI_PUSH`.
3. The client has accepted the join and received the policy.

`ServerSession::pushUi` checks all three. It returns `OL_ERR_WRONG_PHASE`
before the accept, and `OL_ERR_DENIED` when gate 1 or 2 fails. The client
checks them again, so a push that skips them is dropped on arrival.

**Admission on the client** (lua-ui-push.md §3.6). The client admits a
`MODULE` or `CONSTANTS` update only when all of these hold:

1. **It is signed.** The push signature verifies with the policy's
   `SIGNING_KEY`. The signature covers a 132-byte message
   (`uiPushSignedMessage`): `"openloader.uipush.v1"`, the version, op, flags,
   policy version, update id, total length, name and payload SHA-256.
2. **The policy is trusted.** The policy's own signature is by a key the user
   pinned (`[server_policy] trusted_keys`). An unsigned push, or a push under
   a policy that is only verified but not pinned, is never admitted.
3. **It is listed or unlocked.** Either its `(name, sha256)` is in the
   policy's script list with `OL_SCRIPT_UI_SANDBOX`, or an honoured
   `ADMIN_UNLOCK` with `UI_PUSH` scope is in force.

`UNLOAD` and `RESET` need only the gates above, because they only remove.
In practice:

- always push with a signing key (`SessionConfig::signingSeed`);
- publish the key's fingerprint, so players can pin it;
- list every module you push.

```cpp
d2rgs::UiUpdate update;
update.op = OL_NET_UI_OP_MODULE;
update.name = "hud_theme";
update.payload.assign(luaSource.begin(), luaSource.end());
uint32_t id = 0;
if (session.pushUi(update, &id) == OL_OK) { /* sent as one or more type 18 frames */ }
```

**Rules.**

- `updateId` increases within a join. The session assigns it.
- An update larger than one body is split into fragments of at most 65 333
  data bytes each, sent in order. The client reassembles them, checks the
  hash, then admits.
- Push only after the policy that lists the module. A later policy may add
  modules.
- `RESET` on a new policy is a good habit when the module list shrinks.

## Testing

`tests/conformance/gameplay` holds the checks a port should pass:

- **`d2rgs_wire_test.cpp`** checks the encoders against the published vectors
  (lua-ui-push.md §6.1, §6.2 and §6.3). It also checks policy rules (client
  bits cleared, record order, limits), push admission, constants encoding,
  facts splitting and the refuse body.
- **`roundtrip_test.cpp`** connects a `ServerSession` to the real client
  `JoinSession` (`services/net`) and `ReplicationService`
  (`services/replication`). It covers:
  - a manifest that matches and one that does not;
  - the policy echo;
  - facts from a running `server_ref` game, through the client into
    replication;
  - pushes ignored by a Wave 1 client.

A port that reimplements the encoders can swap them in behind these tests.
The receivers do not change.

## Checklist

- [ ] 0xd0 messages from a client reach its session, and the session's frames
      reach that client in order.
- [ ] The server's group digests, at least `contract`, are computed like the
      client's, and a refuse closes the connection.
- [ ] Facts are raised where the server applies the change, and sent once per
      frame after the accept, only with `factsVersion` ≠ 0.
- [ ] The policy is sent right after the accept, signed, with the extension
      block when Lua, endpoints or pushes are in use.
- [ ] The signing seed is stored only on the server, and approved scripts are
      listed (and signed, when `SIGNATURE_REQUIRED` is set).
- [ ] Pushes go only to clients with `UI_PUSH`, under a policy that allows
      them, with increasing update ids.
- [ ] The conformance suite passes against the port's encoders.
