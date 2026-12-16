#!/usr/bin/env bash
set -euo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GAME_DIR=""

usage() {
  cat <<'EOF'
Usage: install_openloader_clean91923.sh [D2R_DIR]
       install_openloader_clean91923.sh --game-dir <D2R_DIR>

Installs the full all-in-one OpenLoader Clean-91923 package strictly into <D2R>/OpenLoader/.
Zero files are written to <D2R>/ root. Existing OpenLoader.toml is preserved on upgrade.
If D2R_DIR is omitted, the parent folder, $WINEPREFIX, and common Proton/Steam locations are scanned.
EOF
}

while (($#)); do
  case "$1" in
    -h|--help)
      usage
      exit 0
      ;;
    --game-dir)
      if (($# < 2)) || [[ -z "$2" ]]; then
        echo "ERROR: --game-dir requires a folder path." >&2
        exit 2
      fi
      GAME_DIR="$2"
      shift 2
      ;;
    -*)
      echo "ERROR: unrecognised argument: $1" >&2
      echo "Run install_openloader_clean91923.sh --help for usage." >&2
      exit 2
      ;;
    *)
      if [[ -n "$GAME_DIR" ]]; then
        echo "ERROR: unexpected extra argument: $1" >&2
        exit 2
      fi
      GAME_DIR="$1"
      shift
      ;;
  esac
done

is_d2r_dir() {
  local d="$1"
  [[ -d "$d" && -f "$d/D2R.exe" && -f "$d/.build.info" && -d "$d/Data" ]]
}

