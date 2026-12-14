#!/usr/bin/env python3
"""Package and verify the OpenLoader release: OpenLoader.zip, OpenLoader-SDK.zip and SHA256SUMS.txt."""

from __future__ import annotations

import argparse
import fnmatch
import hashlib
import io
import re
import struct
import subprocess
import sys
import zipfile
import zlib
from dataclasses import dataclass
from pathlib import Path, PurePosixPath
from typing import Iterable, Optional, Sequence

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scrub"))
import scrub  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
RUNTIME_ZIP = "OpenLoader.zip"
SDK_ZIP = "OpenLoader-SDK.zip"
SUMS_FILE = "SHA256SUMS.txt"
ARCHIVES = (RUNTIME_ZIP, SDK_ZIP)
SAMPLE_CONFIG = "tools/release/sample/OpenLoader.toml"
# Never named OpenLoader.toml, so extracting a newer release cannot overwrite a user's settings.
CONFIG_MEMBER = "OpenLoader.toml.example"
GUIDE = "tools/release/README.md"
SCRIPTS_DIR = "tools/release/scripts"
SCRIPTS = ("install_openloader.bat", "launch_openloader.bat", "uninstall_openloader.bat")

ZIP_TIMESTAMP = (1980, 1, 1, 0, 0, 0)
ZIP_CREATE_SYSTEM = 3
FILE_MODE = 0o100644
BINARY_MODE = 0o100755


class ReleaseError(Exception):
    """A packaging input is missing, unreadable or not allowed in a release."""


@dataclass(frozen=True)
class Binary:
    name: str
    build_subdir: str
    archive: str
    required: bool
    folder: str = ""

    @property
    def member(self) -> str:
        return f"{self.folder}/{self.name}" if self.folder else self.name


# Paths follow each target's CMAKE_CURRENT_BINARY_DIR in a single-config (Ninja) build.
BINARIES = (
    Binary("OpenLoaderCore.dll", "core/compose", RUNTIME_ZIP, True),
    Binary("OpenLoaderCompatCore.dll", "compat/d2rcore", RUNTIME_ZIP, False),
    Binary("openloader-dump.exe", "core/host", RUNTIME_ZIP, True),
    Binary("ol_mapper_launch.exe", "compat/mapper", RUNTIME_ZIP, True),
    Binary("ol_tls_host.dll", "compat/mapper", RUNTIME_ZIP, True),
    Binary("openloader-lua.dll", "plugins/openloader-lua", RUNTIME_ZIP, True, "plugins"),
    Binary("ol_fakehost.exe", "tests/fakegame", SDK_ZIP, False),
)


@dataclass(frozen=True)
class Layout:
    files: tuple
    optional_files: tuple
    trees: tuple
    optional_trees: tuple
    renamed: tuple = ()  # (member name, repository path)

    def tree_of(self, path: str) -> Optional[str]:
        return next((t for t in self.trees + self.optional_trees if path.startswith(t + "/")), None)


LEGAL = ("LICENSE", "THIRD_PARTY_NOTICES.md")
OPTIONAL_LEGAL = ("COPYING",)

LAYOUTS = {
    RUNTIME_ZIP: Layout(
        files=LEGAL,
        optional_files=OPTIONAL_LEGAL,
        trees=("docs/user", "docs/integration", "docs/d2rgs", "data"),
        optional_trees=(),
        renamed=(("README.md", GUIDE), (CONFIG_MEMBER, SAMPLE_CONFIG))
        + tuple((name, f"{SCRIPTS_DIR}/{name}") for name in SCRIPTS),
    ),
    SDK_ZIP: Layout(
        files=LEGAL + ("sdk/include/openloader/LICENSE",),
        optional_files=OPTIONAL_LEGAL,
        trees=("sdk/include/openloader", "sdk/docs", "samples", "tests/conformance/gameplay", "backend/server_ref"),
        optional_trees=("sdk/cmake",),
    ),
}

