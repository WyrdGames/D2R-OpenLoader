# Wire profiles

A wire profile selects the byte layout of vitals messages (life, mana, stamina
updates) exchanged between client and server during a joined session. The
profile is chosen **only by the handshake**, never clamped, and never changed
mid-join. See also [d2rl-envelope.md](d2rl-envelope.md) and
[d2em-manifest.md](d2em-manifest.md).

## Defined profiles

| Id | Name | Constant | Description |
|----|------|----------|-------------|
| 0 | Vanilla | `OL_WIRE_PROFILE_VANILLA` | The game's own message layouts for vitals (bit-packed, variable width) |
| 1 | Aligned vitals | `OL_WIRE_PROFILE_ALIGNED_VITALS` | Byte-aligned 32-bit fields for life, mana, stamina |

Values are never reused. Future profiles are additive (new id, new constant).

## Profile selection (the ONLY way)

1. The client fills `ol_direct_join_request.wireProfile` with the profile it
   offers (one per join attempt).
2. The client's D2EM manifest (type 7 fragments) encodes the profile in the
   **CONTRACT group** (group id 1, name `contract`). The CONTRACT digest is
   the SHA-256 of:
   - 1 byte: `0x01` (the contract version tag)
   - 1 byte: the wire profile id (`0x00` for VANILLA, `0x01` for ALIGNED_VITALS)
   - 4 bytes LE: the core protocol version (`OL_API_VERSION`)
3. The server compares the client's CONTRACT digest against its own.
4. **Type 8 accept** (empty body): selects exactly the profile the client
   offered. No body means no server-side override.
5. **Type 9 refuse** naming the `contract` group: the profiles do not match.
   The connection closes.

There is no negotiation, fallback or clamping. A client that offers VANILLA
joins only servers that accept VANILLA; a client that offers ALIGNED_VITALS
joins only servers that accept ALIGNED_VITALS.

**Clarification (S1A-R nit):** A wire-profile mismatch is encoded as a
CONTRACT group digest mismatch in the D2EM manifest. Because the profile id
is an input to the CONTRACT digest, a server that expects a different profile
sees a CONTRACT digest mismatch and sends a type 9 refuse with group
`contract`, the expected digest and the actual digest. The refuse does not
carry the profile id directly; the receiver infers from the group name that
the profile was the reason.

## ServerPolicy echo

After the handshake, a type 16 ServerPolicy echoes the selected profile in
`ol_server_policy.wireProfile`. If the echo differs from the profile selected
by the handshake, the client ends the join (protocol error). The echo is a
consistency check only; it does not change the selection.

## Enforcement

A message that does not fit the selected profile is a protocol error that ends
the join. Neither side clamps values to fit: the sender must format according
to the profile, and the receiver validates strictly. This is deliberate: a
mixed-profile join would cause silent data corruption in vitals.

## Vitals layout per profile

### Vanilla (id 0)

The game's own vitals messages use a bit-packed layout where life, mana and
stamina fields are variable-width. The exact bit widths are determined by the
game version and are outside the scope of this specification; they are the
layouts the game would use without the open loader.

### Aligned vitals (id 1)

Vitals messages use byte-aligned 32-bit signed little-endian fields:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 4 | life (signed LE, fixed point x256) |
| 4 | 4 | lifeMax (signed LE, fixed point x256) |
| 8 | 4 | mana (signed LE, fixed point x256) |
| 12 | 4 | manaMax (signed LE, fixed point x256) |
| 16 | 4 | stamina (signed LE, fixed point x256) |
| 20 | 4 | staminaMax (signed LE, fixed point x256) |

Total: 24 bytes. All values are signed 32-bit fixed point (x256) matching the
`ol_unit_snapshot` layout in `host/backend/units.h`.
