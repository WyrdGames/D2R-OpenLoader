#!/usr/bin/env bash
set -euo pipefail

OL_RAW="$(dirname "${BASH_SOURCE[0]}")"
if [[ -L "$OL_RAW" ]]; then
  echo "error: refusing to run from symlinked OpenLoader directory: $OL_RAW" >&2
  exit 2
fi
OL="$(cd "$OL_RAW" && pwd)"
D2R="$(dirname "$OL")"
ORIG_ARGS=("$@")

usage() {
  cat <<'EOF'
Usage: ./OpenLoader/launch_openloader_clean91923.sh [options] [--] [game args...]

Options:
  -h, --help             Show this help and exit 0
  --dry-run              Verify image, manifests and bindings without mapping (skips netns/DC-3)
  --stop-before-entry    Map image and verify bindings, stop before game entry point
  --no-netns             Skip unshare network namespace isolation (same as OL_NO_NETNS=1; requires DC-3 marker)
  -mod, --mod NAME       Activate mod NAME (<D2R>/mods/NAME) and forward -mod NAME to the game
  --game-args STR        Additional game argument string forwarded to D2R
  --dc3-marker FILE      Path to DC-3 offline verification marker file
  --patch-table FILE     Path to runtime patch table file (default: <D2R>/OpenLoader/clean91923.olpatch)
  --                     Forward all remaining arguments directly to D2R (e.g. -txt)

Environment overrides:
  WINEPREFIX             Auto-detected when <D2R> lies under .../drive_c/...
  OL_RUNNER              Explicit runner binary (overrides auto-detection)
  PROTON_BIN             Explicit Proton script/binary (runs with "run")
  PROTONPATH             Explicit Proton folder for umu-run or direct Proton
  GAMEID                 umu-run game ID (default: umu-default)
  OL_NO_NETNS=1          Equivalent to --no-netns
EOF
}

DRY_RUN=0
NO_NETNS=0
if [[ "${OL_NO_NETNS:-0}" == 1 ]]; then
  NO_NETNS=1
fi
USER_DC3_MARKER=""
PATCH_TABLE="$OL/clean91923.olpatch"
launch=()
game=()

