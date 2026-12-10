"""Per-case comparison of worker results against the reference core (lane F, SPEC §5.4).

Verdicts use parity_schema.CALL_STATUSES, which extend the oracle gap report's match/differ/crash/unimplemented/unreplayable.
Pointers are compared by address space, never by raw value: image by RVA, arena by offset, core by export ordinal.
Heap, exec-region and core-internal pointers are opaque, and a match through them carries a "match-opaque" detail.
"""

from __future__ import annotations

from typing import Any

import parity_schema as ps

ARENA_BASE = 0x60000000000
ARENA_SIZE = 64 << 20
USER_MIN = 0x10000
USER_MAX = 0x800000000000
DETAIL_ITEMS = 4

Key = tuple


def ret_spec(case: dict, sig: dict | None) -> tuple[str, int | None]:
    """(kind, size) of the return: int, bool, void, f32, f64, ptr, cstr, wstr or fixed."""
    if sig is None:
        ret = case["ret"]
        return ret["kind"], ret.get("size")
    if sig.get("sret"):
        return "ptr", 8
    ret = sig.get("ret") or {}
    kind, size, typ = ret.get("kind"), ret.get("size"), str(ret.get("type", ""))
    if kind == "void":
        return "void", None
    if kind == "float":
        return ("f64", 8) if "double" in typ else ("f32", 4)
    if kind == "int":
        return ("bool", 1) if typ.strip() in ("bool", "_Bool") else ("int", size)
    if kind in ("ptr", "fnptr"):
        return "ptr", 8
    if kind in ("cstr", "wstr", "fixed"):
        return kind, size
    return case["ret"]["kind"], case["ret"].get("size")


def _arg_kinds(case: dict, sig: dict | None) -> dict[int, str]:
    """Case argument index -> sigtable argument kind; an sret buffer is argument 0."""
    if sig is None:
        return {}
    kinds = {i + (1 if sig.get("sret") else 0): a.get("kind") for i, a in enumerate(sig.get("args") or [])}
    if sig.get("sret"):
        kinds[0] = "fixed"
    return kinds


def _int(v: str | None) -> int | None:
    return None if v is None else int(v, 16)


def _mask(v: int, size: int | None) -> int:
    return v if not size else v & ((1 << (8 * size)) - 1)


def _str_prefix(raw: bytes, unit: int) -> bytes:
    for i in range(0, len(raw) - unit + 1, unit):
        if raw[i:i + unit] == b"\0" * unit:
            return raw[:i + unit]
    return raw


class _Spaces:
    """Classifies a 64-bit value by address space from one label's memmap phase record (PROTOCOL.md memmap.json)."""

    def __init__(self, memmap: dict | None):
        self.image = None
        self.modules: list[tuple[int, int, str, str]] = []
        self.exports: dict[int, int] = {}
        self.regions: list[tuple[int, int]] = []
        if not memmap:
            return
        if memmap.get("image"):
            self.image = (int(memmap["image"]["base"], 16), int(memmap["image"]["size"], 16))
        core_base = None
        for m in memmap.get("modules", []):
            base, size = int(m["base"], 16), int(m["size"], 16)
            self.modules.append((base, size, m["role"], m["name"].lower()))
            if m["role"] == "core":
                core_base = base
        if core_base is not None:
            self.exports = {core_base + int(e["rva"], 16): e["ord"] for e in memmap.get("core_exports", [])}
        self.regions = [(int(r["base"], 16), int(r["size"], 16)) for r in memmap.get("exec_regions", [])]

    def key(self, v: int) -> Key:
        if v == 0:
            return ("null",)
        if ARENA_BASE <= v < ARENA_BASE + ARENA_SIZE:
            return ("arena", v - ARENA_BASE)
        if self.image and self.image[0] <= v < self.image[0] + self.image[1]:
            return ("image", v - self.image[0])
        if v in self.exports:
            return ("core", self.exports[v])
        for base, size, role, name in self.modules:
            if base <= v < base + size:
                if role == "core":
                    return ("opaque", "core")
                return (role, name, v - base)
        if any(b <= v < b + s for b, s in self.regions):
            return ("opaque", "alloc")
        if USER_MIN <= v < USER_MAX:
            return ("opaque", "heap")
        return ("raw", v)


