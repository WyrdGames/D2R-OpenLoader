"""Tier 3 cases from recorded call traces, trace format v1 (lane G, SPEC §5.5)."""

from __future__ import annotations

import json
import shutil
import struct
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

import cases_synth
import parity_schema

PHASE_EXPORTS = cases_synth.PHASE_EXPORTS
MAX_CASES_PER_ORDINAL = 64
POINTER_KINDS = ("ptr", "fnptr", "cstr", "wstr", "fixed", "byref")
DUMPED_KINDS = ("cstr", "wstr", "fixed", "byref")
SCN_MEM_EXECUTE = 0x20000000
HEADER_READ = 0x10000
UNMARKED = "unmarked"


class TraceError(Exception):
    """The trace can't be read; the run is refused with this reason."""


class BadRecord(Exception):
    """A record lacks a field or holds an unusable one; the run is refused naming it."""


def _field(rec: dict, name: str, parse):
    try:
        return parse(rec[name])
    except (KeyError, IndexError, TypeError, ValueError, AttributeError) as exc:
        raise BadRecord(f"bad_record: {rec.get('k')}.{name}") from exc


def _hex(value) -> int:
    return int(value, 16)


def _dump(dump) -> dict | None:
    """An argument dump, when it holds bytes."""
    if not dump or int(dump.get("n", 0)) <= 0:
        return None
    bytes.fromhex(dump["hex"])
    return dump


@dataclass(frozen=True)
class ImageLayout:
    base: int
    size: int
    exec_ranges: tuple[tuple[int, int], ...]

    def contains(self, addr: int) -> bool:
        return self.base <= addr < self.base + self.size

    def in_exec(self, addr: int) -> bool:
        return any(self.base + lo <= addr < self.base + hi for lo, hi in self.exec_ranges)


def read_layout(image: Path) -> ImageLayout:
    """Preferred base, SizeOfImage and executable section ranges, from the PE headers only."""
    with image.open("rb") as fh:
        data = fh.read(HEADER_READ)
    try:
        if data[:2] != b"MZ":
            raise ValueError("missing MZ signature")
        (pe,) = struct.unpack_from("<I", data, 0x3C)
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("missing PE signature")
        nsec, opt_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
        opt = pe + 24
        (magic,) = struct.unpack_from("<H", data, opt)
        if magic == 0x20B:
            (base,) = struct.unpack_from("<Q", data, opt + 24)
        elif magic == 0x10B:
            (base,) = struct.unpack_from("<I", data, opt + 28)
        else:
            raise ValueError(f"unknown optional header magic {magic:#x}")
        (size,) = struct.unpack_from("<I", data, opt + 56)
        ranges = []
        for i in range(nsec):
            off = opt + opt_size + 40 * i
            vsize, rva, rsize = struct.unpack_from("<III", data, off + 8)
            (chars,) = struct.unpack_from("<I", data, off + 36)
            if chars & SCN_MEM_EXECUTE:
                ranges.append((rva, rva + max(vsize, rsize)))
    except struct.error as exc:
        raise ValueError(f"{image}: truncated PE headers") from exc
    return ImageLayout(base, size, tuple(ranges))


def _lines(run_dir: Path) -> Iterator[str]:
    plain = run_dir / "trace.jsonl"
    if plain.is_file():
        with plain.open("r", encoding="utf-8") as fh:
            yield from fh
        return
    packed = run_dir / "trace.jsonl.zst"
    if not packed.is_file():
        raise TraceError("no_trace")
    if shutil.which("zstd") is None:
        raise TraceError("zstd_unavailable")
    proc = subprocess.Popen(["zstd", "-dc", "--", str(packed)], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                            text=True, encoding="utf-8")
    assert proc.stdout is not None
    try:
        yield from proc.stdout
    finally:
        proc.stdout.close()
        if proc.wait() != 0:
            raise TraceError("decompress_failed")


