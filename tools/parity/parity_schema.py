"""Record constants and validators for the loader-parity worker, tier 2 and tier 3 files (PROTOCOL.md).

Every validate_<record>(obj) returns a list of error strings; an empty list means the record is valid.
Stdlib only. Field lists here and in PROTOCOL.md must change together.
"""

from __future__ import annotations

import re
from typing import Any, Callable

SCHEMA_VERSION = 1

PHASES = ("load", "map", "host", "prepare", "initialize", "settle")
DIFF_PHASES = ("host", "prepare", "initialize")
PHASE_STATUSES = ("ok", "returned_zero", "exception", "timeout", "skipped")
MODES = ("image", "core-only")

WORKER_EXIT = {
    "ok": 0, "usage": 60, "image_base": 61, "arena": 62, "image_sha": 63,
    "driver_load": 64, "phase_failed": 65, "timeout": 66,
}

MODULE_ROLES = ("core", "image", "tlshost", "worker", "host", "system")
ADDR_SPACES = ("null", "image", "arena", "core", "alloc", "host", "tlshost", "worker", "system", "heap", "other")
EXC_SPACES = ("core", "image", "other")
RET_PTR_SPACES = ("image", "arena", "core", "alloc", "heap", "null", "other")

ARG_KINDS = ("int", "f64", "f32", "cstr", "wstr", "buf", "img", "null")
RET_KINDS = ("int", "ptr", "cstr", "wstr", "fixed", "void", "f32", "f64")
RESULT_STATUSES = ("ok", "exception", "timeout", "missing_export", "denied", "bad_case")
CALL_STATUSES = ("match", "differ", "crash", "timeout", "unimplemented", "unreplayable", "denied", "n/a", "opaque",
                 "bad_case")
FIDELITY = ("recorded_match", "recorded_differ")

CODE_KINDS = ("inline_hook", "inline_hook_mid", "ret_patch", "nop_patch", "code_patch")
SLOT_KINDS = ("iat", "vtable", "fnptr", "data_ptr", "data")
SITE_FAMILIES = ("code", "slot")
TARGET_SPACES = ("core", "image", "alloc", "host", "tlshost", "system", "heap", "null")
SITE_VERDICTS = ("match", "differ", "ref_only", "ours_only", "host_only", "inapplicable")
ROLLUP = ("match", "mismatch", "missing", "untested", "opaque")

MAX_RESULT_WRITES = 64
CTX_BYTES = 64
CTX_ALIGN = 8
BULK_THRESHOLD = 4096
PAGE_SIZE = 4096

_HEX = re.compile(r"^0x[0-9a-f]+$")
_BYTES = re.compile(r"^(?:[0-9a-f]{2})*$")
_PROT = re.compile(r"^(?:NA|R|RW|WC|X|RX|RWX|WCX)(?:\+G)?(?:\+NC)?$")

Errors = list[str]
Check = Callable[[Any, str, Errors], None]


def is_hex(v: Any) -> bool:
    return isinstance(v, str) and bool(_HEX.match(v))


def is_hex_bytes(v: Any) -> bool:
    return isinstance(v, str) and bool(_BYTES.match(v))


def _int(v: Any, p: str, e: Errors) -> None:
    if not isinstance(v, int) or isinstance(v, bool):
        e.append(f"{p}: expected int")


def _nonneg(v: Any, p: str, e: Errors) -> None:
    _int(v, p, e)
    if isinstance(v, int) and not isinstance(v, bool) and v < 0:
        e.append(f"{p}: expected >= 0")


def _num(v: Any, p: str, e: Errors) -> None:
    if not isinstance(v, (int, float)) or isinstance(v, bool):
        e.append(f"{p}: expected number")


def _bool(v: Any, p: str, e: Errors) -> None:
    if not isinstance(v, bool):
        e.append(f"{p}: expected bool")


def _str(v: Any, p: str, e: Errors) -> None:
    if not isinstance(v, str):
        e.append(f"{p}: expected string")


def _hex(v: Any, p: str, e: Errors) -> None:
    if not is_hex(v):
        e.append(f"{p}: expected lowercase 0x hex string")


def _bytes(v: Any, p: str, e: Errors) -> None:
    if not is_hex_bytes(v):
        e.append(f"{p}: expected lowercase hex byte string")


def _prot(v: Any, p: str, e: Errors) -> None:
    if not isinstance(v, str) or not _PROT.match(v):
        e.append(f"{p}: expected protection name like RX or RW+G")


