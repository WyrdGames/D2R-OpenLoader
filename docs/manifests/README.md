# Manifests

A manifest tells the core where it may hook a hosted image, and proves each site with a masked
SHA-256. It never holds raw bytes. In this repository, open manifests exist only for the fakegame
(`manifests/fakegame/`). A manifest for a real game image is private and never committed.

| Page | For |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | adding or changing a fakegame section: the checklist a reviewer applies |
| [validation.md](validation.md) | every `manifest_validate` rule, its ID, and how to fix it |
| [scanner-diff.md](scanner-diff.md) | scanner v2: draft sections and `--diff` between two synthetic builds |
| [../design/manifest-schema.md](../design/manifest-schema.md) | the schema-v2 format and what the core does with it at attach |

## Tools

| Tool | What it does |
|---|---|
| `tools/manifest_validate/manifest_validate.py` | Checks the schema, enforces hash-only content, checks section ownership, key consistency and duplicate sites. CI runs it on `manifests/fakegame/*.toml`. |
| `tools/scanner/scan.py` | Resolves hash-only anchors in a PE64 image and writes draft sections. `--diff` compares two build directories. |
| `manifests/schema/validate_manifest.py` | The seam's reference validator (format rules only). `manifest_validate` rejects everything it rejects. |

All three use only the Python 3.11+ standard library.

## Quick reference

```sh
# What CI runs
python3 tools/manifest_validate/manifest_validate.py --fakegame --allow-placeholders \
    --ownership .ownership manifests/fakegame/*.toml

# One lane checking its own section before committing
python3 tools/manifest_validate/manifest_validate.py --ownership .ownership --lane W2-L3 --strict \
    manifests/fakegame/chat.toml

# Test suites
python3 -m unittest discover -s tools/manifest_validate -v
python3 -m unittest discover -s tools/scanner -v
```

## Schema v2 in one screen

```toml
schema_version = 2

[image]
key = "fakegame-x64"            # the host's imageKey; fakegame keys start with "fakegame"

[[entry]]
name = "site_frame"             # unique in the merged manifest
side = "fakegame"               # always "fakegame" under manifests/fakegame/
kind = "function"               # function (default) | iat_slot | pointer_slot
rva = 0x00001000
length = 24                     # function: 8..4096 with >= 8 unmasked bytes; slots: exactly 8
mask = "ffffffffffffffff00000000ffffffffffffffffffffffff"   # optional, 00/ff per byte
sha256 = "<64 lowercase hex>"   # SHA-256 of the length bytes at rva, each ANDed with its mask byte
```

Only `length`, `mask` and `sha256` describe content. Any other key is an error, and byte-shaped
text anywhere in the file fails validation, comments included.
