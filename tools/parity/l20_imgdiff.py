"""Import the real launcher's image-at-InitializeGame diff as tier 2 patch sites for the recorded reference.

    l20_imgdiff.py --diff <run>/image-at-init.diff.json [--ours-patchsites patchsites.json] [--image PATH]
                   [--ours LABEL] --out patchsites.json

The diff lists every image range that differs from the file at the snapshot, with decoded jmp/call/pointer targets
labelled by module. Each range becomes patch-site entries keyed like patchdiff (site rva, code or slot family) with
the kinds patchdiff uses. Noise ranges become volatile pages and are excluded, except pointers into the core inside
them; PE-header ranges (the loader's own header sits at the base) and IAT slots bound to system modules (import
binding, not a takeover) are excluded and counted in summary.excluded, and contiguous pointer runs are listed in
summary.tables. With --ours-patchsites the entries are
joined with our tier 2 sites, so ref_only lists the game functions the recorded core takes over that ours doesn't.
Without our evidence, or when the recording's image hash differs from our sites' or from --image's, nothing is compared:
every verdict is inapplicable and "inapplicable" gives the reason. An --image that differs is not used to decode.
--image (the game executable) adds .pdata function starts, sections and the IAT; without it the diff's own flags
decide. Exit: 0 written, 2 input or output error, 77 diff absent.
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

import parity_schema as ps
import private_out

DIFF_NAME = "image-at-init.diff.json"
PHASE = "initialize"
EXIT_SKIP = 77

# Field names of the diff file, in one place: a rename on the producer side is a one-line change here.
F = {
    "v": "v", "image": "image", "sha256": "sha256", "snapshot": "snapshot", "ranges": "ranges",
    "rva": "rva", "len": "len", "before": "before", "after": "after", "code": "code", "section": "section",
    "noise": "noise", "iat": "iat", "decoded": "decoded", "at": "at", "how": "how", "target": "target",
    "module": "module", "addr": "addr", "trva": "rva", "ord": "ord",
}
HOW_BRANCH = ("jmp", "call")
HOW_PTR = "ptr"
IMAGE_MODULE = "image"
CODE_TARGET_SPACES = ("core", "image", "system")
PTR_KINDS = ("iat", "vtable", "fnptr", "data_ptr")
TABLE_MIN = 4


class DiffError(ValueError):
    """Unusable image diff."""


def _i(v) -> int:
    if isinstance(v, int) and not isinstance(v, bool):
        return v
    if isinstance(v, str) and ps.is_hex(v):
        return int(v, 16)
    raise DiffError(f"expected an int or 0x hex string, got {v!r}")


def _h(v: int) -> str:
    return f"0x{v:x}"


def map_target(t: dict | None, core_module: str) -> dict | None:
    """A decoded target to a patchsites target: the core by module offset (no ordinal unless given), the image by
    rva, any other module as system, no module as heap (joined as opaque with heap/alloc on our side)."""
    if not t:
        return None
    module = t.get(F["module"])
    off = t.get(F["trva"])
    if module is None:
        return {"space": "heap"}
    if module == IMAGE_MODULE:
        return {"space": "image", "rva": _h(_i(off)) if off is not None else None}
    if module.lower() == core_module.lower():
        out = {"space": "core", "rva": _h(_i(off)) if off is not None else None}
        if t.get(F["ord"]) is not None:
            out["ord"] = _i(t[F["ord"]])
        return out
    return {"space": "system", "module": module}


def _code_kind(after: bytes) -> str:
    if after[:1] in (b"\xc3", b"\xc2"):
        return "ret_patch"
    if after and all(b == 0x90 for b in after):
        return "nop_patch"
    return "code_patch"


def _slot_kind(rng: dict, at: int, target: dict | None, img) -> str:
    if rng.get(F["iat"]) or (img is not None and img.in_iat(at)):
        return "iat"
    if target is None or target["space"] not in CODE_TARGET_SPACES:
        return "data_ptr"
    section = rng.get(F["section"])
    if section is None and img is not None:
        sec = img.section(at)
        section = sec.name if sec else None
    return "vtable" if section == ".rdata" else "fnptr"


def _ptr_entries(rng: dict, core_module: str, img=None, only_core: bool = False) -> tuple[list[dict], set[int]]:
    """Slot entries for the range's decoded pointers, and the bytes they cover."""
    out: list[dict] = []
    covered: set[int] = set()
    for d in rng.get(F["decoded"]) or []:
        if d.get(F["how"]) != HOW_PTR:
            continue
        at = _i(d[F["at"]])
        target = map_target(d.get(F["target"]), core_module)
        if only_core and (target is None or target["space"] != "core"):
            continue
        out.append({"site": at, "family": "slot", "kind": _slot_kind(rng, at, target, img), "target": target})
        covered.update(range(at, at + 8))
    return out, covered


