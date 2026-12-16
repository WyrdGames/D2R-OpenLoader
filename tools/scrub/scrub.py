#!/usr/bin/env python3
"""D2R-OpenLoader repository scrubber (public pattern list, optional private list)."""

from __future__ import annotations

import argparse
import base64
import binascii
import codecs
import fnmatch
import hashlib
import os
import re
import shlex
import stat
import struct
import subprocess
import sys
import zlib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Iterable, Iterator, Optional, Sequence

try:
    import re._parser as _re_parser
except ImportError:
    _re_parser = None

try:
    import tomllib
except ImportError:
    tomllib = None

REQUIRED_AUTHOR_NAME = "Nugwa628"
REQUIRED_AUTHOR_EMAIL = "112085691+Nugwa628@users.noreply.github.com"
PRIVATE_ENV_VAR = "SCRUB_PRIVATE_PATTERNS"
MAX_FILE_BYTES = 32 * 1024 * 1024
BINARY_SNIFF_BYTES = 8192


class ScrubError(Exception):
    """Usage or environment problem (exit code 2), never a scrub finding."""


@dataclass(frozen=True, order=True)
class Violation:
    location: str
    line: int
    rule: str
    message: str
    oid: str = ""
    redact: bool = field(default=False, compare=False)

    def format(self) -> str:
        loc = f"{self.location}@{self.oid}" if self.oid else self.location
        return f"{loc}:{self.line}: {self.rule}: {self.message}"


_NON_ASCII_FOLD = str.maketrans({0x0130: "i", 0x0131: "i", 0x017F: "s", 0x212A: "k"})


def _fold_ascii_lower(text: str) -> str:
    return text.lower() if text.isascii() else text.translate(_NON_ASCII_FOLD).lower()


def _required_ascii_literal(pattern: str, flags: int) -> str:
    if _re_parser is None:
        return ""
    try:
        parsed = _re_parser.parse(pattern, flags)
    except re.error:
        return ""
    best = ""

    def collect(sub) -> None:
        nonlocal best
        cur: list = []
        for op, av in sub:
            if op == _re_parser.LITERAL and av < 128:
                cur.append(chr(av).lower())
            else:
                if len(cur) > len(best):
                    best = "".join(cur)
                cur.clear()
                if op == _re_parser.SUBPATTERN and av[3]:
                    collect(av[3])
        if len(cur) > len(best):
            best = "".join(cur)

    collect(parsed)
    return best


@dataclass
class Rule:
    id: str
    pattern: str
    message: str
    flags: int = re.IGNORECASE
    paths: tuple = ()
    in_path: bool = True
    in_content: bool = True
    in_message: bool = True
    line_skip: Optional[str] = None
    exempt: Optional[Callable] = None
    regex: "re.Pattern[str]" = field(init=False, repr=False, compare=False)
    skip_regex: Optional["re.Pattern[str]"] = field(init=False, repr=False, compare=False)
    required_literal: str = field(init=False, repr=False, compare=False)

    def __post_init__(self) -> None:
        self.regex = re.compile(self.pattern, self.flags)
        self.skip_regex = re.compile(self.line_skip, re.IGNORECASE) if self.line_skip else None
        self.required_literal = _required_ascii_literal(self.pattern, self.flags)


def _ban(rule_id: str, pattern: str, what: str, **kw) -> Rule:
    return Rule(rule_id, pattern, f"banned term: {what}", **kw)


BUILD_FILE_GLOBS = (
    "CMakeLists.txt", "*.cmake", "*.cmake.in", "CMakePresets.json", "CMakeUserPresets.json",
    "Makefile", "*.mk", "*.mak", "*.ninja", "*.vcxproj", "*.props", "*.targets", "*.gradle",
    "*.yml", "*.yaml", "*.sh", "*.ps1", "*.bat", "*.cmd",
    ".ci/*", ".githooks/*", ".github/*", "cmake/*", "scripts/*",
)

PACKER_TOOLS = (
    r"upx", r"themida", r"vmprotect", r"oreans", r"enigma[ _-]?protector", r"obsidium", r"asprotect",
    r"aspack", r"nspack", r"armadillo", r"molebox", r"pecompact", r"mpress", r"petite", r"kkrunchy",
    r"crinkler", r"pelock", r"confuserex", r"dotfuscator", r"eazfuscator", r"pyarmor", r"ollvm",
    r"obfuscator-llvm", r"exe[ _-]?cryptor",
)

HEX_RUN = (
    r"(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[ ,:-]+){7,}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])"
    r"|(?:0x[0-9A-Fa-f]{2}\s*,\s*){7,}0x[0-9A-Fa-f]{2}"
    r"|(?:\\x[0-9A-Fa-f]{2}){8,}"
)

MANIFEST_BUILD_GLOBS = ("manifests/builds/*", "*/manifests/builds/*")
MANIFEST_FAKEGAME_GLOBS = ("manifests/fakegame/*", "*/manifests/fakegame/*")
MANIFEST_GLOBS = MANIFEST_BUILD_GLOBS + MANIFEST_FAKEGAME_GLOBS
MANIFEST_ALLOWED_DIRS = ("schema", "fakegame")

RAW_BYTE_KEYS = r"expected[_-]bytes|raw[_-]bytes|original[_-]bytes|orig[_-]bytes|bytes"

SPEC_GLOBS = ("docs/specs/*",)
HEX_BLOB = (
    r"(?:0x[0-9A-Fa-f]{2}\s*,\s*){31,}0x[0-9A-Fa-f]{2}"
    r"|(?:\\x[0-9A-Fa-f]{2}){32,}"
    r"|(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[ ,]+){31,}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])"
    r"|(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[:-]){64,}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])"
    r"|(?<![0-9A-Fa-f])[0-9A-Fa-f]{256,}(?![0-9A-Fa-f])"
)
HEX_MZ = r"(?<![0-9A-Fa-f])(?:0x|\\x)?4d[ ,:-]*(?:0x|\\x)?5a[ ,:-]*(?:0x|\\x)?(?:90|00|50)"
PACKER_SECTIONS = (
    r"UPX[0-3!]", r"\.vmp[0-9]", r"\.themida", r"\.winlice", r"\.enigma[12]", r"\.aspack", r"\.mpress[12]",
    r"\.nsp[0-9]", r"\.perplex",
)


def _low_entropy(match: "re.Match[str]") -> bool:
    return len({c.lower() for c in match.group() if c in "0123456789abcdefABCDEF"}) <= 4


def _round_constant(match: "re.Match[str]") -> bool:
    digits = match.group(1)
    if re.fullmatch(r"([0-9A-Fa-f])\1*", digits):
        return True
    value = int(digits, 16)
    return value & (value - 1) == 0 or value & (value + 1) == 0


PUBLIC_RULES: tuple = (
    _ban("BAN-DECOMPILED", r"decompiled", "decompiled"),
    _ban("BAN-GHIDRA", r"ghidra", "ghidra"),
    _ban("BAN-DASM", r"(?<![a-z])dasm(?![a-z])", "DASM"),
    _ban("BAN-COOKIE", r"cookie", "cookie"),
    _ban("BAN-VOLSERIAL", r"volserial", "volserial"),
    _ban("BAN-NOCOOKIE", r"nocookie", "nocookie"),
    _ban("BAN-REIMAGINED", r"reimagined", "Reimagined"),
    _ban("BAN-D2RRCORE", r"d2rrcore", "D2RRCore"),
    _ban("BAN-REIMAGINEDRUNTIME", r"reimaginedruntime", "ReimaginedRuntime"),
    _ban("BAN-REIMAGINEDHOST", r"reimaginedhost", "ReimaginedHost"),
    _ban("BAN-RL-PREFIX", r"(?<![A-Za-z0-9])RL_", "RL_ prefix", flags=0),
    _ban("BAN-COAUTHOR", r"co-authored-by", "Co-Authored-By"),
    _ban("BAN-GMAIL", r"gmail\.com", "gmail.com"),
    _ban("BAN-HOME-PATH", r"/home/", "/home/ path"),
    _ban("BAN-D2WORK", r"/d2work", "/d2work path"),
    _ban("BAN-MAHO", r"\.maho", ".maho"),
    _ban("BAN-KOISHI", r"koishi", "koishi"),
    _ban("BAN-DASM-DECODE", r"dasm[_-]?decode", "dasm_decode"),
    _ban("BAN-D2RSYM", r"d2rsym", "d2rsym"),
    _ban("BAN-WINLICENSE", r"winlicense", "WinLicense"),
    _ban("BAN-BNET-PATCHES", r"bnet-patches", "bnet-patches"),
    _ban("BAN-WERDEGAMES", r"git\.werdegames\.com", "git.werdegames.com"),
    Rule("NAME-OD2R", r"od2r", "naming rule: od2r is a retired name"),
    Rule("NAME-OPEN-D2R", r"open_d2r", "naming rule: open_d2r is a retired name"),
    Rule("NAME-OPEND2R", r"opend2r", "naming rule: OpenD2R is a retired name"),
    Rule("NAME-D2ROPENLOADER", r"d2ropenloader", "naming rule: D2ROpenLoader is a retired name"),
    # `d2rl::` is matched case-sensitively: the vendored PluginSDK's own C++ namespace `D2RL::` is an ABI 4 protocol name.
    Rule("NAME-D2RL", r"d2rl_|(?-i:d2rl::)", "naming rule: d2rl_ and d2rl:: are only allowed in the kept legacy paths"),
    Rule(
        "NAME-D2RCORE", r"D2RCore|D2RCORE", "naming rule: D2RCore is only allowed in the kept compat paths",
        flags=0, in_message=False,
    ),
    Rule(
        "PACKER", r"(?<![A-Za-z0-9])(?:" + "|".join(PACKER_TOOLS) + r")(?![A-Za-z0-9])",
        "packer, protector or obfuscator tool name in a build file",
        paths=BUILD_FILE_GLOBS, in_path=False,
    ),
    Rule(
        "PACKER-PATH", r"(?<![A-Za-z0-9])(?:" + "|".join(PACKER_TOOLS) + r")(?![A-Za-z0-9])",
        "packer, protector or obfuscator tool name in a file or directory name", in_content=False, in_message=False,
    ),
    Rule(
        "PACKER-SECTION", r"(?<![A-Za-z0-9])(?:" + "|".join(PACKER_SECTIONS) + r")(?![A-Za-z0-9])",
        "packer or protector section marker", in_path=False,
    ),
    Rule(
        "IMG-HEX-BLOB", HEX_BLOB, "large hex byte array (image bytes must never be embedded)", in_path=False,
        exempt=_low_entropy,
    ),
    Rule("IMG-HEX-MZ", HEX_MZ, "hex-encoded MZ executable header", in_path=False),
    Rule(
        "MANIFEST-RAWBYTES", r"(?<![A-Za-z0-9_-])[\"']?(?:" + RAW_BYTE_KEYS + r")[\"']?\s*[:=]",
        "raw byte key in a manifest (hash-only: length, mask and sha256 only)",
        paths=MANIFEST_GLOBS, in_path=False,
    ),
    Rule(
        "MANIFEST-HEXRUN", HEX_RUN, "raw byte run in a manifest (hash-only: length, mask and sha256 only)",
        paths=MANIFEST_GLOBS, in_path=False, line_skip=r"[\"']?mask[\"']?\s*[:=]",
    ),
    Rule(
        "DECOMP-NAME",
        r"(?<![A-Za-z0-9])(?:(?:FUN|DAT|LAB|PTR|SUB|EXT|UNK)_|Catch_All_@?|(?:switchD|caseD)_)"
        r"(?=[0-9a-fA-F]*\d)[0-9a-fA-F]{4,16}(?![A-Za-z0-9])",
        "decompiler-style name (FUN_, DAT_, LAB_, PTR_, SUB_, Catch_All_ followed by an address)", flags=0,
    ),
    Rule(
        "DECOMP-IDA-NAME",
        r"(?<![A-Za-z0-9_])(?:sub|loc|off|unk|byte|word|dword|qword)_(?=[0-9A-Fa-f]*\d)[0-9A-Fa-f]{6,16}(?![A-Za-z0-9])",
        "disassembler-style name (sub_, loc_, dword_ followed by an address)",
    ),
    Rule(
        "DECOMP-TYPE",
        r"(?<![A-Za-z0-9_])(?:undefined[1-8]|[a-z]{1,3}Var\d+|unaff_[A-Za-z0-9]+|in_[ER]?[ABCD]X)(?![A-Za-z0-9])",
        "decompiler-style type or variable name (undefined4, uVar1, unaff_ESI)", flags=0,
    ),
    Rule(
        "SPEC-DECOMPILER-NAME", r"(?<![A-Za-z0-9_])(?:FUN|DAT|LAB|PTR)_",
        "decompiler-style name prefix in a spec (FUN_, DAT_, LAB_, PTR_)", flags=0, paths=SPEC_GLOBS, in_path=False,
    ),
    Rule(
        "SPEC-DECOMPILER-VAR", r"(?<![A-Za-z0-9_])(?:param_\d+|local_[0-9a-f]*\d[0-9a-f]*)(?![A-Za-z0-9])",
        "decompiler-style variable name in a spec (param_1, local_1c)", flags=0, paths=SPEC_GLOBS, in_path=False,
    ),
    Rule(
        "SPEC-ADDRESS", r"(?<![0-9A-Za-z_])0x(?=[0-9A-Fa-f]*[0-9])([0-9A-Fa-f]{5,})(?![0-9A-Za-z_])",
        "hex value shaped like an address or RVA in a spec (round constants and masks are exempt)",
        paths=SPEC_GLOBS, in_path=False, exempt=_round_constant,
    ),
    Rule(
        "SPEC-ADDRESS-LABELLED",
        r"\b(?:rva|va|addr|address|offset|base|ptr|pointer)\b[ \t]*[:=@(]?[ \t]*[`'\"]?"
        r"(?=[0-9A-Fa-f]*[A-Fa-f])(?=[0-9A-Fa-f]*\d)(?:0x)?[0-9A-Fa-f]{6,16}(?![0-9A-Za-z_])",
        "address-shaped hex value after an address label in a spec", paths=SPEC_GLOBS, in_path=False,
    ),
    Rule(
        "SPEC-STRUCT-OFFSET",
        r"\+[ \t]?0x[0-9A-Fa-f]+|\boffsetof\s*\(|^[ \t]*\|[ \t]*[`]?(?:0x[0-9A-Fa-f]{1,4}|\+\d+)[`]?[ \t]*\|"
        r"|/\*[ \t]*0x[0-9A-Fa-f]{1,4}[ \t]*\*/|\boffset[ \t]*(?:=|:|is|of|at)?[ \t]*[`]?0x[0-9A-Fa-f]+",
        "struct-offset shape in a spec (+0x.. field tables, offsetof lists)",
        flags=re.IGNORECASE | re.MULTILINE, paths=SPEC_GLOBS, in_path=False,
    ),
)