def _enum(values: tuple[str, ...]) -> Check:
    def check(v: Any, p: str, e: Errors) -> None:
        if v not in values:
            e.append(f"{p}: expected one of {', '.join(values)}, got {v!r}")
    return check


def _nullable(check: Check) -> Check:
    def inner(v: Any, p: str, e: Errors) -> None:
        if v is not None:
            check(v, p, e)
    return inner


def _list_of(check: Check) -> Check:
    def inner(v: Any, p: str, e: Errors) -> None:
        if not isinstance(v, list):
            e.append(f"{p}: expected list")
            return
        for i, item in enumerate(v):
            check(item, f"{p}[{i}]", e)
    return inner


def _map_of(check: Check) -> Check:
    def inner(v: Any, p: str, e: Errors) -> None:
        if not isinstance(v, dict):
            e.append(f"{p}: expected object")
            return
        for k, item in v.items():
            check(item, f"{p}.{k}", e)
    return inner


def _obj(required: dict[str, Check], optional: dict[str, Check] | None = None) -> Check:
    def inner(v: Any, p: str, e: Errors) -> None:
        if not isinstance(v, dict):
            e.append(f"{p}: expected object")
            return
        for key, check in required.items():
            if key not in v:
                e.append(f"{p}.{key}: missing")
            else:
                check(v[key], f"{p}.{key}", e)
        for key, check in (optional or {}).items():
            if key in v:
                check(v[key], f"{p}.{key}", e)
    return inner


def _const(value: Any) -> Check:
    def check(v: Any, p: str, e: Errors) -> None:
        if v != value:
            e.append(f"{p}: expected {value!r}, got {v!r}")
    return check


def _run(check: Check, obj: Any, root: str) -> Errors:
    errs: Errors = []
    check(obj, root, errs)
    return errs


# writes-<phase>.jsonl

_SLOT = _obj({"off": _hex, "space": _enum(ADDR_SPACES), "offset": _nullable(_hex), "ord": _nullable(_nonneg)})

_WRITE = _obj({
    "k": _const("write"), "phase": _enum(PHASES), "rva": _hex, "len": _nonneg,
    "old": _bytes, "new": _bytes, "ctx_rva": _hex, "ctx": _bytes, "sec": _nullable(_str), "slots": _list_of(_SLOT),
}, {"partial": _const(True)})
_BULK = _obj({
    "k": _const("bulk"), "phase": _enum(PHASES), "rva": _hex, "len": _nonneg, "pages": _nonneg, "fnv_new": _hex,
    "slots": _list_of(_SLOT),
}, {"partial": _const(True)})
_PROTECT = _obj({
    "k": _const("protect"), "phase": _enum(PHASES), "rva": _hex, "size": _nonneg, "old": _prot, "new": _prot,
}, {"partial": _const(True)})


def validate_write(obj: Any) -> Errors:
    errs = _run(_WRITE, obj, "write")
    if not errs:
        n = obj["len"]
        if len(obj["old"]) != 2 * n or len(obj["new"]) != 2 * n:
            errs.append("write: old and new must each hold len bytes")
        if n > BULK_THRESHOLD:
            errs.append(f"write: runs over {BULK_THRESHOLD} bytes must be bulk records")
        _check_ctx(obj, "write", errs)
        _check_slots(obj, "write", errs)
    return errs


def _check_ctx(w: dict, p: str, errs: Errors) -> None:
    rva, start = int(w["rva"], 16), int(w["ctx_rva"], 16)
    if start % CTX_ALIGN or not rva - CTX_ALIGN < start <= rva:
        errs.append(f"{p}.ctx_rva: must be rva rounded down to {CTX_ALIGN}")
    if len(w["ctx"]) > 2 * CTX_BYTES:
        errs.append(f"{p}.ctx: at most {CTX_BYTES} bytes")


def validate_bulk(obj: Any) -> Errors:
    errs = _run(_BULK, obj, "bulk")
    if not errs and obj["len"] <= BULK_THRESHOLD:
        errs.append(f"bulk: len must exceed {BULK_THRESHOLD}")
    if not errs and obj["slots"]:
        errs.append("bulk: slots must be empty")
    return errs


def validate_protect(obj: Any) -> Errors:
    return _run(_PROTECT, obj, "protect")


