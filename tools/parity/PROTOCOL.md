# Loader-parity worker protocol (v1)

This document is the seam between the worker (`compat/parity/`) and the Python tools in `tools/parity/`. `parity_schema.py` validates every record described here, and it and this file change together. All addresses and RVAs are lowercase `0x` hex strings, and byte strings are lowercase hex pairs with no prefix.

Labels such as `ref` and `ours` come from the private config. Nothing in this repository names a real core, image or build.

## Driver ABI

The driver ABI is defined in `compat/parity/include/ol_parity/protocol.h` (`OLPAR_DRIVER_ABI 1`).

- A driver DLL exports `olpar_get_driver(uint32_t abi)`. For an ABI it does not serve, it returns null. The worker has a built-in driver named `handoff`.
- Each driver function returns an `olpar_status`:
  - `OLPAR_OK` when the step ran;
  - `OLPAR_RETURNED_ZERO` when the core reported failure;
  - `OLPAR_SKIPPED` when the step does not apply.

  On any other result, the driver writes a NUL-terminated reason into `err`, at most `cap` bytes. The worker catches exceptions, so drivers do not.
- `load` must set `ctx->coreModule` to the module that serves the core DLL name.
- `host` runs after `map`. It may be a no-op that returns `OLPAR_SKIPPED`.
- `prepare` calls the core export at ordinal `OLPAR_ORD_PREPARE` with `(imageBase, imageSize, gamePath, tlsDirRva)`. `initialize` calls the export at `OLPAR_ORD_INITIALIZE` with no arguments. Each stores the core's return value in `*ret`. The worker records `returned_zero` when `*ret == 0`.
- Public code never names a core. Exports are resolved by ordinal, and the image's import DLL name comes from `--import-name`.
- In core-only mode (`flags` bit 0), the worker maps no image, and it calls only `load`.

## Worker CLI

```
ol_parity_worker.exe --label L --driver handoff|<dll> [--driver-config S] --core <dll>
   (--image <pe> --image-sha256 H --import-name <dll> | --core-only) --game-dir <dir> [--game-path <w>] --out <dir>
   [--serve] [--settle-ms 250] [--phase-timeout-ms 30000] [--call-timeout-ms 2000] [--no-tier2-files]
```

The phases run in this order, and every phase runs on the main thread:

| Phase | What runs |
|---|---|
| `load` | arena reserve, then driver `load` |
| `map` | map the image at its preferred base, redirecting its `--import-name` imports to `--core` |
| `host` | driver `host` |
| `prepare` | driver `prepare` |
| `initialize` | driver `initialize` |
| `settle` | sleep `--settle-ms`, then snapshot again |

`--game-path` defaults to `<game-dir>\D2R.exe`.

| Exit | Meaning |
|---|---|
| 0 | ok |
| 60 | usage, including an `--out` or output file that is refused or cannot be written |
| 61 | image not at its preferred base (never relocated) |
| 62 | arena not at `0x60000000000` |
| 63 | image sha256 mismatch |
| 64 | driver load failed |
| 65 | phase failed (`worker.json` is still written) |
| 66 | call or phase timeout |

## Worker output files (`--out`, omitted with `--no-tier2-files`)

The worker follows links, refuses to write inside a git work tree, and replaces an existing file instead of truncating it.

### `worker.json`

```
{"v":1,"label":"ref","mode":"image|core-only","driver":"handoff",
 "core":{"path":"…","base":"0x…"|null},
 "image":{"path":"…","sha256":"…","base":"0x…","size":"0x…"}|null,
 "arena":{"base":"0x60000000000","size":"0x4000000"},"settle_ms":250,
 "phases":[{"phase":"load","status":"ok|returned_zero|exception|timeout|skipped","ms":1.5,
            "ret":"0x1"|null,"threads":3,"err":"…"|null,
            "exc":{"code":"0xc0000005","space":"core|image|other","rva":"0x…"|null}|null}],
 "volatile_pages":["0x…"],"exit":0}
```

- `phases` lists the phases that ran, in phase order.
- `volatile_pages` holds the image RVAs of the 4 KiB pages that changed between `initialize` and `settle`. They are excluded from every later diff.
- `image` is null only in core-only mode.

### `memmap.json`

```
{"v":1,"phases":[{"phase":"initialize","image":{"base":"0x…","size":"0x…"}|null,
  "modules":[{"name":"core.dll","role":"core|image|tlshost|worker|host|system","base":"0x…","size":"0x…"}],
  "exec_regions":[{"base":"0x…","size":"0x…","protect":"RX","alloc_base":"0x…"}],
  "core_exports":[{"ord":1,"rva":"0x…"}]}]}
```

