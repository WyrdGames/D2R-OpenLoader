"""Static loader-parity surface diff from PE headers only (exports, imports, version info, sections, hashes).

Compares reference loader cores and the game image that imports them against our compat core's per-ordinal
classification. No code is read or disassembled. Output for real inputs stays private: --out-dir must lie
outside this repository.

Paths come from flags or, when a flag is absent, from the environment:
  OL_PARITY_CORES        NAME=PATH entries joined by os.pathsep (reference cores)
  OL_PARITY_IMAGE        game image whose import table names the cores
  OL_PARITY_IMAGE_FILE   optional on-disk game executable (identity and version only)
  OL_PARITY_EXTRA        extra binaries joined by os.pathsep (summarised for composition)
  OL_PARITY_OURS         our core's per-ordinal TSV: ordinal, name, group, area, class (a/b/c/d), ...
  OL_PARITY_OUT          output directory
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from collections import Counter
from pathlib import Path

from pe_surface import PeError, Surface, read_surface

REPO = Path(__file__).resolve().parents[2]
CLASS_NAMES = {"a": "real", "b": "forwarded", "c": "stub", "d": "unbound"}
CLASS_ORDER = ["real", "forwarded", "stub", "unbound", "missing"]
UNMAPPED = "unmapped"


def load_ours(path: Path) -> dict[int, dict]:
    rows: dict[int, dict] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) < 5:
            raise ValueError(f"{path}: expected at least 5 columns, got {len(cols)}: {line!r}")
        ordinal, name, group, area, cls = cols[:5]
        if cls not in CLASS_NAMES:
            raise ValueError(f"{path}: unknown class {cls!r} for ordinal {ordinal}")
        rows[int(ordinal)] = {"ordinal": int(ordinal), "name": name, "group": group, "area": area,
                              "class": CLASS_NAMES[cls]}
    return rows


def _match(ours: dict[int, dict], by_name: dict[str, dict], ordinal: int | None, name: str | None) -> dict | None:
    if ordinal is not None and ordinal in ours:
        return ours[ordinal]
    if name and name in by_name:
        return by_name[name]
    return None


def _entry(ours, by_name, ordinal, name, forwarder=None) -> dict:
    hit = _match(ours, by_name, ordinal, name)
    row = {"ordinal": ordinal, "name": name}
    if forwarder:
        row["forwarder"] = forwarder
    if hit:
        row.update(ours_name=hit["name"], group=hit["group"], area=hit["area"], **{"class": hit["class"]})
        row["name_differs"] = bool(name) and name != hit["name"]
    else:
        row.update(area=UNMAPPED, **{"class": "missing"})
    return row


def _tally(rows: list[dict]) -> dict:
    classes = Counter(r["class"] for r in rows)
    areas: dict[str, Counter] = {}
    groups: dict[str, Counter] = {}
    for r in rows:
        areas.setdefault(r["area"], Counter())[r["class"]] += 1
        groups.setdefault(r.get("group", UNMAPPED), Counter())[r["class"]] += 1
    return {
        "total": len(rows),
        "classes": {c: classes.get(c, 0) for c in CLASS_ORDER},
        "areas": {a: {c: n.get(c, 0) for c in CLASS_ORDER} | {"total": sum(n.values())}
                  for a, n in sorted(areas.items(), key=lambda kv: -sum(kv[1].values()))},
        "groups": {g: {c: n.get(c, 0) for c in CLASS_ORDER} | {"total": sum(n.values())}
                   for g, n in sorted(groups.items(), key=lambda kv: -sum(kv[1].values()))},
        "name_differs": sum(1 for r in rows if r.get("name_differs")),
    }


def identity(s: Surface) -> dict:
    named = sum(1 for e in s.exports if e.name)
    return {
        "path": s.path, "file": Path(s.path).name, "size": s.size, "sha256": s.sha256,
        "machine": f"{s.machine:#x}", "pe32_plus": s.pe32_plus, "kind": "dll" if s.is_dll else "exe",
        "timestamp": s.timestamp, "export_timestamp": s.export_timestamp, "export_dll_name": s.export_dll_name,
        "pdb_path": s.pdb_path, "version_fixed": s.version_fixed, "version_strings": s.version_strings,
        "sections": [{"name": x.name, "virtual_size": x.virtual_size, "raw_size": x.raw_size,
                      "characteristics": f"{x.characteristics:#010x}"} for x in s.sections],
        "exports": {"total": len(s.exports), "named": named, "noname": len(s.exports) - named,
                    "forwarders": sum(1 for e in s.exports if e.forwarder)},
        "import_dlls": {d: len(s.imports_from(d)) for d in s.import_dlls()},
    }


def _core_names(s: Surface, label: str) -> set[str]:
    names = {Path(s.path).name.lower(), label.lower()}
    if s.export_dll_name:
        names.add(s.export_dll_name.lower())
    return names


def compare_cores(a: Surface, b: Surface) -> dict:
    ea = {e.ordinal: e for e in a.exports}
    eb = {e.ordinal: e for e in b.exports}
    na = {e.name: e for e in a.exports if e.name}
    nb = {e.name: e for e in b.exports if e.name}
    same_ord = set(ea) & set(eb)
    same_pair = sum(1 for o in same_ord if ea[o].name == eb[o].name)
    moved = sorted(n for n in set(na) & set(nb) if na[n].ordinal != nb[n].ordinal)
    fa = {(e.ordinal, e.name, e.forwarder) for e in a.exports if e.forwarder}
    fb = {(e.ordinal, e.name, e.forwarder) for e in b.exports if e.forwarder}
    da, db = set(map(str.lower, a.import_dlls())), set(map(str.lower, b.import_dlls()))
    return {
        "a": Path(a.path).name, "b": Path(b.path).name,
        "identical_file": a.sha256 == b.sha256,
        "ordinals_common": len(same_ord), "ordinals_only_a": len(set(ea) - set(eb)),
        "ordinals_only_b": len(set(eb) - set(ea)),
        "ordinal_and_name_equal": same_pair,
        "names_common": len(set(na) & set(nb)),
        "names_only_a": sorted(set(na) - set(nb)), "names_only_b": sorted(set(nb) - set(na)),
        "names_on_other_ordinal": moved,
        "noname_ordinals_common": sum(1 for o in same_ord if not ea[o].name and not eb[o].name),
        "forwarders_equal": fa == fb, "forwarders_a": len(fa), "forwarders_b": len(fb),
        "import_dlls_only_a": sorted(da - db), "import_dlls_only_b": sorted(db - da),
        "import_names_common": len({(i.dll.lower(), i.name, i.ordinal) for i in a.imports}
                                   & {(i.dll.lower(), i.name, i.ordinal) for i in b.imports}),
        "imports_a": len(a.imports), "imports_b": len(b.imports),
        "section_names_a": [x.name for x in a.sections], "section_names_b": [x.name for x in b.sections],
    }


def build(cores: dict[str, Surface], image: Surface | None, image_file: Surface | None,
          extras: list[Surface], ours: dict[int, dict]) -> dict:
    by_name = {r["name"]: r for r in ours.values()}
    report: dict = {"ours": {"total": len(ours), "classes": dict(Counter(r["class"] for r in ours.values()))},
                    "cores": {}, "image": None, "compositions": [], "extras": [identity(x) for x in extras]}
    for label, core in cores.items():
        rows = [_entry(ours, by_name, e.ordinal, e.name, e.forwarder) for e in sorted(core.exports,
                                                                                    key=lambda e: e.ordinal)]
        ref_ords = {e.ordinal for e in core.exports}
        ref_names = {e.name for e in core.exports if e.name}
        extra_ours = sorted(o for o, r in ours.items() if o not in ref_ords and r["name"] not in ref_names)
        report["cores"][label] = {"identity": identity(core), "summary": _tally(rows), "exports": rows,
                                  "ours_not_in_reference": [ours[o] for o in extra_ours]}
    if image is not None:
        img: dict = {"identity": identity(image), "file_identity": identity(image_file) if image_file else None,
                     "import_dlls": {d: len(image.imports_from(d)) for d in image.import_dlls()}, "by_core": {}}
        for label, core in cores.items():
            names = _core_names(core, label)
            imps = [i for i in image.imports if i.dll.lower() in names]
            ce_ord = {e.ordinal: e for e in core.exports}
            ce_name = {e.name: e for e in core.exports if e.name}
            rows = []
            for i in imps:
                row = _entry(ours, by_name, i.ordinal, i.name)
                row["dll"] = i.dll
                row["resolves_in_reference"] = (i.ordinal in ce_ord) if i.ordinal is not None else (i.name in ce_name)
                rows.append(row)
            img["by_core"][label] = {"dll_names": sorted({i.dll for i in imps}), "summary": _tally(rows),
                                     "unresolved_in_reference": sum(1 for r in rows if not r["resolves_in_reference"]),
                                     "imports": rows}
        report["image"] = img
    labels = list(cores)
    for i, la in enumerate(labels):
        for lb in labels[i + 1:]:
            report["compositions"].append({"a_label": la, "b_label": lb} | compare_cores(cores[la], cores[lb]))
    return report


def _class_row(counts: dict) -> str:
    return " | ".join(str(counts.get(c, 0)) for c in CLASS_ORDER)


def _area_table(summary: dict, key: str = "areas") -> list[str]:
    if not summary["total"]:
        return ["None."]
    out = [f"| {key[:-1].capitalize()} | " + " | ".join(CLASS_ORDER) + " | total |",
           "|---|" + "---:|" * (len(CLASS_ORDER) + 1)]
    for area, counts in summary[key].items():
        out.append(f"| {area} | {_class_row(counts)} | {counts['total']} |")
    return out


def _ident_lines(ident: dict) -> list[str]:
    v = ident["version_strings"]
    ver = ", ".join(f"{k}={v[k]}" for k in ("ProductName", "FileDescription", "FileVersion", "InternalName",
                                            "OriginalFilename", "CompanyName") if v.get(k)) or "none"
    e = ident["exports"]
    return [f"- `{ident['file']}`: {ident['size']:,} bytes, sha256 `{ident['sha256']}`, PE timestamp "
            f"`{ident['timestamp']:#x}`, export name `{ident['export_dll_name']}`, PDB `{ident['pdb_path']}`",
            f"  - version resource: {ver}",
            f"  - exports {e['total']} ({e['named']} named, {e['noname']} NONAME, {e['forwarders']} forwarders); "
            f"sections {', '.join(s['name'] for s in ident['sections'])}",
            f"  - imports from {len(ident['import_dlls'])} DLLs: "
            + ", ".join(f"{d} {n}" for d, n in ident["import_dlls"].items())]


def render_md(rep: dict) -> str:
    md = ["# Loader parity: static surface diff", "",
          "PE headers only: export and import tables, version resources, section headers, file hashes. "
          "Classes for our core come verbatim from the per-ordinal coverage TSV "
          "(real = a, forwarded = b, stub = c, unbound = d); `missing` = the reference has it, our core does not. "
          f"Exports and imports our core lacks are in area `{UNMAPPED}`.", "", "## Headline", ""]
    md.append(f"Our core: {rep['ours']['total']} exports.")
    md.append("")
    md += ["| Surface | total | " + " | ".join(CLASS_ORDER) + " | name differs |",
           "|---|---:|" + "---:|" * (len(CLASS_ORDER) + 1)]
    for label, c in rep["cores"].items():
        s = c["summary"]
        md.append(f"| {label} exports | {s['total']} | {_class_row(s['classes'])} | {s['name_differs']} |")
    if rep["image"]:
        for label, b in rep["image"]["by_core"].items():
            s = b["summary"]
            md.append(f"| image imports from {label} ({', '.join(b['dll_names']) or 'none'}) | {s['total']} | "
                      f"{_class_row(s['classes'])} | {s['name_differs']} |")
    md.append("")
    for comp in rep["compositions"]:
        md += [f"## Composition: {comp['a_label']} vs {comp['b_label']}", "",
               f"- identical file: {comp['identical_file']}",
               f"- ordinals: {comp['ordinals_common']} common, {comp['ordinals_only_a']} only in {comp['a']}, "
               f"{comp['ordinals_only_b']} only in {comp['b']}; {comp['ordinal_and_name_equal']} with equal "
               f"ordinal and name ({comp['noname_ordinals_common']} of them NONAME in both)",
               f"- names: {comp['names_common']} common, {len(comp['names_only_a'])} only in {comp['a']}, "
               f"{len(comp['names_only_b'])} only in {comp['b']}, {len(comp['names_on_other_ordinal'])} on another ordinal",
               f"- forwarders: {comp['forwarders_a']} vs {comp['forwarders_b']}, identical set: {comp['forwarders_equal']}",
               f"- imports: {comp['imports_a']} vs {comp['imports_b']} entries, {comp['import_names_common']} common; "
               f"DLLs only in {comp['a']}: {', '.join(comp['import_dlls_only_a']) or 'none'}; "
               f"only in {comp['b']}: {', '.join(comp['import_dlls_only_b']) or 'none'}",
               f"- sections: {', '.join(comp['section_names_a'])} vs {', '.join(comp['section_names_b'])}", ""]
        if comp["names_only_a"]:
            md += [f"Names only in {comp['a']}: " + ", ".join(f"`{n}`" for n in comp["names_only_a"]), ""]
        if comp["names_only_b"]:
            md += [f"Names only in {comp['b']}: " + ", ".join(f"`{n}`" for n in comp["names_only_b"]), ""]
        if comp["names_on_other_ordinal"]:
            md += ["Names on another ordinal: " + ", ".join(f"`{n}`" for n in comp["names_on_other_ordinal"]), ""]
    md += ["## Identities", ""]
    for label, c in rep["cores"].items():
        md += [f"Core `{label}`:"] + _ident_lines(c["identity"]) + [""]
    if rep["image"]:
        md += ["Game image (import source):"] + _ident_lines(rep["image"]["identity"]) + [""]
        if rep["image"]["file_identity"]:
            md += ["Game executable on disk:"] + _ident_lines(rep["image"]["file_identity"]) + [""]
    for x in rep["extras"]:
        md += ["Extra:"] + _ident_lines(x) + [""]
    for label, c in rep["cores"].items():
        md += [f"## {label}: exports per area", ""] + _area_table(c["summary"]) + [""]
        md += ["Per group of our core:", ""] + _area_table(c["summary"], "groups") + [""]
        missing = [r for r in c["exports"] if r["class"] == "missing"]
        if missing:
            md += [f"Missing in our core ({len(missing)}): "
                   + ", ".join(f"`{r['ordinal']} {r['name'] or '(noname)'}`" for r in missing), ""]
        if c["ours_not_in_reference"]:
            md += [f"In our core but not in {label} ({len(c['ours_not_in_reference'])}): "
                   + ", ".join(f"`{r['ordinal']} {r['name']}`" for r in c["ours_not_in_reference"]), ""]
    if rep["image"]:
        for label, b in rep["image"]["by_core"].items():
            md += [f"## Image imports from {label}: per area", "",
                   f"Unresolved in {label} itself: {b['unresolved_in_reference']}.", ""] + _area_table(b["summary"]) + [""]
            md += ["Per group of our core:", ""] + _area_table(b["summary"], "groups") + [""]
    return "\n".join(md) + "\n"


def _inside_repo(path: Path) -> bool:
    try:
        path.resolve().relative_to(REPO)
        return True
    except ValueError:
        return False


def _split(value: str | None) -> list[str]:
    return [v for v in (value or "").split(os.pathsep) if v]


def main(argv: list[str] | None = None) -> int:
    env = os.environ
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--core", action="append", metavar="NAME=PATH", help="reference core (repeatable)")
    ap.add_argument("--image", default=env.get("OL_PARITY_IMAGE"))
    ap.add_argument("--image-file", default=env.get("OL_PARITY_IMAGE_FILE"))
    ap.add_argument("--extra", action="append", metavar="PATH")
    ap.add_argument("--ours", default=env.get("OL_PARITY_OURS"))
    ap.add_argument("--out-dir", default=env.get("OL_PARITY_OUT"))
    args = ap.parse_args(argv)
    core_specs = args.core or _split(env.get("OL_PARITY_CORES"))
    extras = args.extra or _split(env.get("OL_PARITY_EXTRA"))
    if not core_specs or not args.ours or not args.out_dir:
        ap.error("need at least one --core, plus --ours and --out-dir (or the OL_PARITY_* variables)")
    out = Path(args.out_dir)
    if _inside_repo(out):
        print(f"refusing to write inside the repository: {out}", file=sys.stderr)
        return 2
    try:
        cores = {}
        for spec in core_specs:
            label, sep, path = spec.partition("=")
            if not sep or not label or not path:
                ap.error(f"--core expects NAME=PATH, got {spec!r}")
            cores[label] = read_surface(path)
        image = read_surface(args.image) if args.image else None
        image_file = read_surface(args.image_file) if args.image_file else None
        extra = [read_surface(p) for p in extras]
        ours = load_ours(Path(args.ours))
    except (OSError, PeError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    rep = build(cores, image, image_file, extra, ours)
    out.mkdir(parents=True, exist_ok=True)
    (out / "surface.json").write_text(json.dumps(rep, indent=1) + "\n", encoding="utf-8")
    (out / "surface.md").write_text(render_md(rep), encoding="utf-8")
    print(f"wrote {out / 'surface.json'} and {out / 'surface.md'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