def validate_write_record(obj: Any) -> Errors:
    """One line of writes-<phase>.jsonl, dispatched on "k"."""
    kind = obj.get("k") if isinstance(obj, dict) else None
    fn = {"write": validate_write, "bulk": validate_bulk, "protect": validate_protect}.get(kind)
    return fn(obj) if fn else [f"writes: unknown record kind {kind!r}"]


# memmap.json and worker.json

_MEMMAP_PHASE = _obj({
    "phase": _enum(PHASES),
    "image": _nullable(_obj({"base": _hex, "size": _hex})),
    "modules": _list_of(_obj({"name": _str, "role": _enum(MODULE_ROLES), "base": _hex, "size": _hex})),
    "exec_regions": _list_of(_obj({"base": _hex, "size": _hex, "protect": _prot, "alloc_base": _hex})),
    "core_exports": _list_of(_obj({"ord": _nonneg, "rva": _hex})),
})
_MEMMAP = _obj({"v": _const(SCHEMA_VERSION), "phases": _list_of(_MEMMAP_PHASE)})


def validate_memmap_phase(obj: Any) -> Errors:
    return _run(_MEMMAP_PHASE, obj, "memmap")


def validate_memmap(obj: Any) -> Errors:
    return _run(_MEMMAP, obj, "memmap")


_PHASE_RECORD = _obj(
    {"phase": _enum(PHASES), "status": _enum(PHASE_STATUSES), "ms": _num},
    {"ret": _nullable(_hex), "threads": _nonneg, "err": _nullable(_str),
     "exc": _nullable(_obj({"code": _hex, "space": _enum(EXC_SPACES), "rva": _nullable(_hex)}))},
)

_WORKER = _obj(
    {
        "v": _const(SCHEMA_VERSION), "label": _str, "mode": _enum(MODES), "driver": _str,
        "core": _obj({"path": _str, "base": _nullable(_hex)}),
        "image": _nullable(_obj({"path": _str, "sha256": _str, "base": _hex, "size": _hex})),
        "arena": _obj({"base": _hex, "size": _hex}),
        "settle_ms": _nonneg,
        "phases": _list_of(_PHASE_RECORD),
        "volatile_pages": _list_of(_hex),
        "exit": _nonneg,
    },
)


def validate_worker(obj: Any) -> Errors:
    """worker.json."""
    errs = _run(_WORKER, obj, "worker")
    if not errs:
        names = [p["phase"] for p in obj["phases"]]
        if names != list(PHASES[: len(names)]):
            errs.append(f"worker.phases: must follow {', '.join(PHASES)} in order, got {names}")
        if obj["mode"] == "image" and obj["image"] is None:
            errs.append("worker.image: required in image mode")
    return errs


# stdout: ready / fatal / result; stdin: case

_READY = _obj({"k": _const("ready"), "label": _str, "mode": _enum(MODES), "phases": _map_of(_enum(PHASE_STATUSES))})
_FATAL = _obj({"k": _const("fatal"), "exit": _nonneg, "why": _str})


def validate_ready(obj: Any) -> Errors:
    errs = _run(_READY, obj, "ready")
    if not errs:
        unknown = sorted(set(obj["phases"]) - set(PHASES))
        if unknown:
            errs.append(f"ready.phases: unknown phases {unknown}")
    return errs


def validate_fatal(obj: Any) -> Errors:
    return _run(_FATAL, obj, "fatal")


def _arg(v: Any, p: str, e: Errors) -> None:
    if not isinstance(v, dict) or v.get("k") not in ARG_KINDS:
        e.append(f"{p}.k: expected one of {', '.join(ARG_KINDS)}")
        return
    kind = v["k"]
    if kind in ("int", "f64", "f32"):
        _obj({"v": _hex})(v, p, e)
    elif kind in ("cstr", "wstr"):
        _obj({"s": _str})(v, p, e)
    elif kind == "buf":
        _obj({"buf": _str})(v, p, e)
    elif kind == "img":
        _obj({"rva": _hex})(v, p, e)


_CASE = _obj(
    {
        "k": _const("case"), "case": _str, "ord": _nonneg, "area": _str, "batch": _str, "prelude": _bool,
        "source": _str, "args": _list_of(_arg),
        "bufs": _map_of(_obj({"size": _nonneg, "hex": _bytes})),
        "ret": _obj({"kind": _enum(RET_KINDS)}, {"size": _nonneg}),
    },
    {"recorded": _obj({}, {"rax": _hex, "out": _map_of(_obj({"n": _nonneg, "hex": _bytes}))})},
)