detect_game_dir() {
  local parent
  parent="$(dirname "$SRC")"
  if is_d2r_dir "$parent"; then
    GAME_DIR="$parent"
    return 0
  fi

  if [[ -n "${WINEPREFIX:-}" ]]; then
    local cand
    for cand in \
      "$WINEPREFIX/drive_c/Program Files (x86)/Diablo II Resurrected" \
      "$WINEPREFIX/drive_c/Program Files/Diablo II Resurrected"; do
      if is_d2r_dir "$cand"; then
        GAME_DIR="$cand"
        return 0
      fi
    done
  fi

  local -a matches=()
  local -a seen=()
  local cand real prev dup

  if [[ -n "${HOME:-}" ]]; then
    shopt -s nullglob
    local -a globs=(
      "$HOME"/Games/*/compatdata/pfx/drive_c/"Program Files (x86)"/"Diablo II Resurrected"
      "$HOME"/Games/*/compatdata/*/pfx/drive_c/"Program Files (x86)"/"Diablo II Resurrected"
      "$HOME"/Games/*/drive_c/"Program Files (x86)"/"Diablo II Resurrected"
      "$HOME"/.local/share/Steam/steamapps/common/"Diablo II Resurrected"
      "$HOME"/.local/share/Steam/steamapps/compatdata/*/pfx/drive_c/"Program Files (x86)"/"Diablo II Resurrected"
      "$HOME"/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/"Diablo II Resurrected"
      "$HOME"/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/compatdata/*/pfx/drive_c/"Program Files (x86)"/"Diablo II Resurrected"
    )
    shopt -u nullglob
    for cand in "${globs[@]}"; do
      is_d2r_dir "$cand" || continue
      real="$(realpath "$cand")"
      dup=0
      for prev in "${seen[@]}"; do
        [[ "$prev" == "$real" ]] && { dup=1; break; }
      done
      ((dup)) && continue
      seen+=("$real")
      matches+=("$cand")
    done
  fi

  if ((${#matches[@]} == 1)); then
    GAME_DIR="${matches[0]}"
    return 0
  elif ((${#matches[@]} > 1)); then
    echo "ERROR: multiple Diablo II Resurrected installs were found; pass the target path explicitly:" >&2
    for cand in "${matches[@]}"; do
      echo "  $cand" >&2
    done
    exit 3
  fi

  echo "ERROR: could not auto-detect your Diablo II Resurrected folder." >&2
  echo "Pass the path explicitly: ./install_openloader_clean91923.sh \"/path/to/Diablo II Resurrected\"" >&2
  exit 3
}

if [[ -z "$GAME_DIR" ]]; then
  detect_game_dir
fi

GAME_DIR="${GAME_DIR%/}"
[[ -n "$GAME_DIR" && -d "$GAME_DIR" ]] || { echo "ERROR: folder not found: $GAME_DIR" >&2; exit 3; }

if [[ -f "$SRC/D2R.exe" ]]; then
  echo "ERROR: this package was extracted flat into a game folder ($SRC)." >&2
  echo "Extract the archive into its own temporary folder and re-run from there. Nothing was changed." >&2
  exit 3
fi

[[ -f "$GAME_DIR/D2R.exe" ]] || { echo "ERROR: $GAME_DIR/D2R.exe was not found. Nothing was changed." >&2; exit 3; }
[[ -f "$GAME_DIR/.build.info" ]] || { echo "ERROR: $GAME_DIR/.build.info was not found. Nothing was changed." >&2; exit 3; }
[[ -d "$GAME_DIR/Data" ]] || { echo "ERROR: $GAME_DIR/Data was not found. Nothing was changed." >&2; exit 3; }

DEST="$GAME_DIR/OpenLoader"
PAYLOAD_SRC="$SRC/OpenLoader"
if [[ -f "$SRC/OpenLoaderCore.dll" ]]; then
  PAYLOAD_SRC="$SRC"
fi

PUB_FILES=(
  "COPYING"
  "LICENSE"
  "OpenLoader.toml.example"
  "OpenLoaderCore.dll"
  "THIRD_PARTY_NOTICES.md"
  "data/stash/openloader_stash_tab_body.json"
  "docs/d2rgs/README.md"
  "docs/integration/combat-host.md"
  "docs/integration/compat-record-mode.md"
  "docs/integration/host-attach.md"
  "docs/integration/log-lines.md"
  "docs/integration/settings-host.md"
  "docs/user/compat/compat-matrix.md"
  "docs/user/guide/getting-started.md"
  "docs/user/guide/joining-d2rgs.md"
  "docs/user/guide/log-lines.md"
  "docs/user/guide/retail-data.md"
  "ol_mapper_launch.exe"
  "ol_tls_host.dll"
  "openloader-dump.exe"
  "plugins/openloader-lua.dll"
)

CLEAN_FILES=(
  "ol_private_launch.exe"
  "ol_private_host.dll"
  "OpenLoaderCompatCore.dll"
  "image/d2r-91923-clean.exe"
  "bindings/d2r-91923-clean.toml"
  "clean91923.olpatch"
  "data-builds.toml"
)

TOP_FILES=(
  "README.md"
  "install_openloader_clean91923.bat"
  "install_openloader_clean91923.sh"
  "launch_openloader_clean91923.bat"
  "launch_openloader_clean91923.sh"
  "uninstall_openloader_clean91923.bat"
  "uninstall_openloader_clean91923.sh"
)

MANIFEST_NAMES=(
  "automap.toml"
  "bindings.toml"
  "boot.toml"
  "chat.toml"
  "combat.toml"
  "console.toml"
  "controller.toml"
  "gamedata.toml"
  "guards.toml"
  "lifecycle.toml"
  "net.toml"
  "netguard.toml"
  "other.toml"
  "render_audio.toml"
  "saves.toml"
  "stash_ui.toml"
  "strings_ui.toml"
  "ui.toml"
  "units.toml"
  "world.toml"
)

SUBDIRS=(
  "image"
  "bindings"
  "manifests"
  "manifests/d2r-91923-clean"
  "plugins"
  "data"
  "data/stash"
  "docs"
  "docs/d2rgs"
  "docs/integration"
  "docs/user"
  "docs/user/compat"
  "docs/user/guide"
)

for rel in "${PUB_FILES[@]}" "${CLEAN_FILES[@]}"; do
  if [[ ! -f "$PAYLOAD_SRC/$rel" ]]; then
    echo "ERROR: package payload is incomplete; missing $rel. Nothing was changed." >&2
    exit 4
  fi
done
for m in "${MANIFEST_NAMES[@]}"; do
  if [[ ! -f "$PAYLOAD_SRC/manifests/d2r-91923-clean/$m" ]]; then
    echo "ERROR: package payload is incomplete; missing manifests/d2r-91923-clean/$m. Nothing was changed." >&2
    exit 4
  fi
done
for rel in "${TOP_FILES[@]}"; do
  if [[ ! -f "$SRC/$rel" ]]; then
    echo "ERROR: package payload is incomplete; missing $rel. Nothing was changed." >&2
    exit 4
  fi
done

if [[ -L "$DEST" ]]; then
  echo "ERROR: refusing to write through symlink: $DEST. Nothing was changed." >&2
  exit 2
fi
if [[ -e "$DEST" && ! -d "$DEST" ]]; then
  echo "ERROR: destination path exists and is not a directory: $DEST. Nothing was changed." >&2
  exit 2
fi
for sub in "${SUBDIRS[@]}"; do
  p="$DEST/$sub"
  if [[ -L "$p" ]]; then
    echo "ERROR: refusing to write through symlink: $p. Nothing was changed." >&2
    exit 2
  fi
  if [[ -e "$p" && ! -d "$p" ]]; then
    echo "ERROR: destination path exists and is not a directory: $p. Nothing was changed." >&2
    exit 2
  fi
done

for rel in "${PUB_FILES[@]}" "${CLEAN_FILES[@]}" "${TOP_FILES[@]}" "OpenLoader.toml"; do
  dst="$DEST/$rel"
  if [[ -L "$dst" ]]; then
    echo "ERROR: refusing to overwrite symlink: $dst. Nothing was changed." >&2
    exit 2
  fi
  if [[ -d "$dst" ]]; then
    echo "ERROR: refusing to overwrite directory: $dst. Nothing was changed." >&2
    exit 2
  fi
done
for m in "${MANIFEST_NAMES[@]}"; do
  dst="$DEST/manifests/d2r-91923-clean/$m"
  if [[ -L "$dst" ]]; then
    echo "ERROR: refusing to overwrite symlink: $dst. Nothing was changed." >&2
    exit 2
  fi
  if [[ -d "$dst" ]]; then
    echo "ERROR: refusing to overwrite directory: $dst. Nothing was changed." >&2
    exit 2
  fi
done

install_file_atomic() {
  local src="$1" dst="$2" mode="$3"
  local dir tmp
  dir="$(dirname "$dst")"
  if [[ -L "$dst" ]]; then
    echo "ERROR: refusing to overwrite symlink: $dst" >&2
    exit 2
  fi
  if [[ -d "$dst" ]]; then
    echo "ERROR: refusing to overwrite directory: $dst" >&2
    exit 2
  fi
  tmp="$(mktemp "$dir/.ol.XXXXXX")"
  if ! cp -- "$src" "$tmp" || ! chmod "$mode" "$tmp" || ! mv -f -- "$tmp" "$dst"; then
    rm -f -- "$tmp"
    echo "ERROR: failed to install $dst" >&2
    exit 4
  fi
}

if [[ -d "$DEST" && "$(realpath "$SRC")" == "$(realpath "$DEST")" ]]; then
  chmod 0755 "$DEST/install_openloader_clean91923.sh" "$DEST/launch_openloader_clean91923.sh" "$DEST/uninstall_openloader_clean91923.sh"
  echo "OpenLoader Clean-91923 is already in place at \"$DEST\" (all files verified)."
else
  echo "Installing OpenLoader Clean-91923 (Full Portable) into \"$DEST\""
  for sub in "${SUBDIRS[@]}"; do
    mkdir -p "$DEST/$sub"
  done
  for rel in "${PUB_FILES[@]}" "${CLEAN_FILES[@]}"; do
    mode="0644"
    if [[ "$rel" == *.exe || "$rel" == *.dll ]]; then
      mode="0755"
    fi
    install_file_atomic "$PAYLOAD_SRC/$rel" "$DEST/$rel" "$mode"
  done
  for m in "${MANIFEST_NAMES[@]}"; do
    install_file_atomic "$PAYLOAD_SRC/manifests/d2r-91923-clean/$m" "$DEST/manifests/d2r-91923-clean/$m" "0644"
  done
  for rel in "${TOP_FILES[@]}"; do
    mode="0644"
    if [[ "$rel" == *.sh ]]; then
      mode="0755"
    fi
    install_file_atomic "$SRC/$rel" "$DEST/$rel" "$mode"
  done
fi

if [[ -f "$DEST/OpenLoader.toml" ]]; then
  echo "[upgrade] Preserving existing OpenLoader.toml"
else
  install_file_atomic "$DEST/OpenLoader.toml.example" "$DEST/OpenLoader.toml" "0644"
  echo "[install] Created OpenLoader.toml from OpenLoader.toml.example"
fi

echo
echo "OpenLoader Clean-91923 installed into \"$DEST\" (${#MANIFEST_NAMES[@]} manifest files)."
echo "Retail D2R, mods, saves, and third-party folders were not modified."
echo "Launch example:"
echo "  \"$DEST/launch_openloader_clean91923.sh\" --mod mymod -txt"