def _records(run_dir: Path, bad: list[int]) -> Iterator[dict]:
    """Every parseable record; a torn line (a crashed writer) bumps bad[0]."""
    for line in _lines(run_dir):
        if not line.strip():
            continue
        try:
            rec = json.loads(line)
        except json.JSONDecodeError:
            bad[0] += 1
            continue
        if isinstance(rec, dict):
            yield rec


def _marks(run_dir: Path) -> list[dict]:
    path = run_dir / "marks.jsonl"
    if not path.is_file():
        return []
    try:
        return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
    except json.JSONDecodeError as exc:
        raise BadRecord(f"bad_record: marks.jsonl line {exc.lineno}") from exc


class _Phases:
    """Maps a call's shim time to the latest mark at or before it (marks merged through the clock record)."""

    def __init__(self, marks: list[dict], clock_unix: int | None) -> None:
        points = []
        for m in marks:
            if "t" in m:
                points.append((_field(m, "t", int), _field(m, "phase", str)))
            elif "unix_ns" in m and clock_unix is not None:
                points.append((_field(m, "unix_ns", int) - clock_unix, _field(m, "phase", str)))
        self.points = sorted(points, key=lambda p: p[0])

    def at(self, t: int) -> str:
        phase = UNMARKED
        for when, name in self.points:
            if when > t:
                break
            phase = name
        return phase


def check_base(ret_addrs: Iterator[int], layout: ImageLayout) -> bool:
    """O-1: every ret_addr inside the preferred-base image lies in an executable section, and at least one does."""
    hits = 0
    for addr in ret_addrs:
        if layout.contains(addr):
            if not layout.in_exec(addr):
                return False
            hits += 1
    return hits > 0


def _slot(call: dict, index: int) -> int:
    name, i = ("a", index) if index < 4 else ("s", index - 4)
    if i >= len(_field(call, name, list)):
        raise TraceError("short_arg_slots")
    return _field(call, name, lambda regs: _hex(regs[i]))


def _float_slot(call: dict, index: int, f32: bool) -> str:
    raw = _field(call, "x", lambda regs: _hex(regs[index])) if index < 4 else _slot(call, index)
    return hex(raw & 0xFFFFFFFF if f32 else raw)


class Unreplayable(Exception):
    pass


def _arg(call: dict, index: int, a: dict, layout: ImageLayout, bufs: dict, over_image: list[int]) -> dict:
    kind = a["kind"]
    if kind == "int":
        return {"k": "int", "v": hex(_slot(call, index))}
    if kind == "float":
        f32 = a.get("type") == "float"
        return {"k": "f32" if f32 else "f64", "v": _float_slot(call, index, f32)}
    if kind not in POINTER_KINDS:
        raise ValueError(f"unknown sigtable arg kind {kind!r}")
    value = _slot(call, index)
    if value == 0:
        return {"k": "null"}
    dump = _field(call, "in", lambda v: _dump(v.get(str(index)))) if "in" in call else None
    if kind in DUMPED_KINDS and dump:
        n = int(dump["n"])
        if kind in ("cstr", "wstr"):
            size = max(a["max"], n + a["elem"])
        else:
            size = max(a.get("dump", a.get("size", n)), n)
        if layout.contains(value):
            over_image.append(index)
        name = f"b{len(bufs)}"
        bufs[name] = {"size": size, "hex": dump["hex"]}
        return {"k": "buf", "buf": name}
    if layout.contains(value):
        return {"k": "img", "rva": hex(value - layout.base)}
    raise Unreplayable("foreign_pointer")


def convert(call: dict, entry: dict, layout: ImageLayout) -> tuple[list[dict], dict, int]:
    """(args, bufs, image pointers replaced by their dump) for one replayable call; raises Unreplayable."""
    bufs: dict[str, dict] = {}
    over_image: list[int] = []
    args: list[dict] = []
    shift = 0
    if entry.get("sret"):
        bufs["b0"] = {"size": cases_synth.ret_spec(entry)["size"], "hex": ""}
        args.append({"k": "buf", "buf": "b0"})
        shift = 1
    for i, a in enumerate(entry["args"]):
        args.append(_arg(call, i + shift, a, layout, bufs, over_image))
    return args, bufs, len(over_image)


