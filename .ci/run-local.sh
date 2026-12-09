#!/usr/bin/env bash
set -euo pipefail

run_priv=0
while [ "$#" -gt 0 ]; do
  case "$1" in
    --priv)
      run_priv=1
      ;;
    -h|--help)
      echo "Usage: .ci/run-local.sh [--priv]"
      echo "  --priv  Also run SCRUB-PRIV using SCRUB_PRIVATE_PATTERNS (outside the repo)."
      exit 0
      ;;
    *)
      echo "run-local.sh: unknown argument: $1" >&2
      exit 2
      ;;
  esac
  shift
done

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

step_names=()
step_results=()
failures=0

record_step() {
  step_names+=("$1")
  step_results+=("$2")
  if [ "$2" != "PASS" ]; then
    failures=$((failures + 1))
  fi
}

run_step() {
  local name="$1"
  shift
  echo "=== [${name}] ==="
  if "$@"; then
    record_step "$name" "PASS"
    return 0
  else
    record_step "$name" "FAIL"
    return 1
  fi
}

run_tool_tests() {
  (
    cd "$repo_root"
    python3 -m unittest discover -s tools/ownership -v
    python3 -m unittest discover -s tools/scrub -v
    python3 -m unittest discover -s tools/scanner -v
  )
}

run_scrub_public() {
  env -u SCRUB_PRIVATE_PATTERNS python3 "$repo_root/tools/scrub/scrub.py" \
    --repo "$repo_root" --history --history-content
}

run_img_free() {
  env -u SCRUB_PRIVATE_PATTERNS python3 "$repo_root/tools/scrub/scrub.py" \
    --repo "$repo_root" --img-free --history-content
}

run_scrub_priv() {
  if [ -z "${SCRUB_PRIVATE_PATTERNS:-}" ]; then
    echo "SCRUB-PRIV: SCRUB_PRIVATE_PATTERNS is not set." >&2
    return 1
  fi
  if [ ! -f "$SCRUB_PRIVATE_PATTERNS" ]; then
    echo "SCRUB-PRIV: pattern file not found: $SCRUB_PRIVATE_PATTERNS" >&2
    return 1
  fi
  python3 "$repo_root/tools/scrub/scrub.py" \
    --repo "$repo_root" --history --history-content \
    --private-patterns "$SCRUB_PRIVATE_PATTERNS"
}

prepare_wine_prefix() {
  local prefix="$repo_root/build/msvc-wine/wineprefix"
  mkdir -p "$prefix"
  export WINEPREFIX="$prefix"
  export WINEARCH="win64"
  export WINEDLLOVERRIDES="mscoree,mshtml="
  export WINEDEBUG="-all"
  export DISPLAY=""
  if [ ! -f "$prefix/system.reg" ]; then
    wineboot --init >/dev/null 2>&1 || true
  fi
  wine reg add 'HKCU\Software\Wine\WineDbg' /v ShowCrashDialog /t REG_DWORD /d 0 /f >/dev/null 2>&1
}

run_msvc_wine_configure() {
  if [ -z "${OPENLOADER_MSVC_WINE_ROOT:-}" ]; then
    echo "msvc-wine: OPENLOADER_MSVC_WINE_ROOT must be set to your msvc-wine toolchain root." >&2
    return 1
  fi
  if [ ! -x "$OPENLOADER_MSVC_WINE_ROOT/bin/x64/cl.exe" ]; then
    echo "msvc-wine: missing cl.exe under OPENLOADER_MSVC_WINE_ROOT=$OPENLOADER_MSVC_WINE_ROOT" >&2
    return 1
  fi
  (cd "$repo_root" && cmake --preset msvc-wine)
}

run_step "tools-unittest" run_tool_tests || true
run_step "SCRUB" run_scrub_public || true
run_step "IMG-FREE" run_img_free || true

if [ "$run_priv" -eq 1 ]; then
  run_step "SCRUB-PRIV" run_scrub_priv || true
fi

if run_step "linux-x6-configure" bash -c 'cd "$1" && cmake --preset linux-x6' _ "$repo_root"; then
  if run_step "linux-x6-build" bash -c 'cd "$1" && cmake --build --preset linux-x6' _ "$repo_root"; then
    run_step "linux-x6-ctest" bash -c 'cd "$1" && ctest --preset linux-x6 --no-tests=ignore --output-on-failure' _ "$repo_root" || true
  else
    record_step "linux-x6-ctest" "FAIL"
  fi
else
  record_step "linux-x6-build" "FAIL"
  record_step "linux-x6-ctest" "FAIL"
fi

if run_step "msvc-wine-configure" run_msvc_wine_configure; then
  if run_step "msvc-wine-build" bash -c 'cd "$1" && cmake --build --preset msvc-wine' _ "$repo_root"; then
    if run_step "wine-prefix-init" prepare_wine_prefix; then
      run_step "msvc-wine-ctest-wine" bash -c 'cd "$1" && WINEPREFIX="$1/build/msvc-wine/wineprefix" WINEARCH=win64 WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all DISPLAY="" ctest --preset msvc-wine -L WINE --output-on-failure' _ "$repo_root" || true
      run_step "msvc-wine-ctest-attach" bash -c 'cd "$1" && WINEPREFIX="$1/build/msvc-wine/wineprefix" WINEARCH=win64 WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all DISPLAY="" ctest --preset msvc-wine -L ATTACH --output-on-failure' _ "$repo_root" || true
      run_step "msvc-wine-ctest-other" bash -c 'cd "$1" && WINEPREFIX="$1/build/msvc-wine/wineprefix" WINEARCH=win64 WINEDLLOVERRIDES="mscoree,mshtml=" WINEDEBUG=-all DISPLAY="" ctest --preset msvc-wine -LE "WINE|ATTACH" --no-tests=ignore --output-on-failure' _ "$repo_root" || true
    else
      record_step "msvc-wine-ctest-wine" "FAIL"
      record_step "msvc-wine-ctest-attach" "FAIL"
      record_step "msvc-wine-ctest-other" "FAIL"
    fi
  else
    record_step "wine-prefix-init" "FAIL"
    record_step "msvc-wine-ctest-wine" "FAIL"
    record_step "msvc-wine-ctest-attach" "FAIL"
    record_step "msvc-wine-ctest-other" "FAIL"
  fi
else
  record_step "msvc-wine-build" "FAIL"
  record_step "wine-prefix-init" "FAIL"
  record_step "msvc-wine-ctest-wine" "FAIL"
  record_step "msvc-wine-ctest-attach" "FAIL"
  record_step "msvc-wine-ctest-other" "FAIL"
fi

echo ""
echo "=== run-local.sh summary ==="
total="${#step_names[@]}"
passed=$((total - failures))
for i in "${!step_names[@]}"; do
  printf "  [%s] %s\n" "${step_results[$i]}" "${step_names[$i]}"
done
if [ "$failures" -eq 0 ]; then
  echo "Result: PASS (${passed}/${total} passed)"
  exit 0
else
  echo "Result: FAIL (${passed}/${total} passed, ${failures} failed)"
  exit 1
fi
