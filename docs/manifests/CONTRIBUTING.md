# Contributing a manifest section

This guide is for any lane that adds or changes a file under `manifests/fakegame/`. Real-image
manifests are never contributed. They stay private, outside this repository, whoever made them.

## Before you start

1. **Own the file.** Your lane must own `manifests/fakegame/<section>.toml` in the newest
   `.ownership/wave-*.toml` that names it. A file with no owner, or with two owners in one wave,
   fails CI (`MV-OWNER`). Ownership changes go through the seam lane, not through your branch.
2. **Pick the section name.** The file stem is the section: `[a-z][a-z0-9_]{0,31}`. Prefix site
   names with your section (`chat.send`, `automap_reveal`). A dotted prefix that names *another*
   section gets a warning (`MV-SECTION-PREFIX`), because it usually means the site is in the wrong file.
3. **Pick the image key.** It must equal the `imageKey` your fakegame host passes, and it must
   start with `fakegame`. Sections that share a key are cross-checked for clashing names and RVAs
   (as warnings, since they may describe different fixture builds).

## Writing entries

- Use `side = "fakegame"` on every entry. `client` is for private real-image manifests only.
- Produce `sha256` from the fakegame binary your tests build, or with `tools/scanner` run on that
  binary (`--side fakegame --image-key <key>`). Never paste bytes, disassembly or strings to "show
  your work": put a reviewer-facing description in `notes` (printable ASCII, at most 200
  characters, and no byte sequences).
- Mask only what moves between builds: relocated pointers, rel32 targets, RIP-relative
  displacements. A function entry needs at least 8 unmasked bytes. A fully masked slot is allowed,
  but it is only bounds-checked, so you get a warning.
- If the hash is generated at build time, write `sha256 = "000…0"` (64 zeros). That is a
  **placeholder**: it proves nothing and cannot attach. CI accepts it as a warning
  (`--allow-placeholders`). A placeholder that is not yet placed uses `rva = 0x00000000` and
  `length = 1`, and is excluded from the duplicate-RVA check. Replace placeholders with real
  hashes as soon as the fixture is stable.

## What fails review

| You did | Rule |
|---|---|
| added `bytes`, `expected_bytes`, `pattern`, `signature`, `code`, `text`, ... | `MV-RAWBYTES` |
| any other unknown key (`hook = true`, `[[sites]]`, ...) | `MV-KEY` |
| a byte run, `0x41, 0x42` list, `\x41` escapes, a long hex literal or a base64 blob, even in a comment | `MV-HEXRUN`, `MV-BLOB` |
| non-ASCII text | `MV-ASCII` |
| two entries with one name, or one RVA, or overlapping ranges, in one manifest | `MV-DUP-NAME`, `MV-DUP-RVA`, `MV-OVERLAP` |
| sections of one directory disagree on `[image] key`, `[image] sha256` or `[build]` | `MV-IDENTITY` |
| `side = "client"`, or a key not starting with `fakegame`, under `manifests/fakegame/` | `MV-FAKEGAME` |

The full list is in [validation.md](validation.md).

## Checklist before you commit

```sh
python3 tools/manifest_validate/manifest_validate.py --ownership .ownership --lane <your lane> \
    --strict manifests/fakegame/<section>.toml
python3 tools/scrub/scrub.py --repo . --staged
python3 tools/scrub/scrub.py --repo . --img-free --staged
```

`--strict` also fails on warnings. Use it locally, and fix or explain each warning in your PR.
CI runs without `--strict` and with `--allow-placeholders`, over every fakegame section.

## When the fakegame binary changes

Rebuild the fakegame and rescan it into a scratch directory outside the repository. Then compare
it with a scratch copy of the previous build (see [scanner-diff.md](scanner-diff.md)):

```sh
python3 tools/scanner/scan.py --diff <old build dir> <new build dir> --shift-ok
```

`shifted` sites only need their `rva` updated. `changed` and `missing` sites need a reviewer to
look at the fakegame source. Never point the scanner at a real game image inside this repository.
The scanner refuses an `--out-dir` in the repository other than `manifests/fakegame/`, and it
refuses `manifests/fakegame/` unless `--side fakegame` is given.
