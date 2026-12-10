"""Tier 2 patch-site classification (lane E).

Reads each worker's writes-<phase>.jsonl and memmap.json (PROTOCOL.md), places every run in an image section and
function (the image's .pdata), classifies it, resolves its target by address arithmetic only, and joins the labels
three ways. Output follows parity_schema.validate_patchsites. Nothing outside the image file and the worker records
is ever read: hook targets in core modules or exec regions are named by space, ordinal or offset only.
"""

from __future__ import annotations

import bisect
import json
import struct
from dataclasses import dataclass, field
from pathlib import Path

import parity_schema as ps
import pe_surface

DIR_EXCEPTION = 3
DIR_IAT = 12
SCN_EXECUTE = 0x20000000
VERDICT_ORDER = ("ref_only", "differ", "ours_only", "host_only", "match", "inapplicable")
MAX_HOOK = 14
OPAQUE_SPACES = ("heap", "alloc")


class PatchdiffError(ValueError):
    """A worker output directory or the image cannot be classified."""


def _h(v: int) -> str:
    return f"{v:#x}"


def _i(v: str) -> int:
    return int(v, 16)


@dataclass
class Image:
    sha256: str
    sections: list[pe_surface.Section]
    reader: pe_surface._Reader
    func_begins: list[int]
    func_ends: list[int]
    iat: tuple[int, int]
    iat_names: dict[int, str]

    def section(self, rva: int) -> pe_surface.Section | None:
        for s in self.sections:
            if s.rva <= rva < s.rva + max(s.virtual_size, s.raw_size):
                return s
        return None

    def is_exec(self, rva: int) -> bool:
        s = self.section(rva)
        return bool(s and s.characteristics & SCN_EXECUTE)

    def func(self, rva: int) -> int | None:
        i = bisect.bisect_right(self.func_begins, rva) - 1
        return self.func_begins[i] if i >= 0 and rva < self.func_ends[i] else None

    def in_iat(self, rva: int) -> bool:
        return self.iat[0] <= rva < self.iat[0] + self.iat[1]

    def file_byte(self, rva: int) -> int:
        try:
            return self.reader.data[self.reader.off(rva)]
        except pe_surface.PeError:
            return 0


def _iat_names(r: pe_surface._Reader) -> dict[int, str]:
    out: dict[int, str] = {}
    width, flag, fmt = (8, 1 << 63, "<Q") if r.pe32_plus else (4, 1 << 31, "<I")
    rva, _ = r.directory(pe_surface.DIR_IMPORT)
    while rva:
        oft, _, _, name_rva, ft = r.u("<IIIII", rva)
        if not (oft or name_rva or ft):
            break
        dll = r.cstr(name_rva)
        for i in range(pe_surface.MAX_ENTRIES):
            (v,) = r.u(fmt, (oft or ft) + width * i)
            if v == 0:
                break
            out[ft + width * i] = f"{dll}#{v & 0xFFFF}" if v & flag else f"{dll}!{r.cstr((v & 0x7FFFFFFF) + 2)}"
        rva += 20
    return out


