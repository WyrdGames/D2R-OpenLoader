# manifest_validate rules

```
python3 tools/manifest_validate/manifest_validate.py [--fakegame] [--allow-placeholders]
    [--ownership PATH [--lane NAME]] [--strict] [--format text|json] PATH...
```

- A **file** argument is one manifest. A **directory** argument is one manifest made of every
  `*.toml` directly inside it, merged in byte order of file name, as the core loads it.
  Subdirectories and other files are ignored.
- `--fakegame` requires `side = "fakegame"` and a `fakegame*` image key. It is implied for any path
  under `manifests/fakegame/`.
- `--ownership` takes `.ownership/` (every `wave-*.toml`, in wave-number order) or one map file.
  The repository root is the directory that holds `.ownership/`.
- Exit status: `0` valid, `1` invalid, `2` usage error (bad option, unreadable ownership map).
  Warnings fail only with `--strict`.
- Each finding prints as `path:line: level: RULE: message`. The offending text itself is never
  printed.

## Rules

| Rule | Level | Fails on |
|---|---|---|
| `MV-TOML` | error | unreadable file or invalid TOML |
| `MV-SIZE`, `MV-BINARY`, `MV-ASCII` | error | a file over 1 MiB, NUL bytes, or any character outside printable ASCII and tab |
| `MV-SECTION` | error | a file stem outside `[a-z][a-z0-9_]{0,31}` |
| `MV-SCHEMA` | error | `schema_version` other than 2, a missing or ill-typed entry field, a bad name, side, kind, rva, length, sha256 or mask, fewer than 8 unmasked bytes in a function, a slot that is not 8 bytes, `rva + length` past 4 GiB, invalid `[build]` |
| `MV-KEY` | error | any key the schema does not define (top level, `[image]` or `[[entry]]`) |
| `MV-RAWBYTES` | error | a key that names image content (`bytes`, `expected_bytes`, `raw_bytes`, `pattern`, `signature`, `prologue_bytes`, `code`, `text`, `strings`, `disasm`, `hex`, `data`, `opcodes`, ...), or `notes` that read as a byte sequence |
| `MV-HEXRUN` | error | anywhere in the file, comments included: 4 or more spaced/comma/colon/dash hex byte pairs, a list of four or more `0xNN` values, two or more `\xNN` or `\uNNNN` escapes, or 16 or more contiguous hex digits. The values of `sha256` and `mask` keys are the only exceptions |
| `MV-BLOB` | error | a run of 40 or more base64 characters mixing upper case, lower case and digits (or `+` and `/`) |
| `MV-IDENTITY` | error | a missing or invalid `[image] key` or `[image] sha256`, or sections of one directory that disagree on `[image] key`, `[image] sha256` or `[build]` (sections may omit the optional ones) |
| `MV-FAKEGAME` | error | fakegame mode with `side = "client"`, or an image key not starting with `fakegame` |
| `MV-PLACEHOLDER` | error, or warning with `--allow-placeholders` | `sha256` of 64 zeros. With `rva = 0` and `length = 1` the entry is *unplaced*: it skips the shape and RVA checks |
| `MV-DUP-NAME` | error | a site name repeated in one manifest (in any section) |
| `MV-DUP-RVA`, `MV-OVERLAP` | error | two placed sites at one RVA, or a site that starts inside the previous one |
| `MV-OWNER` | error | with `--ownership`: a section owned by no lane, by several lanes in the deciding wave, by a lane other than `--lane`, or outside the repository |
| `MV-USAGE` | error | a path that does not exist, or a directory without `*.toml` |
| `MV-DUP-NAME`, `MV-DUP-RVA`, `MV-OVERLAP` | warning | the same checks across *separate* manifests that share one `[image] key` |
| `MV-SECTION-PREFIX` | warning | a dotted name whose prefix names another section of the same manifest |
| `MV-MASK` | warning | a mask that keeps every byte (omit it), or a fully masked slot (bounds-checked only) |
| `MV-EMPTY` | warning | a section with no entries |

## Relationship to the other checks

- `manifests/schema/schema-v2.json` and `manifests/schema/validate_manifest.py` (seam lane) define
  the format. The test suite checks that this tool's key sets, enums and limits equal the JSON
  Schema, and that it rejects every case the seam validator rejects.
- `tools/scrub/scrub.py` also inspects `manifests/fakegame/` (`MANIFEST-*` rules) as part of the
  repository-wide scrub. It is the backstop. `manifest_validate` is the precise, per-line check
  contributors run.
- The core re-checks everything at attach (bounds, mask, hash), and refuses the whole manifest on
  any failure.

## JSON output

`--format json` prints `{valid, errors, warnings, manifests: [{path, image_key, sections, entries,
placeholders, owners}], findings: [{level, rule, where, message}]}` for tooling.
