"""Per-ordinal rollup, headline and REPORT.md (lane H): joins coverage, tier 1 surface, tier 2 patchsites and tier 3 calls."""

from __future__ import annotations

import json
from collections import Counter
from datetime import datetime, timezone
from pathlib import Path

import parity_schema as ps
from run_parity import load_coverage

OURS = "ours"
NOT_RUN = "not run"

COMPARABLE = ("match", "differ", "crash", "timeout", "unimplemented")
FAILING = ("differ", "crash", "timeout", "unimplemented")
OPAQUE = "opaque"
OPAQUE_LINE = "opaque (not comparable under D-3)"
STUB_CLASSES = ("c", "d")
CLASS_NAMES = {"a": "real", "b": "forwarded", "c": "stub", "d": "unbound"}
SITE_ORDER = ("ref_only", "differ", "ours_only", "host_only", "match", "inapplicable")

# Gap ranking for offline single player and plugins: a higher weight means the area matters more.
AREA_WEIGHTS = {
    "boot": (5, "the game does not start without it"),
    "save": (5, "character load and save"),
    "plugin": (5, "the plugin SDK surface"),
    "tables": (4, "data tables drive every game rule"),
    "units": (4, "players, monsters and items in play"),
    "session": (3, "creating and joining the local game"),
    "strings": (3, "every on-screen text"),
    "ui": (3, "menus and panels"),
    "render": (2, "drawing; failures are usually visible, not fatal"),
    "network": (1, "offline single player barely touches it"),
}
DEFAULT_AREA_WEIGHT = 1
GAP_KIND_WEIGHTS = {"missing": 3, "takeover": 3, "mismatch": 2}
WORST = 30
GAPS = 30


def build(coverage: Path, surface: Path | None, patchsites: Path | None, calls: Path | None, sig: dict,
          *, ours: str = OURS, recorded: dict | None = None, image_mode_na: str | None = None) -> tuple[dict, str]:
    """Build parity.json and REPORT.md.

    coverage: the coverage TSV (run_parity.load_coverage reads it).
    surface: tier 1 surface.json, or None.
    patchsites: patchsites.json (parity_schema.validate_patchsites), or None.
    calls: calls.jsonl (parity_schema.validate_call per line), or None.
    sig: the sigtable, for "no typed signature" untested reasons.
    ours: the label of our core in patchsites and calls.
    recorded: a recorded real-launcher session, {"calls": Path | None, "patchsites": Path | None, "meta": dict | None}
        (l20_replay and l20_imgdiff outputs); it gets its own headline in parity["recorded"], apart from the main one.
    image_mode_na: why the reference cannot run in image mode in the worker; the main headline is then core-only.
    Returns (parity, markdown): parity passes parity_schema.validate_parity; run_parity prints
    parity_schema.headline_line(parity["headline"]).
    """
    cov = load_coverage(coverage)
    surf = _load_json(surface) if surface else None
    sites = _load_patchsites(patchsites) if patchsites else None
    call_recs = _load_calls(calls) if calls else None
    typed = {int(k) for k in (sig or {}).get("ordinals", {})}

    ref = _reference(call_recs, sites)
    others = _other_labels(call_recs, sites, ref, ours)
    na = dict(sites["na"]) if sites else {}

    surf_rows = _surface_rows(surf)
    ords = set(cov)
    if ref and ref in surf_rows:
        ords |= {o for o, r in surf_rows[ref].items() if r.get("class") == "missing"}
    by_ord_calls: dict[int, list[dict]] = {}
    for c in call_recs or ():
        by_ord_calls.setdefault(c["ord"], []).append(c)
    by_ord_sites = _sites_by_ordinal(sites, ref, ours) if sites else {}
    no_diff = _no_comparison(sites, ref, ours) if sites else None

    rows = []
    for o in sorted(ords):
        c = cov.get(o, {})
        area = c.get("area") or _surface_area(surf_rows, ref, o)
        row: dict = {"ordinal": o, "name": c.get("name") or _surface_name(surf_rows, o), "area": area,
                     "group": c.get("group"), "class": CLASS_NAMES.get(c.get("class", ""), c.get("class"))}
        row["surface"] = ({lbl: _surface_brief(r[o]) for lbl, r in surf_rows.items() if o in r}
                          if surf is not None else None)
        row["t2"] = _t2(by_ord_sites.get(o, [])) if sites else None
        if no_diff:
            row["t2"]["verdict"] = "inapplicable"
        row["t3"] = _t3(by_ord_calls.get(o, []), ours, others, na) if call_recs is not None else None
        row["status"] = _rollup(c.get("class"), row["t2"], row["t3"])
        row["untested_reason"] = (_untested_reason(o, c, row, surf_rows, ref, typed, call_recs is not None)
                                  if row["status"] == "untested" else None)
        rows.append(row)

    denom = len(typed) or len(rows)
    headline = _counts(rows, denom)
    areas = {}
    for a in sorted({r["area"] or "unmapped" for r in rows}):
        sub = [r for r in rows if (r["area"] or "unmapped") == a]
        a_denom = sum(1 for r in sub if r["ordinal"] in typed) if typed else len(sub)
        areas[a] = _counts(sub, a_denom)
    takeovers = ([_site_brief(s, ref, ours) for s in sites["sites"] if s["verdict"] == "ref_only"]
                 if sites and not no_diff else [])

    parity = {
        "v": ps.SCHEMA_VERSION,
        "generated": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "inputs": _inputs(coverage, surface, patchsites, calls, surf, sites, call_recs, typed, ref, ours, others),
        "headline": headline,
        "areas": areas,
        "ordinals": rows,
        "takeovers_ref_only": takeovers,
    }
    parity["inputs"]["image_mode_na"] = image_mode_na
    parity["inputs"]["not_compared"] = no_diff
    if no_diff:
        parity["inputs"]["tiers"]["t2"] = "inapplicable"
    if recorded and (recorded.get("calls") or recorded.get("patchsites")):
        parity["recorded"] = _recorded(coverage, recorded, sig, ours, set(cov))
    return parity, render_md(parity, sites, denom_from_sig=bool(typed), no_diff=no_diff)


