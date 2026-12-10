"""Synthetic tier 3 cases from sigtable kinds and invented values (lane G, SPEC §5.5-5.7)."""

from __future__ import annotations

import json
import struct
from dataclasses import dataclass, field
from pathlib import Path

import parity_schema

MAX_ARGS = 12
PHASE_EXPORTS = (2040, 2042)
MAX_CASES_PER_ORDINAL = 24
OPAQUE_ARG_KINDS = ("ptr", "fnptr")
INT_VALUES = (0, 1, -1, 2, 0x7FFFFFFF, 0xFFFFFFFF)
BOOL_VALUES = (0, 1)
FLOAT_VALUES = (0.0, 1.0, -1.0, 0.5)
STRINGS = ("", "a", "abc", "x" * 255)
BUF_PATTERNS = ("zero", "a5", "ascending")


@dataclass(frozen=True)
class Batch:
    name: str
    preludes: tuple[int, ...] = ()
    ordinals: tuple[int, ...] = ()


@dataclass
class _Arg:
    arg: dict
    buf: dict | None = None


@dataclass
class _Plan:
    batches: list[Batch] = field(default_factory=list)

    def batch_of(self, ordinal: int) -> Batch | None:
        return next((b for b in self.batches if ordinal in b.preludes or ordinal in b.ordinals), None)


WAVE_PLANS = {
    "W1": (
        Batch("plugin/synthetic", ordinals=(1, 2, 3, 7, 13)),
        Batch("boot/synthetic", ordinals=(126, 127, 1344, 2073, 2074)),
        Batch("render/synthetic", ordinals=(220, 221, 222)),
    ),
    "W2": (
        Batch("strings/synthetic", preludes=(1200,), ordinals=(1201, 1202, 1203, 1204, 1205)),
        Batch("tables/synthetic", preludes=(168, 1025), ordinals=(1038, 1040, 1162, 1163, 1075)),
    ),
}


def ret_spec(entry: dict) -> dict:
    """The case "ret" for one sigtable entry."""
    ret = entry["ret"]
    kind = ret["kind"]
    if kind == "void":
        return {"kind": "void"}
    if kind == "int":
        return {"kind": "int", "size": ret["size"]}
    if kind == "float":
        return {"kind": "f32" if ret.get("type") == "float" else "f64"}
    if kind in ("cstr", "wstr"):
        return {"kind": kind, "size": ret["max"]}
    if kind in ("fixed", "sret", "byref"):
        return {"kind": "fixed", "size": ret.get("dump", ret.get("size", 0))}
    if kind in ("ptr", "fnptr"):
        return {"kind": "ptr"}
    raise ValueError(f"unknown sigtable ret kind {kind!r}")


def arg_count(entry: dict) -> int:
    return len(entry["args"]) + (1 if entry.get("sret") else 0)


def fully_typed(entry: dict) -> bool:
    """No opaque pointer argument and no opaque pointer return (SPEC §1.3)."""
    if any(a["kind"] in OPAQUE_ARG_KINDS for a in entry["args"]):
        return False
    return entry["ret"]["kind"] not in OPAQUE_ARG_KINDS


def _mask(value: int, size: int) -> int:
    return value & ((1 << (8 * size)) - 1)


def _pattern(name: str, size: int) -> str:
    if name == "zero":
        return ""
    if name == "a5":
        return "a5" * size
    return bytes(i & 0xFF for i in range(size)).hex()


def _float_hex(value: float, f32: bool) -> str:
    raw = struct.pack("<f", value) if f32 else struct.pack("<d", value)
    return hex(int.from_bytes(raw, "little"))


def _encode(text: str, elem: int) -> str:
    return text.encode("utf-16-le" if elem == 2 else "latin-1").hex()


