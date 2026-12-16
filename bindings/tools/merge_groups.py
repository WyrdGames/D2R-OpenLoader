#!/usr/bin/env python3
"""Merge the PV-BIND lane fragments (groups/*.toml, g00_base first) into the single binding table d2r-91923-clean.toml."""

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

VALUE_KEYS = ("kind", "rva", "value", "host", "policy")
GROUPS_RE = re.compile(r'^groups = \[.*\]$')
GROUP_ID_RE = re.compile(r'^[A-Za-z0-9_-]+$')
RESTRICTED_COMMENT_RE = re.compile(
    r"d2rcore|slot\s+dump|live-slots|slot\+8|\bslot\s+S[0-9a-f]+|bindings/evidence/",
    re.IGNORECASE,
)


def keep_comment(line):
    return not (line.lstrip().startswith("#") and RESTRICTED_COMMENT_RE.search(line))


def load_evidence_group(evidence_dir, group, cache, errors):
    if group in cache:
        return cache[group]
    path = evidence_dir / f"{group}.evidence.toml"
    if not path.is_file():
        errors.append(f"missing evidence file {path}")
        cache[group] = {}
        return cache[group]
    data = tomllib.loads(path.read_text(encoding="utf-8"))
    if data.get("schema") != "olp-evidence/1" or data.get("group") != group or not isinstance(data.get("evidence"), dict):
        errors.append(f"{path.name}: expected schema='olp-evidence/1', group='{group}', and [evidence] table")
        cache[group] = {}
        return cache[group]
    cache[group] = data["evidence"]
    return cache[group]


def split_file(path):
    """Returns (image table or None, [(leading comment/blank lines, block lines)]); skips header and trailing comments."""
    lines = path.read_text(encoding="utf-8").splitlines()
    i = 0
    while i < len(lines) and lines[i].startswith("#"):
        i += 1
    image_lines, items, pending = [], [], []
    block = None
    in_image = False
    for line in lines[i:]:
        if line.startswith("schema = "):
            continue
        if line == "[image]":
            in_image = True
            image_lines.append(line)
            continue
        if in_image:
            if line.strip():
                image_lines.append(line)
                continue
            in_image = False
        if line in ("[[binding]]", "[[stub]]"):
            block = [line]
            items.append((pending, block))
            pending = []
        elif block is not None and line.strip() and not line.startswith("#"):
            block.append(line)
        else:
            block = None
            pending.append(line)
    image = tomllib.loads("\n".join(image_lines))["image"] if image_lines else None
    return image, items


def strip_blank_edges(lines):
    while lines and not lines[0].strip():
        lines = lines[1:]
    while lines and not lines[-1].strip():
        lines = lines[:-1]
    return lines