def _ret_ptr_key(res: dict) -> Key:
    rp = res.get("ret_ptr")
    if rp is None:
        return ("raw", _int(res.get("rax")))
    space = rp["space"]
    if space == "null":
        return ("null",)
    if space == "heap":
        return ("opaque", "heap")
    if space == "core":
        return ("core", rp["ord"]) if rp.get("ord") is not None else ("opaque", "core")
    return (space, rp.get("rva"))


def _show(key: Key) -> str:
    if key[0] == "opaque":
        return key[1]
    return ":".join(str(hex(p) if isinstance(p, int) and key[0] != "core" else p) for p in key)


class _Diff:
    def __init__(self) -> None:
        self.diffs: list[str] = []
        self.opaque: set[str] = set()

    def note_key(self, what: str, a: Key, b: Key) -> None:
        if a != b:
            self.diffs.append(f"{what}: ref {_show(a)}, ours {_show(b)}")
        elif a[0] == "opaque":
            self.opaque.add(f"{what} {a[1]}")


def _compare_ret(kind: str, size: int | None, ref: dict, lbl: dict, d: _Diff) -> None:
    if kind == "void":
        return
    if kind in ("int", "bool"):
        a, b = _mask(_int(ref.get("rax")) or 0, size), _mask(_int(lbl.get("rax")) or 0, size)
        if kind == "bool":
            a, b = int((a & 0xff) != 0), int((b & 0xff) != 0)
        if a != b:
            d.diffs.append(f"ret: ref {a:#x}, ours {b:#x}")
        return
    if kind in ("f32", "f64"):
        n = 4 if kind == "f32" else 8
        a, b = _mask(_int(ref.get("xmm0")) or 0, n), _mask(_int(lbl.get("xmm0")) or 0, n)
        if a != b:
            d.diffs.append(f"ret: ref {a:#x}, ours {b:#x}")
        return
    if kind in ("cstr", "wstr", "fixed"):
        ra, rb = ref.get("ret_deref"), lbl.get("ret_deref")
        if ra is not None and rb is not None:
            a, b = bytes.fromhex(ra), bytes.fromhex(rb)
            if kind == "fixed":
                if size:
                    a, b = a[:size], b[:size]
            else:
                unit = 1 if kind == "cstr" else 2
                a, b = _str_prefix(a, unit), _str_prefix(b, unit)
            if a != b:
                d.diffs.append(f"ret {kind}: ref {a.hex()}, ours {b.hex()}")
            return
        d.note_key("ret", _ret_ptr_key(ref), _ret_ptr_key(lbl))
        if (ra is None) != (rb is None):
            d.diffs.append(f"ret {kind}: dereferenced on one side only")
        return
    d.note_key("ret", _ret_ptr_key(ref), _ret_ptr_key(lbl))


def _compare_bufs(case: dict, sig: dict | None, ref: dict, lbl: dict, d: _Diff) -> None:
    kinds = _arg_kinds(case, sig)
    buf_kind = {a["buf"]: kinds.get(i) for i, a in enumerate(case["args"]) if a.get("k") == "buf"}
    ref_bufs, lbl_bufs = ref.get("bufs") or {}, lbl.get("bufs") or {}
    for name in case["bufs"]:
        if (name in ref_bufs) != (name in lbl_bufs):
            d.diffs.append(f"buf {name}: returned on one side only")
            continue
        if name not in ref_bufs:
            continue
        a, b = bytes.fromhex(ref_bufs[name]), bytes.fromhex(lbl_bufs[name])
        if buf_kind.get(name) in ("cstr", "wstr"):
            unit = 1 if buf_kind[name] == "cstr" else 2
            a, b = _str_prefix(a, unit), _str_prefix(b, unit)
        if a == b:
            continue
        at = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
        d.diffs.append(f"buf {name}[{at:#x}]: ref {a[at:at + 8].hex()}, ours {b[at:at + 8].hex()}")