STRUCTURAL_RULE_IDS = ("IMG-B64-BLOB", "IMG-EMBEDDED-PE", "MANIFEST-REALIMAGE", "PATH-PRIVATE-DIR")

TRAILER_RULE_ID = "HIST-TRAILER"
TRAILER_PATTERNS = (
    r"co[- ]?authored[- ]?by",
    r"\b(?:generated|assisted|created|written|authored|produced)\s+(?:with|by|using)\s+\[?"
    r"(?:claude|chatgpt|gpt|copilot|gemini|codex|cursor|aider|cline|windsurf|devin|an? ai\b|llm)",
    r"^[ \t]*(?:ai[- ])?(?:co[- ]?authored|co[- ]?developed|generated|assisted|powered|authored|helped|created|written"
    r"|made|produced|drafted|built)[- ](?:by|with)\s*:",
    r"^[ \t]*generated\s+(?:with|by)\s+",
    r"^[ \t]*[\w-]*(?:by|with)\s*:[^\n]*\b(?:claude|chatgpt|gpt|copilot|gemini|codex|cursor|aider|cline|windsurf|devin"
    r"|llm|anthropic|openai|assistant|bot|agent|ai)\b",
    r"claude\.com/claude-code|claude code|noreply@anthropic\.com|noreply@openai\.com|copilot@github\.com",
    "\U0001F916",
)
TRAILER_REGEX = re.compile("|".join(f"(?:{p})" for p in TRAILER_PATTERNS), re.IGNORECASE | re.MULTILINE)

BANNED_SUFFIXES = (
    ".exe", ".dll", ".pe", ".bin", ".dmp", ".pdb", ".gpr", ".decompiled.c", ".tsv",
    ".sys", ".ocx", ".drv", ".scr", ".so", ".dylib", ".lib", ".obj", ".o", ".a", ".pyc",
    ".gzf", ".idb", ".i64", ".ilk", ".exp", ".olpatch",
)
EXT_EXEMPT_PATHS: tuple = (
    "bindings/inventory.tsv",
    "bindings/tools/*.tsv",
)

BINARY_ALLOWLIST = (
    (".png", b"\x89PNG\r\n\x1a\n", 256 * 1024),
    (".ico", b"\x00\x00\x01\x00", 256 * 1024),
)

PNG_CHUNKS = (b"IHDR", b"PLTE", b"IDAT", b"IEND", b"tRNS", b"gAMA", b"cHRM", b"sRGB", b"sBIT", b"pHYs", b"bKGD")

NATIVE_MAGICS = (
    b"\x7fELF", b"\xfe\xed\xfa\xce", b"\xfe\xed\xfa\xcf", b"\xce\xfa\xed\xfe", b"\xcf\xfa\xed\xfe",
    b"\xca\xfe\xba\xbe",
)


@dataclass(frozen=True)
class Allow:
    glob: str
    rules: tuple
    reason: str
    line: Optional[str] = None


CONTENT_RULES = ("BAN-*", "NAME-*", "PACKER*", "DECOMP-*")
ALLOW: tuple = (
    Allow("tools/scrub/scrub.py", CONTENT_RULES, "defines the patterns"),
    Allow("tools/scrub/test_scrub.py", CONTENT_RULES, "negative tests need the banned strings"),
    Allow("tools/scrub/README.md", CONTENT_RULES, "documents the patterns"),
    Allow(".githooks/*", ("BAN-COAUTHOR",), "the commit-msg hook rejects the trailer"),
    Allow(".ci/*", ("BAN-COAUTHOR",), "the CI audit scripts reject the trailer"),
    Allow(".github/workflows/*", ("BAN-COAUTHOR",), "the CI audit step rejects the trailer"),
    Allow("compat/abi4/*", ("NAME-D2RL",), "kept legacy ABI 4 names"),
    Allow("compat/abi5/*", ("NAME-D2RL",), "kept legacy ABI 5 names"),
    Allow("compat/tests/*", ("NAME-D2RL",), "ABI 4/5 fixtures"),
    Allow("third_party/d2rl_pluginsdk/*", ("NAME-D2RL", "NAME-D2RCORE"), "vendored MIT PluginSDK"),
    Allow("compat/d2rcore/*", ("NAME-D2RCORE",), "clean-room D2RCore compatibility layer"),
    Allow("docs/specs/d2rcore-compat/*", ("NAME-D2RCORE",), "published D2RCore compatibility specs"),
    Allow("host/*", ("NAME-D2RCORE",), "open-source OpenLoader host and launcher"),
    Allow("bindings/*", ("NAME-D2RCORE",), "open-source binding tables and tools"),
    Allow("bindings/README.md", ("BAN-D2RSYM",), "documents legacy symbol-import workflow"),
    Allow("bindings/tools/merge_groups.py", ("BAN-D2RSYM",), "binding group merge tool"),
    Allow("THIRD_PARTY_NOTICES.md", ("NAME-D2RL",), "the notice names the vendored SDK path", line=r"d2rl_pluginsdk"),
)


@dataclass(frozen=True)
class NameAllow:
    rule: str
    pattern: str
    reason: str
    paths: tuple = ()
    regex: "re.Pattern[str]" = field(init=False, repr=False, compare=False)

    def __post_init__(self) -> None:
        object.__setattr__(self, "regex", re.compile(self.pattern))


_NAME_END = r"(?![A-Za-z0-9_])"
_NAME_START = r"(?<![A-Za-z0-9_])"
PROTOCOL_NAME_ALLOW: tuple = (
    NameAllow("NAME-D2RL", _NAME_START + r"D2RL_PLUGIN_[A-Z0-9_]+" + _NAME_END, "PluginSDK ABI 4 protocol names"),
    NameAllow("NAME-D2RL", _NAME_START + r"D2RLPlugin\w*" + _NAME_END, "PluginSDK ABI 4 protocol names"),
    NameAllow("NAME-D2RL", _NAME_START + r"D2RL_PLUGIN_SDK_DIR" + _NAME_END, "PluginSDK location variable"),
    NameAllow("NAME-D2RL", _NAME_START + r"third_party/d2rl_pluginsdk" + _NAME_END, "vendored PluginSDK path string"),
    NameAllow(
        "NAME-D2RL", _NAME_START + r"D2RL_FIXTURES" + _NAME_END, "ABI 4 fixture target list",
        paths=("core/host/CMakeLists.txt", "compat/abi4/*", "compat/abi5/*", "compat/tests/*"),
    ),
    NameAllow(
        "NAME-D2RL", _NAME_START + r"d2rl_fixture_", "ABI 4 fixture target prefix",
        paths=("core/host/CMakeLists.txt", "compat/abi4/*", "compat/abi5/*", "compat/tests/*"),
    ),
)


def is_protocol_name(table: Sequence[NameAllow], path: str, rule_id: str, line_text: str, start: int, end: int) -> bool:
    for entry in table:
        if entry.rule != rule_id or (entry.paths and not any(path_matches(g, path) for g in entry.paths)):
            continue
        if any(m.start() <= start and end <= m.end() for m in entry.regex.finditer(line_text)):
            return True
    return False


def path_matches(glob: str, path: str) -> bool:
    if "/" in glob:
        return fnmatch.fnmatchcase(path, glob)
    return fnmatch.fnmatchcase(path.rsplit("/", 1)[-1], glob)


def is_allowed(allow: Sequence[Allow], path: str, rule_id: str, line_text: str) -> bool:
    for entry in allow:
        if not path_matches(entry.glob, path):
            continue
        if not any(fnmatch.fnmatchcase(rule_id, pat) for pat in entry.rules):
            continue
        if entry.line is None or re.search(entry.line, line_text, re.IGNORECASE):
            return True
    return False


