# Manifest schema v2

A manifest names the places in a hosted image that the core may hook, and proves each one by a hash.
It never holds raw bytes. Open manifests exist only for the fakegame (`manifests/fakegame/`); any
manifest for a real image is private and never enters this repository.

Files: [`manifests/schema/schema-v2.json`](../../manifests/schema/schema-v2.json) (JSON Schema of one
section), [`manifests/schema/validate_manifest.py`](../../manifests/schema/validate_manifest.py)
(full rules, stdlib only), loader-side rules in
`core/include/openloader_internal/hook_service.h`.

## Layout

A manifest is **one section file, or a directory of section files**. The host passes either as
`manifestPath`, or the same sections in memory as `manifestBuffers` (named `<section>.toml`). In a directory every `*.toml` directly inside it is a section (no recursion; other
files are ignored), merged in byte order of file name. The section name is the file stem,
`[a-z][a-z0-9_]{0,31}` (`boot.toml`, `core.toml`, ...). This matches `tools/scanner`, which writes one
file per section into one directory per build.

```toml
schema_version = 2

[image]
key = "fakegame-x64"          # must equal the host's imageKey
# sha256 = "<64 hex>"         # optional; when present the host's imageHash must equal it

[build]                       # optional, advisory (written by tools/scanner)
time_date_stamp = 0x00000001
size_of_image = 0x00010000

[[entry]]
name = "site_frame"           # unique across all sections; the hook point name
side = "fakegame"             # "client" or "fakegame"
kind = "function"             # function (default) | iat_slot | pointer_slot
rva = 0x00001000
length = 24
mask = "ffffffffffffffff00000000ffffffffffffffffffffffff"   # optional
sha256 = "<64 lowercase hex>"
# notes = "printable ASCII, <= 200 characters"
```

## Keys

| Key | Rule |
|---|---|
| `schema_version` | `2` |
| `[image] key` | 1..64 of `[A-Za-z0-9_.-]`; identical in every section |
| `[image] sha256` | optional; 64 lowercase hex; identical in every section that has it |
| `[build]` | optional; exactly `time_date_stamp` and `size_of_image` (u32); identical across sections. Provenance for scanner diffs only: the core never compares it with in-image headers |
| `name` | 1..64 of `[A-Za-z0-9_.-]`, unique across the merged manifest |
| `side` | `client` (a game client image) or `fakegame` (the open test image). Under `manifests/fakegame/` it must be `fakegame`, so a client manifest can never pass as an open one |
| `kind` | `function`: inline hook at a function entry; `iat_slot`: an import address slot; `pointer_slot`: a function-pointer table slot |
| `rva` | u32; `rva + length` inside the host's `moduleSize` |
| `length` | `function`: 8..4096; slots: exactly 8 |
| `mask` | optional; exactly `2 * length` lowercase hex digits, each byte `00` or `ff`; omitted = all `ff` |
| `sha256` | 64 lowercase hex: SHA-256 of the `length` bytes at `rva`, each AND its mask byte |
| `notes` | optional; printable ASCII, <= 200 characters |

Any other key is an error, so bytes or text cannot slip in. A `function` entry needs at least 8
unmasked bytes. A fully masked slot is allowed but is only bounds-checked (the validator warns).

## Verification at attach (core)

For every entry: bounds against `moduleSize`, then mask, hash, compare. The manifest is all or
nothing: a parse error, unknown key, duplicate name, identity mismatch (`[image] key` vs `imageKey`,
`[image] sha256` vs `imageHash`), out-of-bounds entry or hash mismatch refuses the **whole** manifest.
Then zero hooks are installed, one `ERROR` line names each failing entry, and the hook capability is
`Refused`; the attach itself still returns `OL_OK`. PE headers in the image are not consulted.

## What changed from the Wave 0 formats

| Wave 0 | v2 |
|---|---|
| core reader: `[[sites]]` with `hook = true`, `image_key` top-level, schema 1 | `[[entry]]`, `[image] key`; which sites get hooks is decided by code and config, not the manifest |
| scanner: `[[entry]]` + `side`/`mask`, `[build]`, no image key | same, plus a required `[image]` table and optional `kind` |
| one file | file or directory, merged |

## Follow-ups outside this seam (recorded for their owners)

- `tools/scanner/scan.py` writes `side = "client"` and no `[image]` table; it needs an image-key option
  and `side = "fakegame"` when writing into `manifests/fakegame/`.
- `tools/scrub/scrub.py`'s fakegame manifest check expects `[[entries]]`, `[build] timestamp/size/key`
  and `side = "client"` only. It must accept schema v2 before M-L1/M-L2 commit `manifests/fakegame/*.toml`.
- `tests/fakegame/gen_manifest.py` still writes schema 1 for the kit runtime; M-L1/M-L2 replace it.