def _write_maps(res: dict, volatile: frozenset[int] | set[int]) -> tuple[dict[int, int], dict[int, int]]:
    """Post and pre bytes by RVA; ctx bytes outside every run are unchanged, so they count as both."""
    writes = res.get("image_writes") or []
    new: dict[int, int] = {}
    for w in writes:
        if "ctx" in w:
            start = int(w["ctx_rva"], 16)
            new.update((start + i, b) for i, b in enumerate(bytes.fromhex(w["ctx"])))
    old = dict(new)
    for w in writes:
        base = int(w["rva"], 16)
        for i, (o, n) in enumerate(zip(bytes.fromhex(w["old"]), bytes.fromhex(w["new"]))):
            old[base + i], new[base + i] = o, n
    for m in (new, old):
        for rva in [r for r in m if r - r % ps.PAGE_SIZE in volatile]:
            del m[rva]
    return new, old


def _compare_image(ref: dict, lbl: dict, sp_ref: _Spaces, sp_lbl: _Spaces, volatile, d: _Diff) -> None:
    tot_a, tot_b = ref.get("image_writes_total", 0), lbl.get("image_writes_total", 0)
    trunc = tot_a > len(ref.get("image_writes") or []) or tot_b > len(lbl.get("image_writes") or [])
    if trunc and tot_a != tot_b:
        d.diffs.append(f"image: {tot_a} write runs on ref, {tot_b} on ours")
        return
    new_a, old_a = _write_maps(ref, volatile)
    new_b, old_b = _write_maps(lbl, volatile)
    old = {**old_b, **old_a}
    bad = sorted(r for r in set(new_a) | set(new_b) if new_a.get(r, old[r]) != new_b.get(r, old[r]))
    differing: list[int] = []
    for q in sorted({r - r % 8 for r in bad}):
        span = range(q, q + 8)
        if all(r in old for r in span):
            ka = sp_ref.key(int.from_bytes(bytes(new_a.get(r, old[r]) for r in span), "little"))
            kb = sp_lbl.key(int.from_bytes(bytes(new_b.get(r, old[r]) for r in span), "little"))
            if ka == kb and ka[0] != "raw":
                if ka[0] == "opaque":
                    d.opaque.add(f"image {ka[1]}")
                continue
        differing.append(q)
    if differing:
        shown = ", ".join(f"{q:#x}" for q in differing[:DETAIL_ITEMS])
        more = f" (+{len(differing) - DETAIL_ITEMS})" if len(differing) > DETAIL_ITEMS else ""
        d.diffs.append(f"image writes differ at {shown}{more}")
    elif trunc:
        d.opaque.add(f"image writes truncated at {ps.MAX_RESULT_WRITES} runs on both")


def _exc(res: dict) -> str:
    exc = res.get("exc") or {}
    where = f" in {exc['space']}" if exc.get("space") else ""
    rva = f"+{exc['rva']}" if exc.get("rva") else ""
    died = " (worker died)" if res.get("died") else ""
    return f"{exc.get('code', '?')}{where}{rva}{died}"


