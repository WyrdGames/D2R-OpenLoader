#!/usr/bin/env python3
import argparse
import fnmatch
import subprocess
import sys
import tomllib
from pathlib import Path


def normalize_path(raw: str) -> str:
    cleaned = raw.replace("\\", "/").strip()
    while cleaned.startswith("./"):
        cleaned = cleaned[2:]
    if cleaned.startswith("/"):
        cleaned = cleaned.lstrip("/")
    parts = cleaned.split("/")
    if ".." in parts:
        raise ValueError(f"path traversal not allowed: {raw}")
    return cleaned


def is_path_allowed(path: str, owned: list[str], excluded: list[str] | None = None) -> bool:
    norm_path = normalize_path(path)
    matched = False
    for raw_rule in owned:
        rule = normalize_path(raw_rule)
        if rule.endswith("/"):
            if norm_path.startswith(rule):
                matched = True
                break
        elif norm_path == rule:
            matched = True
            break

    if not matched:
        return False

    for raw_excl in excluded or []:
        excl = normalize_path(raw_excl)
        if excl.endswith("/"):
            if norm_path.startswith(excl):
                return False
        elif norm_path == excl:
            return False

    return True


def load_ownership_map(map_path: Path) -> dict:
    with map_path.open("rb") as fh:
        data = tomllib.load(fh)
    lanes = data.get("lanes")
    if not isinstance(lanes, dict) or not lanes:
        raise ValueError(f"ownership map {map_path} has no [lanes.*] tables")
    return data


def resolve_lane_from_branch(data: dict, branch: str) -> str | None:
    lanes = data.get("lanes", {})
    matches: list[str] = []
    for lane_id, cfg in lanes.items():
        if not isinstance(cfg, dict):
            continue
        exact_branch = cfg.get("branch")
        if isinstance(exact_branch, str) and exact_branch == branch:
            matches.append(lane_id)
            continue
        pattern = cfg.get("branch_pattern")
        if isinstance(pattern, str) and fnmatch.fnmatch(branch, pattern):
            matches.append(lane_id)
            continue
        if branch == lane_id or branch.endswith(f"/{lane_id}"):
            matches.append(lane_id)

    if len(matches) == 1:
        return matches[0]
    if len(matches) > 1:
        raise ValueError(f"branch '{branch}' matched multiple lanes: {', '.join(matches)}")
    return None


def find_map_and_lane(auto_dir: Path, branch: str) -> tuple[Path | None, str | None]:
    if not auto_dir.is_dir():
        return None, None
    candidates: list[tuple[Path, str]] = []
    for map_path in sorted(auto_dir.glob("wave-*.toml")):
        data = load_ownership_map(map_path)
        lane_id = resolve_lane_from_branch(data, branch)
        if lane_id is not None:
            candidates.append((map_path, lane_id))
    if not candidates:
        return None, None
    if len(candidates) > 1:
        desc = ", ".join(f"{p.name}:{l}" for p, l in candidates)
        raise ValueError(f"branch '{branch}' matched multiple wave maps: {desc}")
    return candidates[0]


def get_changed_files(repo: Path, base: str | None, head: str, staged: bool) -> list[str]:
    if staged:
        cmd = ["git", "-C", str(repo), "diff", "--cached", "--name-only"]
    elif base:
        cmd = ["git", "-C", str(repo), "diff", "--name-only", f"{base}...{head}"]
    else:
        raise ValueError("either --files, --staged, or --base must be specified")
    res = subprocess.run(cmd, check=True, capture_output=True, text=True)
    return [line.strip() for line in res.stdout.splitlines() if line.strip()]


def check_files(data: dict, lane_id: str, files: list[str]) -> list[str]:
    lanes = data.get("lanes", {})
    if lane_id not in lanes:
        raise ValueError(f"unknown lane '{lane_id}'")
    lane_cfg = lanes[lane_id]
    owned = lane_cfg.get("owned", [])
    excluded = lane_cfg.get("excluded", [])
    if not isinstance(owned, list) or not all(isinstance(x, str) for x in owned):
        raise ValueError(f"lane '{lane_id}' has invalid 'owned' list")
    if not isinstance(excluded, list) or not all(isinstance(x, str) for x in excluded):
        raise ValueError(f"lane '{lane_id}' has invalid 'excluded' list")
    return [f for f in files if not is_path_allowed(f, owned, excluded)]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify changed files against wave ownership TOML.")
    parser.add_argument("--map", type=Path, dest="map_path", help="Path to wave ownership TOML file.")
    parser.add_argument("--auto-map", type=Path, help="Directory of wave-*.toml files for branch lookup.")
    parser.add_argument("--lane", help="Lane ID in the ownership map.")
    parser.add_argument("--branch", help="Branch name used to resolve the lane.")
    parser.add_argument("--files", nargs="*", help="Explicit list of changed file paths.")
    parser.add_argument("--base", help="Base git ref for diff.")
    parser.add_argument("--head", default="HEAD", help="Head git ref for diff (default: HEAD).")
    parser.add_argument("--staged", action="store_true", help="Check staged files in git index.")
    parser.add_argument("--repo", type=Path, default=Path("."), help="Git repository root.")
    args = parser.parse_args(argv)

    try:
        map_path = args.map_path
        lane_id = args.lane

        if map_path is None and args.auto_map is not None:
            if not args.branch:
                print("ownership: --auto-map requires --branch", file=sys.stderr)
                return 2
            map_path, resolved_lane = find_map_and_lane(args.auto_map, args.branch)
            if map_path is None:
                print(f"ownership: no wave map matched branch '{args.branch}', skipping.")
                return 0
            lane_id = lane_id or resolved_lane

        if map_path is None:
            print("ownership: --map or --auto-map is required", file=sys.stderr)
            return 2

        data = load_ownership_map(map_path)
        if lane_id is None:
            if not args.branch:
                print("ownership: --lane or --branch is required", file=sys.stderr)
                return 2
            lane_id = resolve_lane_from_branch(data, args.branch)
            if lane_id is None:
                print(f"ownership: branch '{args.branch}' not found in {map_path}", file=sys.stderr)
                return 2

        if args.files is not None:
            files = args.files
        else:
            files = get_changed_files(args.repo, args.base, args.head, args.staged)

        violations = check_files(data, lane_id, files)
    except (OSError, ValueError, tomllib.TOMLDecodeError, subprocess.CalledProcessError) as exc:
        print(f"ownership: error: {exc}", file=sys.stderr)
        return 2

    if violations:
        print(f"ownership: FAIL for lane '{lane_id}' ({len(violations)} violation(s)):", file=sys.stderr)
        for v in violations:
            print(f"  - {v}", file=sys.stderr)
        return 1

    print(f"ownership: PASS for lane '{lane_id}' ({len(files)} file(s) checked).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
