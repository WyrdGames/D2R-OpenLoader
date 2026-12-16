# tools/scrub

Stdlib-only Python 3 scrubber for the D2R-OpenLoader tree (`SCRUB` gate; `IMG-FREE` with `--img-free`; `SCRUB-PRIV` when given a private pattern file).

    python3 tools/scrub/scrub.py [--repo DIR] [--staged] [--history] [--history-content]
                                 [--range REVLIST] [--pre-push] [--remote-url URL]
                                 [--message-file FILE] [--private-patterns FILE] [--require-private] [--img-free]
    python3 -m unittest discover -s tools/scrub -v

Exit codes: 0 clean, 1 violations, 2 usage or environment error. Each violation prints as `path:line: RULE-ID: message`; a path hit uses line 0. Matched text is never printed.

| Mode | Scans |
|---|---|
| default | tracked and untracked-not-ignored files in the work tree (a plain directory walk outside git) |
| `--staged` | the staged blobs (pre-commit) and the configured author identity |
| `--message-file F` | a commit message file (commit-msg) and the configured author identity |
| `--history` | every commit: author must be exactly the required identity, no co-author or tool attribution trailer, no banned term in message or committer |
| `--history-content` | every file version ever committed |
| `--range REVLIST` | limit `--history` and `--history-content` to the given `git rev-list` arguments (skips the worktree scan) |
| `--pre-push` | read `git pre-push` ref updates from stdin, exclude locally-present remote-old OIDs and (for new and updated remote refs when `--remote-url` is given) locally-present commits advertised by `git ls-remote` against the push URL (failing closed to a full scan if `ls-remote` is omitted or fails), and run public, `IMG-FREE` and private scans over one shared git read |
| `--img-free` | the same tree (or `--staged`, `--history-content`) but only the image-related rule families, see below |

`--history`, `--history-content` and the default tree scan combine. `--repo` should be the repository root.

## Rule families

| Family | What it catches |
|---|---|
| `BAN-*` | public banned terms. Includes `.koishi` (`BAN-KOISHI`), `.maho`, `.d2rsym`, `DASM` and `dasm_decode` in any spelling (`BAN-DASM-DECODE`), decompiler and cookie terms, private paths and addresses |
| `NAME-*` | naming rule: `od2r`, `open_d2r`, `OpenD2R` and `D2ROpenLoader` fail everywhere; `d2rl_` and `d2rl::` are allowed only in `compat/abi4/`, `compat/abi5/`, `compat/tests/` and `third_party/d2rl_pluginsdk/`, apart from the protocol names below; `D2RCore` (case sensitive, also `D2RCORE`) is allowed only in `compat/d2rcore/`, `docs/specs/d2rcore-compat/` and `third_party/d2rl_pluginsdk/`. Lower-case directory names such as `compat/d2rcore` are not matched, and `NAME-D2RCORE` is not applied to commit messages |
| `PACKER`, `PACKER-PATH`, `PACKER-SECTION` | packer, protector or obfuscator tool names in build files (`PACKER`) and in file or directory names (`PACKER-PATH`), and section markers such as `UPX0`, `.vmp0`, `.themida` in any file |
| `EXT-BANNED`, `BIN-*` | banned file types (including `.olpatch` local runtime patch tables, strictly banned from git) and binaries (only validated small `.png` and `.ico` pass); `BIN-EXECUTABLE` for a PE, ELF or Mach-O image |
| `IMG-EMBEDDED-PE` | a PE image (MZ header whose `e_lfanew` points at `PE\0\0`) inside any file, including appended to an allowed `.png` or `.ico` and inside a base64 blob |
| `IMG-B64-BLOB` | a base64 byte array of 256 or more characters, inline or wrapped over lines (quotes and C string pieces allowed). Pure hex lines, runs of one character and low-variety text are ignored |
| `IMG-HEX-BLOB`, `IMG-HEX-MZ` | a hex byte array: 32 or more bytes as `0x41, 0x42`, `\x41\x42`, `41 42` (space or comma), 65 or more as `41:42` or `41-42`, or 256 or more contiguous hex digits (a run with four or fewer distinct digits, such as zero padding, is ignored); and any hex spelling of an `MZ` executable header (contiguous, spaced, `0x` lists or `\x` escapes) |
| `MANIFEST-REALIMAGE` | open manifests exist only for the fakegame: any file under `manifests/builds/` (at any depth) fails, and under `manifests/` only `manifests/schema/` and `manifests/fakegame/` are allowed (a loose `manifests/README.md` fails too) |
| `MANIFEST-*` | files under `manifests/fakegame/` must be `.toml` that pass a strict key and value-shape schema (`schema_version`, `[build]` with `timestamp`/`size`/`key`, and `[[anchors]]`/`[[entries]]` with `name`, `side = "client"`, `rva`, `length`, `mask` (00/ff pairs or `x`/`?`), `sha256` (64 hex), `kind`, `section`, `notes`); any other key or byte-like payload fails (`MANIFEST-SCHEMA`, `MANIFEST-FORMAT`), and raw byte keys or byte runs fail (`MANIFEST-RAWBYTES`, `MANIFEST-HEXRUN`, also under `manifests/builds/`) |
| `DECOMP-NAME`, `DECOMP-IDA-NAME`, `DECOMP-TYPE` | decompiler and disassembler names anywhere in the repo, including code comments, docs and commit messages (see below) |
| `SPEC-*` | spec pattern set, applied only to `docs/specs/**` (see below) |
| `HIST-*` | identity and trailers (commit author, annotated tag tagger and message, and `Co-Authored-By`, `Generated-by`, `Assisted-by`, `Powered-by`, `Authored-with`, `Helped-by` style trailers) |
| `PRIV-nnn` | private patterns |