def main():
    bindings_dir = Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser()
    ap.add_argument("--groups", default=str(bindings_dir / "groups"), help="folder of lane fragments; g00_base.toml must exist")
    ap.add_argument("--meta", help="optional image/IMAGE_META.json of the image the host maps (defaults to [image] in g00_base.toml)")
    ap.add_argument("--evidence", help="folder of restricted <group>.evidence.toml files (default: <groups>/../evidence if present)")
    ap.add_argument("--source-image-key", help="allow fragment [image] key to match this key when emitting for a sibling image")
    ap.add_argument("--out", default=str(bindings_dir / "d2r-91923-clean.toml"), help="output merged binding table path")
    args = ap.parse_args()

    evidence_dir = Path(args.evidence) if args.evidence else (Path(args.groups).resolve().parent / "evidence")
    if not args.evidence and not evidence_dir.is_dir():
        evidence_dir = None
    evidence_cache = {}

    files = sorted(Path(args.groups).glob("*.toml"))
    if not files or files[0].name != "g00_base.toml":
        sys.exit("error: groups/g00_base.toml must sort first")

    if args.meta:
        meta = json.loads(Path(args.meta).read_text(encoding="utf-8"))
        pe = meta["pe"]
        identity = {
            "key": meta["image_key"],
            "time_date_stamp": int(pe["time_date_stamp"], 16),
            "size_of_image": int(pe["size_of_image"], 16),
            "image_base": int(pe["image_base"], 16),
        }
        if not meta.get("valid") or meta.get("layout") != "file":
            sys.exit("error: IMAGE_META.json is not a valid file-layout image")
    else:
        base_image, _ = split_file(files[0])
        if not isinstance(base_image, dict) or not all(
            k in base_image for k in ("key", "time_date_stamp", "size_of_image", "image_base")
        ):
            sys.exit("error: groups/g00_base.toml must define complete [image] metadata when --meta is omitted")
        identity = {
            "key": base_image["key"],
            "time_date_stamp": int(base_image["time_date_stamp"]),
            "size_of_image": int(base_image["size_of_image"]),
            "image_base": int(base_image["image_base"]),
        }

    first = {}
    out_sections = []
    errors, merged = [], 0
    olpatch_sha256 = None
    expected_frag_key = args.source_image_key or identity["key"]
    for path in files:
        image, items = split_file(path)
        if image is not None and image.get("key") != expected_frag_key:
            errors.append(f"{path.name}: [image] key {image.get('key')!r} is not {expected_frag_key!r}")
        if path.name == "g00_base.toml":
            if image is not None and "olpatch_sha256" in image:
                sha_val = image["olpatch_sha256"]
                if not isinstance(sha_val, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", sha_val):
                    errors.append(f"{path.name}: [image].olpatch_sha256 must be 64 hex characters")
                else:
                    olpatch_sha256 = sha_val
            extra_keys = set(image or ()) - (set(identity) | {"olpatch_sha256"})
            if extra_keys:
                errors.append(f"{path.name}: unexpected [image] keys {sorted(extra_keys)}")
            elif args.source_image_key:
                if (image is None or image.get("time_date_stamp") != identity["time_date_stamp"]
                        or image.get("image_base") != identity["image_base"]):
                    errors.append(f"{path.name}: [image] stamp/base differs from {Path(args.meta).name}")
            elif image is None or {k: image.get(k) for k in identity} != identity:
                errors.append(f"{path.name}: [image] differs from IMAGE_META.json")
        body = []
        for lead, block in items:
            entry = tomllib.loads("\n".join(block[1:]))
            entry["_table"] = block[0]
            name = entry["name"]
            if block[0] == "[[binding]]":
                has_ev = "evidence" in entry
                has_ref = "evidence_ref" in entry
                if has_ev == has_ref:
                    errors.append(f"{path.name}: {name} must have exactly one of evidence or evidence_ref")
                    continue
                if has_ev:
                    if not isinstance(entry["evidence"], str) or not entry["evidence"]:
                        errors.append(f"{path.name}: {name} evidence must be a non-empty string")
                        continue
                else:
                    ref = entry["evidence_ref"]
                    if not isinstance(ref, str) or ":" not in ref:
                        errors.append(f"{path.name}: {name} evidence_ref must be '<group>:{name}'")
                        continue
                    ref_group, ref_name = ref.split(":", 1)
                    if not GROUP_ID_RE.match(ref_group) or ref_name != name:
                        errors.append(f"{path.name}: {name} evidence_ref {ref!r} must be '<group>:{name}'")
                        continue
                    if evidence_dir is not None:
                        ev_map = load_evidence_group(evidence_dir, ref_group, evidence_cache, errors)
                        if not isinstance(ev_map.get(name), str) or not ev_map[name]:
                            errors.append(f"{path.name}: {name} missing from {ref_group}.evidence.toml")
                            continue
                if "rva" in entry:
                    rva = entry["rva"]
                    if not isinstance(rva, int) or isinstance(rva, bool) or rva <= 0 or rva >= identity["size_of_image"]:
                        errors.append(f"{path.name}: {name} rva must be a positive integer below size_of_image")
                        continue
                if "value" in entry:
                    val = entry["value"]
                    if not isinstance(val, int) or isinstance(val, bool):
                        errors.append(f"{path.name}: {name} value must be an integer")
                        continue
                    if entry.get("kind") == "const" and val < 0:
                        errors.append(f"{path.name}: {name} const value must be non-negative")
                        continue
                    if entry.get("kind") == "field" and not (-(1 << 31) < val <= (1 << 31) - 1):
                        errors.append(f"{path.name}: {name} field value must fit (INT32_MIN, INT32_MAX]")
                        continue
            if name in first:
                prev_entry, prev_block, prev_file = first[name]
                same = prev_entry["_table"] == entry["_table"] and all(
                    prev_entry.get(k) == entry.get(k) for k in VALUE_KEYS)
                if not same:
                    errors.append(f"{name}: {path.name} conflicts with {prev_file}")
                    continue
                union = sorted(set(prev_entry.get("groups", [])) | set(entry.get("groups", [])))
                if union != sorted(prev_entry.get("groups", [])):
                    idx = next(k for k, l in enumerate(prev_block) if GROUPS_RE.match(l))
                    prev_block[idx] = "groups = [" + ", ".join(f'"{g}"' for g in union) + "]"
                    prev_entry["groups"] = union
                merged += 1
                body.extend(l for l in lead if l.startswith("#") and keep_comment(l))
                continue
            first[name] = (entry, block, path.name)
            body.extend(l for l in lead if keep_comment(l))
            body.append(block)
        out_sections.append((path.name, body))

    if errors:
        for e in errors:
            print("error:", e, file=sys.stderr)
        return 1

    stamp = first.get("game.const.expected_build_stamp")
    if stamp is None or stamp[0].get("value") != identity["time_date_stamp"]:
        print("error: game.const.expected_build_stamp must equal the image TimeDateStamp", file=sys.stderr)
        return 1

    out = [
        f"# PRIVATE PV-BIND binding table for image key {identity['key']}. Generated by tools/merge_groups.py from groups/*.toml; "
        "do not edit. Schema and evidence key in README.md.",
        "",
        'schema = "olp-bindings/1"',
        "",
        "[image]",
        f'key = "{identity["key"]}"',
        f"time_date_stamp = 0x{identity['time_date_stamp']:08x}",
        f"size_of_image = 0x{identity['size_of_image']:08x}",
        f"image_base = 0x{identity['image_base']:x}",
    ]
    if olpatch_sha256 is not None:
        out.append(f'olpatch_sha256 = "{olpatch_sha256}"')
    for name, body in out_sections:
        flat = []
        for part in body:
            flat.extend(part if isinstance(part, list) else [part])
        flat = strip_blank_edges(flat)
        if not flat:
            continue
        out += ["", "", f"# ════ groups/{name} " + "═" * max(4, 60 - len(name)), ""]
        prev_blank = False
        for line in flat:
            blank = not line.strip()
            if not (blank and prev_blank):
                out.append(line)
            prev_blank = blank
    Path(args.out).write_text("\n".join(out) + "\n", encoding="utf-8")

    bindings = sum(1 for e, _, _ in first.values() if e["_table"] == "[[binding]]")
    stubs = len(first) - bindings
    print(f"merged {len(files)} fragments: {len(first)} entries ({bindings} bindings, {stubs} stubs), "
          f"{merged} identical duplicates folded, 0 conflicts")
    return 0


if __name__ == "__main__":
    sys.exit(main())
