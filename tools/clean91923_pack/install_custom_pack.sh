#!/usr/bin/env bash
set -euo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GAME_DIR=""

usage() {
  cat <<'EOF'
Usage: install_custom_pack.sh [D2R_DIR]
       install_custom_pack.sh --game-dir <D2R_DIR>

Installs the Clean-91923 OpenLoader Custom Pack overlay strictly into <D2R>/OpenLoader/.
Public OpenLoader.zip must already be installed in <D2R>/OpenLoader/ first.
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
      echo "Run install_custom_pack.sh --help for usage." >&2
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
  echo "Pass the path explicitly: ./install_custom_pack.sh \"/path/to/Diablo II Resurrected\"" >&2
  exit 3
}

if [[ -z "$GAME_DIR" ]]; then
  detect_game_dir
fi

GAME_DIR="${GAME_DIR%/}"
[[ -n "$GAME_DIR" && -d "$GAME_DIR" ]] || { echo "ERROR: folder not found: $GAME_DIR" >&2; exit 3; }

if [[ -f "$SRC/D2R.exe" ]]; then
  echo "ERROR: this package was extracted flat into a game folder ($SRC)." >&2
  echo "Extract the Custom Pack archive preserving its OpenLoader/ folder and re-run from there. Nothing was changed." >&2
  exit 3
fi

[[ -f "$GAME_DIR/D2R.exe" ]] || { echo "ERROR: $GAME_DIR/D2R.exe was not found. Nothing was changed." >&2; exit 3; }
[[ -f "$GAME_DIR/.build.info" ]] || { echo "ERROR: $GAME_DIR/.build.info was not found. Nothing was changed." >&2; exit 3; }
[[ -d "$GAME_DIR/Data" ]] || { echo "ERROR: $GAME_DIR/Data was not found. Nothing was changed." >&2; exit 3; }

DEST="$GAME_DIR/OpenLoader"
if [[ -L "$DEST" ]]; then
  echo "ERROR: refusing to write through symlink: $DEST. Nothing was changed." >&2
  exit 2
fi
if [[ ! -f "$DEST/OpenLoaderCore.dll" ]]; then
  echo "ERROR: $DEST/OpenLoaderCore.dll was not found." >&2
  echo "Install public OpenLoader.zip into \"$GAME_DIR\" first, then re-run this installer." >&2
  echo "Nothing was written." >&2
  exit 2
fi

CP_FILES=(
  "ol_private_launch.exe"
  "ol_private_host.dll"
  "OpenLoaderCompatCore.dll"
  "image/d2r-91923-clean.exe"
  "bindings/d2r-91923-clean.toml"
  "clean91923.olpatch"
  "data-builds.toml"
  "install_custom_pack.bat"
  "install_custom_pack.sh"
  "uninstall_custom_pack.bat"
  "uninstall_custom_pack.sh"
  "launch_custom_pack.bat"
  "launch_custom_pack.sh"
  "README-CustomPack.md"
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

for rel in "${CP_FILES[@]}"; do
  if [[ ! -f "$SRC/$rel" ]]; then
    echo "ERROR: Custom Pack payload is incomplete; missing $rel next to this script. Nothing was changed." >&2
    exit 4
  fi
done
for m in "${MANIFEST_NAMES[@]}"; do
  if [[ ! -f "$SRC/manifests/d2r-91923-clean/$m" ]]; then
    echo "ERROR: Custom Pack payload is incomplete; missing manifests/d2r-91923-clean/$m next to this script. Nothing was changed." >&2
    exit 4
  fi
done

for p in "$DEST" "$DEST/image" "$DEST/bindings" "$DEST/manifests" "$DEST/manifests/d2r-91923-clean"; do
  if [[ -L "$p" ]]; then
    echo "ERROR: refusing to write through symlink: $p. Nothing was changed." >&2
    exit 2
  fi
  if [[ -e "$p" && ! -d "$p" ]]; then
    echo "ERROR: destination path exists and is not a directory: $p. Nothing was changed." >&2
    exit 2
  fi
done

for rel in "${CP_FILES[@]}"; do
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

if [[ "$(realpath "$SRC")" == "$(realpath "$DEST")" ]]; then
  for m in "${MANIFEST_NAMES[@]}"; do
    if [[ ! -f "$DEST/manifests/d2r-91923-clean/$m" ]]; then
      echo "ERROR: Custom Pack payload is incomplete; missing manifests/d2r-91923-clean/$m in \"$DEST\"." >&2
      exit 4
    fi
  done
  chmod 0755 "$DEST/install_custom_pack.sh" "$DEST/uninstall_custom_pack.sh" "$DEST/launch_custom_pack.sh"
  echo "OpenLoader Clean-91923 Custom Pack is already in place at \"$DEST\" (${#MANIFEST_NAMES[@]} manifest files verified)."
  echo "Existing OpenLoader.toml, public OpenLoader files, retail D2R, mods, and third-party folders were not modified."
  echo "Launch example:"
  echo "  \"$DEST/launch_custom_pack.sh\" --mod mymod -txt"
  exit 0
fi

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
  tmp="$(mktemp "$dir/.cp.XXXXXX")"
  if ! cp -- "$src" "$tmp" || ! chmod "$mode" "$tmp" || ! mv -f -- "$tmp" "$dst"; then
    rm -f -- "$tmp"
    echo "ERROR: failed to install $dst" >&2
    exit 4
  fi
}

echo "Installing OpenLoader Clean-91923 Custom Pack into \"$DEST\""
mkdir -p "$DEST/image" "$DEST/bindings" "$DEST/manifests/d2r-91923-clean"

for rel in "${CP_FILES[@]}"; do
  mode="0644"
  if [[ "$rel" == *.sh ]]; then
    mode="0755"
  fi
  install_file_atomic "$SRC/$rel" "$DEST/$rel" "$mode"
done
for m in "${MANIFEST_NAMES[@]}"; do
  install_file_atomic "$SRC/manifests/d2r-91923-clean/$m" "$DEST/manifests/d2r-91923-clean/$m" "0644"
done

echo
echo "OpenLoader Clean-91923 Custom Pack installed into \"$DEST\" (${#MANIFEST_NAMES[@]} manifest files)."
echo "Existing OpenLoader.toml, public OpenLoader files, retail D2R, mods, and third-party folders were not modified."
echo "Launch example:"
echo "  \"$DEST/launch_custom_pack.sh\" --mod mymod -txt"
