# Offline manifest scanner

Stdlib-only Python 3.11+. Reads a PE64 image read-only and writes hash-only draft manifest sections.
No image bytes or image strings are ever written to an anchor file or a manifest: only string hashes,
masks, lengths and RVAs of the input it was given.

## Where output goes

Output for any real image stays private and outside this repository. `--out-dir` has no default and
the scanner refuses a directory inside the repository, except `manifests/fakegame/` (the fake game, the
only image that belongs here). Anchor files, manifests, build stamps and runtime-library files derived from a
real image are kept in a private location and never committed. This repository's tests and docs use only
the synthetic images built by `synthetic.py`.

```sh
python3 scan.py --hash-string 'some diagnostic text'          # hashes for an anchor file
python3 scan.py --image <exe> --anchors <anchors.toml> --image-key <key> --out-dir <private dir outside the repo>
python3 scan.py --diff <old_dir> <new_dir> [--format json] [--shift-ok]   # patch-day review
python3 -m unittest discover -s . -v
```

Options for `--image`: `--image-key <key>` (required; written as `[image] key`), `--side client|fakegame`
(default `client`; `manifests/fakegame/` takes only `fakegame`), `--mapped` for a memory dump (file offset
equals RVA), and `--crt-lib <lib>` (repeatable) to drop MSVC runtime functions from the candidates.

`--diff` matches sites by name and classes each as `added`, `changed`, `shifted` (only the rva moved; the
masked bytes are identical), `missing` or unchanged. `--format json` gives the same result as data, and
`--shift-ok` exits `0` when shifts are the only differences. Either side may be a single section file.
See [docs/manifests/scanner-diff.md](../../docs/manifests/scanner-diff.md).

Exit status: `0` clean, `1` something to review (any anchor not `ok`, or `--diff` found differences),
`2` unusable input.

## Anchor file

```toml
schema_version = 1

[[anchor]]
name = "frame_update"        # unique
section = "core"             # writes core.toml
strings = ["<sha256>"]       # the function must reference every one
# length = 32                # hashed window; default min(32, function size)
# mask = "ffff00..."         # one byte per hashed byte; default derived from the instructions
# sha256 = "<sha256>"        # copy from a reviewed manifest; picks between candidates, flags drift
```

A string hash is the SHA-256 of the stored bytes (ASCII or UTF-16LE) without the terminator.
Unknown keys are errors, so raw bytes or text cannot be added by accident.

## Manifest entry

Each section starts with `[image] key` and `[build]`. Entries: `name`, `side` (`client` unless
`--side fakegame`), `rva`, `length`, `mask` (omitted when nothing is masked), `sha256`. The output passes
`tools/manifest_validate`.
To verify: take `length` bytes at `rva`, AND each with the mask byte (`ff` or `00`), and SHA-256 the result.
The derived mask zeroes rel32 branch targets, RIP-relative displacements, base-relocated pointers, and the
`disp32` of operands addressed through a register that a `lea` loaded with the image base (switch tables).
An explicit `mask` that keeps a base-relocated byte makes the anchor `unusable`.

| status | in the manifest |
|---|---|
| `ok` | entry |
| `drifted` (found by strings, recorded hash differs) | entry with a `# REVIEW` line |
| `missing`, `ambiguous`, `unusable` | `# UNRESOLVED` line only |

Every section named in the anchor file is rewritten on each run. One directory holds one build of one image
key: the scanner refuses to write next to another build's (or another key's, or a hand-written) section
files, and `--diff` refuses a directory that mixes builds or image keys.

## Limits

- A function is only a candidate if it has a `.pdata` entry. Frameless leaf functions have none.
- Chained unwind fragments are attributed to their primary function.
- Image-base registers are followed in address order, and only `lea` sets or clears one. A copy made with
  `mov` is not masked; a register reused after a `mov` can have a struct offset masked.
- A memory dump without its `.reloc` data has no relocations to mask or check.
- The runtime-library filter matches whole code sections, so hand-written assembly objects that hold
  several routines in one section are not recognised.

`synthetic.py` builds the test images and COFF archives. The tests use only those and a temporary directory:
no third-party binaries, no image fixtures, no reads outside `tools/scanner/`.