def range_entries(rng: dict, core_module: str, img=None) -> list[dict]:
    """Entries {site, family, kind, target} for one non-noise range. A code range may hold a pointer table (an
    executable section written as data): decoded pointers become slots there too, and only changed bytes that no
    hook or pointer explains are a code patch."""
    start, n = _i(rng[F["rva"]]), _i(rng[F["len"]])
    before, after = bytes.fromhex(rng[F["before"]]), bytes.fromhex(rng[F["after"]])
    if len(before) != n or len(after) != n:
        raise DiffError(f"range {_h(start)}: before and after must each hold len bytes")
    out, covered = _ptr_entries(rng, core_module, img)
    changed = [start + i for i in range(n) if before[i] != after[i] and start + i not in covered]
    if rng[F["code"]]:
        hooks = [d for d in rng.get(F["decoded"]) or [] if d.get(F["how"]) in HOW_BRANCH]
        for d in hooks:
            at = _i(d[F["at"]])
            mid = img is not None and img.func(at) != at
            out.append({"site": at, "family": "code", "kind": "inline_hook_mid" if mid else "inline_hook",
                        "target": map_target(d.get(F["target"]), core_module)})
        if not hooks and changed:
            first = changed[0] - start
            out.append({"site": changed[0], "family": "code", "kind": _code_kind(after[first:]), "target": None})
        return out
    for q in sorted({a & ~7 for a in changed}):
        lo, hi = max(q, start), min(q + 8, start + n)
        new = after[lo - start:hi - start]
        space = "null" if len(new) == 8 and struct.unpack("<Q", new)[0] == 0 else "heap"
        out.append({"site": q, "family": "slot", "kind": "data", "target": {"space": space, "bytes": new.hex()}})
    return out


def _is_header(rng: dict, img=None) -> bool:
    """A range before the first section: the loader's own PE header sits at the image base in the recording."""
    return rng.get(F["section"]) is None and (img is None or img.section(_i(rng[F["rva"]])) is None)


def _pages(start: int, n: int) -> list[int]:
    first = start & ~(ps.PAGE_SIZE - 1)
    return list(range(first, start + max(n, 1), ps.PAGE_SIZE))


def load_diff(path: Path) -> dict:
    try:
        obj = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise DiffError(f"{path}: {exc}") from exc
    if not isinstance(obj, dict) or obj.get(F["v"]) != 1 or not isinstance(obj.get(F["ranges"]), list):
        raise DiffError(f"{path}: expected an object with \"v\": 1 and \"ranges\"")
    if not isinstance(obj.get(F["image"]), dict) or not isinstance(obj[F["image"]].get(F["sha256"]), str):
        raise DiffError(f"{path}: image.sha256 missing")
    return obj


def ref_entries(diff: dict, core_module: str, img=None) -> tuple[dict[tuple[int, str], dict], list[int], dict[str, int]]:
    """({(site, family): entry}, volatile pages, excluded counts) for the recorded reference. Excluded: PE-header
    ranges, IAT slots bound to system modules (ordinary import binding, which our mapper does before our baseline)
    and noise ranges; a pointer into the core inside a noise range is still signal."""
    entries: dict[tuple[int, str], dict] = {}
    volatile: set[int] = set()
    excluded = {"pe_header": 0, "iat_system": 0, "noise": 0}
    for i, rng in enumerate(diff[F["ranges"]]):
        try:
            if _is_header(rng, img):
                excluded["pe_header"] += 1
                continue
            if rng.get(F["noise"]):
                volatile.update(_pages(_i(rng[F["rva"]]), _i(rng[F["len"]])))
                got, _ = _ptr_entries(rng, core_module, img, only_core=True)
                if not got:
                    excluded["noise"] += 1
            else:
                got = range_entries(rng, core_module, img)
            for e in got:
                if e["kind"] == "iat" and (e["target"] or {}).get("space") == "system":
                    excluded["iat_system"] += 1
                    continue
                e["section"] = rng.get(F["section"])
                entries[(e["site"], e["family"])] = e
        except (KeyError, TypeError, ValueError) as exc:
            raise DiffError(f"ranges[{i}]: {exc}") from exc
    return entries, sorted(volatile), excluded