IMG_FREE_RULES = (
    "IMG-*", "BIN-EXECUTABLE", "BIN-NOTALLOWED", "EXT-BANNED", "PACKER*", "BAN-KOISHI", "BAN-MAHO", "BAN-D2RSYM",
    "BAN-DASM", "BAN-DASM-DECODE", "BAN-WINLICENSE", "BAN-BNET-PATCHES",
    "MANIFEST-*", "PATH-PRIVATE-DIR", "NAME-D2RCORE", "FILE-TOO-LARGE", "SCRUB-IO",
)


def is_img_free_rule(rule_id: str) -> bool:
    return any(fnmatch.fnmatchcase(rule_id, pat) for pat in IMG_FREE_RULES)


def is_native_executable(data: bytes) -> bool:
    if data[:4] in NATIVE_MAGICS:
        return True
    if data[:2] == b"MZ" and len(data) >= 0x40:
        (pe_offset,) = struct.unpack_from("<I", data, 0x3C)
        return data[pe_offset:pe_offset + 4] == b"PE\0\0"
    return False


def find_embedded_pe(data: bytes) -> bool:
    pos = data.find(b"MZ", 1)
    while pos >= 0:
        if pos + 0x40 <= len(data):
            (pe_offset,) = struct.unpack_from("<I", data, pos + 0x3C)
            if 0x40 <= pe_offset <= 0x10000 and data[pos + pe_offset:pos + pe_offset + 4] == b"PE\0\0":
                return True
        pos = data.find(b"MZ", pos + 1)
    return False


B64_LINE_RE = re.compile(r"^[\s\"'`,+\\;()\[\]{}<>]*([A-Za-z0-9+/]{40,}={0,2})[\s\"'`,+\\;()\]}>]*$")
B64_BLOB_CHARS = 256
B64_PE_CHARS = 120
B64_INLINE_RE = re.compile(r"[A-Za-z0-9+/]{%d,}={0,2}" % B64_PE_CHARS)
B64_DECODE_LIMIT = 4 * 1024 * 1024


def _looks_like_base64(blob: str) -> bool:
    return (
        len(set(blob)) >= 24 and re.search(r"[a-z]", blob) is not None and re.search(r"[A-Z]", blob) is not None
        and re.search(r"\d", blob) is not None and re.fullmatch(r"[0-9A-Fa-f]+", blob.rstrip("=")) is None
    )


def base64_blobs(text: str) -> Iterator[tuple]:
    run: list = []
    first = 0

    def flush() -> Optional[tuple]:
        blob = "".join(run)
        run.clear()
        return (first, blob) if len(blob) >= B64_PE_CHARS and _looks_like_base64(blob) else None

    for no, line in enumerate(text.split("\n"), 1):
        m = B64_LINE_RE.match(line.rstrip("\r"))
        if m:
            if not run:
                first = no
            run.append(m.group(1))
            continue
        done = flush()
        if done:
            yield done
        for inline in B64_INLINE_RE.finditer(line):
            if _looks_like_base64(inline.group()):
                yield no, inline.group()
    done = flush()
    if done:
        yield done


def decode_base64_blob(blob: str) -> bytes:
    body = blob.rstrip("=")[:B64_DECODE_LIMIT]
    body = body[:len(body) - len(body) % 4]
    try:
        return base64.b64decode(body, validate=True)
    except (binascii.Error, ValueError):
        return b""


def _line_bounds(text: str, pos: int) -> tuple:
    start = text.rfind("\n", 0, pos) + 1
    end = text.find("\n", pos)
    return start, len(text) if end < 0 else end


MANIFEST_FREE_FILES = ("README.md", ".gitkeep")
IDENT_RE = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.:\-]{0,127}")
SHORT_IDENT_RE = re.compile(r"[A-Za-z0-9_.:\-]{1,48}")
KEY_RE = re.compile(r"[A-Za-z0-9_.:\-]{1,64}")
SHA256_RE = re.compile(r"[0-9A-Fa-f]{64}")
HEX_MASK_RE = re.compile(r"(?:(?:00|[Ff][Ff]) ?)+")
CHAR_MASK_RE = re.compile(r"[xX?.]+")
PAYLOAD_HEX_RE = re.compile(r"[0-9A-Fa-f]{16,}")
PAYLOAD_DECIMALS_RE = re.compile(r"(?:\d{1,3}[ ,;]+){7,}\d{1,3}")
PAYLOAD_PADDED_RE = re.compile(r"[A-Za-z0-9+/]{12,}={1,2}")
PAYLOAD_TOKEN_RE = re.compile(r"[A-Za-z0-9+/_-]{24,}")
MANIFEST_BUILD_KEYS = ("timestamp", "size", "key", "time_date_stamp", "size_of_image")
MANIFEST_IMAGE_KEYS = ("key", "sha256")
MANIFEST_ENTRY_KEYS = ("name", "side", "rva", "length", "mask", "sha256", "kind", "section", "notes")
MANIFEST_TOP_KEYS = ("schema_version", "image", "build", "anchors", "entries", "entry")
MANIFEST_ARRAYS = ("anchors", "entries", "entry")
_TABLE_HEADER_RE = re.compile(r"^\s*(\[\[?)\s*([^\]]+?)\s*\]\]?\s*(?:#.*)?$")
_KEY_LINE_RE = re.compile(r"^\s*(?:\"([^\"]*)\"|'([^']*)'|([A-Za-z0-9_-]+))\s*=")
_TOML_ERR_LINE_RE = re.compile(r"line (\d+)")


def is_manifest_path(path: str) -> bool:
    return any(path_matches(g, path) for g in MANIFEST_FAKEGAME_GLOBS)


def real_image_manifest_problem(path: str, is_tree: bool = False) -> Optional[str]:
    if any(path_matches(g, path) for g in MANIFEST_BUILD_GLOBS):
        return "manifests/builds/ is not allowed: open manifests exist only for the fakegame (manifests/fakegame/)"
    parts = path.split("/")
    if is_tree:
        if any(parts[i] == "manifests" and parts[i + 1] == "builds" for i in range(len(parts) - 1)):
            return "manifests/builds/ is not allowed: open manifests exist only for the fakegame (manifests/fakegame/)"
        if parts[0] == "manifests" and len(parts) >= 2 and parts[1] not in MANIFEST_ALLOWED_DIRS:
            return "only manifests/schema/ and manifests/fakegame/ are allowed under manifests/"
        return None
    if parts[0] == "manifests" and (len(parts) < 3 or parts[1] not in MANIFEST_ALLOWED_DIRS):
        return "only manifests/schema/ and manifests/fakegame/ are allowed under manifests/"
    return None


PRIVATE_DIR_PREFIXES = (
    "owner-manifests",
    "bindings/evidence",
    "notes",
    "anchors",
    "scan-runs",
)


def private_dir_problem(path: str, is_tree: bool = False) -> Optional[str]:
    norm = path.strip("/").lower()
    if not norm:
        return None
    for prefix in PRIVATE_DIR_PREFIXES:
        if norm.startswith(prefix + "/") or (is_tree and norm == prefix):
            return f"{prefix}/ is a local-only private directory and must never be committed"
    return None


def _is_int(value, lo: int, hi: int) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and lo <= value <= hi


def _payload_like(text: str, long_tokens: bool) -> bool:
    if PAYLOAD_HEX_RE.search(text) or PAYLOAD_DECIMALS_RE.search(text) or PAYLOAD_PADDED_RE.search(text):
        return True
    if long_tokens:
        return any(re.search(r"\d", t) and re.search(r"[A-Za-z]", t) for t in PAYLOAD_TOKEN_RE.findall(text))
    return False


def _ident(value, rx: "re.Pattern[str]") -> bool:
    return isinstance(value, str) and rx.fullmatch(value) is not None and not _payload_like(value, False)


def _check_mask(value) -> bool:
    if not isinstance(value, str) or not 1 <= len(value) <= 8192:
        return False
    return HEX_MASK_RE.fullmatch(value) is not None or CHAR_MASK_RE.fullmatch(value) is not None


def _check_notes(value) -> bool:
    return (
        isinstance(value, str) and len(value) <= 200 and all(0x20 <= ord(c) <= 0x7E for c in value)
        and not _payload_like(value, True)
    )


class _ManifestLines:
    def __init__(self, text: str) -> None:
        self.keys: dict = {}
        self.tables: dict = {}
        counts: dict = {}
        ctx = ("", 0)
        for no, line in enumerate(text.splitlines(), 1):
            h = _TABLE_HEADER_RE.match(line)
            if h:
                name = h.group(2).strip("\"' ")
                idx = counts.get(name, 0) if h.group(1) == "[[" else 0
                counts[name] = idx + 1
                ctx = (name, idx)
                self.tables.setdefault(ctx, no)
                continue
            k = _KEY_LINE_RE.match(line)
            if k:
                self.keys.setdefault((ctx, k.group(1) or k.group(2) or k.group(3)), no)

    def key(self, table: str, idx: int, key: str) -> int:
        return self.keys.get(((table, idx), key)) or self.tables.get((table, idx)) or self.keys.get((("", 0), table)) or 1


def validate_manifest(text: str) -> list:
    if tomllib is None:
        return [(1, "manifest validation needs Python 3.11 or newer (tomllib)")]
    try:
        doc = tomllib.loads(text)
    except tomllib.TOMLDecodeError as exc:
        m = _TOML_ERR_LINE_RE.search(str(exc))
        return [(int(m.group(1)) if m else 1, "manifest is not valid TOML")]
    where = _ManifestLines(text)
    problems: list = []

    def bad(table: str, idx: int, key: str, what: str) -> None:
        problems.append((where.key(table, idx, key), what))

    schema_ver = doc.get("schema_version")
    for key, value in doc.items():
        if key not in MANIFEST_TOP_KEYS:
            bad("", 0, key, "unknown top-level key (manifests are hash-only)")
        elif key == "schema_version":
            if not _is_int(value, 1, 1000):
                bad("", 0, key, "schema_version must be a small integer")
        elif key == "image":
            _check_image(value, bad)
        elif key == "build":
            _check_build(value, bad)
        elif not isinstance(value, list):
            bad("", 0, key, f"{key} must be an array of tables")
        else:
            for idx, entry in enumerate(value):
                _check_entry(key, idx, entry, bad, schema_ver)
    return problems


def _check_image(value, bad) -> None:
    if not isinstance(value, dict):
        bad("", 0, "image", "image must be a table")
        return
    for key, v in value.items():
        if key not in MANIFEST_IMAGE_KEYS:
            bad("image", 0, key, "unknown key in [image] (manifests are hash-only)")
        elif key == "key":
            if not _ident(v, KEY_RE):
                bad("image", 0, key, "invalid value shape for image key")
        elif key == "sha256":
            if not (isinstance(v, str) and SHA256_RE.fullmatch(v) is not None):
                bad("image", 0, key, "invalid value shape for image sha256")


