#!/usr/bin/env bash
set -euo pipefail

SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GAME_DIR=""
PURGE_CONFIG=0

usage() {
  cat <<'EOF'
Usage: uninstall_openloader_clean91923.sh [D2R_DIR] [--purge-config]
       uninstall_openloader_clean91923.sh --game-dir <D2R_DIR> [--purge-config]

Removes all installed OpenLoader Clean-91923 files and OpenLoader/cache/ from <D2R>/OpenLoader/.
By default, OpenLoader.toml and user-added files are preserved; pass --purge-config to also remove OpenLoader.toml and logs/.
Retail D2R, mods, saves, and third-party folders are never touched.
EOF
}

while (($#)); do
  case "$1" in
    -h|--help)
      usage
      exit 0
      ;;
    --yes|-y)
      shift
      ;;
    --purge-config)
      PURGE_CONFIG=1
      shift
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
      echo "Run uninstall_openloader_clean91923.sh --help for usage." >&2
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

is_d2r_with_ol() {
  local d="$1"
  [[ -d "$d" && -f "$d/D2R.exe" && -f "$d/.build.info" && -d "$d/Data" && -d "$d/OpenLoader" ]]
}

detect_game_dir() {
  local parent
  parent="$(dirname "$SELF_DIR")"
  if [[ "$(basename "$SELF_DIR")" == "OpenLoader" && -d "$parent/OpenLoader" ]]; then
    GAME_DIR="$parent"
    return 0
  fi
  if is_d2r_with_ol "$parent"; then
    GAME_DIR="$parent"
    return 0
  fi

  if [[ -n "${WINEPREFIX:-}" ]]; then
    local cand
    for cand in \
      "$WINEPREFIX/drive_c/Program Files (x86)/Diablo II Resurrected" \
      "$WINEPREFIX/drive_c/Program Files/Diablo II Resurrected"; do
      if is_d2r_with_ol "$cand"; then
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
      is_d2r_with_ol "$cand" || continue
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
    echo "ERROR: multiple Diablo II Resurrected installs with OpenLoader/ were found; pass the target path explicitly:" >&2
    for cand in "${matches[@]}"; do
      echo "  $cand" >&2
    done
    exit 3
  fi

  echo "ERROR: could not locate a Diablo II Resurrected folder with OpenLoader/." >&2
  echo "Pass the path explicitly: ./uninstall_openloader_clean91923.sh \"/path/to/Diablo II Resurrected\"" >&2
  exit 3
}

if [[ -z "$GAME_DIR" ]]; then
  detect_game_dir
fi

GAME_DIR="${GAME_DIR%/}"
if [[ -z "$GAME_DIR" || "$GAME_DIR" == "/" ]]; then
  echo "ERROR: refusing to uninstall from root path." >&2
  exit 3
fi
[[ -d "$GAME_DIR" ]] || { echo "ERROR: folder not found: $GAME_DIR" >&2; exit 3; }

TARGET="$GAME_DIR/OpenLoader"
if [[ -L "$TARGET" ]]; then
  echo "ERROR: refusing to modify symlink: $TARGET. Nothing was removed." >&2
  exit 2
fi
[[ -d "$TARGET" ]] || { echo "ERROR: OpenLoader folder not found at $TARGET. Nothing was removed." >&2; exit 3; }

