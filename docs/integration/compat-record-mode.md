# Compat record mode

Record mode makes one run of the clean-room compat core (`OpenLoaderCompatCore`) list every compat gap it passes
through, instead of stopping at the first one. It is off unless you turn it on, and while it is off the compat core
behaves exactly as it does without it.

## Turning it on

Set `OL_COMPAT_RECORD` to a file path in the environment of the process that loads the compat core:

```sh
OL_COMPAT_RECORD=/path/to/compat-record.tsv <launch command>
```

An empty value or `0`, `off`, `false` or `no` (any case) leaves record mode off. On Windows hosts the path may
contain any Unicode characters. A host can also call `ol_cr_record_open(path)` and
`ol_cr_record_close()` from `<openloader/compat/d2rcore_record.h>`; `ol_cr_record_open` replaces an `OL_COMPAT_RECORD`
file chosen earlier.

The file is replaced when record mode starts. It is rewritten whenever a new gap appears and whenever a gap's count
reaches a power of two, and once more at exit, so it is up to date even if the process dies.

## What changes in record mode

| Situation | Off (default) | Record mode |
| --- | --- | --- |
| A placeholder ordinal is called (no real body yet: the saves group, unimplemented noname ordinals) | does nothing | does nothing, records `placeholder` |
| An ordinal looks up a binding that is absent, has another kind, or is a null function | uses its neutral value | same, records `unbound` |
| `ol_cr_first_unbound_required` finds a required binding unbound | returns its name; the host refuses to attach | records `required` for each and returns null, so the host attaches |
| A tables, world or other validation check would stop the process (a table check, an Excel load error, an outdoor fatal) | logs, then stops startup (table checks exit with 211, Excel errors with 210) or aborts | logs, records `fatal`, and the export returns its zero value (0, null, false or nothing) |
| A memory-safety check fails (below) | logs, then stops the process | logs, records `abort`, writes the file, then stops the process as before |
| A noname check would call the game's `fatal_error` | calls it | records `fatal` and skips the call; the export returns the neutral value it already returns after it |

The memory-safety checks never recover, because the game would go on to read or write past what the table holds:
table vector size limit and allocation failure (1173-1176), the Excel text line-ending buffer size limit and
allocation failure (1184), `Levels.Id` other than its row index, `Levels.Act`
above 4, Levels or LevelDefs outside 1-65536 rows or with different row counts (1162, 1163), gem rows past the item
table (1181), item-type relation storage that does not match the row count or an `Equiv1`/`Equiv2` parent outside
the table (1182; a circular parent chain stays a `fatal`), and ItemStatCost above 32,768 rows (1223).

1176 (AppendTreasureClassItem) checks its own entry limit first; that check stays a `fatal`, so in record mode the
export returns null. Only the growth step after it, through the shared vector code, aborts.

A recovered `fatal` leaves game state the real game never reaches. **Run record mode only with throwaway saves**: a
copy of the save folder or a test slot, never characters you want to keep.

Only exports of the tables, world, other and items groups are wrapped so that a `fatal` returns from the export. The
wrapper is registered only in record mode; with record mode off the export table holds the same functions as before.
After a recovered `fatal` the game receives a zero value it may not expect, so later records can be consequences of an
earlier one: read the file from the first `fatal` onward.

The wrapper is an extra call frame. It forwards exactly the parameters and result the export declares, so an export
must declare everything the game passes and uses: every argument, and a result of the width the game reads. An export
that declares less can still work with record mode off, because a tail call hands the game's registers on untouched,
and then break only in record mode. `test_record_forwarding` checks every wrapped export's own signature through its
wrapper, and checks the exports whose result the game uses against stand-ins for the game.

## Reading the file

The file is tab-separated, one line per distinct ordinal, kind and detail, sorted by ordinal:

```
# ordinal	count	kind	caller	detail
0	1	required	-	game.fn.platform_factory
0	1	unbound	-	game.fn.load_levels
112	3	placeholder	<module>+0x<offset>
1162	1	fatal	<module>+0x<offset>	Levels row storage is unavailable
1162	1	unbound	<module>+0x<offset>	game.fn.get_data_tables
```

| Column | Meaning |
| --- | --- |
| `ordinal` | The compat export that hit the gap. `0` means no export was on the stack: a lookup made while the groups registered (bindings cached at attach), or the attach check. |
| `count` | How many times this line was hit. Counts are exact after a clean exit; after a crash a count may be lower, but never below the last power of two reached. |
| `kind` | `placeholder`, `unbound`, `required`, `fatal` or `abort`, as in the table above. `overflow` counts hits dropped after 4096 distinct lines. |
| `caller` | The return address into the code that called the export, as `module+0xoffset`, from the first hit. `-` when there was no export frame. |
| `detail` | The binding name for `unbound` and `required`; the message for `fatal`; empty for `placeholder`. |

Useful views:

```sh
awk -F'\t' '$1 != 0' compat-record.tsv                  # gaps hit inside exports
awk -F'\t' '$3 == "fatal"' compat-record.tsv            # checks that would have stopped the run
awk -F'\t' '$3 == "abort"' compat-record.tsv            # the memory-safety check that did stop it
sort -t$'\t' -k2,2nr compat-record.tsv | head           # hottest gaps
```

An `unbound` line is not always a bug: some bindings are optional, and the ordinal then uses its documented neutral
value. Compare it against the binding list in that group's spec under `docs/specs/d2rcore-compat/`.

## How the ordinal and caller are found

Placeholders pass their ordinal and their own return address. Other records walk the stack (`RtlCaptureStackBackTrace`
and `RtlLookupFunctionEntry` on Windows, the unwinder on Linux) to the innermost frame whose function is a registered
export, and use that frame's return address as the caller. `ol_cr_register_all` gives the recorder the export table in
record mode; a host that registers groups itself calls `ol_cr_record_attach`. Without an export table, or when the
export's frame cannot be found (for example after a tail call), the ordinal is `0`.

Every hit walks the stack, so a lookup in a helper that several exports share is listed under each export that
reached it. The walk itself only captures return addresses; which export a return address belongs to is looked up
once per address and remembered, so repeated hits stay cheap.