def _check_build(value, bad) -> None:
    if not isinstance(value, dict):
        bad("", 0, "build", "build must be a table")
        return
    for key, v in value.items():
        if key not in MANIFEST_BUILD_KEYS:
            bad("build", 0, key, "unknown key in [build] (manifests are hash-only)")
        elif key in ("time_date_stamp", "size_of_image"):
            if not _is_int(v, 0, 0xFFFFFFFF):
                bad("build", 0, key, f"invalid value shape for build {key}")
        elif key in ("timestamp", "size"):
            if not (_is_int(v, 0, 2**40) or (key == "timestamp" and _ident(v, SHORT_IDENT_RE))):
                bad("build", 0, key, f"invalid value shape for build {key}")
        elif not _ident(v, KEY_RE):
            bad("build", 0, key, "invalid value shape for build key")


def _check_entry(table: str, idx: int, entry, bad, schema_ver=None) -> None:
    if not isinstance(entry, dict):
        bad(table, idx, "", f"each {table} item must be a table")
        return
    if table == "entry" or schema_ver == 2:
        side_ok = lambda v: v == "fakegame"
    else:
        side_ok = lambda v: v in ("client", "fakegame")
    checks = {
        "name": lambda v: _ident(v, IDENT_RE),
        "side": side_ok,
        "rva": lambda v: _is_int(v, 0, 0xFFFFFFFF),
        "length": lambda v: _is_int(v, 1, 65536),
        "mask": _check_mask,
        "sha256": lambda v: isinstance(v, str) and SHA256_RE.fullmatch(v) is not None,
        "kind": lambda v: _ident(v, SHORT_IDENT_RE),
        "section": lambda v: _ident(v, SHORT_IDENT_RE),
        "notes": _check_notes,
    }
    for key, value in entry.items():
        if key not in checks:
            bad(table, idx, key, "unknown key (manifests are hash-only: name, side, rva, length, mask, sha256, kind, section, notes)")
        elif not checks[key](value):
            bad(table, idx, key, f"invalid value shape for {key}")


def png_problem(data: bytes) -> Optional[str]:
    pos = 8
    first = True
    while pos + 12 <= len(data):
        (length,) = struct.unpack_from(">I", data, pos)
        ctype = data[pos + 4:pos + 8]
        end = pos + 12 + length
        if end > len(data):
            return "truncated PNG chunk"
        if zlib.crc32(data[pos + 4:pos + 8 + length]) != struct.unpack_from(">I", data, pos + 8 + length)[0]:
            return "PNG chunk checksum mismatch"
        if ctype not in PNG_CHUNKS or (first and ctype != b"IHDR"):
            return "PNG chunk type is not allowed"
        first = False
        pos = end
        if ctype == b"IEND":
            return None if pos == len(data) else "data after the PNG IEND chunk"
    return "PNG has no IEND chunk"


HEX_OBJECT_RE = re.compile(r"[0-9a-f]{40}|[0-9a-f]{64}")
ZERO_OID_RE = re.compile(r"0{40}|0{64}")
PRINTABLE_RUN_RE = re.compile(rb"[\x20-\x7e]{4,}")
GIT_SCISSORS_RE = re.compile(r"^#\s*-{10,}\s*>8\s*-{10,}\s*$")


def strip_git_comments(text: str) -> str:
    out = []
    cut = False
    for line in text.split("\n"):
        if cut or line.startswith("#"):
            cut = cut or bool(GIT_SCISSORS_RE.match(line.rstrip("\r")))
            out.append("")
        else:
            out.append(line)
    return "\n".join(out)


def safe_text(text: str) -> str:
    raw = text.encode("utf-8", "surrogateescape").decode("utf-8", "backslashreplace")
    raw = re.sub(r"[\x00-\x1f\x7f]", lambda m: f"\\x{ord(m.group()):02x}", raw)
    return raw.encode("ascii", "backslashreplace").decode("ascii")


class Scrubber:
    def __init__(
        self,
        private_rules: Sequence[Rule] = (),
        allow: Sequence[Allow] = ALLOW,
        ext_exempt: Sequence[str] = EXT_EXEMPT_PATHS,
        binary_allowlist: Sequence[tuple] = BINARY_ALLOWLIST,
        img_free: bool = False,
    ) -> None:
        self.img_free = img_free
        self.public = tuple(r for r in PUBLIC_RULES if is_img_free_rule(r.id)) if img_free else PUBLIC_RULES
        self.private = tuple(private_rules)
        self.rules = self.public + self.private
        self.allow = tuple(allow)
        self.ext_exempt = tuple(ext_exempt)
        self.binary_allowlist = tuple(binary_allowlist)
        self._prefilters: dict = {}
        self.path_rules = tuple(r for r in self.rules if r.in_path)
        self.public_content_rules = tuple(r for r in self.public if r.in_content)
        self.private_content_rules = tuple(r for r in self.private if r.in_content)
        self.content_rules = tuple(r for r in self.rules if r.in_content)
        self._private_cacheable = all(
            not r.paths and r.line_skip is None and r.exempt is None for r in self.private_content_rules
        ) and not any(
            fnmatch.fnmatchcase(r.id, pat) for r in self.private_content_rules for e in self.allow for pat in e.rules
        )

    def scan_text(
        self,
        text: str,
        rules: Iterable[Rule],
        allow_path: str,
        location: str,
        line_offset: int = 0,
        oid: str = "",
        folded: Optional[str] = None,
        check_allow: bool = True,
    ) -> list:
        out: list = []
        seen: set = set()
        for rule in rules:
            if rule.paths and not any(path_matches(g, allow_path) for g in rule.paths):
                continue
            if rule.required_literal:
                if folded is None:
                    folded = _fold_ascii_lower(text)
                if rule.required_literal not in folded:
                    continue
            for m in rule.regex.finditer(text):
                lstart, lend = _line_bounds(text, m.start())
                line_text = text[lstart:lend]
                lineno = text.count("\n", 0, m.start()) + 1 + line_offset
                if (rule.id, lineno) in seen:
                    continue
                if rule.skip_regex and rule.skip_regex.search(line_text):
                    continue
                if rule.exempt and rule.exempt(m):
                    continue
                if check_allow and is_allowed(self.allow, allow_path, rule.id, line_text):
                    continue
                if is_protocol_name(
                    PROTOCOL_NAME_ALLOW, allow_path, rule.id, line_text, m.start() - lstart, m.end() - lstart
                ):
                    continue
                seen.add((rule.id, lineno))
                msg = rule.message
                out.append(Violation(location, lineno, rule.id, msg, oid=oid))
        return out

    def _public_content_rules(self, text: str, path: str, blob_cache: Optional[dict] = None) -> list:
        pub = [r for r in self.public_content_rules if not r.paths or any(path_matches(g, path) for g in r.paths)]
        key = tuple(r.id for r in pub)
        ckey = ("pub_hit", id(self), key)
        if blob_cache is not None and ckey in blob_cache:
            return pub if blob_cache[ckey] else []
        prefilter = self._prefilters.get(key)
        if prefilter is None:
            joined = "|".join(f"(?:{r.pattern})" for r in pub)
            prefilter = self._prefilters[key] = re.compile(joined or r"(?!)", re.IGNORECASE | re.MULTILINE)
        hit = prefilter.search(text) is not None
        if blob_cache is not None:
            blob_cache[ckey] = hit
        return pub if hit else []

    def _content_rules(self, text: str, path: str) -> list:
        return self._public_content_rules(text, path) + list(self.private_content_rules)

    def matches_private(self, text: str) -> bool:
        if not self.private:
            return False
        folded: Optional[str] = None
        for r in self.private:
            if r.required_literal:
                if folded is None:
                    folded = _fold_ascii_lower(text)
                if r.required_literal not in folded:
                    continue
            if r.regex.search(text):
                return True
        return False

    def matches_private_path(self, path: str) -> bool:
        if not self.private:
            return False
        if self.matches_private(path):
            return True
        parts = path.split("/")
        return any(self.matches_private("/".join(parts[:i])) for i in range(1, len(parts)))

    def check_path(self, path: str, location: Optional[str] = None, is_tree: bool = False, oid: str = "") -> list:
        loc = location or path
        allow_path = f"{path}/" if is_tree else path
        redact = self.matches_private_path(path)
        out = []
        lower = path.lower()
        if not any(path_matches(g, allow_path) for g in self.ext_exempt):
            for suffix in BANNED_SUFFIXES:
                if lower.endswith(suffix):
                    out.append(Violation(loc, 0, "EXT-BANNED", f"banned file type '{suffix}'", oid=oid, redact=redact))
                    break
        out += [
            Violation(v.location, 0, v.rule, v.message, oid=oid, redact=redact)
            for v in self.scan_text(path, self.path_rules, allow_path, loc, oid=oid, check_allow=False)
        ]
        problem = real_image_manifest_problem(path, is_tree=is_tree)
        if problem:
            out.append(Violation(loc, 0, "MANIFEST-REALIMAGE", problem, oid=oid, redact=redact))
        priv_dir = private_dir_problem(path, is_tree=is_tree)
        if priv_dir:
            out.append(Violation(loc, 0, "PATH-PRIVATE-DIR", priv_dir, oid=oid, redact=redact))
        return out

    def check_file(
        self,
        path: str,
        data: bytes,
        location: Optional[str] = None,
        oid: str = "",
        blob_cache: Optional[dict] = None,
    ) -> list:
        loc = location or path
        redact = self.matches_private_path(path)
        out = self.check_path(path, loc, oid=oid)
        if len(data) > MAX_FILE_BYTES:
            out.append(Violation(loc, 0, "FILE-TOO-LARGE", f"file larger than {MAX_FILE_BYTES} bytes", oid=oid, redact=redact))
            return out
        if is_manifest_path(path):
            out += self.check_manifest(path, data, loc, oid=oid)
        if blob_cache is not None and "is_exe" in blob_cache:
            is_exe = blob_cache["is_exe"]
        else:
            is_exe = is_native_executable(data)
            if blob_cache is not None:
                blob_cache["is_exe"] = is_exe
        if is_exe:
            out.append(Violation(loc, 0, "BIN-EXECUTABLE", "native executable or object image", oid=oid, redact=redact))
            return [Violation(v.location, v.line, v.rule, v.message, oid=oid, redact=redact or v.redact) for v in out] if redact else out
        if blob_cache is not None and "has_pe" in blob_cache:
            has_pe = blob_cache["has_pe"]
        else:
            has_pe = find_embedded_pe(data)
            if blob_cache is not None:
                blob_cache["has_pe"] = has_pe
        if has_pe:
            out.append(Violation(loc, 0, "IMG-EMBEDDED-PE", "a PE image is embedded in this file", oid=oid, redact=redact))
        if blob_cache is not None and "is_bin" in blob_cache:
            is_bin = blob_cache["is_bin"]
        else:
            is_bin = b"\0" in data[:BINARY_SNIFF_BYTES]
            if blob_cache is not None:
                blob_cache["is_bin"] = is_bin
        if is_bin:
            if self._binary_allowed(path, data):
                out += self.check_allowed_binary(path, data, loc, oid=oid)
            elif not any(v.rule == "EXT-BANNED" for v in out):
                out.append(Violation(loc, 0, "BIN-NOTALLOWED", "binary file is not on the binary allowlist", oid=oid, redact=redact))
            return [Violation(v.location, v.line, v.rule, v.message, oid=oid, redact=redact or v.redact) for v in out] if redact else out
        if blob_cache is not None and "text" in blob_cache:
            text = blob_cache["text"]
            folded = blob_cache["folded"]
        else:
            text = data.decode("utf-8", "replace")
            folded = _fold_ascii_lower(text)
            if blob_cache is not None:
                blob_cache["text"] = text
                blob_cache["folded"] = folded
        pub_rules = self._public_content_rules(text, path, blob_cache=blob_cache)
        if pub_rules:
            out += self.scan_text(text, pub_rules, path, loc, oid=oid, folded=folded)
        if self.private_content_rules:
            if blob_cache is not None and self._private_cacheable:
                pkey = ("priv", id(self))
                raw_priv = blob_cache.get(pkey)
                if raw_priv is None:
                    raw_priv = [
                        (v.line, v.rule, v.message)
                        for v in self.scan_text(text, self.private_content_rules, "", "", folded=folded)
                    ]
                    blob_cache[pkey] = raw_priv
                out += [Violation(loc, line, rule, msg, oid=oid) for line, rule, msg in raw_priv]
            else:
                out += self.scan_text(text, self.private_content_rules, path, loc, oid=oid, folded=folded)
        out += self.check_encoded_blobs(text, path, loc, oid=oid, blob_cache=blob_cache)
        return [Violation(v.location, v.line, v.rule, v.message, oid=oid, redact=redact or v.redact) for v in out] if redact else out

    def check_encoded_blobs(
        self, text: str, path: str, loc: str, oid: str = "", blob_cache: Optional[dict] = None
    ) -> list:
        if blob_cache is not None and "b64" in blob_cache:
            raw_hits = blob_cache["b64"]
        else:
            raw_hits = []
            for lineno, blob in base64_blobs(text):
                if len(blob) >= B64_BLOB_CHARS:
                    raw_hits.append((lineno, "IMG-B64-BLOB", "large base64 byte array (image bytes must never be embedded)"))
                decoded = decode_base64_blob(blob)
                if is_native_executable(decoded) or find_embedded_pe(decoded):
                    raw_hits.append((lineno, "IMG-EMBEDDED-PE", "a PE image is embedded in this file (base64)"))
            if blob_cache is not None:
                blob_cache["b64"] = raw_hits
        return [
            Violation(loc, lineno, rule, msg, oid=oid)
            for lineno, rule, msg in raw_hits
            if not is_allowed(self.allow, path, rule, "")
        ]

    def check_manifest(self, path: str, data: bytes, loc: str, oid: str = "") -> list:
        name = path.rsplit("/", 1)[-1]
        if name in MANIFEST_FREE_FILES:
            return []
        if not name.endswith(".toml"):
            return [Violation(loc, 1, "MANIFEST-FORMAT", "only .toml files are allowed under manifests/fakegame/", oid=oid)]
        try:
            text = data.decode("utf-8")
        except UnicodeDecodeError:
            return [Violation(loc, 1, "MANIFEST-FORMAT", "manifest is not valid UTF-8 TOML", oid=oid)]
        return [Violation(loc, line, "MANIFEST-SCHEMA", msg, oid=oid) for line, msg in validate_manifest(text)]

    def check_allowed_binary(self, path: str, data: bytes, loc: str, oid: str = "") -> list:
        out = []
        if path.lower().endswith(".png"):
            problem = png_problem(data)
            if problem:
                out.append(Violation(loc, 0, "BIN-PNG", problem, oid=oid))
        text = "\n".join(m.group().decode("ascii") for m in PRINTABLE_RUN_RE.finditer(data))
        out += [
            Violation(loc, 0, v.rule, v.message, oid=oid)
            for v in self.scan_text(text, self._content_rules(text, path), path, loc, oid=oid)
        ]
        return out

    def _binary_allowed(self, path: str, data: bytes) -> bool:
        lower = path.lower()
        return any(
            lower.endswith(suffix) and data.startswith(magic) and len(data) <= limit
            for suffix, magic, limit in self.binary_allowlist
        )

    @staticmethod
    def redact_location(location: str, oid: str = "") -> str:
        digest = hashlib.sha256(location.encode("utf-8", "surrogateescape")).hexdigest()[:8]
        return f"redacted-path-{digest}@{oid}" if oid else f"redacted-path-{digest}"

    def display_location(self, location: str, oid: str = "", redact: bool = False) -> str:
        if redact or self.matches_private(location):
            return self.redact_location(location, oid)
        return f"{location}@{oid}" if oid else location

    def check_message(self, text: str, location: str) -> list:
        rules = [r for r in self.rules if r.in_path and r.in_message and r.id != "BAN-COAUTHOR"]
        out = self.scan_text(text, rules, "", location)
        for m in TRAILER_REGEX.finditer(text):
            out.append(Violation(
                location, text.count("\n", 0, m.start()) + 1, TRAILER_RULE_ID,
                "co-author or tool attribution trailer in a commit message",
            ))
        return sorted(set(out))