The file has one entry per completed phase; a phase that timed out has none. `exec_regions` lists the private executable regions that lie outside every module and outside the image. `core_exports` is read from the export directory of the loaded core, from its headers only.

The protection names are `NA R RW WC X RX RWX WCX`, optionally followed by `+G` (guard) and `+NC` (no-cache).

### `writes-<phase>.jsonl`

These files exist for the `host`, `prepare` and `initialize` phases. Each records the image diff from the previous phase's snapshot.

```
{"k":"write","phase":"prepare","rva":"0x…","len":14,"old":"<hex>","new":"<hex>","ctx_rva":"0x…","ctx":"<hex>","sec":".text"|null,
 "slots":[{"off":"0x…","space":"<address space>","offset":"0x…"|null,"ord":N|null}]}
{"k":"bulk","phase":"initialize","rva":"0x…","len":N,"pages":P,"fnv_new":"0x…","slots":[]}
{"k":"protect","phase":"prepare","rva":"0x…","size":N,"old":"RX","new":"RWX"}
```

- Changed bytes are coalesced into runs. Any gap under 8 bytes is merged into the run.
- A run of more than 4096 bytes becomes a `bulk` record, which stores no bytes. Its `fnv_new` is the FNV-1a-64 hash of the new bytes.
- `ctx_rva` and `ctx` give the post-write context window (see [Write context](#write-context)).
- `sec` is the image section name, or null when the run lies outside every section.
- `slots` classifies every whole qword of `ctx` exactly as in [result `image_writes`](#result-stdout), against that phase's `memmap.json` entry. A `bulk` record has empty `slots`.
- When a phase times out, the watchdog still diffs the image against the previous snapshot and writes this file, and every record in it carries `"partial":true`. It builds no new memory map, because that takes the loader lock, which the stuck phase may hold, so `slots` is classified against the previous phase's map, and readers use that `memmap.json` entry for the timed-out phase. It then writes `worker.json` and exits 66.

### `pagehash-<phase>.bin`

This file holds one little-endian `uint64` FNV-1a-64 hash for each 4 KiB page of the image, in RVA order.

## Serve protocol (`--serve`)

stdin and stdout carry one JSON object per line. The first line on stdout is either `ready` or `fatal`.

```
{"k":"ready","label":"ref","mode":"image","phases":{"load":"ok","map":"ok",…}}
{"k":"fatal","exit":61,"why":"…"}
```

### Case (stdin)

```
{"k":"case","case":"strings/synthetic/1202/0003","ord":1202,"area":"strings","batch":"strings/synthetic","prelude":false,
 "source":"synthetic"|"trace:<stamp>#<seq>",
 "args":[{"k":"int","v":"0x5"},{"k":"f64","v":"0x3ff0000000000000"},{"k":"f32","v":"0x3f800000"},{"k":"cstr","s":"abc"},
         {"k":"wstr","s":"abc"},{"k":"buf","buf":"b0"},{"k":"img","rva":"0x1234"},{"k":"null"}],
 "bufs":{"b0":{"size":64,"hex":"…"}},"ret":{"kind":"int|ptr|cstr|wstr|fixed|void|f32|f64","size":4},
 "recorded":{"rax":"0x…","out":{"5":{"n":16,"hex":"…"}}}}
```

- A case has at most 12 arguments.
- Strings and buffers are placed in the arena in argument order, 16-byte aligned, from the arena start, or from where the last `prelude` case left off. A buffer's `hex` may be shorter than its `size`, and the rest of the buffer is zero.
- `img` passes `imageBase + rva`.
- An `sret` ordinal takes its return buffer as argument 0.
- After the call, the worker restores the image and the arena to the checkpoint. The exception is a `prelude` case, after which the worker takes a new checkpoint instead.

### Result (stdout)

```
{"k":"result","case":"…","label":"ref","status":"ok|exception|timeout|missing_export|denied|bad_case",
 "exc":{"code":"0xc0000005","space":"core|image|other","rva":"0x…"|null},"rax":"0x…","xmm0":"0x…",
 "ret_ptr":{"space":"image|arena|core|alloc|heap|null|other","rva":"0x…"|null,"ord":N|null},"ret_deref":"<hex>"|null,
 "bufs":{"b0":"<hex after>"},
 "image_writes":[{"rva":"0x…","old":"…","new":"…","ctx_rva":"0x…","ctx":"…",
                  "slots":[{"off":"0x…","space":"<address space>","offset":"0x…"|null,"ord":N|null}]},
                 {"rva":"0x…","old":"","new":"","len":N,"fnv_new":"0x…","slots":[]}],
 "image_writes_total":N,"ms":1.2}
{"k":"result","case":"…","label":"ref","status":"bad_case","reason":"…","ms":0}
```

- `exc` is required when `status` is `exception`, and `rax` is required when `status` is `ok`.
- `image_writes` holds at most 64 runs, and `image_writes_total` counts every run.
- Each run carries `ctx_rva` and `ctx` (see [Write context](#write-context)), and `slots`: one entry for every whole 8-byte qword of `ctx`, in order. `off` is the qword's image RVA, and `space`, `offset` and `ord` classify the post-write qword as a pointer (see [Address spaces](#address-spaces)). `offset` is null for `null`, `heap` and `other`, and `ord` is set only for an exact core export.
- A bulk run (more than 4096 bytes) has empty or absent `old` and `new`, no `ctx`, `len`, `fnv_new` (FNV-1a-64 of the new bytes, as in `writes-<phase>.jsonl`) and empty `slots`.
- `ret_deref` holds at most 256 bytes, or the `ret.size` bytes. It is read only from arena, image or heap addresses.
- A case the worker cannot run (bad JSON, a missing or mistyped field, an `img` argument in core-only mode, an `img` RVA outside the image, arguments that overflow the arena) gets a `bad_case` result with a `reason`. Its `case` is empty when the line has none. The arena is restored and the worker keeps serving.
- After a `timeout` result, the worker exits with code 66.

## Write context

Every non-bulk write record, in `writes-<phase>.jsonl` and in a result's `image_writes`, carries a post-write context window, so a reader can rebuild a whole 8-byte value when a write changed only some of its bytes.

- `ctx_rva` is `rva` rounded down to a multiple of 8.
- `ctx` holds the post-write image bytes from `ctx_rva` up to `max(rva + len, rva + 32)`, rounded up to a multiple of 8. It is capped at 64 bytes and at the image end.
- Bytes of `ctx` outside every run are unchanged, so they are both the pre-write and the post-write bytes. Runs are at least 8 bytes apart, so the qwords that hold a run's first and last bytes hold no other run.
- A run longer than 56 bytes can end past the window, so the bytes after such a run are unknown.
- The worker reads `ctx` from image memory only.

## Address spaces

The worker resolves pointers by address arithmetic and page metadata (`VirtualQuery`) only. It never dereferences an address inside a core module or an exec region.

| Space | Identity |
|---|---|
| `image` | RVA from the image base |
| `arena` | offset from `0x60000000000` |
| `core` | export ordinal when the address equals an export exactly, else the RVA |
| `alloc` | committed private executable memory outside every module: offset from its region base |
| `host`, `tlshost`, `worker`, `system` | module name plus RVA |
| `heap` | committed private memory that is not executable |
| `other` | anything else, such as free, reserved or mapped-file memory |
| `null` | zero |

## Tool records

### `calls.jsonl` (written by `diffcall`, read by `parity_report`)

```
{"k":"call","case":"…","ord":1,"area":"plugin","batch":"plugin/synthetic","source":"synthetic","ref":"ref",
 "results":{"ref":"ok","ours":"exception","rr":null},
 "verdicts":{"ours":{"status":"match|differ|crash|timeout|unimplemented|unreplayable|denied|n/a|opaque|bad_case","detail":"…"|null}},
 "fidelity":"recorded_match|recorded_differ"|null,"reason":"…"|null}
```

- `results` holds each label's raw result status, or null when the label did not run the case.
- `verdicts` compares each label other than the reference with the reference.
- `opaque` means the results agree only on values that the worker may not read, such as heap or alloc pointers. `bad_case` means either side's result was `bad_case`.

### `patchsites.json` (written by `patchdiff`, read by `parity_report`)

```
{"v":1,"image":{"sha256":"…"},"labels":["ref","ours"],"na":{"<label>":"<reason>"},
 "volatile_pages":{"ref":["0x…"]},
 "sites":[{"site":"0x…","family":"code|slot","kind":"inline_hook|inline_hook_mid|ret_patch|nop_patch|code_patch|iat|vtable|fnptr|data_ptr|data",
   "section":".text","func":"0x…"|null,"func_name":"…"|null,
   "by":{"ref":{"phase":"prepare","kind":"inline_hook","target":{"space":"core","ord":7}},"ours":null},
   "verdict":"match|differ|ref_only|ours_only|host_only|inapplicable"}],
 "summary":{"by_verdict":{…},"by_kind":{…},"by_section":{…}}}
```

`labels[0]` is always the configured reference, even when it ran core-only and left no patch evidence. Every verdict is `inapplicable` when the reference or every other core left none, and the report then makes no takeover or ours-only claim. A recorded image diff imported without local tier 2 evidence for `ours`, or whose image hash differs from that evidence's or from the configured image's, is the same: its `patchsites.json` carries the reason in `inapplicable`, and the report lists what the recording patched and compares nothing.

A target's fields depend on its space:

| Target space | Fields |
|---|---|
| `core` | `ord`, or `rva` |
| `image` | `rva` |
| `alloc` | `region`, `offset` |
| `host`, `tlshost`, `system` | `module` |
| `data` slot | `bytes` |

### `parity.json` (written by `parity_report`)

`parity.json` holds:

- `headline` and `areas` counts: `match`, `mismatch`, `missing`, `untested`, `tested`, `pct` and `coverage_pct`;
- one `ordinals[]` row per ordinal, with its `status` (`match|mismatch|missing|untested|opaque`). An ordinal is `opaque` when every comparable verdict is `opaque`; one real `match` among otherwise opaque verdicts makes it `match`;
- `takeovers_ref_only`.

`run_parity.py` prints `parity_schema.headline_line(headline)`:

```
PARITY headline=NN.N% (match M / mismatch X / missing Y of T tested; U untested)
```

## Config (`OL_PARITY_CONFIG`)

```
{"v":1,"wine":["<wine>"],"env":{"WINEPREFIX":"…"},
 "image":{"path":"…","sha256":"…","import_name":"<dll the image imports the core as>"},"game_dir":"…","game_path":"<windows path>",
 "reference":"ref",
 "cores":{"ref":{"stage":"…","driver":"handoff","core":"core.dll","mode":"image"},
          "ours":{"stage":"…","driver":"driver.dll","core":"ours.dll","mode":"image","driver_config":"k=v;k=v"},
          "rr":{"stage":"…","driver":"handoff","core":"other.dll","mode":"core-only","allow":"…","na_reason":"…"}},
 "sigtable":"…","coverage":"…","surface":"…","names":"…","deny":"…","overlays":"…","traces":"…","out":"…"}
```

- `image` and `game_dir` are required only when a core runs in image mode. With no image-mode core, tier 2 is not applicable.
- `surface`, `names`, `deny`, `overlays` and `traces` are optional. `--wave W3` needs `traces` and `image.path`, and exits 2 when no trace yields a case.
- A label of `cores` names output directories, so it must be one plain path component.

`core`, and a `driver` other than `handoff`, are host paths, relative to `stage` or absolute. Each stage holds the worker.

When the config or any required input is absent, `run_parity.py` exits 77. That includes each stage's worker, core and driver, and a core-only core's `allow` file when the config names one.

## Output

Every tool refuses to write inside a git work tree, after following symlinks.

- Tier 2 workers write into `<out>/workers/<run>/<label>/`, and tier 3 workers into `<out>/workers-t3/<run>/<label>/<batch>/`. `<run>` is new for every run.
- The reference passes the tier 2 gate only when its worker exits 0 and its `worker.json` is complete, with `prepare` and `initialize` ok.
- Tier 3 takes its volatile pages from `patchsites.json`.

### Runs (`run.json`)

```
{"v":1,"run":"<id>","identity":{"reference":"ref","cores":{"<label>":{"mode":"image","driver":"handoff","driver_config":null}},
 "files":{"cores.<label>.worker|core|driver|library.<file>":{"path":"…","sha256":"…"},"image":{…}}},
 "created":["workers/<dir>","cases/<file>"],
 "stages":{"tier2":{"patchsites.json":"<sha256>"},"tier3":{"calls.jsonl":"<sha256>"}}}
```

- `all` and `tier2` start a new run. `tier3` joins the current run when it has completed tier 2 and not tier 3, and otherwise starts one.
- Starting a run deletes the fixed-name outputs and exactly the worker directories and case files the earlier `run.json` lists under `created`. Nothing else is deleted.
- A stage is listed only once it has completed. A tier 2 that is not applicable lists no file.
- `identity` holds the reference label, each core's mode, driver and driver config, the SHA-256 and path of every `.dll` and `.exe` in its stage and of its named core and driver, and those of the game image. A `tier3` that would join, a stage that would complete and a `report` all exit 3 when it differs from what the config now names.
- `report` exits 3 unless one run has completed every applicable tier and each input still has the digest that tier recorded.
- The one exception is `report --l20-run` on a directory with no `run.json`: it reports the recording alone, titled as such, prints only the `RECORDED` headline and reads no local output.
