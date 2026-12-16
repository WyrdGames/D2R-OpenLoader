#!/usr/bin/env python3
"""Package and verify the OpenLoader release: OpenLoader.zip and SHA256SUMS.txt."""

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
SUMS_FILE = "SHA256SUMS.txt"
ARCHIVES = (RUNTIME_ZIP,)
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
    fallback_subdirs: tuple[str, ...] = ()

    @property
    def member(self) -> str:
        return f"{self.folder}/{self.name}" if self.folder else self.name

    @property
    def candidate_subdirs(self) -> tuple[str, ...]:
        return (self.build_subdir,) + self.fallback_subdirs


# Paths follow each target's CMAKE_CURRENT_BINARY_DIR in a single-config (Ninja) build.
BINARIES = (
    Binary("OpenLoaderCore.dll", "core/compose", RUNTIME_ZIP, True),
    Binary("OpenLoaderCompatCore.dll", "compat/d2rcore", RUNTIME_ZIP, False, fallback_subdirs=("host", "bin", "host/bin")),
    Binary("openloader-dump.exe", "core/host", RUNTIME_ZIP, True),
    Binary("ol_mapper_launch.exe", "compat/mapper", RUNTIME_ZIP, True),
    Binary("ol_tls_host.dll", "compat/mapper", RUNTIME_ZIP, True),
    Binary("openloader-lua.dll", "plugins/openloader-lua", RUNTIME_ZIP, True, "plugins"),
    Binary("ol_private_host.dll", "host", RUNTIME_ZIP, False, fallback_subdirs=("bin", "host/bin")),
    Binary("ol_private_launch.exe", "host", RUNTIME_ZIP, False, fallback_subdirs=("bin", "host/bin")),
    Binary("ol_fakehost.exe", "tests/fakegame", RUNTIME_ZIP, False),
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
        files=LEGAL + ("sdk/include/openloader/LICENSE",),
        optional_files=OPTIONAL_LEGAL + ("bindings/d2r-91923-clean.toml", "data-builds.toml"),
        trees=(
            "docs/user", "docs/integration", "docs/d2rgs", "data",
            "sdk/include/openloader", "sdk/docs", "samples", "tests/conformance/gameplay", "backend/server_ref",
        ),
        optional_trees=("sdk/cmake",),
        renamed=(("README.md", GUIDE), (CONFIG_MEMBER, SAMPLE_CONFIG))
        + tuple((name, f"{SCRIPTS_DIR}/{name}") for name in SCRIPTS),
    ),
}

DENY_SEGMENTS = ("manifests", "private", "evidence", "oracle", "parity", "anchors", "scan-runs", "owner-manifests")
DENY_NAMES = ("fakegame*", "d2r.exe", "d2r-*.exe", "*parity_driver*", "gen_clean91923_patches.py", "*.olpatch")
DENY_SUFFIXES = (".pdb", ".exp", ".lib", ".ilk", ".obj", ".idb", ".i64", ".dmp", ".map", ".pyc")
PACKER_SECTION_RULES = tuple(r for r in scrub.PUBLIC_RULES if r.id == "PACKER-SECTION")
SUMS_LINE = re.compile(r"([0-9a-f]{64})  (\S+)")

