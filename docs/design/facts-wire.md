# Declared-facts wire format (envelope type 17)

The core's declared-facts receiver validates type 17 frames from the server,
applies each record to the client world and raises `OL_EVENT_FACT` per record.
See also [d2rl-envelope.md](d2rl-envelope.md) for the envelope and
[wire-profiles.md](wire-profiles.md) for the wire profile that governs
message layouts.

## Frame layout

A type 17 envelope body contains one facts frame:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 2 | version (LE): the facts frame version; must match `ol_server_policy.factsVersion` |
| 2 | 4 | serverFrame (LE): the server's game frame counter |
| 6 | 2 | recordCount (LE): number of fact records in this frame |
| 8 | varies | records: `recordCount` consecutive fact records |

## Fact record layout

Each record is 20 bytes, fixed size:

| Offset | Size | Field |
|--------|------|-------|
| 0 | 1 | kind (`OL_FACT_*`) |
| 1 | 1 | unitType (`OL_UNIT_*`) |
| 2 | 4 | unitId (LE) |
| 6 | 4 | key (LE): meaning depends on kind |
| 10 | 2 | layer (LE): meaning depends on kind |
| 12 | 4 | value (LE, signed): meaning depends on kind |
| 16 | 4 | frame (LE): the server frame this fact describes |

## Fact kinds

| Kind | Id | unitType/unitId | key | layer | value |
|------|----|-----------------|-----|-------|-------|
| STATE_END | 1 | The unit whose state changed | stateId | 0 | End frame (0 = cleared) |
| COOLDOWN_END | 2 | The unit whose cooldown changed | skillId | 0 | End frame (0 = ready) |
| STAT | 3 | The unit whose stat changed | statId | Stat layer | The stat value |
| SKILL_COST | 4 | The unit that owns the skill | skillId | 0 | Mana cost (fixed point x256) |
| HIT | 5 | **The target** (the unit being hit) | skillId | 0 | Damage (fixed point x256) |
| DEATH | 6 | **The dying unit** | 0 | Killer unit type (`OL_UNIT_*`) | Killer unit id |

**Clarification (S1A-R nit):** For `OL_FACT_HIT` (kind 5), `unitType` and
`unitId` identify the **target** of the hit (the unit receiving damage), not the
attacker. The attacker is not carried in the fact record; a plugin that needs it
subscribes to the client-world hit event which carries both.

For `OL_FACT_DEATH` (kind 6), `unitType` and `unitId` identify the dying unit.
The killer is encoded as `layer` (killer type) and `value` (killer id).

## Validation

The receiver validates each frame before applying any record:

1. **Version**: must equal `ol_server_policy.factsVersion`. A version 0 means
   the server does not send facts; a type 17 frame with version 0 is dropped.
2. **Record bounds**: 8 + 20 * `recordCount` must not exceed the envelope body
   size.
3. **Kind range**: each record's `kind` must be a known `OL_FACT_*` value
   (1..6 in v1). Unknown kinds cause the entire frame to be dropped.
4. **Unit type**: must be a valid `OL_UNIT_*` value (0..5) or `OL_UNIT_NONE`.

A frame that fails any check is dropped whole and counted in
`ol_facts_status.framesRejected`. A bad frame never ends the join; it never
applies partial records.

## Application order

Records within a frame are applied in wire order. The replication backend
(when present) receives each record through its `apply*` functions. After
all records in a frame are applied, the client-world events fire (with the
`DECLARED` flag set) and then `OL_EVENT_FACT` fires once per record.