while (($#)); do
  case "$1" in
    -h|--help)
      usage
      exit 0
      ;;
    --dry-run)
      DRY_RUN=1
      launch+=("--dry-run")
      shift
      ;;
    --stop-before-entry)
      launch+=("--stop-before-entry")
      shift
      ;;
    --no-netns)
      NO_NETNS=1
      shift
      ;;
    -mod|--mod)
      (($# >= 2)) || { echo "error: $1 requires a mod name" >&2; exit 2; }
      launch+=(--mod "$2")
      shift 2
      ;;
    --game-args)
      (($# >= 2)) || { echo "error: --game-args requires an argument string" >&2; exit 2; }
      launch+=(--game-args "$2")
      shift 2
      ;;
    --dc3-marker)
      (($# >= 2)) || { echo "error: --dc3-marker requires a file path" >&2; exit 2; }
      USER_DC3_MARKER="$(realpath -m "$2")"
      shift 2
      ;;
    --patch-table)
      (($# >= 2)) && [[ -n "$2" ]] || { echo "error: --patch-table requires a file path" >&2; exit 2; }
      PATCH_TABLE="$(realpath -m "$2")"
      shift 2
      ;;
    --)
      shift
      while (($#)); do
        game+=("$1")
        shift
      done
      ;;
    *)
      game+=("$1")
      shift
      ;;
  esac
done

LAUNCH_EXE="$OL/ol_private_launch.exe"
if [[ ! -f "$LAUNCH_EXE" ]]; then
  if [[ -f "$OL/OpenLoader/ol_private_launch.exe" ]]; then
    echo "error: this script is inside the extracted archive folder ($OL)." >&2
    echo "fix: run ./install_openloader_clean91923.sh first, then launch from <D2R>/OpenLoader/launch_openloader_clean91923.sh" >&2
    exit 2
  fi
  echo "error: $LAUNCH_EXE was not found" >&2
  echo "fix: run ./install_openloader_clean91923.sh to install OpenLoader Clean-91923 into $OL" >&2
  exit 2
fi
if [[ ! -f "$OL/OpenLoaderCore.dll" ]]; then
  echo "error: $OL/OpenLoaderCore.dll was not found" >&2
  echo "fix: run ./install_openloader_clean91923.sh to reinstall OpenLoader Clean-91923 into $OL" >&2
  exit 2
fi
if [[ ! -f "$PATCH_TABLE" ]]; then
  echo "error: patch table not found: $PATCH_TABLE" >&2
  echo "fix: run ./install_openloader_clean91923.sh to reinstall into $OL, or pass --patch-table FILE" >&2
  exit 2
fi

check_logs_path() {
  if [[ -L "$OL" ]]; then
    echo "error: refusing to use symlink for OpenLoader directory: $OL" >&2
    exit 2
  fi
  if [[ -L "$OL/logs" ]]; then
    echo "error: refusing to use symlink for logs directory: $OL/logs" >&2
    exit 2
  fi
  if [[ -e "$OL/logs" && ! -d "$OL/logs" ]]; then
    echo "error: $OL/logs exists and is not a directory" >&2
    exit 2
  fi
  if [[ -L "$OL/logs/ol-launch.log" ]]; then
    echo "error: refusing to use symlink for log file: $OL/logs/ol-launch.log" >&2
    exit 2
  fi
  if [[ -d "$OL/logs/ol-launch.log" ]]; then
    echo "error: $OL/logs/ol-launch.log exists and is a directory" >&2
    exit 2
  fi
  if [[ -e "$OL/logs/ol-launch.log" ]]; then
    local nlink
    nlink="$(stat -c %h "$OL/logs/ol-launch.log" 2>/dev/null || echo 0)"
    if [[ "$nlink" != "1" ]]; then
      echo "error: refusing to overwrite multiply linked log file (links=$nlink): $OL/logs/ol-launch.log" >&2
      exit 2
    fi
    rm -f -- "$OL/logs/ol-launch.log" || {
      echo "error: cannot replace existing log file: $OL/logs/ol-launch.log" >&2
      exit 2
    }
  fi
}

check_logs_path

REAL_D2R="$(realpath "$D2R")"
if [[ -z "${WINEPREFIX:-}" ]]; then
  if [[ "$REAL_D2R" == */drive_c/* ]]; then
    WINEPREFIX="${REAL_D2R%%/drive_c/*}"
  elif [[ "$REAL_D2R" == */drive_c ]]; then
    WINEPREFIX="${REAL_D2R%/drive_c}"
  fi
fi
if [[ -z "${WINEPREFIX:-}" ]]; then
  echo "error: WINEPREFIX is not set and could not be inferred from $REAL_D2R" >&2
  echo "fix: export WINEPREFIX=/path/to/prefix (or install D2R inside <prefix>/drive_c/...)" >&2
  exit 2
fi
while [[ "$WINEPREFIX" == */ && "$WINEPREFIX" != "/" ]]; do
  WINEPREFIX="${WINEPREFIX%/}"
done
export WINEPREFIX
if [[ "$WINEPREFIX" == */pfx && -n "${WINEPREFIX%/pfx}" && -z "${STEAM_COMPAT_DATA_PATH:-}" ]]; then
  export STEAM_COMPAT_DATA_PATH="${WINEPREFIX%/pfx}"
fi

discover_proton_dir() {
  local cand
  local -a fixed=()
  if [[ -n "${HOME:-}" ]]; then
    fixed=(
      "$HOME/.local/share/Steam/steamapps/common/Proton - Experimental"
      "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/Proton - Experimental"
    )
    for cand in "${fixed[@]}"; do
      if [[ -f "$cand/proton" ]]; then
        printf '%s' "$cand"
        return 0
      fi
    done
    local -a ge=()
    shopt -s nullglob
    ge=(
      "$HOME"/.steam/root/compatibilitytools.d/GE-Proton*
      "$HOME"/.local/share/Steam/compatibilitytools.d/GE-Proton*
      "$HOME"/.var/app/com.valvesoftware.Steam/.local/share/Steam/compatibilitytools.d/GE-Proton*
    )
    shopt -u nullglob
    if ((${#ge[@]} > 0)); then
      local sorted
      while IFS= read -r sorted; do
        if [[ -f "$sorted/proton" ]]; then
          printf '%s' "$sorted"
          return 0
        fi
      done < <(printf '%s\n' "${ge[@]}" | sort -Vr)
    fi
  fi
  return 1
}

configure_steam_client_env() {
  if [[ -z "${STEAM_COMPAT_CLIENT_INSTALL_PATH:-}" && -n "${HOME:-}" ]]; then
    if [[ -d "$HOME/.local/share/Steam" ]]; then
      export STEAM_COMPAT_CLIENT_INSTALL_PATH="$HOME/.local/share/Steam"
    elif [[ -d "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" ]]; then
      export STEAM_COMPAT_CLIENT_INSTALL_PATH="$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"
    fi
  fi
  export SteamAppId="${SteamAppId:-0}"
  export SteamGameId="${SteamGameId:-0}"
}

require_proton_pfx_compat() {
  local runner_desc="$1"
  if [[ "$WINEPREFIX" != */pfx || -z "${WINEPREFIX%/pfx}" ]]; then
    echo "error: direct Proton ($runner_desc) requires a .../pfx compatdata prefix, but WINEPREFIX is \"$WINEPREFIX\"" >&2
    echo "fix: install umu-run (supports arbitrary WINEPREFIX), set OL_RUNNER=wine, or point WINEPREFIX at a .../pfx prefix" >&2
    exit 2
  fi
  export STEAM_COMPAT_DATA_PATH="${WINEPREFIX%/pfx}"
}

RUNNER_CMD=()
IS_PLAIN_WINE=0

if [[ -n "${OL_RUNNER:-}" ]]; then
  if [[ "$(basename "$OL_RUNNER")" == proton ]]; then
    [[ -e "$OL_RUNNER" ]] || { echo "error: OL_RUNNER does not exist: $OL_RUNNER" >&2; exit 2; }
    require_proton_pfx_compat "OL_RUNNER=$OL_RUNNER"
    configure_steam_client_env
    RUNNER_CMD=(python3 "$OL_RUNNER" run)
  else
    RUNNER_CMD=("$OL_RUNNER")
    if [[ "$(basename "$OL_RUNNER")" == wine ]]; then IS_PLAIN_WINE=1; fi
  fi
elif [[ -n "${PROTON_BIN:-}" ]]; then
  [[ -e "$PROTON_BIN" ]] || { echo "error: PROTON_BIN does not exist: $PROTON_BIN" >&2; exit 2; }
  require_proton_pfx_compat "PROTON_BIN=$PROTON_BIN"
  configure_steam_client_env
  if [[ "$(basename "$PROTON_BIN")" == proton ]]; then
    RUNNER_CMD=(python3 "$PROTON_BIN" run)
  else
    RUNNER_CMD=("$PROTON_BIN" run)
  fi
elif command -v umu-run >/dev/null 2>&1; then
  RUNNER_CMD=(umu-run)
  if [[ -z "${PROTONPATH:-}" ]]; then
    if found_proton="$(discover_proton_dir)"; then
      export PROTONPATH="$found_proton"
    fi
  else
    export PROTONPATH
  fi
  export GAMEID="${GAMEID:-umu-default}"
else
  PROTON_SCRIPT=""
  if [[ -n "${PROTONPATH:-}" ]]; then
    if [[ ! -f "$PROTONPATH/proton" ]]; then
      echo "error: PROTONPATH does not contain a proton script: $PROTONPATH/proton" >&2
      exit 2
    fi
    PROTON_SCRIPT="$PROTONPATH/proton"
  elif found_proton="$(discover_proton_dir)"; then
    PROTON_SCRIPT="$found_proton/proton"
  fi
  if [[ -n "$PROTON_SCRIPT" ]]; then
    require_proton_pfx_compat "$PROTON_SCRIPT"
    configure_steam_client_env
    RUNNER_CMD=(python3 "$PROTON_SCRIPT" run)
  elif command -v wine >/dev/null 2>&1; then
    RUNNER_CMD=(wine)
    IS_PLAIN_WINE=1
  else
    echo "error: no compatible Windows runner found (checked PROTON_BIN, umu-run, Proton, wine)" >&2
    echo "fix: install umu-run / Proton / wine, or set OL_RUNNER or PROTON_BIN" >&2
    exit 2
  fi
fi

# Under plain Wine a lingering wineserver from an earlier run can make the image unreadable (exit 46).
wait_wineserver() {
  if ((IS_PLAIN_WINE)) && command -v wineserver >/dev/null 2>&1; then
    wineserver -w
  fi
}

# Refuse if a wineserver is already serving this prefix in another network namespace so sockets cannot bypass DC-3 isolation.
refuse_existing_prefix_wineserver() {
  local dev ino want host uid p pid cwd ns found=0
  if ! dev="$(stat -L -c %d "$WINEPREFIX")" || ! ino="$(stat -L -c %i "$WINEPREFIX")"; then
    echo "error: cannot stat WINEPREFIX $WINEPREFIX; refusing" >&2
    exit 44
  fi
  want="$(printf 'server-%x-%x' "$dev" "$ino")"
  host="$(readlink /proc/self/ns/net)"
  uid="$(id -u)"
  for p in /proc/[0-9]*; do
    [[ "$(cat "$p/comm" 2>/dev/null)" == wineserver* && "$(stat -c %u "$p" 2>/dev/null)" == "$uid" ]] || continue
    pid="${p#/proc/}"
    cwd="$(readlink "$p/cwd" 2>/dev/null)" || cwd="unreadable"
    [[ -d "$p" ]] || continue
    if [[ "$cwd" != unreadable && "${cwd##*/}" != "$want" ]]; then continue; fi
    ns="$(readlink "$p/ns/net" 2>/dev/null)" || ns="unreadable"
    echo "error: wineserver pid $pid (server dir $cwd) runs in network namespace $ns$([[ "$ns" == "$host" ]] && echo ' (the host network)'), not the fresh one this run creates; its sockets would bypass the loopback-only namespace" >&2
    found=1
  done
  if ((found)); then
    echo "error: refusing to start; let it exit (WINEPREFIX=$WINEPREFIX wineserver -w) or stop it (wineserver -k)" >&2
    exit 44
  fi
}

# Ensure Wine server rendezvous directories exist as real directories before entering the mount namespace.
prepare_wine_sock_mountpoints() {
  local uid dir parent
  uid="$(id -u)"
  for dir in "/tmp/.wine-$uid" ${XDG_RUNTIME_DIR:+"$XDG_RUNTIME_DIR/wine"} "/run/user/$uid/wine"; do
    [[ -n "$dir" ]] || continue
    parent="${dir%/*}"
    [[ -d "$parent" && -w "$parent" ]] || continue
    if [[ -L "$dir" ]]; then
      echo "error: wine server socket dir $dir is a symlink; refusing" >&2
      exit 45
    fi
    if [[ ! -e "$dir" ]]; then
      mkdir -m 0700 "$dir" || { echo "error: cannot create wine server dir $dir" >&2; exit 45; }
    elif [[ ! -d "$dir" ]]; then
      echo "error: $dir exists and is not a directory; refusing" >&2
      exit 45
    fi
  done
}

# Hide host-namespace wineserver sockets behind private tmpfs mounts inside the fresh mount+network namespace.
isolate_wine_sock_dirs() {
  local uid dir real prev dup mounted_tmp=0
  local -a seen=()
  uid="$(id -u)"
  for dir in "/tmp/.wine-$uid" ${XDG_RUNTIME_DIR:+"$XDG_RUNTIME_DIR/wine"} "/run/user/$uid/wine"; do
    [[ -n "$dir" && -d "$dir" && ! -L "$dir" ]] || continue
    real="$(realpath "$dir")"
    dup=0
    for prev in "${seen[@]}"; do
      [[ "$prev" == "$real" ]] && { dup=1; break; }
    done
    ((dup)) && continue
    seen+=("$real")
    mount -t tmpfs -o mode=0700,size=16m tmpfs "$real" || {
      echo "error: could not mount private tmpfs over wine server dir $real" >&2
      exit 45
    }
    if [[ "$dir" == "/tmp/.wine-$uid" ]]; then mounted_tmp=1; fi
  done
  if ((! mounted_tmp)); then
    echo "error: /tmp/.wine-$uid was not isolated with a private tmpfs; refusing" >&2
    exit 45
  fi
}

# DC-3: re-run inside a fresh loopback-only network+mount namespace for live launches unless --no-netns or --dry-run.
if (( ! DRY_RUN && ! NO_NETNS )) && [[ "${OL_IN_NETNS:-0}" != 1 ]]; then
  if ! command -v unshare >/dev/null 2>&1 || ! unshare --map-current-user --net --mount true >/dev/null 2>&1; then
    echo "error: unprivileged user/network namespace isolation (unshare --map-current-user --net --mount) is unavailable or blocked by kernel policy." >&2
    echo "fix: enable unprivileged user namespaces, OR verify outbound firewall isolation manually, create" >&2
    echo "     \"$OL/dc3-verified.marker\" with \"DC-3 block verified\" on line 1, and pass --no-netns." >&2
    exit 42
  fi
  wait_wineserver
  refuse_existing_prefix_wineserver
  prepare_wine_sock_mountpoints
  exec env OL_IN_NETNS=1 unshare --map-current-user --keep-caps --net --mount --propagation private -- "$0" ${ORIG_ARGS[@]+"${ORIG_ARGS[@]}"}
fi

DRIVE_C="$(cd "$WINEPREFIX/drive_c" 2>/dev/null && pwd -P || true)"
winpath() {
  local a
  a="$(realpath -m "$1")"
  if [[ -n "$DRIVE_C" && "$a" == "$DRIVE_C"/* ]]; then
    a="${a#"$DRIVE_C"/}"
    printf 'C:\\%s' "${a//\//\\}"
  else
    printf 'Z:%s' "${a//\//\\}"
  fi
}

if [[ -n "$USER_DC3_MARKER" ]]; then
  launch+=(--dc3-marker "$(winpath "$USER_DC3_MARKER")")
fi

marker=""
drop=()
if [[ "${OL_IN_NETNS:-0}" == 1 ]]; then
  ifaces="$(awk -F: 'NR > 2 { gsub(/ /, "", $1); print $1 }' /proc/net/dev | sort -u | tr '\n' ' ')"
  if [[ "$ifaces" != "lo " ]]; then
    echo "error: network namespace has interfaces other than loopback ($ifaces); refusing" >&2
    exit 42
  fi
  ip link set lo up || { echo "error: could not bring up loopback in the network namespace" >&2; exit 43; }
  prepare_wine_sock_mountpoints
  isolate_wine_sock_dirs
  check_logs_path
  mkdir -p "$OL/logs"
  marker="$(mktemp "$OL/logs/dc3-run.XXXXXX")"
  trap 'rm -f "$marker"' EXIT
  printf 'DC-3 block verified: unshare --net namespace, interfaces: %s\n' "$ifaces" > "$marker"
  if [[ -z "$USER_DC3_MARKER" ]]; then
    launch+=(--dc3-marker "$(winpath "$marker")")
  fi
  command -v setpriv >/dev/null 2>&1 || { echo "error: setpriv not found; cannot drop namespace capabilities" >&2; exit 43; }
  drop=(setpriv --inh-caps=-all --ambient-caps=-all --)
elif (( ! DRY_RUN )); then
  wait_wineserver
  if [[ -z "$USER_DC3_MARKER" ]]; then
    if [[ -f "$OL/dc3-verified.marker" ]]; then
      launch+=(--dc3-marker "$(winpath "$OL/dc3-verified.marker")")
    else
      echo "error: --no-netns requires a DC-3 offline verification marker." >&2
      echo "fix: verify outbound firewall isolation, create \"$OL/dc3-verified.marker\" with \"DC-3 block verified\"" >&2
      echo "     on line 1 (or pass --dc3-marker FILE), or omit --no-netns to use automatic netns isolation." >&2
      exit 42
    fi
  fi
else
  wait_wineserver
fi

check_logs_path
mkdir -p "$OL/logs"
if [[ -f "$OL/data-builds.toml" ]]; then
  launch+=(--data-policy "$(winpath "$OL/data-builds.toml")")
fi

cd "$D2R"
set +e
${drop[@]+"${drop[@]}"} "${RUNNER_CMD[@]}" "$LAUNCH_EXE" --profile d2r-91923-clean \
  --image "$(winpath "$OL/image/d2r-91923-clean.exe")" \
  --manifest "$(winpath "$OL/manifests/d2r-91923-clean")" \
  --bindings "$(winpath "$OL/bindings/d2r-91923-clean.toml")" \
  --patch-table "$(winpath "$PATCH_TABLE")" \
  --config "$(winpath "$OL/OpenLoader.toml")" \
  --host "$(winpath "$OL/ol_private_host.dll")" \
  --game-dir "$(winpath "$D2R")" \
  --log "$(winpath "$OL/logs/ol-launch.log")" \
  --no-dialogs ${launch[@]+"${launch[@]}"} -- ${game[@]+"${game[@]}"}
rc=$?
set -e
echo "ol_private_launch exit code $rc (log: OpenLoader/logs/ol-launch.log)"
exit "$rc"