IMAGE_DIRECTORY_ENTRY_DEBUG = 6
IMAGE_DEBUG_TYPE_CODEVIEW = 2
RAW_CV_MAX_PATH_LEN = 512
UTF16LE_MAX_HALF_SPAN = 2048
UTF8_STRINGS_RE = re.compile(
    rb"(?:[\x20-\x7e]"
    rb"|\xc2[\xa0-\xbf]|[\xc3-\xdf][\x80-\xbf]"
    rb"|\xe0[\xa0-\xbf][\x80-\xbf]|[\xe1-\xec\xee][\x80-\xbf]{2}|\xed[\x80-\x9f][\x80-\xbf]"
    rb"|\xef[\x80-\xbe][\x80-\xbf]|\xef\xbf[\x80-\xbd]"
    rb"|\xf0[\x90-\xbf][\x80-\xbf]{2}|[\xf1-\xf3][\x80-\xbf]{3}|\xf4[\x80-\x8f][\x80-\xbf]{2}){4,}"
)
UTF16LE_ANCHOR_RE = re.compile(rb"[A-Za-z]\x00:\x00[/\\]\x00|\\\x00\\\x00|/\x00")
_WIN_CHAR = r"[^\s\"'<>|?*;,/\\]"
_WIN_SEG = rf"{_WIN_CHAR}+"
_UNC_HOST = r"(?![.?](?:[/\\]|$))[^\s\"'<>|?*;,/\\:]+"
_POSIX_CHAR = r"(?:[A-Za-z0-9._+@~-]|[^\x00-\x7f\s])"
_POSIX_SEG = rf"{_POSIX_CHAR}+"
# Allow spaces inside directory segments (followed by a separator) without swallowing trailing prose.
WIN_PATH_RE = re.compile(
    rf"(?:(?:\\\\|//)\?[/\\](?=[A-Za-z]:[/\\])|(?<![A-Za-z0-9_]))"
    rf"[A-Za-z]:[/\\]+(?:{_WIN_SEG}(?:[ ]{_WIN_SEG}){{0,3}}[/\\]+)*{_WIN_CHAR}*"
)
UNC_PATH_RE = re.compile(
    rf"(?<![:/\\A-Za-z0-9_])("
    rf"(?:(?:\\\\\?\\[Uu][Nn][Cc]\\|//\?/[Uu][Nn][Cc]/)|(?:\\\\|//))"
    rf"{_UNC_HOST}[/\\]+(?:{_WIN_SEG}(?:[ ]{_WIN_SEG}){{0,3}}[/\\]+)*{_WIN_SEG}"
    rf")"
)
POSIX_PATH_RE = re.compile(
    rf"(?:^|[\s\"'=(])(/(?!/)(?:{_POSIX_SEG}(?:[ ]{_POSIX_SEG}){{0,3}}/)+{_POSIX_CHAR}*)"
)
LINE_SUFFIX_RE = re.compile(r":\d+$")
LEAK_SUFFIXES_SHORT = (".c", ".h", ".cc", ".hh")
LEAK_SUFFIXES_LONG = (
    ".pdb", ".cpp", ".cxx", ".hpp", ".hxx", ".inl", ".asm", ".obj", ".lib", ".ilk", ".exp", ".idb", ".i64",
)
WIN_SYSTEM_ROOTS = frozenset({
    "windows", "winnt", "program files", "program files (x86)", "programdata", "system32", "syswow64",
})
WIN_LEAK_ROOTS = frozenset({
    "users", "documents and settings", "runner", "actions-runner", "workspaces", "workspace", "worktrees", "wt",
    "builds", "build", "src", "source", "sources", "repos", "repo", "projects", "project", "dev", "code",
    "msys64", "cygwin64", "mingw64", "home", "root", "mnt", "srv", "opt", "var", "tmp", "storage", "work",
})
POSIX_LEAK_ROOTS = frozenset({
    "users", "home", "root", "mnt", "srv", "opt", "var", "tmp", "storage", "workspaces", "workspace",
    "runner", "work", "builds", "build", "worktrees", "wt", "media", "run", "private", "usr", "etc",
})
LEAK_ANY_SEGMENTS = frozenset({
    "worktrees", "wt", "msvc-wine", "openloader", "d2r-openloader", "actions-runner", "cmakefiles", "_deps",
})
LEAK_DIR_SEGMENTS = frozenset({
    "core", "compat", "sdk", "services", "plugins", "third_party", "tests", "build", "tools", "backend",
    "src", "include",
})


def binaries_for(archive: str) -> tuple:
    return tuple(b for b in BINARIES if b.archive == archive)