def validate_case(obj: Any) -> Errors:
    errs = _run(_CASE, obj, "case")
    if errs:
        return errs
    src = obj["source"]
    if src != "synthetic" and not re.match(r"^trace:[^#]+#\d+$", src):
        errs.append(f"case.source: expected synthetic or trace:<stamp>#<seq>, got {src!r}")
    if len(obj["args"]) > 12:
        errs.append("case.args: at most 12 arguments")
    for i, a in enumerate(obj["args"]):
        if a.get("k") == "buf" and a.get("buf") not in obj["bufs"]:
            errs.append(f"case.args[{i}].buf: {a.get('buf')!r} not in bufs")
    for name, b in obj["bufs"].items():
        if len(b["hex"]) > 2 * b["size"]:
            errs.append(f"case.bufs.{name}: hex longer than size")
    return errs


_RESULT = _obj(
    {
        "k": _const("result"), "case": _str, "label": _str, "status": _enum(RESULT_STATUSES), "ms": _num,
    },
    {
        "exc": _nullable(_obj({"code": _hex, "space": _enum(EXC_SPACES), "rva": _nullable(_hex)})),
        "rax": _hex, "xmm0": _hex,
        "ret_ptr": _nullable(_obj({"space": _enum(RET_PTR_SPACES), "rva": _nullable(_hex), "ord": _nullable(_nonneg)})),
        "ret_deref": _nullable(_bytes),
        "bufs": _map_of(_bytes),
        "image_writes": _list_of(_obj({"rva": _hex, "slots": _list_of(_SLOT)},
                                      {"old": _bytes, "new": _bytes, "ctx_rva": _hex, "ctx": _bytes,
                                       "len": _nonneg, "fnv_new": _hex})),
        "image_writes_total": _nonneg,
        "reason": _str,
    },
)


def validate_result(obj: Any) -> Errors:
    errs = _run(_RESULT, obj, "result")
    if errs:
        return errs
    if obj["status"] == "exception" and not obj.get("exc"):
        errs.append("result.exc: required when status is exception")
    if obj["status"] == "ok" and "rax" not in obj:
        errs.append("result.rax: required when status is ok")
    if obj["status"] == "bad_case" and "reason" not in obj:
        errs.append("result.reason: required when status is bad_case")
    writes = obj.get("image_writes", [])
    if len(writes) > MAX_RESULT_WRITES:
        errs.append(f"result.image_writes: at most {MAX_RESULT_WRITES} runs")
    if writes and obj.get("image_writes_total", -1) < len(writes):
        errs.append("result.image_writes_total: must count every run")
    for i, w in enumerate(writes):
        p = f"result.image_writes[{i}]"
        if "fnv_new" in w:
            _check_result_bulk(w, p, errs)
        elif not w.get("new") or len(w.get("old", "")) != len(w["new"]):
            errs.append(f"{p}: old and new must be non-empty and the same length")
        elif "ctx" not in w or "ctx_rva" not in w:
            errs.append(f"{p}: ctx and ctx_rva are required")
        else:
            _check_ctx(w, p, errs)
            _check_slots(w, p, errs)
    return errs


def _check_result_bulk(w: dict, p: str, errs: Errors) -> None:
    if w.get("len", 0) <= BULK_THRESHOLD:
        errs.append(f"{p}.len: a bulk run needs len over {BULK_THRESHOLD}")
    if w.get("old") or w.get("new"):
        errs.append(f"{p}: bulk runs carry no old or new bytes")
    if "ctx" in w or "ctx_rva" in w or w["slots"]:
        errs.append(f"{p}: bulk runs carry no ctx and no slots")


