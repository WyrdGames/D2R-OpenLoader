# ServerPolicy (envelope type 16)

The server sends a ServerPolicy to the client after the handshake is accepted
(type 8), announcing what capabilities the server offers and what scripts are
approved for the join session. The client may also send a type 16 to announce
its own capabilities (the CLIENT_CAPS TLV in the D2EM manifest covers the
same ground, so the client type 16 is currently reserved).

See [d2rl-envelope.md](d2rl-envelope.md) for the envelope format and
[wire-profiles.md](wire-profiles.md) for the wire-profile echo.

## Body layout

The type 16 body is the wire encoding of `ol_server_policy` followed by the
script list:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | flags (LE): `OL_POLICY_*` bits |
| 4 | 8 | capabilities (LE): `OL_POLICY_CAP_*` bits |
| 12 | 4 | policyVersion (LE) |
| 16 | 4 | factsVersion (LE): declared-facts frame version; 0 = none |
| 20 | 4 | maxFrameSize (LE): largest envelope the server accepts |
| 24 | 4 | wireProfile (LE): echo of the handshake-selected `OL_WIRE_PROFILE_*` |
| 28 | 4 | scriptCount (LE) |
| 32 | 4 | reserved (LE): must be 0 |
| 36 | 72 | keyFingerprint: SHA-256 hex of the signing key (NUL-padded) |
| 108 | varies | signature (present only when `OL_POLICY_SIGNED` is set) |
| after signature | varies | script entries (`scriptCount` of them) |

### Signature (when OL_POLICY_SIGNED)

| Offset | Size | Field |
|--------|------|-------|
| 0 | 2 | signatureLength (LE) |
| 2 | signatureLength | Ed25519 signature over the policy bytes 0..107 |

### Script entry

Each script entry:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | flags (LE): `OL_SCRIPT_*` bits |
| 4 | 64 | name: module name (NUL-padded) |
| 68 | 72 | sha256: 64 lowercase hex digits of the script content (NUL-padded) |

### Capability bits (`OL_POLICY_CAP_*`)

| Bit | Constant | Meaning |
|---|---|---|
| 0 | `OL_POLICY_CAP_PLUGIN_CHANNEL` (`1ULL << 0`) | Server supports the plugin channel (envelope types 1..5). |
| 1 | `OL_POLICY_CAP_FACTS` (`1ULL << 1`) | Server sends declared-facts frames (envelope type 17). |
| 2 | `OL_POLICY_CAP_UI_UPDATE` (`1ULL << 2`) | Server may send pushed Lua UI updates (envelope type 18). |
| 3 | `OL_POLICY_CAP_SCRIPT_RELOAD` (`1ULL << 3`) | Server allows hot-reloading listed scripts while joined. |
| 4 | `OL_POLICY_CAP_LUA` (`1ULL << 4`) | The v1.1 `OLPX` extension block carries a `LUA` record. |
| 5 | `OL_POLICY_CAP_ENDPOINTS` (`1ULL << 5`) | The v1.1 `OLPX` extension block carries an `ENDPOINTS` record. |
| 6 | `OL_POLICY_CAP_DEV_TOOLS` (`1ULL << 6`) | Server operator explicitly enabled client-side dev tools. |

`OL_POLICY_CAP_DEV_TOOLS` defaults **OFF** for production `ServerManaged` servers; dev/staging servers opt in explicitly by setting bit 6. On the client, `JoinSession::serverAllowsDevTools()` fails closed (`false`) whenever disconnected, before a `ServerPolicy` arrives, or when bit 6 is clear. Hosts using `olnet::JoinSession` wire live transitions to the core via `Core::BindJoinSession(session)` (or `JoinSession::setDevToolsPolicyCallback(...)` directly), propagating join, policy-update, and leave transitions to `Core::SetServerPolicyOverride(...)` (offline `OL_SERVICE_NET` serves `OfflineNetTable()`).

`OL_PLUGIN_FLAG_DEV_TOOL` gating runs at plugin activation/load time (skipped when `allowDevTools == 0` or `OL_POLICY_ALLOW_DEV_PLUGINS` is clear); server-managed realms should pass `ol_host_attach_info::sessionPolicy` (`OL_SESSION_MODE_SERVER_MANAGED`, `allowDevTools = 0`) at attach time so dev plugins never load, while a mid-session `d2rgs` join immediately locks down `isDebugModeEnabled` and `executeConsoleCommand` for the duration of the joined session (already-loaded plugins remain loaded until restart/unload). Enforcement against local `OpenLoader.toml` settings (`[core] allow_dev_tools`, `[core] test_harness`) is strictly **tighten-only**: local configuration may disable dev tools when the server permits them, but can never override or weaken a server operator's OFF setting.

## Trust model

**ServerPolicy trust is local.** The only way a signing key is trusted is when
its SHA-256 fingerprint is pinned in the user's `OpenLoader.toml`:

```toml
[server_policy]
trusted_keys = [
    "abcdef0123456789...",
]
```

No key server, no certificate authority and no online lookup is ever contacted.
The user decides which keys to trust.

### Verification

1. If `OL_POLICY_SIGNED` is not set, `OL_POLICY_VERIFIED` and
   `OL_POLICY_KEY_TRUSTED` are always clear.
2. If signed, the core verifies the Ed25519 signature over bytes 0..107 of the
   body. On success, `OL_POLICY_VERIFIED` is set.
3. If verified, the core looks up `keyFingerprint` in the `trusted_keys` list.
   On match, `OL_POLICY_KEY_TRUSTED` is set.
4. The admin-unlock bit (`OL_POLICY_ADMIN_UNLOCK`) is honoured only when both
   `OL_POLICY_VERIFIED` and `OL_POLICY_KEY_TRUSTED` are set. Otherwise the
   unlock is ignored and only scripts in the hot-reload list are allowed.

## Wire-profile echo

`wireProfile` must echo the profile selected by the handshake
([wire-profiles.md](wire-profiles.md)). If it differs, the client ends the
join (protocol error).

## Script checking

`ol_net_api.checkScript(name, sha256)` returns `OL_OK` when:
- The name + sha256 pair is in the script list, **or**
- `OL_POLICY_ADMIN_UNLOCK` is active (verified + trusted).

Otherwise `OL_ERR_DENIED`.