def is_pe_image(data: bytes) -> bool:
    if len(data) < 0x40 or data[:2] != b"MZ":
        return False
    (pe_offset,) = struct.unpack_from("<I", data, 0x3C)
    return data[pe_offset:pe_offset + 4] == b"PE\0\0"


def _strip_path_punctuation(candidate: str) -> str:
    cleaned = candidate.rstrip(".,;)]'\"")
    cleaned = LINE_SUFFIX_RE.sub("", cleaned)
    return cleaned.rstrip(".,;)]'\"")


def _has_leak_suffix(leaf: str, segment_count: int) -> bool:
    if leaf.endswith(LEAK_SUFFIXES_LONG):
        return True
    return segment_count >= 2 and leaf.endswith(LEAK_SUFFIXES_SHORT)


def _is_leaked_windows_path(path: str) -> bool:
    norm = path.replace("\\", "/")
    if norm.startswith("//?/"):
        norm = norm[4:]
    parts = [seg for seg in norm[3:].split("/") if seg]
    if not parts:
        return False
    lower_parts = [seg.lower() for seg in parts]
    first, leaf, dirs = lower_parts[0], lower_parts[-1], lower_parts[:-1]
    if _has_leak_suffix(leaf, len(parts)):
        return True
    if first in WIN_SYSTEM_ROOTS:
        return False
    if len(parts) >= 2 and first in WIN_LEAK_ROOTS:
        return True
    if len(parts) >= 3 and first == "a":
        return True
    if len(parts) >= 2 and any(seg in LEAK_ANY_SEGMENTS for seg in lower_parts):
        return True
    return len(parts) >= 2 and any(seg in LEAK_DIR_SEGMENTS for seg in dirs)


def _is_leaked_unc_path(path: str) -> bool:
    norm = path.replace("\\", "/")
    if norm.lower().startswith("//?/unc/"):
        rest = norm[8:]
    elif norm.startswith("//"):
        rest = norm[2:]
    else:
        return False
    parts = [seg for seg in rest.split("/") if seg]
    if len(parts) < 2 or parts[0] in (".", "?"):
        return False
    after_host = [seg.lower() for seg in parts[1:]]
    leaf, dirs = after_host[-1], after_host[:-1]
    if _has_leak_suffix(leaf, len(after_host)):
        return True
    if any(seg in LEAK_ANY_SEGMENTS for seg in after_host):
        return True
    return len(after_host) >= 2 and any(
        seg in WIN_LEAK_ROOTS or seg in LEAK_DIR_SEGMENTS for seg in dirs
    )


def _is_leaked_posix_path(path: str) -> bool:
    parts = [seg for seg in path.split("/") if seg]
    if len(parts) < 2:
        return False
    lower_parts = [seg.lower() for seg in parts]
    first, leaf, dirs = lower_parts[0], lower_parts[-1], lower_parts[:-1]
    if _has_leak_suffix(leaf, len(parts)):
        return True
    if first in POSIX_LEAK_ROOTS:
        return True
    if any(seg in LEAK_ANY_SEGMENTS for seg in lower_parts):
        return True
    return any(seg in LEAK_DIR_SEGMENTS for seg in dirs)


def _is_printable_bmp_code_unit(cu: int) -> bool:
    return not (cu < 0x0020 or 0x007F <= cu <= 0x009F or 0xD800 <= cu <= 0xDFFF or cu >= 0xFFFE)


def _utf8_strings(data: bytes) -> Iterable[str]:
    for m in UTF8_STRINGS_RE.finditer(data):
        yield m.group(0).decode("utf-8")