def pointer_tables(sites: list[dict], ref: str, min_entries: int = TABLE_MIN) -> list[dict]:
    """Runs of the reference's pointer slots at an 8-byte stride in one section with one target space."""
    tables: list[dict] = []
    run: list[dict] = []

    def key(s: dict):
        by = s["by"].get(ref)
        if s["family"] != "slot" or by is None or by["kind"] not in PTR_KINDS or not by.get("target"):
            return None
        return s["section"], by["target"]["space"]

    def flush() -> None:
        if len(run) >= min_entries:
            sec, space = key(run[0])
            tables.append({"section": sec, "start": run[0]["site"], "entries": len(run), "target_space": space})

    for s in sites:
        k = key(s)
        if k is not None and run and k == key(run[-1]) and int(s["site"], 16) == int(run[-1]["site"], 16) + 8:
            run.append(s)
            continue
        flush()
        run = [s] if k is not None else []
    flush()
    return tables


def _target_key(t: dict | None):
    if t is None:
        return None
    sp = t["space"]
    if sp == "core":
        return (sp,)
    if sp == "image":
        return sp, t.get("rva")
    if sp in ("host", "tlshost", "system"):
        return sp, (t.get("module") or "").lower()
    if sp in ("heap", "alloc"):
        return ("opaque",)
    if t.get("bytes") is not None:
        return "bytes", t["bytes"]
    return (sp,)


def _verdict(ref: dict | None, ours: dict | None) -> str:
    if ref is None:
        return "host_only" if ours and ours["phase"] == "host" else "ours_only"
    if ours is None:
        return "ref_only"
    same = ref["kind"] == ours["kind"] and _target_key(ref["target"]) == _target_key(ours.get("target"))
    return "match" if same else "differ"


def _incomparable(sha256: str, ours_sites: dict | None, ours: str, img) -> str | None:
    """Why the recording of the image sha256 cannot be compared with our sites, or None."""
    if img is not None and img.sha256.lower() != sha256.lower():
        return "the recording is of a different image than the configured one"
    if ours_sites is not None and ours_sites["image"]["sha256"].lower() != sha256.lower():
        return "the recording is of a different image than the local patch evidence"
    if ours_sites is not None and ours in ours_sites["labels"] and ours not in ours_sites["na"]:
        return None
    reason = ours_sites["na"].get(ours) if ours_sites is not None else None
    return f"no local patch evidence for {ours}" + (f": {reason}" if reason else "")