DENY_SEGMENTS = ("manifests", "private")
DENY_NAMES = ("fakegame*", "d2r.exe")
DENY_SUFFIXES = (".pdb", ".exp", ".lib", ".ilk", ".obj", ".idb", ".i64", ".dmp", ".map", ".pyc")
PACKER_SECTION_RULES = tuple(r for r in scrub.PUBLIC_RULES if r.id == "PACKER-SECTION")
SUMS_LINE = re.compile(r"([0-9a-f]{64})  (\S+)")


def binaries_for(archive: str) -> tuple:
    return tuple(b for b in BINARIES if b.archive == archive)


def is_pe_image(data: bytes) -> bool:
    if len(data) < 0x40 or data[:2] != b"MZ":
        return False
    (pe_offset,) = struct.unpack_from("<I", data, 0x3C)
    return data[pe_offset:pe_offset + 4] == b"PE\0\0"


def denylist_problem(name: str) -> Optional[str]:
    parts = PurePosixPath(name).parts
    lower = [p.lower() for p in parts]
    for segment in DENY_SEGMENTS:
        if segment in lower:
            return f"denied path segment '{segment}'"
    for pattern in DENY_NAMES:
        if any(fnmatch.fnmatchcase(part, pattern) for part in lower):
            return f"denied name '{pattern}'"
    base = lower[-1]
    for suffix in DENY_SUFFIXES:
        if base.endswith(suffix):
            return f"denied file type '{suffix}'"
    return None


def crlf(data: bytes) -> bytes:
    """cmd.exe can miss labels in LF-only batch files."""
    return data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")


def name_problem(name: str) -> Optional[str]:
    if not name or name.startswith("/") or "\\" in name or name.endswith("/"):
        return "not a relative POSIX file path"
    if any(part in ("", ".", "..") for part in name.split("/")):
        return "path has an empty, '.' or '..' segment"
    return None


def member_problems(archive: str, name: str, data: bytes, scrubber: "scrub.Scrubber") -> list:
    """Allowlist, denylist and scrub checks for one archive member."""
    where = f"{archive}:{name}"
    problem = name_problem(name)
    if problem:
        return [f"{where}: {problem}"]
    out = []
    problem = denylist_problem(name)
    if problem:
        out.append(f"{where}: {problem}")
    layout = LAYOUTS[archive]
    binary_members = {b.member for b in binaries_for(archive)}
    allowed_files = set(layout.files + layout.optional_files) | {member for member, _source in layout.renamed}
    if name in binary_members:
        if not is_pe_image(data):
            out.append(f"{where}: not a PE image")
        hits = scrubber.check_path(name) + scrubber.scan_text(data.decode("latin-1"), PACKER_SECTION_RULES, name, name)
        out += [f"{where}: {v.rule}: {v.message}" for v in hits if v.rule != "EXT-BANNED"]
        return out
    if name not in allowed_files and layout.tree_of(name) is None:
        out.append(f"{where}: not on the {archive} allowlist")
    if name.endswith(".bat") and data != crlf(data):
        out.append(f"{where}: batch file does not use CRLF line endings")
    out += [f"{where}: {v.rule}: {v.message}" for v in scrubber.check_file(name, data)]
    return out


def check_members(archive: str, members: dict, allow_missing_binaries: bool) -> list:
    scrubber = scrub.Scrubber()
    out = []
    for name in sorted(members):
        out += member_problems(archive, name, members[name], scrubber)
    layout = LAYOUTS[archive]
    required = list(layout.files) + [member for member, _source in layout.renamed]
    if not allow_missing_binaries:
        required += [b.member for b in binaries_for(archive) if b.required]
    out += [f"{archive}: required member {name} is missing" for name in required if name not in members]
    for tree in layout.trees:
        if not any(name.startswith(tree + "/") for name in members):
            out.append(f"{archive}: required tree {tree}/ is empty")
    return out


def _git(repo: Path, *args: str) -> bytes:
    try:
        return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True).stdout
    except FileNotFoundError as exc:
        raise ReleaseError("git is not on PATH") from exc
    except subprocess.CalledProcessError as exc:
        raise ReleaseError(f"git {' '.join(args)} failed: {exc.stderr.decode(errors='replace').strip()}") from exc