def load_image(path: Path) -> Image:
    surf = pe_surface.read_surface(path)
    r = pe_surface._Reader(Path(path).read_bytes())
    begins: list[tuple[int, int]] = []
    rva, size = r.directory(DIR_EXCEPTION)
    for i in range(size // 12 if rva else 0):
        b, e, _ = r.u("<III", rva + 12 * i)
        if b < e:
            begins.append((b, e))
    begins.sort()
    return Image(surf.sha256, surf.sections, r, [b for b, _ in begins], [e for _, e in begins],
                 r.directory(DIR_IAT), _iat_names(r))


def load_names(path: Path | None) -> dict[int, str]:
    if path is None:
        return {}
    out: dict[int, str] = {}
    for n, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        rva, sep, name = line.partition("\t")
        if not sep:
            raise PatchdiffError(f"{path}:{n}: expected rva<TAB>name")
        out[int(rva, 0)] = name.strip()
    return out


class AddressMap:
    """One memmap.json phase: resolves an absolute address to a target dict without dereferencing it."""

    def __init__(self, phase: dict) -> None:
        if phase["image"] is None:
            raise PatchdiffError(f"memmap phase {phase['phase']} has no image")
        self.base = _i(phase["image"]["base"])
        self.size = _i(phase["image"]["size"])
        self.modules = [(m["role"], m["name"], _i(m["base"]), _i(m["size"])) for m in phase["modules"]]
        self.regions = [(_i(x["base"]), _i(x["size"]), _i(x["alloc_base"])) for x in phase["exec_regions"]]
        self.exports = {_i(x["rva"]): x["ord"] for x in phase["core_exports"]}

    def image_offset(self, addr: int) -> int | None:
        return addr - self.base if self.base <= addr < self.base + self.size else None

    def resolve(self, addr: int) -> dict:
        if addr == 0:
            return {"space": "null"}
        rva = self.image_offset(addr)
        if rva is not None:
            return {"space": "image", "rva": _h(rva)}
        for role, name, base, size in self.modules:
            if role == "image" or not base <= addr < base + size:
                continue
            if role == "core":
                ord_ = self.exports.get(addr - base)
                return {"space": "core", "ord": ord_} if ord_ is not None else {"space": "core", "rva": _h(addr - base)}
            return {"space": "host" if role == "worker" else role, "module": name}
        for base, size, alloc in self.regions:
            if base <= addr < base + size:
                return {"space": "alloc", "region": _h(alloc), "offset": _h(addr - alloc)}
        return {"space": "heap"}

    def is_code(self, addr: int, img: Image) -> bool:
        rva = self.image_offset(addr)
        if rva is not None:
            return img.is_exec(rva)
        if any(role == "core" and base <= addr < base + size for role, _, base, size in self.modules):
            return True
        return any(base <= addr < base + size for base, size, _ in self.regions)

    def is_mapped(self, addr: int) -> bool:
        if self.image_offset(addr) is not None:
            return True
        if any(base <= addr < base + size for _, _, base, size in self.modules):
            return True
        return any(base <= addr < base + size for base, size, _ in self.regions)


@dataclass
class Label:
    name: str
    volatile: list[str]
    maps: dict[str, AddressMap]
    records: dict[str, list[dict]] = field(default_factory=dict)


def _read_json(path: Path) -> dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise PatchdiffError(f"{path}: {exc}") from exc


def load_label(name: str, d: Path, sha256: str) -> Label:
    d = Path(d)
    worker = _read_json(d / "worker.json")
    errs = ps.validate_worker(worker)
    if errs:
        raise PatchdiffError(f"{d / 'worker.json'}: {'; '.join(errs[:3])}")
    if worker["mode"] != "image":
        raise PatchdiffError(f"{d}: label {name} ran core-only; pass it in na instead")
    if worker["image"]["sha256"].lower() != sha256:
        raise PatchdiffError(f"{d}: label {name} mapped a different image")
    memmap = _read_json(d / "memmap.json")
    errs = ps.validate_memmap(memmap)
    if errs:
        raise PatchdiffError(f"{d / 'memmap.json'}: {'; '.join(errs[:3])}")
    maps = {p["phase"]: AddressMap(p) for p in memmap["phases"] if p["image"] is not None}
    lab = Label(name, list(worker["volatile_pages"]), maps)
    ran = {p["phase"]: p["status"] for p in worker["phases"]}
    prev_map = None
    for phase in ps.PHASES:
        if phase in maps:
            prev_map = maps[phase]
        elif ran.get(phase) == "timeout" and prev_map is not None:
            maps[phase] = prev_map
        if phase not in ps.DIFF_PHASES or phase not in ran:
            continue
        path = d / f"writes-{phase}.jsonl"
        if not path.is_file():
            raise PatchdiffError(f"{path} is missing although phase {phase} ran")
        if phase not in maps:
            raise PatchdiffError(f"{d / 'memmap.json'} has no {phase} entry")
        recs = []
        for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if not line.strip():
                continue
            try:
                rec = json.loads(line)
            except ValueError as exc:
                raise PatchdiffError(f"{path}:{n}: {exc}") from exc
            errs = ps.validate_write_record(rec)
            if errs:
                raise PatchdiffError(f"{path}:{n}: {'; '.join(errs[:3])}")
            recs.append(rec)
        lab.records[phase] = recs
    return lab


def _s32(b: bytes, off: int) -> int:
    return struct.unpack_from("<i", b, off)[0]


def decode_hook(buf: bytes, addr: int) -> tuple[str, int, int] | None:
    """("abs", target, length) or ("slot", slot address, length) for a jmp/call at addr whose first bytes are buf."""
    n = len(buf)
    if n >= 5 and buf[0] in (0xE9, 0xE8):
        return "abs", addr + 5 + _s32(buf, 1), 5
    if n >= 2 and buf[0] == 0xEB:
        return "abs", addr + 2 + struct.unpack_from("<b", buf, 1)[0], 2
    if n >= 6 and buf[0] == 0xFF and buf[1] in (0x25, 0x15):
        return "slot", addr + 6 + _s32(buf, 2), 6
    if n >= 12 and buf[:2] == b"\x48\xb8" and buf[10:12] in (b"\xff\xe0", b"\xff\xd0"):
        return "abs", struct.unpack_from("<Q", buf, 2)[0], 12
    if n >= 13 and buf[:2] == b"\x49\xbb" and buf[10:13] in (b"\x41\xff\xe3", b"\x41\xff\xd3"):
        return "abs", struct.unpack_from("<Q", buf, 2)[0], 13
    if n >= 14 and buf[0] == 0x68 and buf[5:9] == b"\xc7\x44\x24\x04" and buf[13] == 0xC3:
        return "abs", struct.unpack_from("<I", buf, 1)[0] | struct.unpack_from("<I", buf, 9)[0] << 32, 14
    return None


def _post(rec: dict) -> tuple[int, bytes]:
    """(start RVA, contiguous post-write bytes) over the ctx window and the run."""
    rva, new = _i(rec["rva"]), bytes.fromhex(rec["new"])
    start, ctx = _i(rec["ctx_rva"]), bytes.fromhex(rec["ctx"])
    lo, hi = rva - start, rva - start + len(new)
    return start, ctx[:lo] + new + ctx[hi:]


def _phase_qword(recs: list[dict], rva: int) -> int | None:
    for rec in recs:
        if rec["k"] != "write":
            continue
        start, buf = _post(rec)
        if start <= rva and rva + 8 <= start + len(buf):
            return struct.unpack_from("<Q", buf, rva - start)[0]
    return None


@dataclass
class Entry:
    site: int
    family: str
    kind: str
    phase: str
    target: dict | None
    func_name: str | None = None
    opaque: tuple | None = None
    end: int | None = None
    opaque_ptr: bool = False

    def by(self) -> dict:
        return {"phase": self.phase, "kind": self.kind, "target": self.target}


def _find_hook(rva: int, start: int, post: bytes, img: Image, amap: AddressMap,
               known: dict[int, int]) -> tuple[int, bytes, str, int, int] | None:
    """(start, post bytes, how, addr, end) of a hook covering rva, tried at its .pdata function start, then at rva."""
    func = img.func(rva)
    for c in dict.fromkeys(x for x in (func, rva) if x is not None and 0 <= rva - x < MAX_HOOK):
        lead = bytes(known.get(a, img.file_byte(a)) for a in range(c, start))
        buf = lead + post[max(c - start, 0):]
        hook = decode_hook(buf, amap.base + c)
        if hook is None:
            continue
        how, addr, length = hook
        if length == 2 and c != func:
            continue  # a jmp short away from a function start is a branch edit (jcc -> jmp), not a detour
        if how == "slot" and addr == amap.base + c + length:
            length += 8
        if rva < c + length:
            return c, buf, how, addr, c + length
    return None


def _code_entry(rec: dict, recs: list[dict], img: Image, amap: AddressMap, known: dict[int, int]) -> Entry:
    rva, new = _i(rec["rva"]), bytes.fromhex(rec["new"])
    start, post = _post(rec)
    found = _find_hook(rva, start, post, img, amap, known)
    if found is not None:
        site, buf, how, addr, end = found
        kind = "inline_hook" if img.func(site) == site else "inline_hook_mid"
        target: dict | None
        if how == "abs":
            target = amap.resolve(addr)
        else:
            slot = amap.image_offset(addr)
            if slot is None:
                target = amap.resolve(addr)
            elif site <= slot and slot + 8 <= site + len(buf):
                target = amap.resolve(struct.unpack_from("<Q", buf, slot - site)[0])
            else:
                ptr = _phase_qword(recs, slot)
                target = amap.resolve(ptr) if ptr is not None else None
        return Entry(site, "code", kind, rec["phase"], target, end=end)
    buf = post[rva - start:]
    if buf[:1] in (b"\xc3", b"\xc2"):
        kind = "ret_patch"
    elif new and all(b == 0x90 for b in new):
        kind = "nop_patch"
    else:
        kind = "code_patch"
    return Entry(rva, "code", kind, rec["phase"], None, opaque=(rec["new"],))


def _slot_entries(rec: dict, img: Image, amap: AddressMap, known: dict[int, int]) -> list[Entry]:
    rva, old = _i(rec["rva"]), bytes.fromhex(rec["old"])
    start, post = _post(rec)
    end = rva + len(old)
    slots = {_i(s["off"]): s["space"] for s in rec["slots"]}

    def before(a: int) -> int:
        if rva <= a < end:
            return old[a - rva]
        if start <= a < start + len(post):
            return post[a - start]
        return known[a] if a in known else img.file_byte(a)

    out = []
    for q in range(rva & ~7, end, 8):
        o, n = bytearray(8), bytearray(8)
        for i in range(8):
            a = q + i
            o[i] = before(a)
            n[i] = post[a - start] if start <= a < start + len(post) else o[i]
        if o == n:
            continue
        ov, nv = struct.unpack("<QQ", bytes(o) + bytes(n))
        sec = img.section(q)
        name = None
        if img.in_iat(q):
            kind, name = "iat", img.iat_names.get(q)
        elif amap.is_code(ov, img) and amap.image_offset(ov) is not None and sec is not None and sec.name == ".rdata":
            kind = "vtable"
        elif amap.is_code(ov, img) and amap.image_offset(ov) is not None and amap.is_code(nv, img):
            kind = "fnptr"
        elif amap.is_mapped(nv):
            kind = "data_ptr"
        else:
            kind = "data"
        opaque_ptr = kind in ("data", "data_ptr") and slots.get(q) in OPAQUE_SPACES
        if opaque_ptr:
            kind, target = "data_ptr", {"space": slots[q]}
        elif kind == "data":
            target = {"space": "null" if nv == 0 else "heap", "bytes": bytes(n).hex()}
        else:
            target = amap.resolve(nv)
        out.append(Entry(q, "slot", kind, rec["phase"], target, func_name=name, opaque_ptr=opaque_ptr))
    return out


def label_entries(lab: Label, img: Image, skip_pages: set[int]) -> dict[tuple[int, str], Entry]:
    out: dict[tuple[int, str], Entry] = {}
    known: dict[int, int] = {}
    for phase in ps.DIFF_PHASES:
        recs = lab.records.get(phase, [])
        amap = lab.maps.get(phase)
        for rec in recs:
            if rec["k"] == "protect":
                continue
            rva = _i(rec["rva"])
            if rec["k"] == "bulk":
                fam = "code" if img.is_exec(rva) else "slot"
                entries = [Entry(rva, fam, "code_patch" if fam == "code" else "data", phase, None,
                                 opaque=(rec["len"], rec["fnv_new"]))]
            elif img.is_exec(rva):
                entries = [_code_entry(rec, recs, img, amap, known)]
            else:
                entries = _slot_entries(rec, img, amap, known)
            for e in entries:
                if e.site & ~(ps.PAGE_SIZE - 1) in skip_pages:
                    continue
                if e.end is not None:
                    for a in range(e.site + 1, e.end):
                        out.pop((a, "code"), None)
                out[(e.site, e.family)] = e
            if rec["k"] == "write":
                start, post = _post(rec)
                known.update((start + i, b) for i, b in enumerate(post))
    return out


def _target_key(t: dict | None):
    if t is None:
        return None
    sp = t["space"]
    if sp == "core":
        return sp, ("ord", t["ord"]) if t.get("ord") is not None else ("rva", t.get("rva"))
    if sp == "image":
        return sp, t["rva"]
    if sp in ("host", "tlshost", "system"):
        return sp, (t.get("module") or "").lower()
    if t.get("bytes") is not None:
        return "bytes", t["bytes"]
    return (sp,)


def same(a: Entry, b: Entry) -> bool:
    """Equal kind and target; alloc and heap targets compare by space, worker-labelled heap/alloc data by kind (D-3)."""
    if a.opaque_ptr and b.opaque_ptr:
        return a.kind == b.kind
    return a.kind == b.kind and _target_key(a.target) == _target_key(b.target) and a.opaque == b.opaque


def verdict(ref: Entry | None, others: list[Entry | None]) -> str:
    present = [e for e in [ref, *others] if e is not None]
    if all(e.phase == "host" for e in present):
        return "host_only"
    if ref is None:
        return "ours_only"
    if all(e is None for e in others):
        return "ref_only"
    return "match" if all(e is not None and same(ref, e) for e in others) else "differ"


def classify(worker_dirs: dict[str, Path], image: Path, names: Path | None, na: dict[str, str], reference: str) -> dict:
    """Build patchsites.json.

    worker_dirs: label -> worker output dir (worker.json, memmap.json, writes-<phase>.jsonl), image-mode labels only.
    image: the mapped image file; sections come from pe_surface.read_surface, functions from its .pdata.
    names: optional TSV "rva<TAB>name" for func_name; None leaves func_name null.
    na: label -> reason for labels with no image (core-only), copied to patchsites["na"].
    reference: the configured reference, always labels[0]; with no worker for it or for any other label, no site is compared.
    Returns the patchsites dict (v, image, labels, na, volatile_pages, sites, summary).
    """
    if not worker_dirs:
        raise PatchdiffError("no image-mode labels to classify")
    img = load_image(Path(image))
    symbols = load_names(names)
    labels = [load_label(name, d, img.sha256) for name, d in worker_dirs.items()]
    skip = {_i(p) for lab in labels for p in lab.volatile}
    per_label = {lab.name: label_entries(lab, img, skip) for lab in labels}
    others = [lab.name for lab in labels if lab.name != reference]
    compared = reference in per_label and bool(others)
    order = [reference, *others]
    keys = sorted({k for entries in per_label.values() for k in entries})

    sites = []
    for key in keys:
        found = {name: per_label.get(name, {}).get(key) for name in order}
        first = next(e for e in found.values() if e is not None)
        rva, family = key
        sec = img.section(rva)
        func = img.func(rva) if family == "code" else None
        func_name = first.func_name or symbols.get(func if func is not None else rva)
        sites.append({
            "site": _h(rva), "family": family, "kind": first.kind,
            "section": sec.name if sec else None, "func": _h(func) if func is not None else None,
            "func_name": func_name,
            "by": {name: (e.by() if e else None) for name, e in found.items()},
            "verdict": verdict(found[reference], [found[o] for o in others]) if compared else "inapplicable",
        })

    summary: dict[str, dict[str, int]] = {"by_verdict": {}, "by_kind": {}, "by_section": {}}
    for s in sites:
        for bucket, value in (("by_verdict", s["verdict"]), ("by_kind", s["kind"]),
                              ("by_section", s["section"] or "(none)")):
            summary[bucket][value] = summary[bucket].get(value, 0) + 1
    return {
        "v": ps.SCHEMA_VERSION, "image": {"sha256": img.sha256}, "labels": order,
        "na": na if reference in per_label else {reference: "no patch evidence", **na},
        "volatile_pages": {reference: [], **{lab.name: lab.volatile for lab in labels}},
        "sites": sites, "summary": summary,
    }


def format_target(t: dict | None) -> str:
    if t is None:
        return "-"
    sp = t["space"]
    if sp == "core":
        return f"core#{t['ord']}" if t.get("ord") is not None else f"core+{t.get('rva')}"
    if sp == "image":
        return f"image+{t['rva']}"
    if sp == "alloc":
        return f"alloc {t['region']}+{t['offset']}"
    if t.get("bytes") is not None:
        return t["bytes"]
    if t.get("module"):
        return f"{sp}:{t['module']}"
    return sp


def _cell(text: str) -> str:
    return text.replace("|", "\\|")


def render_markdown(patchsites: dict) -> str:
    """patchsites.md from a patchsites dict: summary counts, then sites grouped by verdict with ref_only first."""
    labels = patchsites["labels"]
    lines = ["# Patch sites", "", f"Image sha256 `{patchsites['image']['sha256']}`. "
             f"Labels: {', '.join(labels)} (reference `{labels[0]}`)." if labels else "No image-mode labels.", ""]
    if patchsites["na"]:
        lines += ["Not applicable:", ""] + [f"- `{k}`: {v}" for k, v in patchsites["na"].items()] + [""]
    vol = patchsites["volatile_pages"]
    if any(vol.values()):
        lines += ["Volatile pages excluded: " + ", ".join(f"`{k}` {len(v)}" for k, v in vol.items()) + ".", ""]
    lines += ["Alloc targets are named by region and offset only; trampoline bytes are never read.", ""]
    for title, bucket in (("Verdict", "by_verdict"), ("Kind", "by_kind"), ("Section", "by_section")):
        counts = patchsites["summary"][bucket]
        order = [v for v in VERDICT_ORDER if v in counts] if bucket == "by_verdict" else sorted(counts)
        lines += [f"| {title} | Sites |", "|---|---:|"] + [f"| {k} | {counts[k]} |" for k in order] + [""]
    head = "| Site | Kind | Section | Function | " + " | ".join(_cell(lab) for lab in labels) + " |"
    rule = "|---|---|---|---|" + "---|" * len(labels)
    for v in VERDICT_ORDER:
        group = [s for s in patchsites["sites"] if s["verdict"] == v]
        if not group:
            continue
        lines += [f"## {v} ({len(group)})", "", head, rule]
        for s in group:
            fn = s.get("func_name") or s.get("func") or ""
            cells = []
            for lab in labels:
                b = s["by"].get(lab)
                cells.append("-" if b is None else _cell(f"{b['phase']} {b['kind']} → {format_target(b.get('target'))}"))
            lines.append(f"| `{s['site']}` | {s['kind']} | {s['section'] or ''} | {_cell(fn)} | " + " | ".join(cells) + " |")
        lines.append("")
    return "\n".join(lines)
