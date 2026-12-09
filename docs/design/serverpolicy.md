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