def _ret_out(v: dict) -> dict:
    """A ret record's out buffers; each must be a byte count and valid hex of that many bytes at most."""
    out = {}
    for k, d in v.items():
        n = int(d["n"])
        data = bytes.fromhex(d["hex"])
        if n < 0 or len(data) > n:
            raise ValueError("out buffer longer than its count")
        out[k] = {"n": d["n"], "hex": d["hex"]}
    return out


def recorded(ret: dict, ret_kind: dict) -> dict:
    """The case "recorded" from a ret record; a float return has no rax to record."""
    rec: dict = {}
    if ret_kind["kind"] not in ("f32", "f64"):
        rec["rax"] = hex(_field(ret, "rax", _hex))
    out = _field(ret, "out", _ret_out) if ret.get("out") else {}
    if out:
        rec["out"] = out
    return rec


class _Stats:
    def __init__(self, run: str) -> None:
        self.data = {"run": run, "calls": 0, "cases": 0, "refused": None, "skipped": {}, "by_ordinal": {},
                     "dump_over_image": 0}

    def skip(self, ordinal: int | None, reason: str, n: int = 1) -> None:
        sk = self.data["skipped"]
        sk[reason] = sk.get(reason, 0) + n
        if ordinal is not None:
            row = self.data["by_ordinal"].setdefault(str(ordinal), {})
            row[reason] = row.get(reason, 0) + n

    def refuse(self, reason: str) -> tuple[list[dict], dict]:
        self.data["refused"] = reason
        self.data["cases"] = 0
        return [], self.data


def _scan(run_dir: Path, bad: list[int]) -> tuple[dict, int | None, list[int]]:
    """First pass: header, clock and every call's ret_addr."""
    header = None
    clock_unix = None
    ret_addrs: list[int] = []
    for rec in _records(run_dir, bad):
        kind = rec.get("k")
        if kind == "header" and header is None:
            header = rec
        elif kind == "clock" and clock_unix is None:
            clock_unix = _field(rec, "unix_ns", int)
        elif kind == "call":
            ret_addrs.append(_field(rec, "ret_addr", _hex))
    if header is None or header.get("v") != 1:
        raise TraceError("bad_header")
    return header, clock_unix, ret_addrs