def _utf16le_strings(data: bytes) -> Iterable[str]:
    # Expand around ASCII UTF-16LE path delimiters so printable BMP runs stay fast on multi-MB PEs.
    n = len(data)
    last_end = [0, 0]
    for m in UTF16LE_ANCHOR_RE.finditer(data):
        start = m.start()
        parity = start & 1
        if start < last_end[parity]:
            continue
        left = start
        min_left = max(parity, start - UTF16LE_MAX_HALF_SPAN)
        while left - 2 >= min_left:
            cu = data[left - 2] | (data[left - 1] << 8)
            if not _is_printable_bmp_code_unit(cu):
                break
            left -= 2
        right = m.end()
        max_right = min(n, right + UTF16LE_MAX_HALF_SPAN)
        while right + 2 <= max_right:
            cu = data[right] | (data[right + 1] << 8)
            if not _is_printable_bmp_code_unit(cu):
                break
            right += 2
        last_end[parity] = right
        if right - left >= 8:
            yield data[left:right].decode("utf-16-le")


def _leading_printable_utf8(buf: bytes) -> str:
    end = len(buf)
    for i, b in enumerate(buf):
        if b < 0x20 or b == 0x7F:
            end = i
            break
    chunk = buf[:end]
    try:
        text = chunk.decode("utf-8")
    except UnicodeDecodeError as exc:
        text = chunk[:exc.start].decode("utf-8")
    out = []
    for ch in text:
        if not ch.isprintable():
            break
        out.append(ch)
    return "".join(out)