def _verdict(case: dict, ref_res: dict | None, res: dict | None, sig: dict | None,
             sp_ref: _Spaces, sp_lbl: _Spaces, volatile) -> tuple[str, str | None]:
    if res is None:
        return "n/a", None
    if ref_res is None:
        return "n/a", "the reference did not run this case"
    rs, ls = ref_res["status"], res["status"]
    if "denied" in (rs, ls):
        return "denied", f"denied by {'the reference' if rs == 'denied' else 'this core'}"
    if ls == "missing_export":
        return ("n/a", "neither core exports it") if rs == "missing_export" else ("unimplemented", None)
    if rs == "missing_export":
        return "n/a", "the reference lacks the export"
    if ls == "timeout":
        return ("match", "both timed out") if rs == "timeout" else ("timeout", None)
    if ls == "exception":
        if rs == "exception" and (ref_res.get("exc") or {}).get("code") == (res.get("exc") or {}).get("code"):
            return "match", f"both raised {_exc(res)}"
        ref_side = f"ref raised {_exc(ref_res)}" if rs == "exception" else f"ref {rs}"
        return "crash", f"{ref_side}, ours raised {_exc(res)}"
    if rs == "timeout":
        return "differ", "ref timed out, ours returned"
    if rs == "exception":
        return "differ", f"ref raised {_exc(ref_res)}, ours returned"
    d = _Diff()
    kind, size = ret_spec(case, sig)
    _compare_ret(kind, size, ref_res, res, d)
    _compare_bufs(case, sig, ref_res, res, d)
    _compare_image(ref_res, res, sp_ref, sp_lbl, volatile, d)
    if d.diffs:
        return "differ", "; ".join(d.diffs)
    return "match", ("match-opaque: " + ", ".join(sorted(d.opaque))) if d.opaque else None


def _fidelity(case: dict, ref_res: dict | None, sig: dict | None) -> str | None:
    rec = case.get("recorded")
    if not rec or ref_res is None or ref_res["status"] in ("denied", "missing_export"):
        return None
    if ref_res["status"] != "ok":
        return "recorded_differ"
    kind, size = ret_spec(case, sig)
    if "rax" in rec and kind in ("int", "bool"):
        a, b = _mask(int(rec["rax"], 16), size), _mask(_int(ref_res.get("rax")) or 0, size)
        if kind == "bool":
            a, b = int((a & 0xff) != 0), int((b & 0xff) != 0)
        if a != b:
            return "recorded_differ"
    bufs = ref_res.get("bufs") or {}
    for idx, out in (rec.get("out") or {}).items():
        i = int(idx)
        arg = case["args"][i] if i < len(case["args"]) else None
        if not arg or arg.get("k") != "buf" or arg["buf"] not in bufs:
            continue
        got = bytes.fromhex(bufs[arg["buf"]])[:out["n"]]
        if got != bytes.fromhex(out["hex"])[:out["n"]]:
            return "recorded_differ"
    return "recorded_match"


def compare(case: dict, results: dict[str, dict | None], sig: dict | None, ref: str, *,
            volatile: frozenset[int] | set[int] = frozenset(), memmaps: dict[str, dict] | None = None) -> dict:
    """Compare one case's results.

    case: the case record sent to the workers (parity_schema.validate_case).
    results: label -> result record (parity_schema.validate_result), a synthesized record for a crashed worker
        (status exception or timeout, "died": true), or None; a label that is None or missing ran nothing (n/a).
    sig: the case ordinal's sigtable entry, or None; the return is normalised from case["ret"] when sig is None.
    ref: the reference label.
    volatile: image page RVAs excluded from the image-write comparison (every label's volatile set, merged).
    memmaps: label -> memmap.json phase record used to resolve pointer qwords in image writes by space.
    Returns one calls.jsonl record (parity_schema.validate_call), with fidelity set when case has "recorded".
    """
    memmaps = memmaps or {}
    ref_res = results.get(ref)
    sp_ref = _Spaces(memmaps.get(ref))
    verdicts: dict[str, dict[str, Any]] = {}
    for label, res in results.items():
        if label == ref:
            continue
        status, detail = _verdict(case, ref_res, res, sig, sp_ref, _Spaces(memmaps.get(label)), volatile)
        verdicts[label] = {"status": status, "detail": detail}
    return {
        "k": "call", "case": case["case"], "ord": case["ord"], "area": case["area"], "batch": case["batch"],
        "source": case["source"], "ref": ref,
        "results": {label: (res["status"] if res else None) for label, res in results.items()},
        "verdicts": verdicts,
        "fidelity": _fidelity(case, ref_res, sig),
        "reason": None,
    }