def arg_values(a: dict) -> list[_Arg]:
    """Invented values for one sigtable argument, the baseline first."""
    kind = a["kind"]
    if kind == "int":
        size = a["size"]
        values = BOOL_VALUES if a.get("type") == "bool" else INT_VALUES
        seen: dict[int, None] = {}
        for v in values:
            seen.setdefault(_mask(v, size), None)
        return [_Arg({"k": "int", "v": hex(v)}) for v in seen]
    if kind == "float":
        f32 = a.get("type") == "float"
        return [_Arg({"k": "f32" if f32 else "f64", "v": _float_hex(v, f32)}) for v in FLOAT_VALUES]
    if kind in ("cstr", "wstr"):
        elem = a["elem"]
        texts = [s[: a["max"] // elem - 1] for s in STRINGS]
        if a.get("const"):
            return [_Arg({"k": kind, "s": s}) for s in dict.fromkeys(texts)]
        return [_Arg({"k": "buf"}, {"size": a["max"], "hex": _encode(s, elem)}) for s in dict.fromkeys(texts)]
    if kind in ("fixed", "byref"):
        size = a.get("dump", a.get("size", 0))
        return [_Arg({"k": "buf"}, {"size": size, "hex": _pattern(p, size)}) for p in BUF_PATTERNS]
    if kind in OPAQUE_ARG_KINDS:
        return [_Arg({"k": "null"})]
    raise ValueError(f"unknown sigtable arg kind {kind!r}")


def _materialise(choice: list[_Arg]) -> tuple[list[dict], dict]:
    args: list[dict] = []
    bufs: dict[str, dict] = {}
    for item in choice:
        if item.buf is None:
            args.append(dict(item.arg))
            continue
        name = f"b{len(bufs)}"
        bufs[name] = dict(item.buf)
        args.append({"k": "buf", "buf": name})
    return args, bufs


def ordinal_arg_sets(entry: dict, limit: int = MAX_CASES_PER_ORDINAL) -> list[tuple[list[dict], dict]]:
    """Baseline, then one argument varied at a time through its values, at most `limit` sets."""
    columns = [arg_values(a) for a in entry["args"]]
    if entry.get("sret"):
        size = ret_spec(entry)["size"]
        columns.insert(0, [_Arg({"k": "buf"}, {"size": size, "hex": ""})])
    baseline = [col[0] for col in columns]
    sets = [_materialise(baseline)]
    for i, col in enumerate(columns):
        for value in col[1:]:
            if len(sets) >= limit:
                return sets
            choice = list(baseline)
            choice[i] = value
            sets.append(_materialise(choice))
    return sets


def _area(coverage: dict[int, dict], ordinal: int) -> str:
    return coverage.get(ordinal, {}).get("area") or "unknown"


def _plan(sig: dict, coverage: dict[int, dict], wave: str) -> _Plan:
    if wave in WAVE_PLANS:
        return _Plan(list(WAVE_PLANS[wave]))
    if wave != "W4":
        raise ValueError(f"cases_synth: wave {wave!r} is not synthetic (W1, W2, W4)")
    planned = {o for b in WAVE_PLANS.values() for batch in b for o in batch.preludes + batch.ordinals}
    by_area: dict[str, list[int]] = {}
    for key, entry in sig["ordinals"].items():
        ordinal = int(key)
        if ordinal not in planned and ordinal not in PHASE_EXPORTS and fully_typed(entry):
            by_area.setdefault(_area(coverage, ordinal), []).append(ordinal)
    return _Plan([Batch(f"{area}/synthetic", ordinals=tuple(sorted(by_area[area]))) for area in sorted(by_area)])


def _entry(sig: dict, ordinal: int) -> dict:
    entry = sig["ordinals"].get(str(ordinal))
    if entry is None:
        raise ValueError(f"cases_synth: ordinal {ordinal} is planned but absent from the sigtable")
    return entry


def callable_reason(entry: dict) -> str | None:
    """Why an ordinal can never be called through the worker, or None."""
    if entry.get("variadic"):
        return "variadic"
    if arg_count(entry) > MAX_ARGS:
        return "too_many_args"
    return None


def load_overlays(overlay_dir: Path | None) -> list[tuple[str, dict]]:
    """Every case record in overlay-<area>.jsonl files, with its file:line origin."""
    if overlay_dir is None:
        return []
    records: list[tuple[str, dict]] = []
    for path in sorted(overlay_dir.glob("overlay-*.jsonl")):
        for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if not line.strip():
                continue
            where = f"{path.name}:{n}"
            try:
                rec = json.loads(line)
            except json.JSONDecodeError as exc:
                raise ValueError(f"overlay {where}: {exc}") from exc
            if not isinstance(rec, dict) or rec.get("k") != "case" or not isinstance(rec.get("ord"), int):
                raise ValueError(f"overlay {where}: expected a case record with an integer ord")
            records.append((where, rec))
    return records


def generate(sig: dict, coverage: dict[int, dict], deny: set[int], wave: str, overlay_dir: Path | None) -> list[dict]:
    """Cases for one wave.

    sig: the sigtable ({"ordinals": {"<ord>": {"args": [...], "ret": ..., "sret": ..., "variadic": ...}}}).
    coverage: ordinal -> coverage row (run_parity.load_coverage), used for area and name.
    deny: ordinals never to emit.
    wave: "W1", "W2" or "W4" (W3 is traces).
    overlay_dir: optional dir of overlay-<area>.jsonl files whose case records are appended per area; None for none.
    Returns case records (parity_schema.validate_case) with source "synthetic", in batch order, preludes first per batch.
    A prelude ordinal with overlay prelude records uses those instead of its invented baseline.
    """
    plan = _plan(sig, coverage, wave)
    overlay: dict[str, list[tuple[str, dict]]] = {}
    for where, rec in load_overlays(overlay_dir):
        batch = plan.batch_of(rec["ord"])
        if batch is not None and rec["ord"] not in deny:
            overlay.setdefault(batch.name, []).append((where, rec))

    cases: list[dict] = []
    for batch in plan.batches:
        counters: dict[int, int] = {}
        extra = overlay.get(batch.name, [])

        def emit(ordinal: int, args: list[dict], bufs: dict, prelude: bool, where: str | None = None) -> None:
            n = counters.get(ordinal, 0)
            counters[ordinal] = n + 1
            case = {
                "k": "case", "case": f"{batch.name}/{ordinal}/{n:04d}", "ord": ordinal,
                "area": _area(coverage, ordinal), "batch": batch.name, "prelude": prelude, "source": "synthetic",
                "args": args, "bufs": bufs, "ret": ret_spec(_entry(sig, ordinal)),
            }
            errs = parity_schema.validate_case(case)
            if errs:
                raise ValueError(f"cases_synth: {where or case['case']}: " + "; ".join(errs[:3]))
            cases.append(case)

        for ordinal in batch.preludes:
            entry = _entry(sig, ordinal)
            if ordinal in deny or callable_reason(entry):
                continue
            given = [(w, r) for w, r in extra if r["ord"] == ordinal and r.get("prelude")]
            if given:
                for where, rec in given:
                    emit(ordinal, rec.get("args", []), rec.get("bufs", {}), True, where)
            else:
                args, bufs = ordinal_arg_sets(entry, 1)[0]
                emit(ordinal, args, bufs, True)
        for ordinal in batch.ordinals:
            entry = _entry(sig, ordinal)
            if ordinal in deny or callable_reason(entry):
                continue
            for args, bufs in ordinal_arg_sets(entry):
                emit(ordinal, args, bufs, False)
        for where, rec in extra:
            if not rec.get("prelude") and callable_reason(_entry(sig, rec["ord"])) is None:
                emit(rec["ord"], rec.get("args", []), rec.get("bufs", {}), False, where)
    return cases