`BIN-PNG` also rejects PNG text chunks, unknown chunks and data after `IEND`; printable text inside allowed `.png` and `.ico` files is scanned like any other file. `--message-file` ignores git `#` comment lines and everything below the scissors line. Paths that contain a private term are printed as `redacted-path-<hash>`, and non-ASCII or control characters in names are escaped in the output.

## ABI 4 protocol names (`PROTOCOL_NAME_ALLOW`)

The vendored PluginSDK defines names that are part of the ABI 4 plugin contract, so the core host must keep them, like the `D2RL`/`D2EM` wire magics. `NAME-D2RL` skips a match only when it lies inside one of these whole identifiers (a longer identifier such as `D2RL_PLUGIN_abi` or `d2rl_core_foo` still fails, also on the same line as an allowed one):

| Allowed text | Where |
|---|---|
| `D2RL_PLUGIN_[A-Z0-9_]+` (includes `D2RL_PLUGIN_SDK_DIR`) and `D2RLPlugin\w*` | everywhere |
| the path string `third_party/d2rl_pluginsdk` | everywhere |
| `D2RL_FIXTURES` and `d2rl_fixture_` (targets defined under `compat/tests/abi4/fixtures/`) | only `core/host/CMakeLists.txt` and the kept compat paths |

Allowlists are tables in `scrub.py` (`ALLOW`, `PROTOCOL_NAME_ALLOW`, `EXT_EXEMPT_PATHS`, `BINARY_ALLOWLIST`), so every exception shows up in review. The scrubber's own three files may carry `BAN-*`, `NAME-*` and `PACKER*` terms and nothing else.

## Decompiler names (whole repo)

| Rule | Fails on |
|---|---|
| `DECOMP-NAME` | `FUN_`, `DAT_`, `LAB_`, `PTR_`, `SUB_`, `EXT_`, `UNK_`, `Catch_All_[@]`, `switchD_`, `caseD_` followed by 4 to 16 hex digits that include a digit, e.g. `FUN_c0ffee1234`. Case sensitive, so `DATA_SIZE`, `PTR_SIZE`, `LABEL_`, `FUN_x` and `DAT_ADD` pass; `PTR_FUN_...` and `thunk_FUN_...` are caught through the inner name |
| `DECOMP-IDA-NAME` | `sub_`, `loc_`, `off_`, `unk_`, `byte_`, `word_`, `dword_`, `qword_` followed by 6 to 16 hex digits including a digit |
| `DECOMP-TYPE` | `undefined1`..`undefined8`, `uVar1` / `puVar3` style names, `unaff_*`, `in_EAX` style names |

`tools/scrub/` itself may carry these shapes (rule examples and test fixtures); nothing else may. `DECOMP-*` is not part of `--img-free`.

The build stamps and build numbers of real images are not in this public scrubber; they belong to the local private pattern file (`SCRUB-PRIV`).