def _pe_codeview_scan(data: bytes) -> tuple[list[str], list[str]]:
    paths: list[str] = []
    problems: list[str] = []
    seen_offsets: set[int] = set()
    (pe_offset,) = struct.unpack_from("<I", data, 0x3C)
    if pe_offset + 24 <= len(data):
        _, num_sections, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, pe_offset + 4)
        opt_off = pe_offset + 24
        if opt_size >= 2 and opt_off + opt_size <= len(data):
            (magic,) = struct.unpack_from("<H", data, opt_off)
            if magic == 0x10B:
                num_rva_off, dd_off = opt_off + 92, opt_off + 96
            elif magic == 0x20B:
                num_rva_off, dd_off = opt_off + 108, opt_off + 112
            else:
                num_rva_off = dd_off = None
            if dd_off is not None and dd_off + (IMAGE_DIRECTORY_ENTRY_DEBUG + 1) * 8 <= opt_off + opt_size:
                (num_rva,) = struct.unpack_from("<I", data, num_rva_off)
                if num_rva > IMAGE_DIRECTORY_ENTRY_DEBUG:
                    dbg_rva, dbg_size = struct.unpack_from("<II", data, dd_off + IMAGE_DIRECTORY_ENTRY_DEBUG * 8)
                    sec_off = opt_off + opt_size
                    sections = []
                    for i in range(num_sections):
                        entry_off = sec_off + i * 40
                        if entry_off + 40 > len(data):
                            break
                        vsize, vrva, rawsize, rawptr = struct.unpack_from("<IIII", data, entry_off + 8)
                        sections.append((vrva, vsize, rawptr, rawsize))

                    def rva_to_offset(rva: int) -> Optional[int]:
                        for vrva, vsize, rawptr, rawsize in sections:
                            span = max(vsize, rawsize)
                            if rawsize > 0 and vrva <= rva < vrva + span:
                                delta = rva - vrva
                                if delta < rawsize and rawptr + delta < len(data):
                                    return rawptr + delta
                        return None

                    if dbg_rva != 0 or dbg_size != 0:
                        dbg_off = rva_to_offset(dbg_rva) if dbg_rva else None
                        if dbg_off is None or dbg_size < 28 or dbg_off + dbg_size > len(data):
                            problems.append(
                                f"PE Debug Directory is malformed or out of bounds (rva={dbg_rva:#x}, size={dbg_size})"
                            )
                        else:
                            for pos in range(dbg_off, dbg_off + dbg_size - 27, 28):
                                _, _, _, _, dtype, size_of_data, addr_raw, ptr_raw = struct.unpack_from(
                                    "<IIHHIIII", data, pos
                                )
                                if dtype != IMAGE_DEBUG_TYPE_CODEVIEW:
                                    continue
                                if ptr_raw != 0:
                                    cv_off = ptr_raw
                                elif addr_raw != 0:
                                    cv_off = rva_to_offset(addr_raw)
                                else:
                                    cv_off = None
                                if cv_off is None or size_of_data < 4 or cv_off + size_of_data > len(data):
                                    problems.append(
                                        f"PE CodeView debug record is malformed or out of bounds (offset={cv_off}, size={size_of_data})"
                                    )
                                    continue
                                cv = data[cv_off:cv_off + size_of_data]
                                sig = cv[:4]
                                if sig == b"RSDS":
                                    header_len = 24
                                elif sig == b"NB10":
                                    header_len = 16
                                else:
                                    problems.append(f"PE CodeView debug record has unsupported signature: {sig!r}")
                                    continue
                                sig_name = sig.decode("ascii")
                                if size_of_data <= header_len:
                                    problems.append(
                                        f"PE CodeView {sig_name} debug record is truncated (size={size_of_data})"
                                    )
                                    continue
                                path_slice = cv[header_len:]
                                nul = path_slice.find(b"\0")
                                if nul == -1:
                                    problems.append(
                                        f"PE CodeView {sig_name} PDB path is unterminated within debug record (size={size_of_data})"
                                    )
                                    continue
                                if nul == 0:
                                    problems.append(f"PE CodeView {sig_name} PDB path is empty")
                                    continue
                                try:
                                    pdb_path = path_slice[:nul].decode("utf-8")
                                except UnicodeDecodeError:
                                    problems.append(f"PE CodeView {sig_name} PDB path is not valid UTF-8")
                                    continue
                                if not all(ch.isprintable() for ch in pdb_path):
                                    problems.append(f"PE CodeView {sig_name} PDB path contains non-printable characters")
                                    continue
                                # Mark seen only after full validation so raw fallback still inspects malformed records.
                                seen_offsets.add(cv_off)
                                paths.append(pdb_path)

    # Raw fallback catches CodeView records in overlays or images with unmapped/malformed debug entries.
    for sig, header_len, require_pdb_ext in ((b"RSDS", 24, False), (b"NB10", 16, True)):
        sig_name = sig.decode("ascii")
        pos = 0
        while True:
            idx = data.find(sig, pos)
            if idx == -1:
                break
            pos = idx + 4
            if idx in seen_offsets or idx + header_len >= len(data):
                continue
            path_start = idx + header_len
            scan_end = min(path_start + RAW_CV_MAX_PATH_LEN, len(data))
            nul = data.find(b"\0", path_start, scan_end)
            if nul == -1:
                age_off = idx + (20 if sig == b"RSDS" else 12)
                (age,) = struct.unpack_from("<I", data, age_off)
                plausible_hdr = age <= 0xFFFF and (sig == b"RSDS" or struct.unpack_from("<I", data, idx + 4)[0] == 0)
                if plausible_hdr:
                    prefix = _leading_printable_utf8(data[path_start:scan_end])
                    has_sep = any(sep in prefix for sep in ("/", "\\", ":"))
                    has_pdb = ".pdb" in prefix.lower()
                    if len(prefix) >= 4 and (has_pdb or (not require_pdb_ext and has_sep)):
                        problems.append(
                            f"PE raw CodeView {sig_name} PDB path is truncated or unterminated: {prefix[:128]}"
                        )
                        if has_sep:
                            paths.append(prefix)
                continue
            if nul == path_start:
                continue
            try:
                text = data[path_start:nul].decode("utf-8")
            except UnicodeDecodeError:
                continue
            if not all(ch.isprintable() for ch in text):
                continue
            if require_pdb_ext and not text.lower().endswith(".pdb"):
                continue
            paths.append(text)
    return paths, problems