def git_bytes(top: Path, *args: str, check: bool = True) -> bytes:
    proc = subprocess.run(
        ["git", "-C", str(top), "--no-replace-objects", *args],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    if check and proc.returncode != 0:
        raise ScrubError(f"git {args[0]} failed: {proc.stderr.decode('utf-8', 'replace').strip()}")
    return proc.stdout


def find_toplevel(repo: Path) -> Optional[Path]:
    if not repo.is_dir():
        raise ScrubError(f"not a directory: {repo}")
    proc = subprocess.run(
        ["git", "-C", str(repo), "rev-parse", "--show-toplevel"], stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    if proc.returncode != 0:
        return None
    return Path(proc.stdout.decode("utf-8", "replace").strip())


class BlobReader:
    def __init__(self, top: Path) -> None:
        self.proc = subprocess.Popen(
            ["git", "-C", str(top), "--no-replace-objects", "cat-file", "--batch"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        )

    def read_object(self, spec: str) -> Optional[tuple]:
        assert self.proc.stdin is not None and self.proc.stdout is not None
        self.proc.stdin.write(spec.encode() + b"\n")
        self.proc.stdin.flush()
        header = self.proc.stdout.readline().split()
        if len(header) != 3:
            return None
        data = self.proc.stdout.read(int(header[2]))
        self.proc.stdout.read(1)
        return header[1].decode("ascii"), data

    def read(self, spec: str) -> Optional[bytes]:
        found = self.read_object(spec)
        return found[1] if found and found[0] == "blob" else None

    def close(self) -> None:
        if self.proc.stdin:
            self.proc.stdin.close()
        self.proc.wait()
        if self.proc.stdout:
            self.proc.stdout.close()

    def __enter__(self) -> "BlobReader":
        return self

    def __exit__(self, *exc) -> None:
        self.close()


def iter_tree(root: Path, top: Optional[Path]) -> Iterator[str]:
    if top is not None:
        raw = git_bytes(top, "ls-files", "-z", "--cached", "--others", "--exclude-standard")
        for name in sorted(set(raw.decode("utf-8", "surrogateescape").split("\0"))):
            if name:
                yield name
        return
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if d != ".git")
        for fn in sorted(filenames):
            yield os.path.relpath(os.path.join(dirpath, fn), root).replace(os.sep, "/")


def parent_dirs(path: str) -> Iterator[str]:
    parts = path.split("/")
    for i in range(1, len(parts)):
        yield "/".join(parts[:i])


def scan_tree(scrubber: Scrubber, root: Path, top: Optional[Path]) -> tuple:
    base = top if top is not None else root
    violations: list = []
    seen_dirs: set = set()
    count = 0
    for rel in iter_tree(root, top):
        full = base / rel
        try:
            st = os.lstat(full)
        except FileNotFoundError:
            continue
        for parent in parent_dirs(rel):
            if parent not in seen_dirs:
                seen_dirs.add(parent)
                violations += scrubber.check_path(parent, is_tree=True)
        try:
            if stat.S_ISLNK(st.st_mode):
                data = os.readlink(full).encode("utf-8", "surrogateescape")
            elif stat.S_ISREG(st.st_mode):
                with open(full, "rb") as fh:
                    data = fh.read(MAX_FILE_BYTES + 1)
            else:
                continue
        except OSError as exc:
            violations.append(
                Violation(rel, 0, "SCRUB-IO", f"cannot read file: {exc.strerror}", redact=scrubber.matches_private_path(rel))
            )
            continue
        count += 1
        violations += scrubber.check_file(rel, data)
    return violations, count


def parse_raw_diff(raw: bytes) -> Iterator[tuple]:
    tokens = raw.decode("utf-8", "surrogateescape").split("\0")
    i = 0
    while i < len(tokens):
        tok = tokens[i].lstrip("\n")
        if tok.startswith(":"):
            meta = tok[1:].split()
            if len(meta) >= 5 and i + 1 < len(tokens):
                yield meta[1], meta[3], tokens[i + 1]
            i += 2
        else:
            i += 1


def scan_staged(scrubber: Scrubber, top: Path) -> tuple:
    raw = git_bytes(top, "diff", "--cached", "--raw", "-z", "--no-abbrev", "--no-renames", "--diff-filter=ACMT")
    violations: list = []
    seen_dirs: set = set()
    count = 0
    with BlobReader(top) as reader:
        for mode, sha, path in parse_raw_diff(raw):
            for parent in parent_dirs(path):
                if parent not in seen_dirs:
                    seen_dirs.add(parent)
                    violations += scrubber.check_path(parent, is_tree=True)
            if mode == "160000":
                violations += scrubber.check_path(path)
                continue
            data = reader.read(sha)
            if data is None:
                violations.append(
                    Violation(path, 0, "SCRUB-IO", "cannot read staged blob", redact=scrubber.matches_private_path(path))
                )
                continue
            count += 1
            violations += scrubber.check_file(path, data)
    return violations, count


def audit_identity(top: Path) -> list:
    proc = subprocess.run(
        ["git", "-C", str(top), "var", "GIT_AUTHOR_IDENT"], stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    ident = proc.stdout.decode("utf-8", "replace").strip()
    m = re.match(r"^(.*) <(.*)> \d+ [+-]\d{4}$", ident)
    location = "git-config/author"
    if proc.returncode != 0 or not m:
        return [Violation(location, 0, "HIST-AUTHOR", "cannot determine the author identity")]
    if (m.group(1), m.group(2)) != (REQUIRED_AUTHOR_NAME, REQUIRED_AUTHOR_EMAIL):
        return [Violation(location, 0, "HIST-AUTHOR", "configured author is not the required identity")]
    return []


@dataclass(frozen=True)
class CommitRecord:
    sha: str
    author_name: str
    author_email: str
    committer_name: str
    committer_email: str
    author_raw: str
    committer_raw: str
    mergetags: tuple
    extra_headers: tuple
    body: str


@dataclass(frozen=True)
class TagObject:
    tag_name: Optional[str]
    tagger_line: Optional[str]
    extra_headers: tuple
    body: str


@dataclass(frozen=True)
class TagRecord:
    name: str
    objects: tuple


IDENT_LINE_RE = re.compile(r"^(.*) <([^<>]*)> -?\d+ [+-]\d{4}$")
TAGGER_RE = re.compile(r"^tagger (.*) <([^<>]*)> -?\d+ [+-]\d{4}$")
KNOWN_TAG_HEADERS = frozenset({"object", "type", "tag", "tagger", "encoding", "gpgsig", "gpgsig-sha256"})
SINGLE_TAG_HEADERS = frozenset({"object", "type", "tag", "tagger", "encoding"})
MULTILINE_TAG_HEADERS = frozenset({"gpgsig", "gpgsig-sha256"})


def decode_object_text(raw: bytes, encoding: Optional[str], label: str) -> str:
    if encoding is None:
        return raw.decode("utf-8", "surrogateescape")
    try:
        codec = codecs.lookup(encoding)
    except LookupError:
        raise ScrubError(f"unknown encoding in {label}") from None
    if not getattr(codec, "_is_text_encoding", True):
        raise ScrubError(f"unknown encoding in {label}")
    try:
        declared = raw.decode(codec.name, "strict")
    except (UnicodeError, TypeError):
        raise ScrubError(f"cannot decode {label} with declared encoding") from None
    # The stored bytes may really be UTF-8 despite the header (for example a UTF-8 editor in a
    # repository configured for a legacy encoding), so scan the UTF-8 view as well when it differs.
    utf8_view = raw.decode("utf-8", "surrogateescape")
    if utf8_view == declared:
        return declared
    return declared + "\n" + utf8_view


def parse_tag_object(data: bytes, label: str) -> tuple:
    head, _, body = data.partition(b"\n\n")
    header = head.decode("utf-8", "surrogateescape").split("\n")
    seen_headers: set = set()
    prev_key: Optional[str] = None
    tag_name: Optional[str] = None
    tagger_line: Optional[str] = None
    encoding: Optional[str] = None
    extra_headers: list = []
    target = ""
    for line in header:
        if line.startswith(" "):
            if prev_key not in MULTILINE_TAG_HEADERS:
                raise ScrubError(f"malformed header continuation in tag object: {label}")
            extra_headers[-1][1].append(line[1:])
            continue
        key, sep, val = line.partition(" ")
        if not sep or key not in KNOWN_TAG_HEADERS:
            raise ScrubError(f"unsupported header in tag object: {label}")
        if key in SINGLE_TAG_HEADERS and key in seen_headers:
            raise ScrubError(f"duplicate header in tag object: {label}")
        seen_headers.add(key)
        prev_key = key
        if key == "tag":
            tag_name = val
        elif key == "tagger":
            tagger_line = line
        elif key == "object":
            target = val
        elif key == "encoding":
            encoding = val
            extra_headers.append([key, [val]])
        elif key in ("gpgsig", "gpgsig-sha256"):
            extra_headers.append([key, [val]])
    if not target or not HEX_OBJECT_RE.fullmatch(target) or "type" not in seen_headers or "tag" not in seen_headers:
        raise ScrubError(f"malformed tag object: {label}")
    extra = tuple((k, "\n".join(vals)) for k, vals in extra_headers)
    decoded_body = decode_object_text(body, encoding, f"tag object {label}")
    return TagObject(tag_name, tagger_line, extra, decoded_body), target


def parse_commit_object(sha: str, data: bytes) -> CommitRecord:
    head, _, body = data.partition(b"\n\n")
    lines = head.decode("utf-8", "surrogateescape").split("\n")
    raw_headers: list = []
    for line in lines:
        if line.startswith(" "):
            if not raw_headers:
                raise ScrubError(f"malformed commit header continuation: {sha[:12]}")
            raw_headers[-1][1].append(line[1:])
            continue
        key, sep, val = line.partition(" ")
        if not sep:
            raise ScrubError(f"malformed commit header: {sha[:12]}")
        raw_headers.append([key, [val]])
    author_raw = ""
    committer_raw = ""
    encoding: Optional[str] = None
    mergetags: list = []
    extra_headers: list = []
    for key, vals in raw_headers:
        text = "\n".join(vals)
        if key == "author" and not author_raw:
            author_raw = text
        elif key == "committer" and not committer_raw:
            committer_raw = text
        elif key == "mergetag":
            tag_obj, _ = parse_tag_object(text.encode("utf-8", "surrogateescape"), f"commit/{sha[:12]}/mergetag")
            mergetags.append(tag_obj)
        elif key == "encoding":
            if encoding is not None:
                raise ScrubError(f"duplicate encoding header in commit: {sha[:12]}")
            encoding = text
            extra_headers.append((key, text))
        elif key in ("tree", "parent"):
            if not HEX_OBJECT_RE.fullmatch(text):
                extra_headers.append((key, text))
        else:
            extra_headers.append((key, text))
    am = IDENT_LINE_RE.match(author_raw)
    cm = IDENT_LINE_RE.match(committer_raw)
    an, ae = (am.group(1), am.group(2)) if am else ("", "")
    cn, ce = (cm.group(1), cm.group(2)) if cm else ("", "")
    decoded_body = decode_object_text(body, encoding, f"commit {sha[:12]}")
    return CommitRecord(
        sha, an, ae, cn, ce, author_raw, committer_raw,
        tuple(mergetags), tuple(extra_headers), decoded_body,
    )


def read_commits(top: Path, rev_args: Optional[Sequence[str]] = None, reader: Optional[BlobReader] = None) -> list:
    scope = list(rev_args) if rev_args is not None else ["--all"]
    if not scope:
        return []
    raw = git_bytes(top, "rev-list", *scope).decode("utf-8", "surrogateescape")
    shas = [line for line in raw.splitlines() if HEX_OBJECT_RE.fullmatch(line)]
    if not shas:
        return []
    commits: list = []
    own_reader = reader is None
    active = BlobReader(top) if own_reader else reader
    try:
        for sha in shas:
            found = active.read_object(sha)
            if found is None or found[0] != "commit":
                raise ScrubError(f"cannot read commit object: {sha[:12]}")
            commits.append(parse_commit_object(sha, found[1]))
    finally:
        if own_reader:
            active.close()
    return commits


def audit_tag_object(scrubber: Scrubber, obj: TagObject, loc: str, redact: bool) -> list:
    violations: list = []
    if obj.tag_name is not None:
        violations += [
            Violation(loc, 0, v.rule, v.message, redact=redact)
            for v in scrubber.scan_text(obj.tag_name, scrubber.path_rules, "", loc)
        ]
    tagger = TAGGER_RE.match(obj.tagger_line) if obj.tagger_line else None
    if tagger is None or (tagger.group(1), tagger.group(2)) != (REQUIRED_AUTHOR_NAME, REQUIRED_AUTHOR_EMAIL):
        violations.append(
            Violation(f"{loc}/tagger", 0, "HIST-AUTHOR", "tagger is not the required identity", redact=redact)
        )
    if obj.tagger_line:
        tagger_val = obj.tagger_line[len("tagger "):]
        violations += [
            Violation(f"{loc}/tagger", 0, v.rule, v.message, redact=redact)
            for v in scrubber.scan_text(tagger_val, scrubber._content_rules(tagger_val, ""), "", f"{loc}/tagger")
        ]
    for key, text in obj.extra_headers:
        hdr_loc = f"{loc}/{key}"
        violations += [
            Violation(v.location, v.line, v.rule, v.message, redact=redact)
            for v in scrubber.scan_text(text, scrubber._content_rules(text, ""), "", hdr_loc)
        ]
    violations += [
        Violation(v.location, v.line, v.rule, v.message, redact=redact)
        for v in scrubber.check_message(obj.body, f"{loc}/message")
    ]
    return violations


def audit_commit_records(scrubber: Scrubber, commits: Sequence[CommitRecord]) -> list:
    violations: list = []
    for c in commits:
        short = c.sha[:12]
        if (c.author_name, c.author_email) != (REQUIRED_AUTHOR_NAME, REQUIRED_AUTHOR_EMAIL):
            violations.append(Violation(f"commit/{short}/author", 0, "HIST-AUTHOR", "author is not the required identity"))
        violations += scrubber.check_message(c.body, f"commit/{short}/message")
        for label, name, email, raw_val in (
            ("author", c.author_name, c.author_email, c.author_raw),
            ("committer", c.committer_name, c.committer_email, c.committer_raw),
        ):
            ident = f"{name} <{email}>" if (name or email) else raw_val
            ident_loc = f"commit/{short}/{label}"
            violations += [
                Violation(ident_loc, 0, v.rule, v.message)
                for v in scrubber.scan_text(ident, scrubber.path_rules, "", ident_loc)
            ]
            if raw_val:
                violations += [
                    Violation(ident_loc, 0, v.rule, v.message)
                    for v in scrubber.scan_text(raw_val, scrubber._content_rules(raw_val, ""), "", ident_loc)
                ]
        for key, text in c.extra_headers:
            hdr_loc = f"commit/{short}/header/{key}"
            key_redact = scrubber.matches_private(key)
            key_rules = (*scrubber.path_rules, *scrubber._content_rules(key, ""))
            violations += [
                Violation(hdr_loc, 0, v.rule, v.message, redact=key_redact)
                for v in scrubber.scan_text(key, key_rules, "", hdr_loc)
            ]
            violations += [
                Violation(v.location, v.line, v.rule, v.message, redact=key_redact)
                for v in scrubber.scan_text(text, scrubber._content_rules(text, ""), "", hdr_loc)
            ]
        for mtag in c.mergetags:
            violations += audit_tag_object(scrubber, mtag, f"commit/{short}/mergetag", redact=False)
    return violations


def walk_tag_chain(reader: BlobReader, sha: str) -> tuple:
    chain: list = []
    seen: set = set()
    cur = sha
    while True:
        if cur in seen:
            raise ScrubError(f"cycle in tag chain at {cur[:12]}")
        seen.add(cur)
        found = reader.read_object(cur)
        if found is None:
            raise ScrubError(f"missing object in tag chain: {cur[:12]}")
        objtype, data = found
        if objtype != "tag":
            return chain, objtype, cur
        tag_obj, target = parse_tag_object(data, cur[:12])
        chain.append(tag_obj)
        cur = target


def read_tags(top: Path, tag_refs: Optional[Sequence[tuple]] = None, reader: Optional[BlobReader] = None) -> list:
    entries: list = []
    if tag_refs is None:
        raw = git_bytes(top, "for-each-ref", "refs/tags", "--format=%(refname)%00%(objecttype)%00%(objectname)%00")
        fields = raw.decode("utf-8", "surrogateescape").split("\0")
        for i in range(0, len(fields) - 2, 3):
            refname, _, sha = fields[i].lstrip("\n"), fields[i + 1], fields[i + 2]
            entries.append((refname[len("refs/tags/"):], sha))
    else:
        entries.extend(tag_refs)
    if not entries:
        return []
    records: list = []
    own_reader = reader is None
    active = BlobReader(top) if own_reader else reader
    try:
        for name, sha in entries:
            chain, _, _ = walk_tag_chain(active, sha)
            records.append(TagRecord(name, tuple(chain)))
    finally:
        if own_reader:
            active.close()
    return records


def resolve_positive_oids(top: Path, scope: Sequence[str]) -> list:
    if not scope:
        return []
    raw = git_bytes(top, "rev-parse", *scope).decode("utf-8", "surrogateescape")
    pos: list = []
    neg: set = set()
    for line in raw.splitlines():
        if line.startswith("^"):
            oid = line[1:]
            if HEX_OBJECT_RE.fullmatch(oid):
                neg.add(oid)
        elif HEX_OBJECT_RE.fullmatch(line):
            pos.append(line)
    out: list = []
    seen: set = set()
    for oid in pos:
        if oid not in neg and oid not in seen:
            seen.add(oid)
            out.append(oid)
    return out


def peel_to_type(reader: BlobReader, sha: str) -> tuple:
    _, objtype, target = walk_tag_chain(reader, sha)
    return objtype, target


def list_tree_entries(top: Path, tree_sha: str) -> tuple:
    raw = git_bytes(top, "ls-tree", "-r", "-t", "-z", "--full-tree", tree_sha)
    blobs: set = set()
    path_only: set = set()
    for entry in raw.decode("utf-8", "surrogateescape").split("\0"):
        if not entry:
            continue
        meta, sep, path = entry.partition("\t")
        if not sep:
            continue
        parts = meta.split()
        if len(parts) != 3:
            continue
        mode, objtype, sha = parts
        if objtype == "blob" and mode != "160000":
            blobs.add((sha, path))
        else:
            path_only.add((sha, path, objtype == "tree"))
    return blobs, path_only


def read_tags_for_range(top: Path, rev_args: Sequence[str], reader: Optional[BlobReader] = None) -> list:
    if not rev_args:
        return []
    sym_raw = git_bytes(top, "rev-parse", "--symbolic-full-name", *rev_args).decode("utf-8", "surrogateescape")
    pos_refs: list = []
    neg_refs: set = set()
    for line in sym_raw.splitlines():
        if line.startswith("^"):
            neg_refs.add(line[1:])
        elif line:
            pos_refs.append(line)
    tag_refs: list = []
    seen_shas: set = set()
    seen_pairs: set = set()
    for ref in pos_refs:
        if ref in neg_refs or not ref.startswith("refs/tags/"):
            continue
        sha = git_bytes(top, "rev-parse", "--verify", ref).decode("utf-8", "surrogateescape").strip()
        pair = (ref[len("refs/tags/"):], sha)
        if pair not in seen_pairs:
            seen_pairs.add(pair)
            seen_shas.add(sha)
            tag_refs.append(pair)
    own_reader = reader is None
    active = BlobReader(top) if own_reader else reader
    try:
        for oid in resolve_positive_oids(top, rev_args):
            if oid in seen_shas:
                continue
            found = active.read_object(oid)
            if found is not None and found[0] == "tag":
                pair = (oid[:12], oid)
                if pair not in seen_pairs:
                    seen_pairs.add(pair)
                    seen_shas.add(oid)
                    tag_refs.append(pair)
        return read_tags(top, tag_refs, reader=active)
    finally:
        if own_reader:
            active.close()


def audit_tag_records(scrubber: Scrubber, tags: Sequence[TagRecord]) -> list:
    violations: list = []
    for tag in tags:
        loc = f"tag/{tag.name}"
        redact = scrubber.matches_private(tag.name)
        violations += [
            Violation(loc, 0, v.rule, v.message, redact=redact)
            for v in scrubber.scan_text(tag.name, scrubber.path_rules, "", loc)
        ]
        for obj in tag.objects:
            violations += audit_tag_object(scrubber, obj, loc, redact)
    return violations


def audit_dest_refs(scrubber: Scrubber, dest_refs: Sequence[tuple]) -> list:
    violations: list = []
    for kind, name in dest_refs:
        loc = f"{kind}/{name}"
        redact = scrubber.matches_private(name)
        violations += [
            Violation(loc, 0, v.rule, v.message, redact=redact)
            for v in scrubber.scan_text(name, scrubber.path_rules, "", loc)
        ]
    return violations


def audit_tags(scrubber: Scrubber, top: Path, tag_refs: Optional[Sequence[tuple]] = None) -> list:
    return audit_tag_records(scrubber, read_tags(top, tag_refs))


def audit_history(
    scrubber: Scrubber,
    top: Path,
    rev_args: Optional[Sequence[str]] = None,
    tag_refs: Optional[Sequence[tuple]] = None,
) -> tuple:
    with BlobReader(top) as reader:
        commits = read_commits(top, rev_args, reader=reader)
        if tag_refs is not None:
            tags = read_tags(top, tag_refs, reader=reader)
        elif rev_args is not None:
            tags = read_tags_for_range(top, rev_args, reader=reader)
        else:
            tags = read_tags(top, reader=reader)
    violations = audit_commit_records(scrubber, commits) + audit_tag_records(scrubber, tags)
    return violations, len(commits)


def list_history_blobs(
    top: Path,
    rev_args: Optional[Sequence[str]] = None,
    reader: Optional[BlobReader] = None,
) -> tuple:
    scope = list(rev_args) if rev_args is not None else ["--all"]
    if not scope:
        return (), (), ()
    raw = git_bytes(
        top, "log", "-r", "-t", "--root", "-m", "--no-renames", "--diff-filter=ACMT", "--raw", "-z",
        "--no-abbrev", "--format=", *scope,
    )
    pairs: set = set()
    path_only: set = set()
    for mode, sha, path in parse_raw_diff(raw):
        if mode == "040000":
            path_only.add((sha, path, True))
        elif mode == "160000":
            path_only.add((sha, path, False))
        else:
            pairs.add((sha, path))
    pos_oids = resolve_positive_oids(top, scope)
    if pos_oids:
        tree_shas: set = set()
        own_reader = reader is None
        active = BlobReader(top) if own_reader else reader
        try:
            for oid in pos_oids:
                objtype, target = peel_to_type(active, oid)
                if objtype == "tree":
                    tree_shas.add(target)
        finally:
            if own_reader:
                active.close()
        for tree_sha in sorted(tree_shas):
            tree_blobs, tree_paths = list_tree_entries(top, tree_sha)
            pairs |= tree_blobs
            path_only |= tree_paths
    seen = {sha for sha, _ in pairs} | {sha for sha, _, _ in path_only}
    extra: set = set()
    listing = git_bytes(top, "rev-list", "--objects", *scope).decode("utf-8", "surrogateescape")
    for line in listing.split("\n"):
        sha, sep, path = line.partition(" ")
        if sep and sha not in seen and HEX_OBJECT_RE.fullmatch(sha):
            extra.add((sha, path or "<unnamed>"))
    return tuple(sorted(pairs)), tuple(sorted(extra)), tuple(sorted(path_only))


def scan_history_blobs_multi(
    scrubbers: Sequence[Scrubber],
    top: Path,
    pairs: Sequence[tuple],
    extra: Sequence[tuple],
    path_only: Sequence[tuple] = (),
    reader: Optional[BlobReader] = None,
) -> tuple:
    results = [[] for _ in scrubbers]
    if not pairs and not extra and not path_only:
        return results, 0
    scanned = 0
    own_reader = reader is None
    active = BlobReader(top) if own_reader else reader
    try:
        last_sha: Optional[str] = None
        last_data: Optional[bytes] = None
        last_cache: Optional[dict] = None
        for sha, path in pairs:
            if sha != last_sha:
                last_sha, last_data = sha, active.read(sha)
                last_cache = {}
            oid = sha[:7]
            if last_data is None:
                for scrubber, out_list in zip(scrubbers, results):
                    out_list.append(
                        Violation(path, 0, "SCRUB-IO", "cannot read a committed blob", oid=oid, redact=scrubber.matches_private_path(path))
                    )
                continue
            scanned += 1
            for scrubber, out_list in zip(scrubbers, results):
                out_list += scrubber.check_file(path, last_data, oid=oid, blob_cache=last_cache)
        last_sha = None
        last_obj: Optional[tuple] = None
        last_cache = None
        for sha, path in extra:
            if sha != last_sha:
                last_sha, last_obj = sha, active.read_object(sha)
                last_cache = {}
            if last_obj is None:
                continue
            objtype, data = last_obj
            oid = sha[:7]
            if objtype == "blob":
                scanned += 1
                for scrubber, out_list in zip(scrubbers, results):
                    out_list += scrubber.check_file(path, data, oid=oid, blob_cache=last_cache)
            elif objtype == "tree" and path != "<unnamed>":
                for scrubber, out_list in zip(scrubbers, results):
                    out_list += scrubber.check_path(path, is_tree=True, oid=oid)
        for sha, path, is_tree in path_only:
            oid = sha[:7]
            for scrubber, out_list in zip(scrubbers, results):
                out_list += scrubber.check_path(path, is_tree=is_tree, oid=oid)
    finally:
        if own_reader:
            active.close()
    return results, scanned


def scan_history_content(scrubber: Scrubber, top: Path, rev_args: Optional[Sequence[str]] = None) -> tuple:
    with BlobReader(top) as reader:
        pairs, extra, path_only = list_history_blobs(top, rev_args, reader=reader)
        results, count = scan_history_blobs_multi((scrubber,), top, pairs, extra, path_only, reader=reader)
    return results[0], count


_ALLOWED_RANGE_FLAGS = ("--not", "--all", "--tags", "--branches", "--remotes")
_ALLOWED_RANGE_PREFIXES = ("--tags=", "--branches=", "--remotes=", "--glob=")


def parse_range_args(raw_ranges: Sequence[str]) -> list:
    out: list = []
    for item in raw_ranges:
        try:
            parts = shlex.split(item)
        except ValueError as exc:
            raise ScrubError(f"invalid --range value: {exc}") from None
        out.extend(parts)
    if not out:
        raise ScrubError("--range cannot be empty")
    for tok in out:
        if tok.startswith("-") and tok not in _ALLOWED_RANGE_FLAGS and not tok.startswith(_ALLOWED_RANGE_PREFIXES):
            raise ScrubError(f"unsupported option in --range: {tok}")
    return out


def git_object_type(top: Path, sha: str) -> Optional[str]:
    proc = subprocess.run(
        ["git", "-C", str(top), "--no-replace-objects", "cat-file", "-t", sha],
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
    )
    return proc.stdout.decode("ascii", "replace").strip() if proc.returncode == 0 else None


def remote_advertised_commits(top: Path, remote_url: str) -> Optional[list]:
    if not remote_url or remote_url.startswith("-"):
        return None
    env = dict(os.environ, GIT_TERMINAL_PROMPT="0")
    try:
        proc = subprocess.run(
            ["git", "-C", str(top), "--no-replace-objects", "ls-remote", "--", remote_url],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            env=env, timeout=60,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    if proc.returncode != 0:
        return None
    advertised: list = []
    seen: set = set()
    for raw_line in proc.stdout.decode("utf-8", "surrogateescape").splitlines():
        oid, sep, ref = raw_line.partition("\t")
        if not sep or not ref or not HEX_OBJECT_RE.fullmatch(oid):
            return None
        if oid not in seen:
            seen.add(oid)
            advertised.append(oid)
    if not advertised:
        return []
    try:
        check = subprocess.run(
            ["git", "-C", str(top), "--no-replace-objects", "cat-file", "--batch-check=%(objectname) %(objecttype)"],
            input=("\n".join(advertised) + "\n").encode("ascii"),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
    except OSError:
        return None
    if check.returncode != 0:
        return None
    commits: list = []
    for line in check.stdout.decode("utf-8", "surrogateescape").splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[1] == "commit" and HEX_OBJECT_RE.fullmatch(parts[0]):
            commits.append(parts[0])
    return commits


def parse_pre_push_stdin(top: Path, stream, remote_url: Optional[str] = None) -> tuple:
    new_shas: list = []
    seen_new: set = set()
    exclude_shas: list = []
    seen_exclude: set = set()
    tag_refs: list = []
    seen_tags: set = set()
    dest_refs: list = []
    seen_dest_refs: set = set()
    for raw_line in stream:
        line = raw_line.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 4:
            raise ScrubError("malformed pre-push stdin line")
        local_ref, local_sha, remote_ref, remote_sha = parts
        if not HEX_OBJECT_RE.fullmatch(local_sha) or not HEX_OBJECT_RE.fullmatch(remote_sha):
            raise ScrubError("malformed pre-push stdin object id")
        if ZERO_OID_RE.fullmatch(local_sha):
            continue
        if local_sha not in seen_new:
            seen_new.add(local_sha)
            new_shas.append(local_sha)
        if ZERO_OID_RE.fullmatch(remote_sha):
            pass
        elif remote_sha not in seen_exclude and git_object_type(top, remote_sha) is not None:
            seen_exclude.add(remote_sha)
            exclude_shas.append(remote_sha)
        if remote_ref.startswith("refs/tags/"):
            tag_key = (remote_ref[len("refs/tags/"):], local_sha)
            if tag_key not in seen_tags:
                seen_tags.add(tag_key)
                tag_refs.append(tag_key)
        else:
            if remote_ref.startswith("refs/heads/"):
                dest_key = ("branch", remote_ref[len("refs/heads/"):])
            else:
                ref_name = remote_ref[len("refs/"):] if remote_ref.startswith("refs/") else remote_ref
                dest_key = ("ref", ref_name)
            if dest_key not in seen_dest_refs:
                seen_dest_refs.add(dest_key)
                dest_refs.append(dest_key)
            if local_ref.startswith("refs/tags/") or git_object_type(top, local_sha) == "tag":
                tag_name = local_ref[len("refs/tags/"):] if local_ref.startswith("refs/tags/") else remote_ref
                tag_key = (tag_name, local_sha)
                if tag_key not in seen_tags:
                    seen_tags.add(tag_key)
                    tag_refs.append(tag_key)
    if not new_shas:
        return [], [], []
    excludes = list(exclude_shas)
    # Commits the push URL already advertises are public there, so they are not rescanned; this covers branch
    # updates that merge in other public branches as well as new refs. Only the push URL's own advertisement
    # counts: local tracking refs can point at another repo. If it cannot be read, nothing extra is excluded.
    if remote_url is not None:
        advertised = remote_advertised_commits(top, remote_url)
        if advertised:
            for oid in advertised:
                if oid not in seen_exclude:
                    seen_exclude.add(oid)
                    excludes.append(oid)
    rev_args = [*new_shas, "--not", *excludes] if excludes else list(new_shas)
    return rev_args, tag_refs, dest_refs


PRIVATE_CATEGORY_RE = re.compile(r"\[([A-Za-z][A-Za-z0-9_-]{0,31})\]")
CI_ENV_VARS = ("CI", "GITHUB_ACTIONS")


def running_in_ci(environ=None) -> bool:
    env = os.environ if environ is None else environ
    return any(env.get(name, "").strip().lower() not in ("", "0", "false", "no") for name in CI_ENV_VARS)


def load_private_rules(path: Path, top: Optional[Path], root: Path) -> list:
    try:
        resolved = path.resolve(strict=True)
    except OSError:
        raise ScrubError("private pattern file not found") from None
    for base in {root.resolve(), (top or root).resolve()}:
        try:
            resolved.relative_to(base)
        except ValueError:
            continue
        raise ScrubError("private pattern file must live outside the repository")
    rules: list = []
    category = ""
    try:
        lines = resolved.read_text(encoding="utf-8-sig").splitlines()
    except (OSError, UnicodeDecodeError):
        raise ScrubError("private pattern file is not readable UTF-8") from None
    for lineno, raw in enumerate(lines, 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        header = PRIVATE_CATEGORY_RE.fullmatch(line)
        if header:
            category = header.group(1).lower()
            continue
        source = line[3:] if line.startswith("re:") else re.escape(line)
        rule_id = f"PRIV-{len(rules) + 1:03d}"
        label = f" [{category}]" if category else ""
        try:
            rules.append(Rule(rule_id, source, f"private pattern #{len(rules) + 1}{label} matched"))
        except re.error:
            raise ScrubError(f"private pattern file line {lineno}: invalid regular expression") from None
        if rules[-1].regex.search(""):
            raise ScrubError(f"private pattern file line {lineno}: pattern matches the empty string")
    if not rules:
        raise ScrubError("private pattern file loaded 0 patterns (empty, comments only, or an unfilled template)")
    return rules


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(prog="scrub.py", description="Scrub a D2R-OpenLoader checkout.")
    p.add_argument("--repo", default=".", help="repository root (default: current directory)")
    p.add_argument("--staged", action="store_true", help="scan only the staged blobs (pre-commit) and the author identity")
    p.add_argument("--history", action="store_true", help="also audit every commit's author, committer and message")
    p.add_argument("--history-content", action="store_true", help="also scan every blob ever committed")
    p.add_argument(
        "--range", action="append", default=None, metavar="REVLIST",
        help="limit --history and --history-content to git rev-list arguments (skips worktree scan)",
    )
    p.add_argument(
        "--pre-push", action="store_true",
        help="read git pre-push ref updates from stdin and run public, img-free, and private scans over one git read",
    )
    p.add_argument(
        "--remote-url", default=None,
        help="push destination URL queried via git ls-remote to bound new-branch --pre-push scans",
    )
    p.add_argument("--message-file", help="scan a commit message file and the author identity (commit-msg)")
    p.add_argument("--private-patterns", help="local-only private pattern file kept outside the repository")
    p.add_argument(
        "--require-private", action="store_true",
        help="fail unless a private pattern file is supplied (flag or SCRUB_PRIVATE_PATTERNS) and loads at least one pattern (git hooks)",
    )
    p.add_argument(
        "--img-free", action="store_true",
        help="run only the image-related rule families (IMG-FREE gate); takes no private patterns, --history or --message-file",
    )
    return p


def _emit_result(scrubber: Scrubber, violations: list, out) -> int:
    redacted_locs = {v.location for v in violations if v.redact}
    redacted_prefixes = tuple(f"{loc}/" for loc in redacted_locs)
    deduped = sorted(set(violations))
    for v in deduped:
        must_redact = v.location in redacted_locs or (bool(redacted_prefixes) and v.location.startswith(redacted_prefixes))
        shown_loc = scrubber.display_location(v.location, oid=v.oid, redact=must_redact)
        shown = Violation(shown_loc, v.line, v.rule, v.message)
        print(safe_text(shown.format()), file=out)
    if deduped:
        print(f"scrub: FAIL: {len(deduped)} violation(s)", file=out)
        return 1
    print("scrub: OK", file=out)
    return 0


def run_pre_push(top: Path, private_rules: Sequence[Rule], stdin, out, remote_url: Optional[str] = None) -> int:
    rev_args, tag_refs, dest_refs = parse_pre_push_stdin(top, stdin, remote_url=remote_url)
    scrubber = Scrubber(private_rules)
    with BlobReader(top) as reader:
        commits = read_commits(top, rev_args, reader=reader)
        tags = read_tags(top, tag_refs, reader=reader)
        pairs, extra, path_only = list_history_blobs(top, rev_args, reader=reader)
        blob_results, blob_count = scan_history_blobs_multi(
            (scrubber,), top, pairs, extra, path_only, reader=reader,
        )
    violations = (
        audit_commit_records(scrubber, commits)
        + audit_tag_records(scrubber, tags)
        + audit_dest_refs(scrubber, dest_refs)
        + blob_results[0]
    )
    print(f"scrub: {len(commits)} commit(s) audited", file=out)
    print(f"scrub: {blob_count} historical file version(s) scanned", file=out)
    print(f"scrub: {len(private_rules)} private pattern(s) loaded", file=out)
    return _emit_result(scrubber, violations, out)


def run(args: argparse.Namespace, out, stdin=None) -> int:
    root = Path(args.repo)
    top = find_toplevel(root)
    if args.img_free and (
        args.private_patterns or os.environ.get(PRIVATE_ENV_VAR) or args.history or args.message_file or args.pre_push
        or args.require_private
    ):
        raise ScrubError("--img-free cannot be combined with private patterns, --history, --message-file or --pre-push")
    if args.remote_url is not None and not args.pre_push:
        raise ScrubError("--remote-url requires --pre-push")
    if args.pre_push and (args.staged or args.message_file or args.range is not None):
        raise ScrubError("--pre-push cannot be combined with --staged, --message-file or --range")
    if args.range is not None:
        if args.staged or args.message_file:
            raise ScrubError("--range cannot be combined with --staged or --message-file")
        if not (args.history or args.history_content):
            raise ScrubError("--range requires --history or --history-content")
    needs_git = args.staged or args.history or args.history_content or args.message_file or args.pre_push
    if needs_git and top is None:
        raise ScrubError("this mode needs a git repository")
    private_path = args.private_patterns or os.environ.get(PRIVATE_ENV_VAR)
    if private_path and running_in_ci():
        raise ScrubError("private patterns are local-only: refusing to run them in CI (CI or GITHUB_ACTIONS is set)")
    if args.require_private and not private_path:
        raise ScrubError(f"private patterns are required: export {PRIVATE_ENV_VAR} (exported, not just assigned) as an existing pattern file outside the repository")
    private_rules = load_private_rules(Path(private_path), top, root) if private_path else []
    if args.pre_push:
        assert top is not None
        return run_pre_push(top, private_rules, sys.stdin if stdin is None else stdin, out, remote_url=args.remote_url)
    rev_args = parse_range_args(args.range) if args.range is not None else None
    scrubber = Scrubber(private_rules, img_free=args.img_free)
    violations: list = []
    scanned = 0
    if args.staged:
        assert top is not None
        found, scanned = scan_staged(scrubber, top)
        violations += found + audit_identity(top)
    elif not args.message_file and rev_args is None:
        found, scanned = scan_tree(scrubber, root, top)
        violations += found
    if args.message_file:
        assert top is not None
        try:
            text = Path(args.message_file).read_bytes().decode("utf-8", "replace")
        except OSError:
            raise ScrubError("cannot read the commit message file") from None
        violations += scrubber.check_message(strip_git_comments(text), "commit-message") + audit_identity(top)
    if args.history or args.history_content:
        assert top is not None
        if args.history:
            found, commits = audit_history(scrubber, top, rev_args=rev_args)
            violations += found
            print(f"scrub: {commits} commit(s) audited", file=out)
        if args.history_content:
            found, blobs = scan_history_content(scrubber, top, rev_args=rev_args)
            violations += found
            print(f"scrub: {blobs} historical file version(s) scanned", file=out)
    if args.img_free:
        violations = [v for v in violations if is_img_free_rule(v.rule)]
        print(f"scrub: img-free mode, {scanned} file(s) scanned", file=out)
    else:
        print(f"scrub: {len(private_rules)} private pattern(s) loaded, {scanned} file(s) scanned", file=out)
    return _emit_result(scrubber, violations, out)


def main(argv: Optional[Sequence[str]] = None, out=None, stdin=None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return run(args, out or sys.stdout, stdin=stdin)
    except ScrubError as exc:
        print(f"scrub: error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