SUBDIRS=(
  "image"
  "bindings"
  "manifests"
  "manifests/d2r-91923-clean"
  "cache"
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

for sub in "${SUBDIRS[@]}"; do
  p="$TARGET/$sub"
  if [[ -L "$p" ]]; then
    echo "ERROR: refusing to modify symlink: $p. Nothing was removed." >&2
    exit 2
  fi
done
if ((PURGE_CONFIG)) && [[ -L "$TARGET/logs" ]]; then
  echo "ERROR: refusing to modify symlink: $TARGET/logs. Nothing was removed." >&2
  exit 2
fi

refuse_protected() {
  echo "ERROR: refusing to modify \"$TARGET\" because it contains a protected retail entry ($1)." >&2
  echo "Nothing was removed." >&2
  exit 3
}

[[ ! -e "$TARGET/D2R.exe" ]] || refuse_protected "D2R.exe"
[[ ! -e "$TARGET/.build.info" ]] || refuse_protected ".build.info"

if [[ -e "$TARGET/Data" ]]; then
  [[ -d "$TARGET/Data" ]] || refuse_protected "Data"
  # Distinguish retail Data/ from OpenLoader's lowercase data/stash/ on both case-sensitive and case-insensitive FS.
  if [[ ! -d "$TARGET/data" ]] || [[ "$(stat -c '%d:%i' "$TARGET/Data" 2>/dev/null)" != "$(stat -c '%d:%i' "$TARGET/data" 2>/dev/null)" ]]; then
    refuse_protected "Data/"
  fi
  if [[ ! -d "$TARGET/Data/stash" ]] || find "$TARGET/Data" -mindepth 1 ! -path "$TARGET/Data/stash" ! -path "$TARGET/Data/stash/*" -print -quit | grep -q .; then
    refuse_protected "Data/"
  fi
fi

if find "$TARGET" \( -name 'D2R.exe' -o -name '.build.info' \) -print -quit | grep -q .; then
  refuse_protected "nested retail file"
fi

check_owned_dir() {
  local dir="$1"
  if [[ -e "$dir" ]]; then
    if [[ ! -d "$dir" ]]; then
      echo "ERROR: refusing to remove non-directory path: $dir. Nothing was removed." >&2
      exit 2
    fi
    if find "$dir" -type l -print -quit | grep -q .; then
      echo "ERROR: refusing to remove symlink inside directory: $dir. Nothing was removed." >&2
      exit 2
    fi
  fi
}

check_owned_dir "$TARGET/cache"
if ((PURGE_CONFIG)); then
  check_owned_dir "$TARGET/logs"
fi

OWNED_FILES=(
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
  "ol_private_launch.exe"
  "ol_private_host.dll"
  "OpenLoaderCompatCore.dll"
  "image/d2r-91923-clean.exe"
  "bindings/d2r-91923-clean.toml"
  "clean91923.olpatch"
  "data-builds.toml"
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

OWNED_RELS=("${OWNED_FILES[@]}")
for m in "${MANIFEST_NAMES[@]}"; do
  OWNED_RELS+=("manifests/d2r-91923-clean/$m")
done
if ((PURGE_CONFIG)); then
  OWNED_RELS+=("OpenLoader.toml")
fi

for rel in "${OWNED_RELS[@]}"; do
  p="$TARGET/$rel"
  if [[ -L "$p" ]]; then
    echo "ERROR: refusing to remove symlink: $p. Nothing was removed." >&2
    exit 2
  fi
  if [[ -e "$p" && ! -f "$p" ]]; then
    echo "ERROR: refusing to remove non-regular path: $p. Nothing was removed." >&2
    exit 2
  fi
done

for rel in "${OWNED_RELS[@]}"; do
  p="$TARGET/$rel"
  if [[ -f "$p" && ! -L "$p" ]]; then
    rm -f -- "$p"
  fi
done

if [[ -d "$TARGET/cache" && ! -L "$TARGET/cache" ]]; then
  rm -rf -- "$TARGET/cache"
fi
if ((PURGE_CONFIG)) && [[ -d "$TARGET/logs" && ! -L "$TARGET/logs" ]]; then
  rm -rf -- "$TARGET/logs"
fi

for sub in \
  "image" \
  "bindings" \
  "manifests/d2r-91923-clean" \
  "manifests" \
  "plugins" \
  "data/stash" \
  "data" \
  "docs/d2rgs" \
  "docs/integration" \
  "docs/user/compat" \
  "docs/user/guide" \
  "docs/user" \
  "docs"; do
  rmdir "$TARGET/$sub" 2>/dev/null || true
done
rmdir "$TARGET" 2>/dev/null || true

left=""
for rel in "${OWNED_RELS[@]}"; do
  if [[ -e "$TARGET/$rel" || -L "$TARGET/$rel" ]]; then
    left="$rel"
    break
  fi
done
if [[ -z "$left" && ( -e "$TARGET/cache" || -L "$TARGET/cache" ) ]]; then
  left="cache"
fi
if ((PURGE_CONFIG)) && [[ -z "$left" && ( -e "$TARGET/logs" || -L "$TARGET/logs" ) ]]; then
  left="logs"
fi

if [[ -n "$left" ]]; then
  echo "ERROR: could not remove $left from \"$TARGET\"." >&2
  echo "Close Diablo II Resurrected and any OpenLoader window, then run the uninstaller again." >&2
  exit 4
fi

echo "Removed OpenLoader Clean-91923 and cache from \"$TARGET\"."
if ((PURGE_CONFIG)); then
  echo "OpenLoader.toml and logs were also removed (--purge-config)."
else
  echo "Existing OpenLoader.toml and any user-added files were preserved."
fi
echo "Retail D2R, mods, saves, and third-party folders were not touched."
