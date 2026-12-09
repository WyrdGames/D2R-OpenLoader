# Scanner v2 and `--diff`

`tools/scanner/scan.py` turns a hash-only anchor file into draft schema-v2 sections for one PE64
build, and `--diff` compares two build directories site by site. This page covers the open
workflow, which uses **synthetic and fakegame images only**. Running the scanner on a real game
image is a private activity: its output stays outside this repository, and no test, fixture,
doc or CI job here reads one.

## Writing a build directory

```sh
python3 tools/scanner/scan.py --image <fakegame.exe> --anchors <anchors.toml> \
    --image-key fakegame-x64 --side fakegame --out-dir <scratch>/fakegame-build-1
```

| Option | v2 behaviour |
|---|---|
| `--image-key KEY` | required. Written as `[image] key` into every section; 1..64 of `[A-Za-z0-9_.-]` |
| `--side client\|fakegame` | default `client`. `manifests/fakegame/` accepts only `fakegame` |
| `--out-dir DIR` | one directory per build. The scanner refuses a directory that already holds sections of another build or another image key, and hand-written sections without `[build]` |

Each section starts with `[image]` and `[build]` (time stamp and image size, advisory), followed by
one `[[entry]]` per resolved anchor. Output passes `manifest_validate` (`--fakegame` for fakegame
side), and the scanner tests check this.

## Comparing two builds

```sh
python3 tools/scanner/scan.py --diff <old dir> <new dir> [--format text|json] [--shift-ok]
```

Both arguments may also be single section files. Sites are matched by **name**, which is unique
across a build directory, so a site that moved to another section is still matched.

| Class | Meaning | Action |
|---|---|---|
| `added` | name only in the new build. When its content equals a `missing` site, the line says `same content as missing <site>` (likely a rename) | review the new anchor |
| `missing` | name only in the old build | find the site or drop the hook |
| `shifted` | same section, side, kind, length, mask and sha256; only `rva` differs. The masked bytes are identical and the function only moved | update `rva` |
| `changed` | anything else differs: content (`sha256`, `length`, `mask`, `kind`, `side`) or `section`, with or without an rva change | reviewer reads the source |
| `unchanged` | every field equal (a missing `kind` equals `function`) | nothing |

Text output for the synthetic two-build fixture below (hashes and masks shortened to 12 digits,
never any bytes):

```
old: 00000001_00006000 key=fakegame-synth-x64 (5 entries)
new: 00000002_00006000 key=fakegame-synth-x64 (5 entries)
added    core/chat_channel at 0x000010a0
changed  boot/mover: section core -> boot, rva 0x000010a0 -> 0x000010c0
changed  core/physics_step: rva 0x00001050 -> 0x00001070, sha256 3a2099211e0e... -> 26db2d85b8b0...
shifted  core/frame_update: rva 0x00001020 -> 0x00001040 (+0x20)
missing  core/legacy_path (was 0x00001080)
1 added, 2 changed, 1 shifted, 1 missing, 1 unchanged
```

`--format json` prints `{old, new, added, changed, shifted, missing, unchanged, differs}` with full
hashes, and `changed[].fields` maps each field to `{old, new}`.

Exit status: `0` no differences, `1` differences to review, `2` unusable input (a directory that
mixes builds or image keys, a name in two sections, a duplicate, invalid TOML, an entry without an
integer `rva`). With `--shift-ok`, a diff whose *only* differences are `shifted` sites exits `0`.

## The synthetic two-build fixture

`tools/scanner/test_scanner.py` (`SyntheticBuildDiffTest`) builds two fakegame-style PE64 images in
memory with `synthetic.py`:

- **build 1**: `boot`, `update`, `physics`, `legacy`, `mover`.
- **build 2**: `boot` unchanged and in place, then a new function inserted after it, so every
  later site shifts. `physics` gets a different prologue, `legacy` is dropped, `chat` is added,
  and the `mover` anchor is filed under another section.

Both are scanned with one anchor file shape into temporary directories, then diffed. The test
asserts one site of each class and the exact summary line. It also asserts that no full hash,
code byte or anchor string reaches the output. Use the same pattern for a new diff case: add
functions to `synthetic.py` images, never a binary fixture.