def from_run(run_dir: Path, sig: dict, coverage: dict[int, dict], deny: set[int], image: Path,
             max_per_ordinal: int = MAX_CASES_PER_ORDINAL) -> tuple[list[dict], dict]:
    """Cases from one recorded run.

    run_dir: holds trace.jsonl or trace.jsonl.zst (read through `zstd -dc`), marks.jsonl and counts.json.
    sig, coverage, deny: as in cases_synth.generate.
    image: the image file; its .text range at the preferred base verifies the trace's ret_addr values.
    Returns (cases, stats). cases are replayable case records with source "trace:<run>#<seq>".
    stats is {"run": str, "calls": int, "cases": int, "refused": str | None,
              "skipped": {reason: int}, "by_ordinal": {"<ord>": {reason: int}},
              "dump_over_image": int}; refused is "image_base_unverified"
    when the base check fails (then cases is empty), and reasons include foreign_pointer, reentrant, denied, data_export,
    phase_export and variadic.
    Other refusals: no_trace, zstd_unavailable, decompress_failed, bad_header, and "bad_record: <kind>.<field>" for a
    record lacking a field or holding an unusable one. Other skip reasons: unknown_export,
    no_signature, too_many_args, duplicate, cap (over max_per_ordinal distinct cases), shim_cap (the shim's own drops),
    torn_line. dump_over_image counts kept-case arguments whose image pointer became an arena copy of its in dump
    (spec order: the dump wins), so pointer identity is lost there.
    """
    run = run_dir.name
    stats = _Stats(run)
    layout = read_layout(image)
    bad = [0]
    try:
        header, clock_unix, ret_addrs = _scan(run_dir, bad)
        if not check_base(iter(ret_addrs), layout):
            stats.data["calls"] = len(ret_addrs)
            return stats.refuse("image_base_unverified")
        exports = {"exports": [], **header}
        exec_exports = _field(exports, "exports", lambda v: {int(e["ord"]): bool(e["exec"]) for e in v})
        phases = _Phases(_marks(run_dir), clock_unix)
    except (TraceError, BadRecord) as exc:
        return stats.refuse(str(exc))

    kept: dict[int, dict] = {}
    seen: set[str] = set()
    per_ordinal: dict[int, int] = {}
    bad = [0]
    try:
        for rec in _records(run_dir, bad):
            kind = rec.get("k")
            if kind == "call":
                stats.data["calls"] += 1
                made = _case(rec, run, sig, coverage, deny, exec_exports, layout, phases, stats)
                if made is None:
                    continue
                case, over_image = made
                key = json.dumps([case["ord"], case["args"], case["bufs"]], sort_keys=True)
                if key in seen:
                    stats.skip(case["ord"], "duplicate")
                elif per_ordinal.get(case["ord"], 0) >= max_per_ordinal:
                    stats.skip(case["ord"], "cap")
                else:
                    seen.add(key)
                    per_ordinal[case["ord"]] = per_ordinal.get(case["ord"], 0) + 1
                    kept[rec["seq"]] = case
                    stats.data["dump_over_image"] += over_image
            elif kind == "ret" and rec.get("seq") in kept:
                case = kept[rec["seq"]]
                case["recorded"] = recorded(rec, case["ret"])
            elif kind == "drop":
                stats.skip(rec.get("ord"), "shim_cap", _field(rec, "count", int) if "count" in rec else 0)
    except (TraceError, BadRecord) as exc:
        return stats.refuse(str(exc))
    if bad[0]:
        stats.skip(None, "torn_line", bad[0])

    batches: dict[str, list[dict]] = {}
    for seq in sorted(kept):
        case = kept[seq]
        errs = parity_schema.validate_case(case)
        if errs:
            return stats.refuse(f"bad_record: case {seq}: " + "; ".join(errs[:3]))
        batches.setdefault(case["batch"], []).append(case)
    cases = [c for group in batches.values() for c in group]
    stats.data["cases"] = len(cases)
    return cases, stats.data


def _case(call: dict, run: str, sig: dict, coverage: dict[int, dict], deny: set[int], exec_exports: dict[int, bool],
          layout: ImageLayout, phases: _Phases, stats: _Stats) -> tuple[dict, int] | None:
    """(case, dump_over_image) for one call record, or None after counting why it is skipped."""
    ordinal = _field(call, "ord", int)
    entry = sig["ordinals"].get(str(ordinal))
    reason = None
    if ordinal not in exec_exports:
        reason = "unknown_export"
    elif not exec_exports[ordinal]:
        reason = "data_export"
    elif ordinal in PHASE_EXPORTS:
        reason = "phase_export"
    elif ordinal in deny:
        reason = "denied"
    elif entry is None:
        reason = "no_signature"
    elif "depth" in call and _field(call, "depth", int) > 0:
        reason = "reentrant"
    else:
        reason = cases_synth.callable_reason(entry)
    if reason is None:
        try:
            args, bufs, over_image = convert(call, entry, layout)
        except (Unreplayable, TraceError) as exc:
            reason = str(exc)
    if reason:
        stats.skip(ordinal, reason)
        return None
    seq = _field(call, "seq", int)
    area = coverage.get(ordinal, {}).get("area") or "unknown"
    batch = f"{area}/trace:{run}/{phases.at(_field(call, 't', int))}"
    return {
        "k": "case", "case": f"{batch}/{ordinal}/{seq}", "ord": ordinal, "area": area, "batch": batch,
        "prelude": False, "source": f"trace:{run}#{seq}", "args": args, "bufs": bufs,
        "ret": cases_synth.ret_spec(entry),
    }, over_image
