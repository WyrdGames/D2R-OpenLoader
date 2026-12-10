# tools/parity

Stdlib-only Python 3.11+. A static loader-parity surface diff that reads PE headers only: the export and import tables, the version resource, the CodeView PDB path, the section headers and the file hash. It never reads or disassembles code.

    python3 tools/parity/surface.py --core NAME=PATH [--core NAME=PATH ...] --ours TSV --out-dir DIR \
        [--image PATH] [--image-file PATH] [--extra PATH ...]
    python3 -m unittest discover -s tools/parity -v
    python3 tools/parity/run_private_tests.py

The second command runs only the tests that need private inputs. It exits 77 when all of them skip, and CTest runs it under the `PRIVATE` label.

## Inputs

- `--core`: a reference loader core.
- `--image`: the game image whose import table names the cores.
- `--image-file`: optionally, the on-disk executable. It is used only for identity and version.
- `--extra`: other binaries. Their identity is summarised for the composition comparison.
- `--ours`: our core's per-ordinal TSV. The columns are `ordinal, name, group, area, class`, and any columns after these are ignored. The class is `a` real, `b` forwarded, `c` stub or `d` unbound binding.

Each flag falls back to an environment variable: `OL_PARITY_CORES` (`NAME=PATH` entries joined by `os.pathsep`), `OL_PARITY_IMAGE`, `OL_PARITY_IMAGE_FILE`, `OL_PARITY_EXTRA`, `OL_PARITY_OURS` and `OL_PARITY_OUT`.

## Output

The tool writes `surface.json` and `surface.md` into `--out-dir`.

- **Reference exports.** Every export of each reference core is listed by ordinal, name and forwarder, and is classified against our core: `real`, `forwarded`, `stub`, `unbound`, or `missing` when our core lacks it.
- **Image imports.** Every import the image takes from each core is classified the same way.
- **Counts.** The tool counts each class per area and per group.
- **Core comparisons.** Each pair of cores is compared on ordinals, names, forwarders, imports and sections.

Real inputs are private, so `--out-dir` must lie outside any git work tree, after following symlinks. The tests use synthetic images only. The private check runs only when `OL_PARITY_CORES` and `OL_PARITY_OURS` are set and every file they and the optional variables name exists, and is skipped otherwise.

Exit status: `0` when the report is written; `2` for unusable input or an output path inside a git work tree.