def pe_path_leak_problems(data: bytes) -> list[str]:
    """Check a PE binary's CodeView PDB path and embedded UTF-8/UTF-16LE strings for leaked local paths."""
    pdb_paths, problems = _pe_codeview_scan(data)
    seen_paths: set[str] = set()

    for pdb_path in pdb_paths:
        if any(sep in pdb_path for sep in ("/", "\\", ":")):
            if pdb_path not in seen_paths:
                seen_paths.add(pdb_path)
                problems.append(f"PE CodeView PDB path leaks directory or drive: {pdb_path}")

    def scan_text(text: str, default_encoding: str) -> None:
        def label(candidate: str) -> str:
            if default_encoding == "UTF-8" and candidate.isascii():
                return "ASCII"
            return default_encoding

        for m in WIN_PATH_RE.finditer(text):
            candidate = _strip_path_punctuation(m.group(0))
            if candidate and candidate not in seen_paths and _is_leaked_windows_path(candidate):
                seen_paths.add(candidate)
                problems.append(f"PE embeds leaked {label(candidate)} Windows path: {candidate}")
        for m in UNC_PATH_RE.finditer(text):
            candidate = _strip_path_punctuation(m.group(1))
            if candidate and candidate not in seen_paths and _is_leaked_unc_path(candidate):
                seen_paths.add(candidate)
                problems.append(f"PE embeds leaked {label(candidate)} UNC path: {candidate}")
        for m in POSIX_PATH_RE.finditer(text):
            candidate = _strip_path_punctuation(m.group(1))
            if candidate and candidate not in seen_paths and _is_leaked_posix_path(candidate):
                seen_paths.add(candidate)
                problems.append(f"PE embeds leaked {label(candidate)} POSIX path: {candidate}")

    for text in _utf8_strings(data):
        scan_text(text, "UTF-8")
    for text in _utf16le_strings(data):
        scan_text(text, "UTF-16LE")
    return problems


def denylist_problem(name: str) -> Optional[str]:
    parts = PurePosixPath(name).parts
    lower = [p.lower() for p in parts]
    for segment in DENY_SEGMENTS:
        if segment.lower() in lower:
            return f"denied path segment '{segment}'"
    for pattern in DENY_NAMES:
        pattern_lower = pattern.lower()
        if any(fnmatch.fnmatchcase(part, pattern_lower) for part in lower):
            return f"denied name '{pattern}'"
    base = lower[-1]
    for suffix in DENY_SUFFIXES:
        if base.endswith(suffix.lower()):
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
        else:
            out += [f"{where}: {leak}" for leak in pe_path_leak_problems(data)]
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
        found = next(
            (p for subdir in binary.candidate_subdirs if (p := build_dir / subdir / binary.name).is_file()),
            None,
        )
        if found is not None:
            members[binary.member] = found.read_bytes()
        elif binary.required and not allow_missing_binaries:
            expected = build_dir / binary.build_subdir / binary.name
            raise ReleaseError(f"{archive}: required binary {binary.name} is missing (expected {expected})")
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
    """Write OpenLoader.zip and SHA256SUMS.txt into out_dir; return {file name: sha256}."""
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
    """Check SHA256SUMS.txt and every member of OpenLoader.zip; return the problems found."""
    sums_path = out_dir / SUMS_FILE
    if not sums_path.is_file():
        return [f"{sums_path}: missing"]
    sums, problems = parse_sums(sums_path.read_text(encoding="ascii", errors="replace"))
    expected_archives = set(ARCHIVES)
    for entry in sorted(out_dir.iterdir(), key=lambda p: p.name):
        if entry.is_file() and entry.name.lower().endswith(".zip") and entry.name not in expected_archives:
            problems.append(f"{entry.name}: unexpected archive in release directory")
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
    p.add_argument("--out-dir", type=Path, help="directory to write OpenLoader.zip and SHA256SUMS.txt into")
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