def _recorded(coverage: Path, recorded: dict, sig: dict, ours: str, cov_ords: set[int]) -> dict:
    sub, _ = build(coverage, None, recorded.get("patchsites"), recorded.get("calls"), sig, ours=ours)
    call_ords = {r["ordinal"] for r in sub["ordinals"] if r["t3"] and r["t3"]["cases"]}
    outside = Counter(c["ord"] for c in (_load_calls(recorded["calls"]) if recorded.get("calls") else ())
                      if c["ord"] not in cov_ords)
    patched = []
    if sub["inputs"]["tiers"]["t2"] == "inapplicable":
        ref = sub["inputs"]["reference"]
        patched = [_site_brief(s, ref, ours) for s in _load_patchsites(recorded["patchsites"])["sites"] if s["by"].get(ref)]
    return {"patched": patched, "meta": recorded.get("meta"), "inputs": sub["inputs"], "headline": sub["headline"], "areas": sub["areas"],
            "ordinals": [r for r in sub["ordinals"] if r["ordinal"] in call_ords or r["t2"] and r["t2"]["sites"]],
            "takeovers_ref_only": sub["takeovers_ref_only"],
            "outside_coverage": {"ordinals": len(outside), "calls": sum(outside.values())}}


def recorded_line(headline: dict) -> str:
    """The recorded-session counterpart of parity_schema.headline_line."""
    return ps.headline_line(headline).replace("PARITY headline=", "RECORDED headline=", 1)


def _load_json(path: Path) -> dict:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def _load_patchsites(path: Path) -> dict:
    obj = _load_json(path)
    errs = ps.validate_patchsites(obj)
    if errs:
        raise ValueError(f"patchsites {path}: " + "; ".join(errs[:5]))
    return obj


