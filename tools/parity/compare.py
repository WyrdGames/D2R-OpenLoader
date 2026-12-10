"""Per-case comparison of worker results against the reference core (lane F, SPEC §5.4).

Verdicts use parity_schema.CALL_STATUSES, which extend the oracle gap report's match/differ/crash/unimplemented/unreplayable.
Pointers are compared by the worker's own space labels (ret_ptr, image write slots), never by classifying raw values here:
image and arena by offset, core exports by ordinal, null as null. Heap, alloc and core-internal pointers are opaque; every
other space and every non-pointer byte compares by value. A verdict whose equality rests only on opaque pointers is
"opaque"; a match that also rests on concrete evidence carries a "match-opaque" detail.
"""

from __future__ import annotations

from typing import Any

import parity_schema as ps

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


LABELED = ("null", "image", "arena", "core")
OPAQUE = ("heap", "alloc")


def _space_key(space: str, offset: str | None, ordinal: int | None) -> Key | None:
    """A worker space label as a comparison key; None when the space compares by value."""
    if space == "null":
        return ("null",)
    if space in ("image", "arena"):
        return (space, _int(offset))
    if space == "core":
        return ("core", ordinal) if ordinal is not None else ("opaque", "core")
    if space in OPAQUE:
        return ("opaque", space)
    return None


def _ret_ptr_key(res: dict) -> Key:
    rp = res.get("ret_ptr")
    key = _space_key(rp["space"], rp.get("rva"), rp.get("ord")) if rp else None
    return key if key is not None else ("raw", _int(res.get("rax")))


def _show(key: Key) -> str:
    if key[0] == "opaque":
        return key[1]
    return ":".join(str(hex(p) if isinstance(p, int) and key[0] != "core" else p) for p in key)


class _Diff:
    def __init__(self) -> None:
        self.diffs: list[str] = []
        self.opaque: set[str] = set()
        self.notes: list[str] = []
        self.concrete = False

    def note_key(self, what: str, a: Key, b: Key) -> None:
        if a != b:
            self.diffs.append(f"{what}: ref {_show(a)}, ours {_show(b)}")
        elif a[0] == "opaque":
            self.opaque.add(f"{what} {a[1]}")
        else:
            self.concrete = True


def _compare_ret(kind: str, size: int | None, ref: dict, lbl: dict, d: _Diff) -> None:
    if kind == "void":
        return
    if kind in ("int", "bool", "f32", "f64"):
        if kind in ("f32", "f64"):
            n = 4 if kind == "f32" else 8
            a, b = _mask(_int(ref.get("xmm0")) or 0, n), _mask(_int(lbl.get("xmm0")) or 0, n)
        else:
            a, b = _mask(_int(ref.get("rax")) or 0, size), _mask(_int(lbl.get("rax")) or 0, size)
            if kind == "bool":
                a, b = int((a & 0xff) != 0), int((b & 0xff) != 0)
        if a != b:
            d.diffs.append(f"ret: ref {a:#x}, ours {b:#x}")
        d.concrete = True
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
            d.concrete = True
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
        d.concrete = True
        a, b = bytes.fromhex(ref_bufs[name]), bytes.fromhex(lbl_bufs[name])
        if buf_kind.get(name) in ("cstr", "wstr"):
            unit = 1 if buf_kind[name] == "cstr" else 2
            a, b = _str_prefix(a, unit), _str_prefix(b, unit)
        if a == b:
            continue
        at = next((i for i in range(min(len(a), len(b))) if a[i] != b[i]), min(len(a), len(b)))
        d.diffs.append(f"buf {name}[{at:#x}]: ref {a[at:at + 8].hex()}, ours {b[at:at + 8].hex()}")


def _volatile(rva: int, volatile) -> bool:
    return rva - rva % ps.PAGE_SIZE in volatile


class _Writes:
    """One result's image writes outside volatile pages: post and pre bytes by RVA, run RVAs, slot labels, bulk runs."""

    def __init__(self, res: dict, volatile: frozenset[int] | set[int]):
        writes = res.get("image_writes") or []
        runs = [w for w in writes if "fnv_new" not in w]
        self.new: dict[int, int] = {}
        for w in runs:
            if "ctx" in w:
                start = int(w["ctx_rva"], 16)
                self.new.update((start + i, b) for i, b in enumerate(bytes.fromhex(w["ctx"])))
        self.old = dict(self.new)
        self.run: set[int] = set()
        for w in runs:
            base = int(w["rva"], 16)
            for i, (o, n) in enumerate(zip(bytes.fromhex(w["old"]), bytes.fromhex(w["new"]))):
                self.old[base + i], self.new[base + i] = o, n
                self.run.add(base + i)
        for m in (self.new, self.old):
            for rva in [r for r in m if _volatile(r, volatile)]:
                del m[rva]
        self.run = {r for r in self.run if not _volatile(r, volatile)}
        self.slots: dict[int, Key | None] = {}
        for w in runs:
            for s in w.get("slots") or []:
                off = int(s["off"], 16)
                if not _volatile(off, volatile):
                    self.slots[off] = _space_key(s["space"], s.get("offset"), s.get("ord"))
        self.bulk: dict[int, tuple[int, str]] = {}
        for w in writes:
            if "fnv_new" in w:
                rva, n = int(w["rva"], 16), w["len"]
                pages = range(rva - rva % ps.PAGE_SIZE, rva + max(n, 1), ps.PAGE_SIZE)
                if not all(p in volatile for p in pages):
                    self.bulk[rva] = (n, w["fnv_new"])