def read_tree(repo: Path, rev: str) -> dict:
    """Map every path in the committed tree of `rev` to (mode, blob id)."""
    out = {}
    for entry in _git(repo, "ls-tree", "-r", "-z", "--full-tree", rev).split(b"\0"):
        if not entry:
            continue
        meta, path = entry.split(b"\t", 1)
        mode, _kind, oid = meta.decode().split()
        out[path.decode("utf-8")] = (mode, oid)
    return out


def read_blob(repo: Path, tree: dict, path: str) -> bytes:
    mode, oid = tree[path]
    if mode not in ("100644", "100755"):
        raise ReleaseError(f"{path}: git mode {mode} is not a regular file")
    return _git(repo, "cat-file", "blob", oid)


def collect_sources(repo: Path, rev: str, tree: dict, archive: str) -> dict:
    layout = LAYOUTS[archive]
    members = {}
    for path in layout.files:
        if path not in tree:
            raise ReleaseError(f"{archive}: {path} is not in {rev}")
        members[path] = read_blob(repo, tree, path)
    for path in layout.optional_files:
        if path in tree:
            members[path] = read_blob(repo, tree, path)
    for path in sorted(tree):
        if layout.tree_of(path) is not None:
            members[path] = read_blob(repo, tree, path)
    for root in layout.trees:
        if not any(p.startswith(root + "/") for p in members):
            raise ReleaseError(f"{archive}: {root}/ has no files in {rev}")
    for member, source in layout.renamed:
        if source not in tree:
            raise ReleaseError(f"{archive}: {source} is not in {rev}")
        data = read_blob(repo, tree, source)
        members[member] = crlf(data) if member.endswith(".bat") else data
    return members


def collect_binaries(build_dir: Path, archive: str, allow_missing_binaries: bool) -> dict:
    members = {}
    for binary in binaries_for(archive):
        path = build_dir / binary.build_subdir / binary.name
        if path.is_file():
            members[binary.member] = path.read_bytes()
        elif binary.required and not allow_missing_binaries:
            raise ReleaseError(f"{archive}: required binary {binary.name} is missing (expected {path})")
        elif binary.required:
            print(f"package_release: dry run, skipping missing {binary.name}", file=sys.stderr)
    return members


def zip_bytes(members: dict, binary_names: Iterable[str] = ()) -> bytes:
    """Deterministic ZIP: sorted members, fixed timestamp, fixed host system and modes."""
    executables = set(binary_names)
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as zf:
        for name in sorted(members):
            info = zipfile.ZipInfo(name, date_time=ZIP_TIMESTAMP)
            info.create_system = ZIP_CREATE_SYSTEM
            info.external_attr = (BINARY_MODE if name in executables else FILE_MODE) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, members[name], compresslevel=9)
    return buf.getvalue()


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def package(
    build_dir: Path, out_dir: Path, repo: Path = REPO_ROOT, rev: str = "HEAD", allow_missing_binaries: bool = False
) -> dict:
    """Write both ZIPs and SHA256SUMS.txt into out_dir; return {file name: sha256}."""
    tree = read_tree(repo, rev)
    blobs = {}
    for archive in ARCHIVES:
        members = collect_sources(repo, rev, tree, archive)
        members.update(collect_binaries(build_dir, archive, allow_missing_binaries))
        problems = check_members(archive, members, allow_missing_binaries)
        if problems:
            raise ReleaseError("refusing to package:\n  " + "\n  ".join(problems))
        blobs[archive] = zip_bytes(members, (b.member for b in binaries_for(archive)))
    out_dir.mkdir(parents=True, exist_ok=True)
    sums = {}
    for archive in ARCHIVES:
        (out_dir / archive).write_bytes(blobs[archive])
        sums[archive] = sha256_hex(blobs[archive])
    lines = "".join(f"{sums[name]}  {name}\n" for name in sorted(sums))
    (out_dir / SUMS_FILE).write_bytes(lines.encode("ascii"))
    return sums