def _load_calls(path: Path) -> list[dict]:
    recs = []
    for n, line in enumerate(Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip():
            continue
        rec = json.loads(line)
        errs = ps.validate_call(rec)
        if errs:
            raise ValueError(f"calls {path}:{n}: " + "; ".join(errs[:5]))
        recs.append(rec)
    return recs


def _reference(calls: list[dict] | None, sites: dict | None) -> str | None:
    if calls:
        return calls[0]["ref"]
    if sites and sites["labels"]:
        return sites["labels"][0]
    return None


def _other_labels(calls, sites, ref, ours) -> list[str]:
    labels: set[str] = set()
    for c in calls or ():
        labels |= set(c["verdicts"])
    if sites:
        labels |= set(sites["labels"]) | set(sites["na"])
    return sorted(labels - {ref, ours})


def _surface_rows(surf: dict | None) -> dict[str, dict[int, dict]]:
    if not surf:
        return {}
    return {lbl: {e["ordinal"]: e for e in core.get("exports", []) if e.get("ordinal") is not None}
            for lbl, core in surf.get("cores", {}).items()}


def _surface_area(surf_rows, ref, o) -> str | None:
    r = surf_rows.get(ref, {}).get(o)
    area = r.get("area") if r else None
    return None if area in (None, "unmapped") else area


def _surface_name(surf_rows, o) -> str | None:
    for rows in surf_rows.values():
        if o in rows and rows[o].get("name"):
            return rows[o]["name"]
    return None


def _surface_brief(r: dict) -> dict:
    out = {"exported": True, "class": r.get("class"), "name": r.get("name")}
    if r.get("forwarder"):
        out["forwarder"] = r["forwarder"]
    if r.get("name_differs"):
        out["name_differs"] = True
    return out


def _target_ords(site: dict, labels: tuple[str, ...]) -> set[int]:
    out = set()
    for lbl in labels:
        by = site["by"].get(lbl)
        t = by.get("target") if by else None
        if t and t.get("space") == "core" and t.get("ord") is not None:
            out.add(t["ord"])
    return out


def _sites_by_ordinal(sites: dict, ref, ours) -> dict[int, list[dict]]:
    out: dict[int, list[dict]] = {}
    for s in sites["sites"]:
        for o in _target_ords(s, (ref, ours)):
            out.setdefault(o, []).append(s)
    return out


def _no_comparison(sites: dict, ref, ours) -> str | None:
    """Why the two cores' patch sites cannot be compared, or None when both left evidence."""
    if sites.get("inapplicable"):
        return sites["inapplicable"]
    for label in (ref, ours):
        if label not in sites["labels"] or label in sites["na"]:
            return f"no patch evidence for {label}" + (f": {sites['na'][label]}" if label in sites["na"] else "")
    return None


def _t2(sites: list[dict]) -> dict:
    if not sites:
        return {"sites": [], "verdict": "none"}
    worst = min((s["verdict"] for s in sites), key=SITE_ORDER.index)
    return {"sites": sorted({s["site"] for s in sites}, key=lambda h: int(h, 16)), "verdict": worst}


def _rollup_label(statuses: list[str]) -> str:
    if any(s in FAILING for s in statuses):
        return "differ"
    if statuses and all(s in ("match", OPAQUE) for s in statuses):
        return "match" if "match" in statuses else OPAQUE
    if statuses and all(s == "n/a" for s in statuses):
        return "n/a"
    return "untested"


def _t3(cases: list[dict], ours: str, others: list[str], na: dict[str, str]) -> dict:
    mine = [c["verdicts"].get(ours, {}).get("status") for c in cases]
    by_status = Counter(s or "not_run" for s in mine)
    fidelity = Counter(c["fidelity"] for c in cases if c.get("fidelity"))
    failing = [c["case"] for c in cases if c["verdicts"].get(ours, {}).get("status") in FAILING]
    other: dict[str, dict] = {}
    for lbl in others:
        st = [c["verdicts"][lbl]["status"] for c in cases if lbl in c["verdicts"]]
        roll = _rollup_label(st) if st else ("n/a" if lbl in na else "untested")
        entry = {"status": roll}
        if roll == "n/a":
            details = {c["verdicts"][lbl].get("detail") for c in cases if lbl in c["verdicts"]} - {None}
            entry["reason"] = na.get(lbl) or (sorted(details)[0] if details else None)
        other[lbl] = entry
    return {"cases": len(cases), "by_status": dict(sorted(by_status.items())), "others": other,
            "fidelity": dict(sorted(fidelity.items())),
            "examples": (failing or [c["case"] for c in cases])[:3]}


def _rollup(cls: str | None, t2: dict | None, t3: dict | None) -> str:
    if not t3:
        return "untested"
    st = t3["by_status"]
    comparable = sum(st.get(s, 0) for s in COMPARABLE)
    if not comparable:
        return OPAQUE if st.get(OPAQUE) else "untested"
    if not any(st.get(s, 0) for s in FAILING):
        return "match"
    if cls in STUB_CLASSES or cls is None or st.get("unimplemented") or (t2 and t2["verdict"] == "ref_only"):
        return "missing"
    return "mismatch"


def _untested_reason(o, cov_row, row, surf_rows, ref, typed, t3_ran) -> str:
    srow = surf_rows.get(ref, {}).get(o) if ref else None
    if srow and srow.get("forwarder"):
        return "forwarder"
    if typed and o not in typed:
        return "no typed signature"
    if not t3_ran:
        return "tier 3 not run"
    st = row["t3"]["by_status"]
    if not row["t3"]["cases"]:
        return "no cases"
    for status, reason in (("denied", "denied"), ("unreplayable", "unreplayable"), ("bad_case", "bad case"),
                           ("n/a", "n/a")):
        if st.get(status):
            return reason
    return "not run for ours"


def _counts(rows: list[dict], denom: int) -> dict:
    n = Counter(r["status"] for r in rows)
    tested = n["match"] + n["mismatch"] + n["missing"]
    return {"match": n["match"], "mismatch": n["mismatch"], "missing": n["missing"], "untested": n["untested"],
            "opaque": n[OPAQUE], "tested": tested, "pct": round(100.0 * n["match"] / tested, 1) if tested else None,
            "coverage_pct": round(100.0 * tested / denom, 1) if denom else None, "denominator": denom}


def _site_brief(s: dict, ref, ours) -> dict:
    by = s["by"].get(ref) or {}
    t = by.get("target") or {}
    return {"site": s["site"], "func": s.get("func"), "func_name": s.get("func_name"), "kind": s["kind"],
            "section": s.get("section"), "phase": by.get("phase"),
            "target_ord": t.get("ord") if t.get("space") == "core" else None, "target": t or None,
            "ours": s["by"].get(ours)}


def _inputs(coverage, surface, patchsites, calls, surf, sites, call_recs, typed, ref, ours, others) -> dict:
    cores = {}
    for lbl, core in (surf or {}).get("cores", {}).items():
        ident = core.get("identity", {})
        cores[lbl] = {"sha256": ident.get("sha256"), "file": ident.get("file")}
    return {
        "coverage": str(coverage),
        "surface": str(surface) if surface else None,
        "patchsites": str(patchsites) if patchsites else None,
        "calls": str(calls) if calls else None,
        "tiers": {"t1": "ok" if surf is not None else NOT_RUN, "t2": "ok" if sites is not None else NOT_RUN,
                  "t3": "ok" if call_recs is not None else NOT_RUN},
        "image": sites["image"] if sites else None,
        "cores": cores,
        "reference": ref, "ours": ours, "others": others,
        "sigtable_ordinals": len(typed),
        "cases": len(call_recs) if call_recs is not None else None,
    }


def _gaps(rows: list[dict]) -> list[dict]:
    gaps = []
    for r in rows:
        if r["status"] in ("mismatch", "missing"):
            kind = r["status"]
        elif r["t2"] and r["t2"]["verdict"] == "ref_only":
            kind = "takeover"
        else:
            continue
        weight = AREA_WEIGHTS.get(r["area"], (DEFAULT_AREA_WEIGHT, ""))[0]
        failing = sum(r["t3"]["by_status"].get(s, 0) for s in FAILING) if r["t3"] else 0
        gaps.append({"ordinal": r["ordinal"], "name": r["name"], "area": r["area"], "kind": kind,
                     "score": weight * GAP_KIND_WEIGHTS[kind], "failing": failing})
    gaps.sort(key=lambda g: (-g["score"], -g["failing"], g["ordinal"]))
    return gaps


def _pct(v) -> str:
    return "n/a" if v is None else f"{v:.1f}%"


def _cell(v) -> str:
    return "" if v is None else str(v).replace("|", "\\|")


def _display_status(r: dict) -> str:
    return "not-tested" if r["status"] == "untested" else r["status"]


def _display_other(entry: dict) -> str:
    if entry["status"] == "n/a" and entry.get("reason"):
        return f"n/a ({entry['reason']})"
    return "not-tested" if entry["status"] == "untested" else entry["status"]


def _render_recorded(rec: dict | None, ours: str, local: bool = True) -> list[str]:
    if not rec:
        return []
    inp, h, meta = rec["inputs"], rec["headline"], rec.get("meta") or {}
    ref = inp["reference"] or "the recording"
    md = ["## Recorded session (real launcher)", "",
          f"Reference `{ref}`, recorded through the real launcher"
          + (f" (run `{meta['run']}`)" if meta.get("run") else "")
          + f", replayed into `{ours}`." + (" Counted apart from the headline above." if local else ""), "",
          "```", recorded_line(h), "```", "",
          f"Tier 2 patch sites: {_cell(inp['patchsites']) or NOT_RUN}. Tier 3 calls: {_cell(inp['calls']) or NOT_RUN}.",
          ""]
    out = rec["outside_coverage"]
    if out["ordinals"]:
        md += [f"{out['calls']} recorded calls over {out['ordinals']} ordinals are outside the coverage TSV and "
               "are not in these counts.", ""]
    if meta.get("by_phase"):
        statuses = sorted({s for c in meta["by_phase"].values() for s in c})
        md += ["| Phase | " + " | ".join(statuses) + " |", "|---|" + "---|" * len(statuses)]
        md += [f"| {p} | " + " | ".join(str(c.get(s, 0)) for s in statuses) + " |" for p, c in meta["by_phase"].items()]
        md.append("")
    if meta.get("capped"):
        md += ["Capped by the recorder (calls kept, a lower bound): "
               + ", ".join(f"{o} ({n})" for o, n in meta["capped"].items()) + ".", ""]
    if meta.get("never_called") is not None:
        md += [f"Exports the recording never called: {len(meta['never_called'])}.", ""]
    if inp["tiers"]["t2"] != NOT_RUN:
        if inp["tiers"]["t2"] == "inapplicable":
            tk = rec["patched"]
            md += [f"Game functions {ref} patches: {len(tk)}. Not compared: {inp['not_compared']}.", ""]
        else:
            tk = rec["takeovers_ref_only"]
            md += [f"Game functions {ref} takes over that ours doesn't: {len(tk)}.", ""]
        if tk:
            md += ["| Site | Function | Kind | Target |", "|---|---|---|---|"]
            for t in tk:
                tgt = t["target"] or {}
                where = tgt.get("module") or tgt.get("space") or ""
                if tgt.get("rva"):
                    where = f"{where}+{tgt['rva']}"
                md.append(f"| {t['site']} | {_cell(t['func_name'] or t['func'])} | {t['kind']} | {_cell(where)} |")
            md.append("")
    bad = [r for r in rec["ordinals"] if r["status"] in ("mismatch", "missing")]
    bad.sort(key=lambda r: (-sum(r["t3"]["by_status"].get(s, 0) for s in FAILING), r["ordinal"]))
    if bad:
        md += ["| Ordinal | Name | Area | Status | Cases | By status |", "|---|---|---|---|---|---|"]
        for r in bad[:WORST]:
            st = ", ".join(f"{k} {v}" for k, v in r["t3"]["by_status"].items())
            md.append(f"| {r['ordinal']} | {_cell(r['name'])} | {_cell(r['area'])} | {r['status']} | "
                      f"{r['t3']['cases']} | {st} |")
        md.append("")
    return md


def render_md(parity: dict, sites: dict | None, denom_from_sig: bool, no_diff: str | None = None) -> str:
    inp, h, rows = parity["inputs"], parity["headline"], parity["ordinals"]
    ref, ours, others = inp["reference"] or "the reference", inp["ours"], inp["others"]
    tiers = inp["tiers"]
    if parity.get("recorded") and tiers["t2"] == NOT_RUN and tiers["t3"] == NOT_RUN:
        return "\n".join(["# Loader parity report (recorded session only)", "",
                          f"Generated {parity['generated']}. The local tiers did not run, so there is no local headline.",
                          "", *_render_recorded(parity["recorded"], ours, local=False)])
    md = ["# Loader parity report", "", f"Generated {parity['generated']}. Reference: `{ref}`; ours: `{ours}`.", ""]
    md += ["| Tier | Input | State |", "|---|---|---|",
           f"| 1 surface | {_cell(inp['surface'])} | {tiers['t1']} |",
           f"| 2 patch sites | {_cell(inp['patchsites'])} | {tiers['t2']} |",
           f"| 3 calls | {_cell(inp['calls'])} | {tiers['t3']} |", ""]

    src = "typed ordinals in the sigtable" if denom_from_sig else "ordinal rows (no sigtable)"
    md += ["## Headline", "", "```", ps.headline_line(h), "```", "",
           f"Parity = match / (match + mismatch + missing) over the {h['tested']} tested ordinals: {_pct(h['pct'])}. "
           f"Coverage = tested / {h['denominator']} {src}: {_pct(h['coverage_pct'])}. "
           f"{h['untested']} of {len(rows)} ordinal rows are not tested.", "",
           f"{OPAQUE_LINE}: {h['opaque']} ordinals whose cases agree only through heap, alloc or core-internal "
           "pointers; they count in neither parity nor its denominator.", ""]
    if inp.get("image_mode_na"):
        md += [f"This headline is core-only. In-worker {ref} image mode: {inp['image_mode_na']}. "
               "Image-mode data comes from the recorded session below.", ""]
    md += _render_recorded(parity.get("recorded"), ours)

    md += ["## Per area", "",
           "| Area | Ordinals | Match | Mismatch | Missing | Opaque | Not tested | Parity | Coverage |",
           "|---|---|---|---|---|---|---|---|---|"]
    for a, c in parity["areas"].items():
        total = c["tested"] + c["opaque"] + c["untested"]
        md.append(f"| {a} | {total} | {c['match']} | {c['mismatch']} | {c['missing']} | {c['opaque']} | "
                  f"{c['untested']} | "
                  f"{_pct(c['pct'])} | {_pct(c['coverage_pct'])} of {c['denominator']} |")
    md.append("")

    unread = f"Tier 2 {NOT_RUN}." if sites is None else f"Inapplicable: {no_diff}." if no_diff else None
    md += [f"## Game functions {ref} takes over that ours doesn't", ""]
    if unread:
        md += [unread, ""]
    elif not parity["takeovers_ref_only"]:
        md += ["None.", ""]
    else:
        md += ["| Site | Function | Kind | Phase | Target ordinal |", "|---|---|---|---|---|"]
        for t in parity["takeovers_ref_only"]:
            fn = t["func_name"] or t["func"] or ""
            md.append(f"| {t['site']} | {_cell(fn)} | {t['kind']} | {_cell(t['phase'])} | {_cell(t['target_ord'])} |")
        md.append("")

    md += ["## Ours only", ""]
    if unread:
        md += [unread, ""]
    else:
        ours_only = [s for s in sites["sites"] if s["verdict"] == "ours_only"]
        if not ours_only:
            md += ["None.", ""]
        else:
            md += ["| Site | Function | Kind | Phase |", "|---|---|---|---|"]
            for s in ours_only:
                by = s["by"].get(ours) or {}
                md.append(f"| {s['site']} | {_cell(s.get('func_name') or s.get('func'))} | {s['kind']} | "
                          f"{_cell(by.get('phase'))} |")
            md.append("")

    gaps = _gaps(rows)
    md += ["## Gaps that matter", "",
           "Mismatching and missing ordinals, and ordinals the reference takes over in tier 2, ranked by "
           "area weight × kind weight for offline single player and plugins.", "",
           "| Area | Weight | Why |", "|---|---|---|"]
    md += [f"| {a} | {w} | {why} |" for a, (w, why) in AREA_WEIGHTS.items()]
    md += ["", "Kind weights: " + ", ".join(f"{k} {w}" for k, w in GAP_KIND_WEIGHTS.items())
           + f"; unknown areas weigh {DEFAULT_AREA_WEIGHT}.", ""]
    if not gaps:
        md += ["No gaps found." if tiers["t3"] != NOT_RUN or tiers["t2"] != NOT_RUN else
               f"Tiers 2 and 3 {NOT_RUN}.", ""]
    else:
        md += ["| Rank | Ordinal | Name | Area | Kind | Score | Failing cases |", "|---|---|---|---|---|---|---|"]
        for i, g in enumerate(gaps[:GAPS], 1):
            md.append(f"| {i} | {g['ordinal']} | {_cell(g['name'])} | {_cell(g['area'])} | {g['kind']} | "
                      f"{g['score']} | {g['failing']} |")
        md.append("")

    md += [f"## Worst {WORST} mismatching ordinals", ""]
    bad = [r for r in rows if r["status"] in ("mismatch", "missing")]
    bad.sort(key=lambda r: (-sum(r["t3"]["by_status"].get(s, 0) for s in FAILING), r["ordinal"]))
    if tiers["t3"] == NOT_RUN:
        md += [f"Tier 3 {NOT_RUN}.", ""]
    elif not bad:
        md += ["None.", ""]
    else:
        md += ["| Ordinal | Name | Area | Class | Status | Cases | By status | Examples |",
               "|---|---|---|---|---|---|---|---|"]
        for r in bad[:WORST]:
            st = ", ".join(f"{k} {v}" for k, v in r["t3"]["by_status"].items())
            md.append(f"| {r['ordinal']} | {_cell(r['name'])} | {_cell(r['area'])} | {_cell(r['class'])} | "
                      f"{r['status']} | {r['t3']['cases']} | {st} | {', '.join(r['t3']['examples'])} |")
        md.append("")

    md += ["## Other cores", ""]
    if not others:
        md += ["None.", ""]
    else:
        md += ["| Core | Match | Differ | Opaque | n/a | Not tested | Reason |", "|---|---|---|---|---|---|---|"]
        for lbl in others:
            n: Counter = Counter()
            reasons = set()
            for r in rows:
                e = (r["t3"] or {}).get("others", {}).get(lbl)
                if e:
                    n[e["status"]] += 1
                    if e.get("reason"):
                        reasons.add(e["reason"])
            if sites and lbl in sites["na"]:
                reasons.add(sites["na"][lbl])
            md.append(f"| {lbl} | {n['match']} | {n['differ']} | {n[OPAQUE]} | {n['n/a']} | {n['untested']} | "
                      f"{_cell('; '.join(sorted(reasons)))} |")
        md.append("")

    md += ["## Volatile pages", ""]
    if sites is None:
        md += [f"Tier 2 {NOT_RUN}.", ""]
    else:
        for lbl, pages in sites["volatile_pages"].items():
            shown = ", ".join(pages[:20]) + (", …" if len(pages) > 20 else "")
            md.append(f"- `{lbl}`: {len(pages)}" + (f" ({shown})" if pages else ""))
        if not sites["volatile_pages"]:
            md.append("None.")
        md.append("")

    md += ["## Not tested, by reason", "", "| Reason | Ordinals |", "|---|---|"]
    for reason, n in sorted(Counter(r["untested_reason"] for r in rows if r["untested_reason"]).items(),
                            key=lambda kv: (-kv[1], kv[0])):
        md.append(f"| {reason} | {n} |")
    md.append("")

    md += ["## Per ordinal", "", "<details><summary>All ordinals</summary>", "",
           "| " + " | ".join(["Ordinal", "Name", "Area", "Class", "Tier 2", ours, *others]) + " |",
           "|" + "---|" * (6 + len(others))]
    for r in rows:
        t2 = r["t2"]["verdict"] if r["t2"] else NOT_RUN
        cells = [_display_other(r["t3"]["others"].get(lbl, {"status": "untested"})) if r["t3"] else NOT_RUN
                 for lbl in others]
        line = [r["ordinal"], r["name"], r["area"], r["class"], t2, _display_status(r), *cells]
        md.append("| " + " | ".join(_cell(c) for c in line) + " |")
    md += ["", "</details>", "", ps.headline_line(h), ""]
    return "\n".join(md)
