# OpenLoader Clean-91923 — All-In-One Portable Package (`d2r-91923-clean`)

> **Open-Source Script Template (LGPL-3.0-or-later).**
> These installer, launcher, and uninstaller scripts and this README are open-source (`LGPL-3.0-or-later`). They do not ship any game executable, manifest payload, or runtime binary patch table—when assembling a local portable package, you must supply your own legally owned `d2r-91923-clean.exe`, `owner-manifests/`, and runtime binary patch table (`*.olpatch`, e.g. `clean91923.olpatch`), which stay strictly local and are never shipped in git or public `OpenLoader.zip` or redistributed publicly.

## What This Package Does

- Installs **everything** strictly inside `<D2R>/OpenLoader/`, including the local runtime binary patch table (`clean91923.olpatch`) alongside `image/d2r-91923-clean.exe` and `manifests/d2r-91923-clean/`.
- Writes **zero files** to `<D2R>/` root.
- Never modifies `D2R.exe`, `.build.info`, `Data/`, `mods/`, saves, or third-party folders.
- Creates `<D2R>/OpenLoader/OpenLoader.toml` from `OpenLoader.toml.example` on first install and preserves an existing `OpenLoader.toml` untouched on upgrade or reinstall.
- Passes the local runtime binary patch table (`*.olpatch`) to `ol_private_launch.exe` via `--patch-table <path>` (defaulting to `<D2R>/OpenLoader/clean91923.olpatch`, auto-discovered or overridden via `--patch-table FILE`).
- Materializes the Clean-91923 extended BSS cache inside `<D2R>/OpenLoader/cache/` at launch and removes `OpenLoader/cache/` cleanly on uninstall.

---

## Windows Quick Start

### 1. Install

Extract this zip into its own temporary folder (do not extract flat into `<D2R>`), then run:

```bat
install_openloader_clean91923.bat
```

Or pass your Diablo II Resurrected folder explicitly:

```bat
install_openloader_clean91923.bat "C:\Program Files (x86)\Diablo II Resurrected"
```

### 2. One-Time DC-3 Offline Firewall Setup

Before `--stop-before-entry` or live launch on Windows, block outbound network traffic:

1. In **Windows Defender Firewall** -> **Outbound Rules**, add Block rules for:
   - `<D2R>\OpenLoader\ol_private_launch.exe`
   - `<D2R>\BlizzardError.exe`
2. Create `<D2R>\OpenLoader\dc3-verified.marker` with `DC-3 block verified` on line 1 (or pass `--dc3-marker FILE`).

### 3. Verify & Launch a Mod

Dry-run check (no DC-3 marker required):

```bat
cd /d "C:\Program Files (x86)\Diablo II Resurrected"
OpenLoader\launch_openloader_clean91923.bat --dry-run --mod mymod -txt
```

Launch a mod (example: `mymod`):

```bat
cd /d "C:\Program Files (x86)\Diablo II Resurrected"
OpenLoader\launch_openloader_clean91923.bat --mod mymod -txt
```

---

## Linux / Steam Deck / Proton / `umu-run` / Wine Quick Start

### 1. Install

Extract this zip into its own temporary folder, then run:

```bash
./install_openloader_clean91923.sh
```

Or pass `<D2R>` (or set `WINEPREFIX`) explicitly:

```bash
./install_openloader_clean91923.sh "$HOME/Games/diablo-ii-resurrected/drive_c/Program Files (x86)/Diablo II Resurrected"
```

### 2. Verify & Launch a Mod

`launch_openloader_clean91923.sh` automatically detects:
- `WINEPREFIX` whenever `<D2R>` is inside `<prefix>/drive_c/...` (override with `WINEPREFIX=/path/to/prefix`).
- Runner priority: `OL_RUNNER` -> `PROTON_BIN` -> `umu-run` (with auto-discovered Steam Proton Experimental / GE-Proton) -> direct Steam/GE-Proton -> `wine`.
- **Automatic DC-3 isolation:** live launches enter a loopback-only `unshare` network+mount namespace with isolated Wine socket directories and drop capabilities before starting the game. Pass `--no-netns` (or `OL_NO_NETNS=1`) only if user namespaces are disabled and you have manually verified firewall isolation and created `OpenLoader/dc3-verified.marker`.

Dry-run check:

```bash
cd "$HOME/Games/diablo-ii-resurrected/drive_c/Program Files (x86)/Diablo II Resurrected"
./OpenLoader/launch_openloader_clean91923.sh --dry-run --mod mymod -txt
```

Launch a mod (auto-detects `umu-run` / Proton / Wine):

```bash
cd "$HOME/Games/diablo-ii-resurrected/drive_c/Program Files (x86)/Diablo II Resurrected"
./OpenLoader/launch_openloader_clean91923.sh --mod mymod -txt
```

Examples with explicit runner or prefix overrides:

```bash
# umu-run with a specific Proton folder and WINEPREFIX:
WINEPREFIX="/path/to/prefix" PROTONPATH="/path/to/GE-Proton" \
  ./OpenLoader/launch_openloader_clean91923.sh --mod mymod -txt

# Direct Steam Proton (requires a .../pfx WINEPREFIX):
WINEPREFIX="/path/to/compatdata/pfx" PROTON_BIN="/path/to/Proton - Experimental/proton" \
  ./OpenLoader/launch_openloader_clean91923.sh --mod mymod -txt

# Plain Wine:
WINEPREFIX="/path/to/prefix" OL_RUNNER=wine \
  ./OpenLoader/launch_openloader_clean91923.sh --mod mymod -txt
```

---

## Upgrading & Uninstalling

- **Upgrade / Reinstall:** re-run `install_openloader_clean91923.bat` (Windows) or `./install_openloader_clean91923.sh` (Linux). Your existing `OpenLoader/OpenLoader.toml` is preserved untouched.
- **Uninstall (preserves `OpenLoader.toml` and user files, removes `OpenLoader/cache/`):**
  - Windows:
    ```bat
    OpenLoader\uninstall_openloader_clean91923.bat
    ```
  - Linux / Proton:
    ```bash
    ./OpenLoader/uninstall_openloader_clean91923.sh
    ```
  - Add `--purge-config` to also delete `OpenLoader/OpenLoader.toml` and `OpenLoader/logs/`.