def parse_sums(text: str) -> tuple:
    sums, problems = {}, []
    for lineno, line in enumerate(text.splitlines(), 1):
        m = SUMS_LINE.fullmatch(line)
        if not m:
            problems.append(f"{SUMS_FILE}:{lineno}: not a '<sha256>  <file>' line")
        elif m.group(2) in sums:
            problems.append(f"{SUMS_FILE}:{lineno}: duplicate entry for {m.group(2)}")
        else:
            sums[m.group(2)] = m.group(1)
    if set(sums) != set(ARCHIVES):
        problems.append(f"{SUMS_FILE}: must list exactly {', '.join(sorted(ARCHIVES))}")
    return sums, problems


def verify_archive(archive: str, data: bytes, allow_missing_binaries: bool) -> list:
    try:
        return _verify_members(archive, zipfile.ZipFile(io.BytesIO(data)), allow_missing_binaries)
    except (zipfile.BadZipFile, zlib.error) as exc:
        return [f"{archive}: not a ZIP file ({exc})"]


def _verify_members(archive: str, zf: zipfile.ZipFile, allow_missing_binaries: bool) -> list:
    out = []
    with zf:
        bad = zf.testzip()
        if bad is not None:
            return [f"{archive}:{bad}: CRC check failed"]
        names = [i.filename for i in zf.infolist()]
        if names != sorted(set(names)):
            out.append(f"{archive}: members are duplicated or not in sorted order")
        members = {}
        for info in zf.infolist():
            if info.is_dir():
                out.append(f"{archive}:{info.filename}: directory entries are not allowed")
                continue
            if info.date_time != ZIP_TIMESTAMP or info.create_system != ZIP_CREATE_SYSTEM:
                out.append(f"{archive}:{info.filename}: timestamp or host system is not the reproducible value")
            members[info.filename] = zf.read(info)
    return out + check_members(archive, members, allow_missing_binaries)


def verify(out_dir: Path, allow_missing_binaries: bool = False) -> list:
    """Check SHA256SUMS.txt and every member of both ZIPs; return the problems found."""
    sums_path = out_dir / SUMS_FILE
    if not sums_path.is_file():
        return [f"{sums_path}: missing"]
    sums, problems = parse_sums(sums_path.read_text(encoding="ascii", errors="replace"))
    for archive in ARCHIVES:
        path = out_dir / archive
        if not path.is_file():
            problems.append(f"{path}: missing")
            continue
        data = path.read_bytes()
        if archive in sums and sha256_hex(data) != sums[archive]:
            problems.append(f"{archive}: SHA-256 does not match {SUMS_FILE}")
        problems += verify_archive(archive, data, allow_missing_binaries)
    return problems


def main(argv: Optional[Sequence[str]] = None) -> int:
    p = argparse.ArgumentParser(prog="package_release.py", description=__doc__)
    p.add_argument("--verify", metavar="OUT_DIR", type=Path, help="verify a packaged release directory and exit")
    p.add_argument("--build-dir", type=Path, help="CMake build directory holding the Windows binaries")
    p.add_argument("--out-dir", type=Path, help="directory to write the ZIPs and SHA256SUMS.txt into")
    p.add_argument("--repo", type=Path, default=REPO_ROOT, help="repository root (default: this checkout)")
    p.add_argument("--rev", default="HEAD", help="git revision whose committed files are packaged (default: HEAD)")
    p.add_argument(
        "--allow-missing-binaries", action="store_true",
        help="dry runs and unit tests only: package or verify without the required Windows binaries",
    )
    args = p.parse_args(argv)
    if args.verify is not None:
        if args.build_dir or args.out_dir:
            p.error("--verify takes no --build-dir or --out-dir")
        problems = verify(args.verify, args.allow_missing_binaries)
        for line in problems:
            print(line, file=sys.stderr)
        print(f"package_release: verify {'FAILED' if problems else 'ok'}: {args.verify}")
        return 1 if problems else 0
    if args.build_dir is None or args.out_dir is None:
        p.error("packaging needs --build-dir and --out-dir")
    try:
        sums = package(args.build_dir, args.out_dir, args.repo, args.rev, args.allow_missing_binaries)
    except ReleaseError as exc:
        print(f"package_release: {exc}", file=sys.stderr)
        return 1
    for name in sorted(sums):
        print(f"{sums[name]}  {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