def _compare_bulk(a: _Writes, b: _Writes, d: _Diff) -> None:
    for rva in sorted(set(a.bulk) | set(b.bulk)):
        ra, rb = a.bulk.get(rva), b.bulk.get(rva)
        if ra is None or rb is None:
            d.diffs.append(f"image bulk write at {rva:#x} on {'ours' if ra is None else 'ref'} only")
        elif ra != rb:
            d.diffs.append(f"image bulk write at {rva:#x}: ref len {ra[0]} fnv {ra[1]}, ours len {rb[0]} fnv {rb[1]}")
        else:
            d.concrete = True


def _compare_image(ref: dict, lbl: dict, volatile, d: _Diff) -> None:
    tot_a, tot_b = ref.get("image_writes_total", 0), lbl.get("image_writes_total", 0)
    trunc = tot_a > len(ref.get("image_writes") or []) or tot_b > len(lbl.get("image_writes") or [])
    if trunc and tot_a != tot_b:
        d.diffs.append(f"image: {tot_a} write runs on ref, {tot_b} on ours")
        return
    a, b = _Writes(ref, volatile), _Writes(lbl, volatile)
    _compare_bulk(a, b, d)
    old = {**b.old, **a.old}
    written = {r - r % 8 for r in a.run | b.run}
    bad = {r - r % 8 for r in set(a.new) | set(b.new) if a.new.get(r, old[r]) != b.new.get(r, old[r])}
    differing: list[int] = []
    for q in sorted(bad):
        ka, kb = a.slots.get(q), b.slots.get(q)
        if ka is not None and ka == kb:
            if ka[0] == "opaque":
                d.opaque.add(f"image {ka[1]}")
                written.discard(q)
            continue
        differing.append(q)
    if written - set(differing):
        d.concrete = True
    if differing:
        shown = ", ".join(f"{q:#x}" for q in differing[:DETAIL_ITEMS])
        more = f" (+{len(differing) - DETAIL_ITEMS})" if len(differing) > DETAIL_ITEMS else ""
        d.diffs.append(f"image writes differ at {shown}{more}")
    elif trunc:
        d.notes.append(f"image writes truncated at {ps.MAX_RESULT_WRITES} runs on both")


def _exc(res: dict) -> str:
    exc = res.get("exc") or {}
    where = f" in {exc['space']}" if exc.get("space") else ""
    rva = f"+{exc['rva']}" if exc.get("rva") else ""
    died = " (worker died)" if res.get("died") else ""
    return f"{exc.get('code', '?')}{where}{rva}{died}"


def _verdict(case: dict, ref_res: dict | None, res: dict | None, sig: dict | None,
             volatile) -> tuple[str, str | None]:
    if res is None:
        return "n/a", None
    if ref_res is None:
        return "n/a", "the reference did not run this case"
    rs, ls = ref_res["status"], res["status"]
    if "bad_case" in (rs, ls):
        bad = ref_res if rs == "bad_case" else res
        who = "the reference" if rs == "bad_case" else "this core"
        return "bad_case", f"{who} rejected the case: {bad.get('reason') or '?'}"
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
    _compare_image(ref_res, res, volatile, d)
    if d.diffs:
        return "differ", "; ".join(d.diffs)
    notes = d.notes + ([", ".join(sorted(d.opaque))] if d.opaque else [])
    if d.opaque and not d.concrete:
        return "opaque", "opaque: " + "; ".join(notes)
    if d.opaque:
        return "match", "match-opaque: " + "; ".join(notes)
    return "match", "; ".join(notes) or None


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
            volatile: frozenset[int] | set[int] = frozenset()) -> dict:
    """Compare one case's results.

    case: the case record sent to the workers (parity_schema.validate_case).
    results: label -> result record (parity_schema.validate_result), a synthesized record for a crashed worker
        (status exception or timeout, "died": true), or None; a label that is None or missing ran nothing (n/a).
    sig: the case ordinal's sigtable entry, or None; the return is normalised from case["ret"] when sig is None.
    ref: the reference label.
    volatile: image page RVAs excluded from the image-write comparison (every label's volatile set, merged).
    Returns one calls.jsonl record (parity_schema.validate_call), with fidelity set when case has "recorded".
    """
    ref_res = results.get(ref)
    verdicts: dict[str, dict[str, Any]] = {}
    for label, res in results.items():
        if label == ref:
            continue
        status, detail = _verdict(case, ref_res, res, sig, volatile)
        verdicts[label] = {"status": status, "detail": detail}
    return {
        "k": "call", "case": case["case"], "ord": case["ord"], "area": case["area"], "batch": case["batch"],
        "source": case["source"], "ref": ref,
        "results": {label: (res["status"] if res else None) for label, res in results.items()},
        "verdicts": verdicts,
        "fidelity": _fidelity(case, ref_res, sig),
        "reason": None,
    }
