"""Tests for the schema-v2 validator. Synthetic sections only; no image is read."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("validate_manifest", HERE / "validate_manifest.py")
vm = importlib.util.module_from_spec(_spec)
sys.modules["validate_manifest"] = vm
_spec.loader.exec_module(vm)


def digest(text: str) -> str:
    return hashlib.sha256(text.encode()).hexdigest()


def section(entries: str, key: str = "example-x64", sha: str | None = None, build: bool = True) -> str:
    lines = ["schema_version = 2", "", "[image]", f'key = "{key}"']
    if sha:
        lines.append(f'sha256 = "{sha}"')
    if build:
        lines += ["", "[build]", "time_date_stamp = 0x00000001", "size_of_image = 0x00010000"]
    return "\n".join(lines) + "\n" + entries


def entry(name: str, side: str = "client", extra: str = "", length: int = 24, rva: int = 0x1000) -> str:
    return (f'\n[[entry]]\nname = "{name}"\nside = "{side}"\nrva = 0x{rva:08x}\nlength = {length}\n'
            f'sha256 = "{digest(name)}"\n{extra}')


class ValidatorTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def write(self, name: str, text: str) -> Path:
        path = self.dir / name
        path.write_text(text, encoding="utf-8")
        return path

    def test_scanner_shaped_section_is_valid(self) -> None:
        mask = "ff" * 8 + "00" * 4 + "ff" * 12
        path = self.write("core.toml", section(entry("frame_update", extra=f'mask = "{mask}"\n')))
        report = vm.validate(path)
        self.assertTrue(report.ok, report.errors)
        self.assertEqual(report.entries, {"frame_update": "core"})

    def test_directory_merges_sections(self) -> None:
        self.write("boot.toml", section(entry("attach_site")))
        self.write("core.toml", section(entry("frame_site") + entry("ui_site", rva=0x2000)))
        (self.dir / "README.txt").write_text("ignored", encoding="utf-8")
        report = vm.validate(self.dir)
        self.assertTrue(report.ok, report.errors)
        self.assertEqual(sorted(report.entries), ["attach_site", "frame_site", "ui_site"])

    def test_duplicate_name_across_sections_fails(self) -> None:
        self.write("boot.toml", section(entry("same")))
        self.write("core.toml", section(entry("same")))
        self.assertFalse(vm.validate(self.dir).ok)

    def test_sections_must_share_identity(self) -> None:
        self.write("boot.toml", section(entry("a"), sha=digest("img")))
        self.write("core.toml", section(entry("b"), sha=digest("other")))
        self.assertFalse(vm.validate(self.dir).ok)
        self.write("core.toml", section(entry("b"), key="other-key", sha=digest("img")))
        self.assertFalse(vm.validate(self.dir).ok)

    def test_sha256_may_be_absent_in_some_sections(self) -> None:
        self.write("boot.toml", section(entry("a"), sha=digest("img")))
        self.write("core.toml", section(entry("b")))
        self.assertTrue(vm.validate(self.dir).ok)

    def test_empty_build_table_fails(self) -> None:
        path = self.write("core.toml", section(entry("a"), build=False).replace("[image]", "[build]\n\n[image]"))
        self.assertFalse(vm.validate(path).ok)

    def test_fakegame_path_needs_adjacent_components(self) -> None:
        nested = self.dir / "manifests" / "fakegame"
        nested.mkdir(parents=True)
        self.assertTrue(vm._under_manifests_fakegame(nested / "core.toml"))
        other = self.dir / "manifests" / "x" / "fakegame"
        other.mkdir(parents=True)
        self.assertFalse(vm._under_manifests_fakegame(other / "core.toml"))
        (nested / "core.toml").write_text(section(entry("site_frame", side="client")), encoding="utf-8")
        self.assertFalse(vm.validate(nested).ok)  # implied --fakegame

    def test_sections_must_share_build(self) -> None:
        self.write("boot.toml", section(entry("a")))
        self.write("core.toml", section(entry("b")).replace("0x00010000", "0x00020000"))
        self.assertFalse(vm.validate(self.dir).ok)

    def test_hash_only_rules(self) -> None:
        bad = [
            entry("raw", extra='bytes = "4889e5"\n'),        # unknown key: raw bytes
            entry("upper").replace(digest("upper"), digest("upper").upper()),
            entry("short", extra='mask = "ffff"\n'),          # mask length
            entry("odd", extra='mask = "' + "fe" * 24 + '"\n'),  # not 00/ff
            entry("thin", extra='mask = "' + "ff" * 7 + "00" * 17 + '"\n'),  # < 8 kept
            entry("tiny", length=4),
            entry("side", side="server"),
            entry("kind", extra='kind = "data"\n'),
            entry("wrap", rva=0xFFFFFFF0),
            entry("bad name!"),
        ]
        for text in bad:
            with self.subTest(text=text.splitlines()[2]):
                path = self.write("core.toml", section(text))
                self.assertFalse(vm.validate(path).ok)

    def test_header_rules(self) -> None:
        for text in (
            section(entry("a")).replace("schema_version = 2", "schema_version = 1"),
            section(entry("a")).replace('[image]\nkey = "example-x64"', ""),
            section(entry("a")) + '\n[sites]\nname = "legacy"\n',
            section(entry("a"), sha="ABC"),
            section(entry("a")).replace("size_of_image = 0x00010000", ""),
        ):
            path = self.write("core.toml", text)
            self.assertFalse(vm.validate(path).ok)

    def test_section_stem_rule(self) -> None:
        path = self.write("Core-1.toml", section(entry("a")))
        self.assertFalse(vm.validate(path).ok)

    def test_slots(self) -> None:
        path = self.write("core.toml", section(entry("table_slot", length=8, extra='kind = "pointer_slot"\nmask = "0000000000000000"\n')))
        report = vm.validate(path)
        self.assertTrue(report.ok, report.errors)
        self.assertTrue(report.warnings)
        path = self.write("core.toml", section(entry("iat", length=16, extra='kind = "iat_slot"\n')))
        self.assertFalse(vm.validate(path).ok)

    def test_fakegame_requires_fakegame_side(self) -> None:
        path = self.write("core.toml", section(entry("site_frame", side="client")))
        self.assertFalse(vm.validate(path, fakegame=True).ok)
        path = self.write("core.toml", section(entry("site_frame", side="fakegame")))
        self.assertTrue(vm.validate(path, fakegame=True).ok)

    def test_empty_directory_fails(self) -> None:
        self.assertFalse(vm.validate(self.dir).ok)

    def test_cli_exit_codes(self) -> None:
        good = self.write("core.toml", section(entry("a")))
        self.assertEqual(vm.main([str(good)]), 0)
        self.write("core.toml", section(entry("a", side="nope")))
        self.assertEqual(vm.main([str(good)]), 1)
        self.assertEqual(vm.main([]), 2)

    def test_json_schema_matches_validator_keys(self) -> None:
        schema = json.loads((HERE / "schema-v2.json").read_text(encoding="utf-8"))
        props = schema["properties"]
        self.assertEqual(set(props), vm.TOP_KEYS)
        self.assertEqual(set(props["image"]["properties"]), vm.IMAGE_KEYS)
        self.assertEqual(set(props["build"]["properties"]), vm.BUILD_KEYS)
        item = props["entry"]["items"]
        self.assertEqual(set(item["properties"]), vm.ENTRY_KEYS)
        self.assertEqual(tuple(item["required"]), vm.ENTRY_REQUIRED)
        self.assertEqual(tuple(item["properties"]["side"]["enum"]), vm.SIDES)
        self.assertEqual(tuple(item["properties"]["kind"]["enum"]), vm.KINDS)


if __name__ == "__main__":
    unittest.main()