def _check_slots(w: dict, p: str, errs: Errors) -> None:
    start = int(w["ctx_rva"], 16)
    want = [hex(start + CTX_ALIGN * i) for i in range(len(w["ctx"]) // (2 * CTX_ALIGN))]
    got = [s["off"] for s in w["slots"]]
    if got != want:
        errs.append(f"{p}.slots: off must step by {CTX_ALIGN} over every whole qword of ctx, got {got}")


def validate_worker_line(obj: Any) -> Errors:
    """One worker stdout line, dispatched on "k"."""
    kind = obj.get("k") if isinstance(obj, dict) else None
    fn = {"ready": validate_ready, "fatal": validate_fatal, "result": validate_result}.get(kind)
    return fn(obj) if fn else [f"worker stdout: unknown record kind {kind!r}"]


# calls.jsonl (lane F writes, lane H reads)

_CALL = _obj(
    {
        "k": _const("call"), "case": _str, "ord": _nonneg, "area": _str, "batch": _str, "source": _str, "ref": _str,
        "results": _map_of(_nullable(_enum(RESULT_STATUSES))),
        "verdicts": _map_of(_obj({"status": _enum(CALL_STATUSES)}, {"detail": _nullable(_str)})),
    },
    {"fidelity": _nullable(_enum(FIDELITY)), "reason": _nullable(_str)},
)


def validate_call(obj: Any) -> Errors:
    errs = _run(_CALL, obj, "call")
    if not errs and obj["ref"] in obj["verdicts"]:
        errs.append("call.verdicts: the reference label has no verdict against itself")
    return errs


# patchsites.json (lane E writes, lane H reads)

_TARGET = _obj(
    {"space": _enum(TARGET_SPACES)},
    {"ord": _nullable(_nonneg), "rva": _nullable(_hex), "region": _nullable(_hex), "offset": _nullable(_hex),
     "module": _nullable(_str), "bytes": _nullable(_bytes)},
)
_BY = _obj({"phase": _enum(PHASES), "kind": _enum(CODE_KINDS + SLOT_KINDS)}, {"target": _nullable(_TARGET)})
_SITE = _obj(
    {
        "site": _hex, "family": _enum(SITE_FAMILIES), "kind": _enum(CODE_KINDS + SLOT_KINDS),
        "section": _nullable(_str), "by": _map_of(_nullable(_BY)), "verdict": _enum(SITE_VERDICTS),
    },
    {"func": _nullable(_hex), "func_name": _nullable(_str)},
)
_PATCHSITES = _obj({
    "v": _const(SCHEMA_VERSION), "image": _obj({"sha256": _str}), "labels": _list_of(_str), "na": _map_of(_str),
    "volatile_pages": _map_of(_list_of(_hex)), "sites": _list_of(_SITE),
    "summary": _obj({"by_verdict": _map_of(_nonneg), "by_kind": _map_of(_nonneg), "by_section": _map_of(_nonneg)}),
}, {"inapplicable": _str})


def validate_site(obj: Any) -> Errors:
    errs = _run(_SITE, obj, "site")
    if not errs:
        fam = "code" if obj["kind"] in CODE_KINDS else "slot"
        if fam != obj["family"]:
            errs.append(f"site.family: kind {obj['kind']} belongs to {fam}")
    return errs


def validate_patchsites(obj: Any) -> Errors:
    errs = _run(_PATCHSITES, obj, "patchsites")
    if not errs:
        for i, s in enumerate(obj["sites"]):
            errs.extend(f"patchsites.sites[{i}]: {m}" for m in validate_site(s))
    return errs


# parity.json (lane H)

_COUNTS = _obj({"match": _nonneg, "mismatch": _nonneg, "missing": _nonneg, "untested": _nonneg, "tested": _nonneg},
               {"pct": _nullable(_num), "coverage_pct": _nullable(_num)})
_ORDINAL = _obj(
    {"ordinal": _nonneg, "name": _nullable(_str), "area": _nullable(_str), "status": _enum(ROLLUP)},
    {"group": _nullable(_str), "class": _nullable(_str), "surface": _nullable(_obj({})),
     "t2": _nullable(_obj({"sites": _list_of(_hex), "verdict": _str})),
     "t3": _nullable(_obj({"cases": _nonneg, "by_status": _map_of(_nonneg)}))},
)
_PARITY = _obj({
    "v": _const(SCHEMA_VERSION), "generated": _str, "inputs": _obj({}), "headline": _COUNTS,
    "areas": _map_of(_COUNTS), "ordinals": _list_of(_ORDINAL), "takeovers_ref_only": _list_of(_obj({})),
})


def validate_parity(obj: Any) -> Errors:
    return _run(_PARITY, obj, "parity")


def headline_line(headline: dict) -> str:
    """The PARITY line run_parity prints from parity.json["headline"]."""
    pct = headline.get("pct")
    shown = "n/a" if pct is None else f"{pct:.1f}%"
    return (f"PARITY headline={shown} (match {headline['match']} / mismatch {headline['mismatch']} / "
            f"missing {headline['missing']} of {headline['tested']} tested; {headline['untested']} untested)")