def convert(diff: dict, ref: str, core_module: str, ours_sites: dict | None = None, ours: str = "ours", img=None,
            source: str | None = None) -> dict:
    """patchsites dict with labels [ref] or [ref, ours]; core_module is the reference core's file name in the diff's
    module labels. Core targets match on space only, since the
    recording names the core by address, not ordinal."""
    ours_by: dict[tuple[int, str], dict] = {}
    ours_meta: dict[tuple[int, str], dict] = {}
    ours_volatile: list[str] = []
    if ours_sites is not None:
        errs = ps.validate_patchsites(ours_sites)
        if errs:
            raise DiffError("ours patchsites: " + "; ".join(errs[:3]))
    sha256 = diff[F["image"]][F["sha256"]]
    why = _incomparable(sha256, ours_sites, ours, img)
    if img is not None and img.sha256.lower() != sha256.lower():
        img = None
    entries, volatile, excluded = ref_entries(diff, core_module, img)
    if why is None:
        ours_volatile = ours_sites["volatile_pages"].get(ours, [])
        for s in ours_sites["sites"]:
            by = s["by"].get(ours)
            if by is not None:
                key = (int(s["site"], 16), s["family"])
                ours_by[key] = by
                ours_meta[key] = s
    skip = set(volatile) | {int(p, 16) for p in ours_volatile}
    labels = [ref] if why else [ref, ours]
    sites = []
    for key in sorted(set(entries) | set(ours_by)):
        site, family = key
        theirs = entries.get(key)
        core_ref = theirs is not None and (theirs["target"] or {}).get("space") == "core"
        if site & ~(ps.PAGE_SIZE - 1) in skip and not core_ref:
            continue
        mine = ours_by.get(key)
        meta = ours_meta.get(key, {})
        sec = img.section(site) if img is not None else None
        func = img.func(site) if img is not None and family == "code" else None
        rec = {
            "site": _h(site), "family": family, "kind": theirs["kind"] if theirs else mine["kind"],
            "section": sec.name if sec else (theirs or meta).get("section"),
            "func": _h(func) if func is not None else meta.get("func"), "func_name": meta.get("func_name"),
            "by": {ref: {"phase": PHASE, "kind": theirs["kind"], "target": theirs["target"]} if theirs else None},
            "verdict": "inapplicable" if why else _verdict(theirs, mine),
        }
        if not why:
            rec["by"][ours] = mine
        sites.append(rec)
    summary: dict[str, dict[str, int]] = {"by_verdict": {}, "by_kind": {}, "by_section": {}}
    for s in sites:
        for bucket, value in (("by_verdict", s["verdict"]), ("by_kind", s["kind"]),
                              ("by_section", s["section"] or "(none)")):
            summary[bucket][value] = summary[bucket].get(value, 0) + 1
    summary["excluded"] = excluded
    summary["tables"] = pointer_tables(sites, ref)
    vol = {ref: [_h(p) for p in volatile]}
    if not why:
        vol[ours] = list(ours_volatile)
    out = {
        "v": ps.SCHEMA_VERSION, "image": {"sha256": sha256}, "labels": labels,
        "na": dict(ours_sites["na"]) if ours_sites else {}, "volatile_pages": vol, "sites": sites,
        "summary": summary, "recorded": {"source": source, "snapshot": diff.get(F["snapshot"])},
    }
    if why:
        out["inapplicable"] = why
    errs = ps.validate_patchsites(out)
    if errs:
        raise DiffError("produced invalid patchsites: " + "; ".join(errs[:3]))
    return out


def summary_lines(summary: dict) -> list[str]:
    ex = summary.get("excluded") or {}
    lines = [f"excluded: {ex.get('iat_system', 0)} IAT slots bound to system modules, "
             f"{ex.get('pe_header', 0)} PE-header ranges (loader header at the base), {ex.get('noise', 0)} noise ranges"]
    lines += [f"{t['entries']}-entry pointer table in {t['section']} at {t['start']} -> {t['target_space']}"
              for t in summary.get("tables") or ()]
    return lines


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(prog="l20_imgdiff.py", description=__doc__.splitlines()[0])
    ap.add_argument("--diff", type=Path, required=True, help=DIFF_NAME)
    ap.add_argument("--reference", required=True, help="label for the recorded reference, e.g. \"<core> (recorded)\"")
    ap.add_argument("--core-module", required=True, help="the reference core's file name as the diff labels it")
    ap.add_argument("--ours-patchsites", type=Path, help="our tier 2 patchsites.json to join with")
    ap.add_argument("--image", type=Path, help="the game executable, for .pdata, sections and the IAT")
    ap.add_argument("--ours", default="ours", help="our core's label (default: ours)")
    ap.add_argument("--out", type=Path, required=True, help="patchsites.json to write")
    args = ap.parse_args(argv)
    if not args.diff.is_file():
        print(f"l20_imgdiff: skip: {args.diff} does not exist")
        return EXIT_SKIP
    try:
        img = None
        if args.image:
            import patchdiff
            img = patchdiff.load_image(args.image)
        ours_sites = json.loads(args.ours_patchsites.read_text(encoding="utf-8")) if args.ours_patchsites else None
        out = convert(load_diff(args.diff), args.reference, args.core_module, ours_sites, args.ours, img, str(args.diff))
    except (DiffError, OSError, json.JSONDecodeError) as exc:
        print(f"l20_imgdiff: error: {exc}", file=sys.stderr)
        return 2
    try:
        private_out.write_json(args.out, out)
    except (private_out.OutputRefused, OSError) as exc:
        print(f"l20_imgdiff: error: {exc}", file=sys.stderr)
        return 2
    print(f"l20_imgdiff: {len(out['sites'])} sites -> {args.out}")
    if "inapplicable" in out:
        print(f"l20_imgdiff: not compared: {out['inapplicable']}")
    for line in summary_lines(out["summary"]):
        print(f"l20_imgdiff: {line}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
