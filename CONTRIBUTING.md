# Contributing to OpenLoader

## Pull request workflow

- **`staging` is retired.** Open all pull requests directly against `main` on GitHub
  (`WyrdGames/D2R-OpenLoader`).
- **One CI pass per PR revision targeting `main`, with no duplicate post-merge run.** There is no
  `staging` branch, no post-merge push CI pass (the `push` trigger is disabled on `ci.yml` and
  `manifest.yml`), and no need for extra manual re-runs. Once GitHub Actions CI passes and an owner
  or maintainer approves, merge straight into `main`.
- **Mirror rule.** GitHub is the canonical forge for `main`. Any Forgejo mirror follows GitHub
  automatically—never merge directly into `main` on Forgejo.

## Local pre-push gates

Run the local checks matching [`.github/workflows/ci.yml`](.github/workflows/ci.yml) before pushing
so CI passes on the first run.

### Linux host-neutral build and Python tool suites

```bash
cmake --preset linux-x6
cmake --build build/linux-x6
ctest --test-dir build/linux-x6 --output-on-failure

python3 -m unittest discover -s tools/ownership -v
python3 -m unittest discover -s tools/scrub -v
python3 -m unittest discover -s tools/scanner -v
python3 -m unittest discover -s tools/datacompat -v
python3 -m unittest discover -s tools/parity -v
python3 -m unittest discover -s tools/oracle/tests -v
python3 -m unittest discover -s tools/release -v
```

### Windows cross-build and Wine gates

From Linux, point `OPENLOADER_MSVC_WINE_ROOT` at your local MSVC toolchain directory and run the
cross-build, Wine, ATTACH, and batch-script release tests:

```bash
export OPENLOADER_MSVC_WINE_ROOT="<path-to-msvc-wine-root>"
cmake --preset msvc-wine
cmake --build build/msvc-wine
ctest --test-dir build/msvc-wine -L WINE --output-on-failure
ctest --test-dir build/msvc-wine -L ATTACH --output-on-failure
OPENLOADER_REQUIRE_BAT_TESTS=1 python3 -m unittest discover -s tools/release -v
```

On native Windows (MSVC x64), use the `windows-msvc` preset instead (`cmake --preset windows-msvc`,
`cmake --build --preset windows-msvc`, `ctest --preset windows-msvc --output-on-failure`).

### Clean-room scrub and ownership checks

Run the provenance scrubber and image-free check over your branch before pushing:

```bash
python3 tools/scrub/scrub.py --repo . --range origin/main..HEAD --history --history-content
env -u SCRUB_PRIVATE_PATTERNS python3 tools/scrub/scrub.py --repo . --img-free
```

If you maintain a local private pattern file, pass it via `SCRUB_PRIVATE_PATTERNS`:

```bash
SCRUB_PRIVATE_PATTERNS=$SCRUB_PRIVATE_PATTERNS \
  python3 tools/scrub/scrub.py --repo . --range origin/main..HEAD --history --history-content --require-private
```

For branches assigned to a wave lane in `.ownership/`, verify lane ownership locally:

```bash
python3 tools/ownership/check_ownership.py \
  --auto-map .ownership \
  --branch "$(git branch --show-current)" \
  --base origin/main \
  --head HEAD
```

## Public vs. local-only boundary

- **Team-written code is open-source.** Everything written by the project (engine, SDK, compat core,
  services, plugins, tools, tests, synthetic `fakegame` fixtures, and documentation) goes into this
  public GitHub repository.
- **Game images and real-image manifests stay private/local.** Blizzard's actual game executables
  and the manifests tied to them must never be committed or uploaded. Only synthetic `fakegame`
  manifests belong under `manifests/fakegame/` (see
  [`docs/manifests/CONTRIBUTING.md`](docs/manifests/CONTRIBUTING.md)).
- **No auth/DRM bypasses or copied game assets.** Never include authentication, DRM, Battle.net,
  login, or licence bypasses, and never commit copied CASC assets or proprietary game data.