## Spec pattern set (`docs/specs/**`)

Published specs describe behaviour, not the image. These rules apply only under `docs/specs/` (nested directories included, so `docs/specs/d2rcore-compat/` is covered):

| Rule | Fails on |
|---|---|
| `SPEC-DECOMPILER-NAME` | the bare prefixes `FUN_`, `DAT_`, `LAB_`, `PTR_` even without an address (case sensitive); the `DECOMP-*` rules apply here too |
| `SPEC-DECOMPILER-VAR` | `param_1` and `local_1c` style names |
| `SPEC-ADDRESS` | `0x` values of 5 or more hex digits that look like an address or RVA. Exempt: one repeated digit (`0xFFFFFFFF`), a power of two (`0x80000000`, `0x10000`) and `2^n - 1` masks (`0x7FFFFFFF`). Use decimal or a vector file for other large constants |
| `SPEC-ADDRESS-LABELLED` | a bare 6 to 16 digit hex value (with a letter and a digit) right after `rva`, `va`, `addr`, `address`, `offset`, `base`, `ptr` or `pointer` |
| `SPEC-STRUCT-OFFSET` | `+0x1c` shapes, `offsetof(`, a table row whose first cell is a hex or `+N` offset, `/* 0x04 */` field comments, `offset 0x..` |

## IMG-FREE mode

    python3 tools/scrub/scrub.py --repo . --img-free [--staged] [--history-content]

Runs only the image-related families and reports only them: `IMG-*`, `BIN-EXECUTABLE`, `BIN-NOTALLOWED`, `EXT-BANNED`, `PACKER*`, `BAN-KOISHI`, `BAN-MAHO`, `BAN-D2RSYM`, `BAN-DASM`, `BAN-DASM-DECODE`, `BAN-WINLICENSE`, `BAN-BNET-PATCHES`, `MANIFEST-*`, `NAME-D2RCORE`, plus `FILE-TOO-LARGE` and `SCRUB-IO`. The summary line reads `scrub: img-free mode, N file(s) scanned`. It takes no private patterns (including `SCRUB_PRIVATE_PATTERNS`), `--history` or `--message-file`; combining them exits 2. The path exceptions are the same as in the normal scan. CI runs it as its own `IMG-FREE` step.

## Private patterns (`SCRUB-PRIV`, local only)

    python3 tools/scrub/scrub.py --repo . --private-patterns /path/outside/the/repo/private.txt
    SCRUB_PRIVATE_PATTERNS=/path/outside/the/repo/private.txt python3 tools/scrub/scrub.py --repo . --history --history-content

Start from `tools/scrub/private-patterns.template`: copy it outside the repository and fill it in there. The template has comments and category headers only, no values. The file format:

- one pattern per line; blank lines and `#` comments are ignored
- a plain line is a literal, case-insensitive match; a `re:` prefix makes it a case-insensitive regular expression
- a line that is only `[name]` starts a category (`[stamps]`, `[rvas]`, `[names]`, `[emails]` in the template; any `[a-z][a-z0-9_-]*` works); patterns before the first header have no category
- ids stay globally numbered `PRIV-001`, `PRIV-002`, and the message shows the category: `private pattern #2 [rvas] matched`. Matched text and pattern values are never printed

The file must live outside the repository (the tool refuses a file inside it). The tool refuses to run private patterns when `CI` or `GITHUB_ACTIONS` is set to anything except empty, `0`, `false` or `no` (exit 2, nothing scanned), whether the file came from `--private-patterns` or the environment variable. Public scans are unaffected. Run `SCRUB-PRIV` locally only, never in CI.

A private file that loads 0 patterns (empty, comments and headers only, or an unfilled template copy) is a usage error (exit 2), and a UTF-8 BOM or CRLF line endings are accepted. `--require-private` additionally fails (exit 2) when neither `--private-patterns` nor `SCRUB_PRIVATE_PATTERNS` is given. The `pre-commit`, `commit-msg` and `pre-push` hooks all pass it, so a commit or push is refused when the variable is unset, not exported (a plain `VAR=file` assignment is not inherited by `git`), points at a missing file, or loads 0 patterns. Each hook prints `scrub: N private pattern(s) loaded`; check that N is nonzero. CI never runs the hooks and keeps scanning without private patterns.
