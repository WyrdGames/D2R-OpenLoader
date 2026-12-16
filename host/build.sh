#!/usr/bin/env bash
# Builds the OpenLoader core inputs, then the Windows x64 host, then runs unit and Wine smoke checks.
set -euo pipefail

HOST_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$HOST_DIR/.." && pwd)"
OL_SRC="${OL_SRC:-$REPO_ROOT}"
OUT="${OUT:-$REPO_ROOT/build}"
OL_PUBLIC_BUILD="${OL_PUBLIC_BUILD:-$OUT/msvc-wine}"
HOST_BUILD="${HOST_BUILD:-$OUT/host-msvc-wine}"
CMAKE="${CMAKE:-cmake}"
export PYTHONDONTWRITEBYTECODE=1

if [[ -z "${OPENLOADER_MSVC_WINE_ROOT:-}" ]]; then
  echo "OPENLOADER_MSVC_WINE_ROOT must point to the MSVC-via-Wine toolchain root" >&2
  exit 1
fi

"$CMAKE" --preset msvc-wine -S "$OL_SRC" -B "$OL_PUBLIC_BUILD"
"$CMAKE" --build "$OL_PUBLIC_BUILD" --target OpenLoaderCore openloader-dump fakegame fakegame_manifest ol_compat_core ol_patching ol_mapper_core ol_tls_host

HOST_CMAKE_ARGS=(
  --preset msvc-wine
  -S "$HOST_DIR"
  -B "$HOST_BUILD"
  -DOL_PUBLIC_SOURCE="$OL_SRC"
  -DOL_PUBLIC_BUILD="$OL_PUBLIC_BUILD"
)
if [[ -n "${OLP_OWNER_MANIFESTS:-}" ]]; then
  HOST_CMAKE_ARGS+=(-DOLP_OWNER_MANIFESTS="$OLP_OWNER_MANIFESTS")
fi
"$CMAKE" "${HOST_CMAKE_ARGS[@]}"
"$CMAKE" --build "$HOST_BUILD"

"$OPENLOADER_MSVC_WINE_ROOT/bin/x64/dumpbin" /nologo /exports "$HOST_BUILD/bin/OpenLoaderCompatCore.dll" > "$HOST_BUILD/dumpbin-compat-exports.txt"
python3 -I "$HOST_DIR/tools/verify_exports.py" --def "$HOST_BUILD/generated/olp_compat_exports.def" \
  --dumpbin "$HOST_BUILD/dumpbin-compat-exports.txt" ${OLP_IMAGE:+--image "$OLP_IMAGE"}

(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_compat_override_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_stand_in_guard_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_save_dir_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_launch_util_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_game_symbols_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_vfs_read_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_core_callbacks_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_mod_settings_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_inventory_page_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_loader_config_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_town_level_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_image_guard_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_pinned_integrity_test.exe "$REPO_ROOT")
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_host_integrity_test.exe "$REPO_ROOT")
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_item_grid_test.exe "$REPO_ROOT/bindings/d2r-91923-clean.toml")
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_render_audio_aspect_test.exe "$REPO_ROOT/bindings/d2r-91923-clean.toml")
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_ui_ext_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_exit_teardown_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_clean91923_patches_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_console_debug_mode_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_cheats_setitems_guard_test.exe)
(cd "$HOST_BUILD/bin" && WINEPREFIX="$HOST_BUILD/wineprefix" WINEDEBUG=-all wine olp_task_container_test.exe \
  ${OLP_IMAGE:+"$(realpath "$OLP_IMAGE")" "$REPO_ROOT/bindings/d2r-91923-clean.toml"})

python3 -I "$HOST_DIR/smoke/run_smoke.py" --bin "$HOST_BUILD/bin" --public-build "$OL_PUBLIC_BUILD" \
  --public-source "$OL_SRC" --out "$HOST_BUILD/smoke" --wineprefix "$HOST_BUILD/wineprefix" \
  --repo-root "$REPO_ROOT" ${OLP_OWNER_MANIFESTS:+--owner-manifests "$OLP_OWNER_MANIFESTS"}
