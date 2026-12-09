# tools/manifest_validate

Stdlib-only Python 3.11+ validator for schema-v2 manifests. It is hash-only, checks section
ownership, and rejects duplicates.

```sh
python3 manifest_validate.py [--fakegame] [--allow-placeholders] [--ownership PATH [--lane NAME]] \
    [--strict] [--format text|json] PATH...
python3 -m unittest discover -s . -v
```

A file argument is one manifest. A directory argument is one merged manifest. Exit `0` valid,
`1` invalid, `2` usage error. Rules and IDs are in
[docs/manifests/validation.md](../../docs/manifests/validation.md). The contributor workflow is in
[docs/manifests/CONTRIBUTING.md](../../docs/manifests/CONTRIBUTING.md).

The tests use only synthetic manifests written to a temporary directory, plus the repository's own
`manifests/fakegame/*.toml` (the CI command). Byte-shaped test inputs are generated at run time,
so this directory holds none.
