"""manifest_validate tests. Synthetic manifests in a temporary directory only; no image is read."""

import contextlib
import importlib.util
import io
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

import manifest_validate as mv

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
SHA = "ab" * 32
OTHER_SHA = "cd" * 32
ZERO = "0" * 64


def hex_run(count, sep=" ", start=0x41):
    """A run of byte-looking hex pairs, built at runtime so this file never holds one."""
    return sep.join(f"{(start + i) & 0xFF:02x}" for i in range(count))


def entry(name="site_a", side="fakegame", rva=0x1000, length=16, sha=SHA, **extra):
    fields = {"name": name, "side": side, "rva": rva, "length": length, "sha256": sha, **extra}
    lines = ["[[entry]]"]
    for key, value in fields.items():
        if value is None:
            continue
        if isinstance(value, bool):
            lines.append(f"{key} = {'true' if value else 'false'}")
        elif isinstance(value, int):
            lines.append(f"{key} = 0x{value:08x}" if key == "rva" else f"{key} = {value}")
        else:
            lines.append(f'{key} = "{value}"')
    return "\n".join(lines) + "\n"


def section(*entries, key="fakegame-test-x64", image_sha=None, build=None, head="", schema=2):
    lines = [head, f"schema_version = {schema}", "", "[image]", f'key = "{key}"']
    if image_sha:
        lines.append(f'sha256 = "{image_sha}"')
    if build:
        lines += ["", "[build]", f"time_date_stamp = 0x{build[0]:08x}", f"size_of_image = 0x{build[1]:08x}"]
    return "\n".join(lines) + "\n\n" + "\n".join(entries)


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = mv.main([str(item) for item in argv])
    return code, out.getvalue(), err.getvalue()


class Base(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(text, bytes):
            path.write_bytes(text)
        else:
            path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def check(self, text, name="core.toml", **options):
        return mv.validate([self.write(name, text)], mv.Options(**options))

    def rules(self, report, level=mv.ERROR):
        return {f.rule for f in report.findings if f.level == level}

    def assertValid(self, report):
        self.assertEqual(report.errors, [], "\n".join(map(str, report.errors)))

    def assertRule(self, report, rule, level=mv.ERROR):
        self.assertIn(rule, self.rules(report, level), "\n".join(map(str, report.findings)))


class StructureTest(Base):
    def test_minimal_valid_section(self):
        report = self.check(section(entry()))
        self.assertValid(report)
        self.assertEqual(report.warnings, [])
        self.assertEqual(len(report.manifests[0].sites), 1)

    def test_every_kind_and_optional_field(self):
        text = section(
            entry("fn", length=24, mask="ff" * 8 + "00" * 4 + "ff" * 12, notes="masked call target"),
            entry("iat", kind="iat_slot", rva=0x3000, length=8),
            entry("ptr", kind="pointer_slot", rva=0x3008, length=8, mask="00" * 8),
            entry("explicit_fn", kind="function", rva=0x2000, length=4096),
            image_sha=SHA, build=(1, 0x10000))
        report = self.check(text)
        self.assertValid(report)
        self.assertRule(report, "MV-MASK", mv.WARNING)  # fully masked pointer slot

    def test_schema_errors(self):
        cases = {
            "schema version": section(entry(), schema=1),
            "bool rva": section(entry(rva=None) + "rva = true\n"),
            "negative rva": section(entry(rva=None) + "rva = -1\n"),
            "big rva": section(entry(rva=0x100000000)),
            "zero length": section(entry(length=0)),
            "long length": section(entry(length=4097)),
            "bool length": section(entry(length=None) + "length = true\n"),
            "upper sha": section(entry(sha=SHA.upper())),
            "short sha": section(entry(sha=SHA[:-2])),
            "bad side": section(entry(side="server")),
            "bad kind": section(entry(kind="vtable")),
            "bad name": section(entry(name="../escape")),
            "long name": section(entry(name="n" * 65)),
            "missing sha": section(entry(sha=None)),
            "missing side": section(entry(side=None)),
            "mask length": section(entry(mask="ff" * 15)),
            "mask bytes": section(entry(mask="fe" * 16)),
            "mask upper": section(entry(mask="FF" * 16)),
            "too few kept": section(entry(mask="ff" * 7 + "00" * 9)),
            "short function": section(entry(length=7)),
            "slot length": section(entry(kind="iat_slot", length=16)),
            "past 4 GiB": section(entry(rva=0xFFFFFFF8, length=16)),
            "notes non-ascii": section(entry(notes="café")),
            "notes long": section(entry(notes="n" * 201)),
            "entry not array": section() + "entry = 3\n",
            "build keys": section(entry()) + "\n[build]\ntime_date_stamp = 1\n",
            "build type": section(entry()) + '\n[build]\ntime_date_stamp = 1\nsize_of_image = "x"\n',
            "no image": "schema_version = 2\n\n" + entry(),
            "bad image key": section(entry(), key="has space"),
            "bad image sha": section(entry(), image_sha="xyz"),
            "not toml": "schema_version = [\n",
        }
        for label, text in cases.items():
            with self.subTest(label):
                report = self.check(text)
                self.assertTrue(report.errors, f"{label} passed")

    def test_section_stem_rule(self):
        for name in ("Core.toml", "1core.toml", "core-x.toml", f"{'c' * 33}.toml"):
            with self.subTest(name):
                self.assertRule(self.check(section(entry()), name), "MV-SECTION")

    def test_empty_section_and_all_ff_mask_warn(self):
        self.assertRule(self.check(section()), "MV-EMPTY", mv.WARNING)
        report = self.check(section(entry(mask="ff" * 16)))
        self.assertValid(report)
        self.assertRule(report, "MV-MASK", mv.WARNING)

    def test_findings_point_at_the_offending_line(self):
        text = section(entry("first"), entry("second", side="server"))
        path = self.write("core.toml", text)
        report = mv.validate([path])
        expected = text.splitlines().index('side = "server"') + 1
        self.assertEqual([f.where for f in report.errors], [f"{path}:{expected}"])


class HashOnlyTest(Base):
    def test_raw_byte_keys_are_named_as_such(self):
        for key in ("bytes", "expected_bytes", "raw_bytes", "original_bytes", "pattern", "signature",
                    "prologue_bytes", "code", "text", "strings", "disasm", "hex", "data", "opcodes"):
            with self.subTest(key):
                self.assertRule(self.check(section(entry() + f'{key} = "x"\n')), "MV-RAWBYTES")

    def test_raw_keys_at_top_level_and_in_image(self):
        self.assertRule(self.check(section(entry(), head='bytes = "x"')), "MV-RAWBYTES")
        text = section(entry()).replace('key = "fakegame-test-x64"', 'key = "fakegame-test-x64"\ndump = "x"')
        self.assertRule(self.check(text), "MV-RAWBYTES")

    def test_other_unknown_keys(self):
        self.assertRule(self.check(section(entry() + "hook = true\n")), "MV-KEY")
        self.assertRule(self.check(section(entry(), head="image_key = \"x\"")), "MV-KEY")
        self.assertRule(self.check(section(entry()) + "[[sites]]\nname = \"x\"\n"), "MV-KEY")

    def test_byte_shaped_text_anywhere_fails(self):
        cases = {
            "spaced run in comment": f"# prologue {hex_run(8)}",
            "short run in comment": f"# {hex_run(4)}",
            "comma run": f"# {hex_run(6, ', ')}",
            "colon run": f"# {hex_run(6, ':')}",
            "0x list": "# " + ", ".join(f"0x{b:02x}" for b in range(0x41, 0x47)),
            "escaped": "# " + "".join(f"\\x{b:02x}" for b in range(0x41, 0x45)),
            "long hex": "# " + hex_run(12, ""),
            "long 0x literal": "# 0x" + hex_run(9, ""),
            "base64": "# " + "QUJDREVGR0hJSktMTU5PUFFSU1RVVldYWVowMTIzNDU2Nzg5" * 2,
        }
        for label, line in cases.items():
            with self.subTest(label):
                report = self.check(section(entry(), head=line))
                self.assertTrue(self.rules(report) & {"MV-HEXRUN", "MV-BLOB"}, label)

    def test_byte_runs_in_values_fail(self):
        self.assertRule(self.check(section(entry(notes=hex_run(4)))), "MV-RAWBYTES")
        self.assertRule(self.check(section(entry(notes=hex_run(8, "")))), "MV-HEXRUN")
        report = self.check(section(entry(name="site_a") + f'# trailing {hex_run(5)}\n'))
        self.assertRule(report, "MV-HEXRUN")

    def test_hashes_masks_and_prose_pass(self):
        text = section(
            entry("fn", length=24, mask="ff" * 8 + "00" * 4 + "ff" * 12,
                  notes="call target masked; see docs/design/manifest-schema.md"),
            image_sha=OTHER_SHA, build=(0x12345678, 0x00200000),
            head="# Hash-only section for the synthetic fakegame build (reviewed 3 times, 2 sites)\n"
                 "# Long identifiers such as site_frame_update_dispatch_listener_registration_hook are fine")
        self.assertValid(self.check(text))

    def test_text_must_be_printable_ascii(self):
        self.assertRule(self.check(section(entry(), head="# café")), "MV-ASCII")
        self.assertRule(self.check(section(entry(), head="# bell \x07")), "MV-ASCII")

    def test_binary_and_oversized_files(self):
        self.assertRule(mv.validate([self.write("core.toml", b"schema_version = 2\n\0\0")]), "MV-BINARY")
        big = section(entry()) + ("# padding line of prose\n" * 50000)
        self.assertRule(self.check(big), "MV-SIZE")


class PlaceholderTest(Base):
    def test_zero_hash_is_an_error_unless_allowed(self):
        unplaced = section(entry("a", rva=0, length=1, sha=ZERO), entry("b", rva=0, length=1, sha=ZERO))
        report = self.check(unplaced)
        self.assertRule(report, "MV-PLACEHOLDER")
        report = self.check(unplaced, allow_placeholders=True)
        self.assertValid(report)
        self.assertRule(report, "MV-PLACEHOLDER", mv.WARNING)
        self.assertNotIn("MV-DUP-RVA", self.rules(report, mv.WARNING) | self.rules(report))
        self.assertTrue(all(site.placeholder and site.unplaced for site in report.manifests[0].sites))

    def test_placed_zero_hash_entries_keep_their_shape_and_duplicate_checks(self):
        placed = section(entry("a", rva=0x2000, length=24, sha=ZERO), entry("b", rva=0x2000, length=24, sha=ZERO))
        report = self.check(placed, allow_placeholders=True)
        self.assertRule(report, "MV-DUP-RVA")
        report = self.check(section(entry("a", rva=0x2000, length=4, sha=ZERO)), allow_placeholders=True)
        self.assertRule(report, "MV-SCHEMA")

    def test_placeholder_names_still_count_as_duplicates(self):
        text = section(entry("a", rva=0, length=1, sha=ZERO), entry("a", rva=0, length=1, sha=ZERO))
        self.assertRule(self.check(text, allow_placeholders=True), "MV-DUP-NAME")


class DuplicateTest(Base):
    def test_duplicates_and_overlaps_inside_one_file(self):
        self.assertRule(self.check(section(entry("a"), entry("a", rva=0x2000))), "MV-DUP-NAME")
        self.assertRule(self.check(section(entry("a"), entry("b"))), "MV-DUP-RVA")
        self.assertRule(self.check(section(entry("a", length=16), entry("b", rva=0x100f))), "MV-OVERLAP")
        self.assertValid(self.check(section(entry("a", length=16), entry("b", rva=0x1010))))

    def test_duplicates_across_the_sections_of_one_directory(self):
        self.write("m/core.toml", section(entry("a")))
        self.write("m/ui.toml", section(entry("a", rva=0x2000)))
        self.write("m/net.toml", section(entry("n", rva=0x1008)))
        report = mv.validate([self.root / "m"])
        self.assertRule(report, "MV-DUP-NAME")
        self.assertRule(report, "MV-OVERLAP")
        self.assertEqual(report.manifests[0].sections, ["core", "net", "ui"])

    def test_separate_manifests_sharing_a_key_only_warn(self):
        a = self.write("a/core.toml", section(entry("a")))
        b = self.write("b/core.toml", section(entry("a", rva=0x1000)))
        c = self.write("c/core.toml", section(entry("a"), key="fakegame-other-x64"))
        report = mv.validate([a, b])
        self.assertValid(report)
        self.assertRule(report, "MV-DUP-NAME", mv.WARNING)
        self.assertRule(report, "MV-DUP-RVA", mv.WARNING)
        report = mv.validate([a, c])
        self.assertEqual(report.findings, [])

    def test_dotted_prefix_naming_another_section_warns(self):
        self.write("m/ui.toml", section(entry("input.key_dispatch")))
        self.write("m/input.toml", section(entry("input.key_state", rva=0x2000)))
        report = mv.validate([self.root / "m"])
        self.assertValid(report)
        self.assertRule(report, "MV-SECTION-PREFIX", mv.WARNING)


class IdentityTest(Base):
    def test_sections_of_a_directory_agree(self):
        cases = {
            "key": (section(entry("a")), section(entry("b", rva=0x2000), key="fakegame-two-x64")),
            "sha": (section(entry("a"), image_sha=SHA), section(entry("b", rva=0x2000), image_sha=OTHER_SHA)),
            "build": (section(entry("a"), build=(1, 0x1000)), section(entry("b", rva=0x2000), build=(2, 0x1000))),
        }
        for label, (first, second) in cases.items():
            with self.subTest(label):
                self.write(f"{label}/core.toml", first)
                self.write(f"{label}/ui.toml", second)
                self.assertRule(mv.validate([self.root / label]), "MV-IDENTITY")

    def test_sha_and_build_may_be_absent_from_some_sections(self):
        self.write("m/core.toml", section(entry("a"), image_sha=SHA, build=(1, 0x1000)))
        self.write("m/ui.toml", section(entry("b", rva=0x2000)))
        self.assertValid(mv.validate([self.root / "m"]))

    def test_fakegame_mode_rejects_client_sides_and_keys(self):
        self.assertRule(self.check(section(entry(side="client")), fakegame=True), "MV-FAKEGAME")
        self.assertRule(self.check(section(entry(), key="game-x64"), fakegame=True), "MV-FAKEGAME")
        self.assertValid(self.check(section(entry(side="client"), key="game-x64")))

    def test_fakegame_mode_is_implied_under_manifests_fakegame(self):
        path = self.write("manifests/fakegame/core.toml", section(entry(side="client")))
        self.assertRule(mv.validate([path]), "MV-FAKEGAME")
        self.assertRule(mv.validate([path.parent]), "MV-FAKEGAME")

    def test_directory_and_path_errors(self):
        (self.root / "empty").mkdir()
        self.write("empty/notes.md", "not a section")
        self.assertRule(mv.validate([self.root / "empty"]), "MV-USAGE")
        self.assertRule(mv.validate([self.root / "absent.toml"]), "MV-USAGE")

    def test_directory_ignores_other_files_and_subdirectories(self):
        self.write("m/core.toml", section(entry("a")))
        self.write("m/README.md", "prose")
        self.write("m/sub/ui.toml", "not toml [")
        report = mv.validate([self.root / "m"])
        self.assertValid(report)
        self.assertEqual(report.manifests[0].sections, ["core"])


class OwnershipTest(Base):
    def map(self, name, lanes):
        lines = []
        for lane, owned in lanes.items():
            lines += [f"[lanes.{lane}]", f'branch = "w/{lane}"', "owned = [" + ", ".join(f'"{p}"' for p in owned) + "]", ""]
        return self.write(f".ownership/{name}", "\n".join(lines))

    def manifest(self, name="core"):
        return self.write(f"manifests/fakegame/{name}.toml", section(entry()))

    def own(self, *paths, lane=None):
        ownership = mv.Ownership.load(self.root / ".ownership")
        return mv.validate(list(paths), mv.Options(ownership=ownership, lane=lane))

    def test_exactly_one_owner(self):
        self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"], "B": ["manifests/fakegame/ui.toml"]})
        report = self.own(self.manifest())
        self.assertValid(report)
        self.assertEqual(report.manifests[0].owners, {"manifests/fakegame/core.toml": "A"})
        self.assertRule(self.own(self.manifest("net")), "MV-OWNER")

    def test_two_owners_in_one_wave_fail(self):
        self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"], "B": ["manifests/fakegame/"]})
        report = self.own(self.manifest())
        self.assertRule(report, "MV-OWNER")
        self.assertIn("A, B", str(report.errors[0]))

    def test_later_wave_decides_and_directories_cover_files(self):
        self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"]})
        self.map("wave-2.toml", {"B": ["manifests/fakegame/"]})
        self.map("wave-10.toml", {"C": ["manifests/fakegame/ui.toml"]})
        self.assertEqual(self.own(self.manifest()).manifests[0].owners, {"manifests/fakegame/core.toml": "B"})
        self.assertEqual(self.own(self.manifest("ui")).manifests[0].owners, {"manifests/fakegame/ui.toml": "C"})

    def test_prefix_without_slash_is_not_a_directory(self):
        self.map("wave-1.toml", {"A": ["manifests/fake"]})
        self.assertRule(self.own(self.manifest()), "MV-OWNER")

    def test_lane_option(self):
        self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"]})
        self.assertValid(self.own(self.manifest(), lane="A"))
        self.assertRule(self.own(self.manifest(), lane="B"), "MV-OWNER")

    def test_directory_manifest_checks_every_section(self):
        self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"]})
        self.manifest()
        self.write("manifests/fakegame/ui.toml", section(entry("u", rva=0x2000)))
        report = self.own(self.root / "manifests" / "fakegame")
        self.assertEqual([f.where for f in report.errors], [str(self.root / "manifests/fakegame/ui.toml")])

    def test_file_outside_the_repository(self):
        self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"]})
        with tempfile.TemporaryDirectory() as other:
            path = Path(other) / "core.toml"
            path.write_text(section(entry()))
            self.assertRule(self.own(path), "MV-OWNER")

    def test_single_map_file_and_unreadable_maps(self):
        path = self.map("wave-1.toml", {"A": ["manifests/fakegame/core.toml"]})
        self.assertEqual(mv.Ownership.load(path).root, self.root.resolve())
        bad = {"no lanes": "x = 1\n", "no owned": "[lanes.A]\nbranch = \"a\"\n", "not toml": "[lanes\n"}
        for label, text in bad.items():
            with self.subTest(label):
                with self.assertRaises(mv.OwnershipError):
                    mv.Ownership.load(self.write(f"maps/{label}/wave-1.toml", text))
        with self.assertRaises(mv.OwnershipError):
            mv.Ownership.load(self.root / "missing")
        (self.root / "nomaps").mkdir()
        with self.assertRaises(mv.OwnershipError):
            mv.Ownership.load(self.root / "nomaps")


class CliTest(Base):
    def test_exit_codes_and_summary(self):
        good = self.write("good/core.toml", section(entry()))
        bad = self.write("bad/core.toml", section(entry(side="server")))
        code, stdout, _ = run(good)
        self.assertEqual(code, 0)
        self.assertIn("manifest_validate: valid: 1 manifests, 1 entries, 0 errors, 0 warnings", stdout)
        code, stdout, _ = run(good, bad)
        self.assertEqual(code, 1)
        self.assertRegex(stdout, rf"{re.escape(str(bad))}:\d+: error: MV-SCHEMA: ")
        self.assertEqual(run()[0], 2)
        self.assertEqual(run("--bogus", good)[0], 2)
        self.assertEqual(run("--lane", "A", good)[0], 2)
        self.assertEqual(run("--ownership", self.root / "missing", good)[0], 2)

    def test_strict_fails_on_warnings(self):
        path = self.write("core.toml", section(entry(mask="ff" * 16)))
        self.assertEqual(run(path)[0], 0)
        self.assertEqual(run("--strict", path)[0], 1)

    def test_allow_placeholders_flag(self):
        path = self.write("core.toml", section(entry(rva=0, length=1, sha=ZERO)))
        self.assertEqual(run(path)[0], 1)
        self.assertEqual(run("--allow-placeholders", path)[0], 0)

    def test_json_output(self):
        path = self.write("core.toml", section(entry(), entry("b", rva=0, length=1, sha=ZERO)))
        code, stdout, _ = run("--format", "json", "--allow-placeholders", path)
        self.assertEqual(code, 0)
        result = json.loads(stdout)
        self.assertTrue(result["valid"])
        self.assertEqual(result["manifests"][0]["entries"], 2)
        self.assertEqual(result["manifests"][0]["placeholders"], 1)
        self.assertEqual([f["rule"] for f in result["findings"]], ["MV-PLACEHOLDER"])

    def test_output_never_echoes_offending_content(self):
        run_text = hex_run(8)
        path = self.write("core.toml", section(entry(), head=f"# {run_text}"))
        _, stdout, _ = run(path)
        self.assertNotIn(run_text, stdout)


class SchemaAgreementTest(unittest.TestCase):
    """The validator's constants follow manifests/schema/schema-v2.json and the seam's validator."""

    SCHEMA = REPO / "manifests" / "schema" / "schema-v2.json"
    SEAM = REPO / "manifests" / "schema" / "validate_manifest.py"

    def setUp(self):
        if not self.SCHEMA.is_file():
            self.skipTest("schema-v2.json not in this checkout")
        self.schema = json.loads(self.SCHEMA.read_text())

    def test_keys_enums_and_limits_match_the_json_schema(self):
        props = self.schema["properties"]
        self.assertEqual(mv.TOP_KEYS, set(props))
        self.assertEqual(props["schema_version"]["const"], mv.SCHEMA_VERSION)
        self.assertEqual(mv.IMAGE_KEYS, set(props["image"]["properties"]))
        self.assertEqual(mv.BUILD_KEYS, set(props["build"]["properties"]))
        item = props["entry"]["items"]
        self.assertEqual(mv.ENTRY_KEYS, set(item["properties"]))
        self.assertEqual(set(mv.ENTRY_REQUIRED), set(item["required"]))
        self.assertEqual(tuple(item["properties"]["side"]["enum"]), mv.SIDES)
        self.assertEqual(tuple(item["properties"]["kind"]["enum"]), mv.KINDS)
        self.assertEqual(item["properties"]["length"]["maximum"], mv.MAX_LENGTH)
        self.assertEqual(self.schema["$defs"]["u32"]["maximum"], mv.U32_MAX)
        self.assertEqual(self.schema["$defs"]["sha256"]["pattern"], f"^{mv.SHA256_RE.pattern}$")
        self.assertEqual(item["properties"]["name"]["pattern"], f"^{mv.NAME_RE.pattern}$")
        self.assertEqual(props["image"]["properties"]["key"]["pattern"], f"^{mv.IMAGE_KEY_RE.pattern}$")

    def test_everything_the_seam_validator_rejects_is_rejected_here(self):
        if not self.SEAM.is_file():
            self.skipTest("seam validator not in this checkout")
        spec = importlib.util.spec_from_file_location("seam_validate_manifest", self.SEAM)
        seam = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = seam
        spec.loader.exec_module(seam)
        corpus = [
            section(entry()), section(entry(side="server")), section(entry(length=7)), section(entry(mask="ff" * 3)),
            section(entry(kind="iat_slot", length=16)), section(entry() + "bytes = \"x\"\n"), section(entry(), schema=1),
            section(entry(), key=""), section(entry("a"), entry("a", rva=0x2000)), "schema_version = 2\n",
            section(entry(rva=0, length=1, sha=ZERO)), section(entry(notes="n" * 201)),
            section(entry(kind="pointer_slot", length=8, mask="00" * 8)),
        ]
        with tempfile.TemporaryDirectory() as temp:
            for index, text in enumerate(corpus):
                with self.subTest(index=index):
                    path = Path(temp) / "core.toml"
                    path.write_text(text)
                    if not seam.validate(path).ok:
                        self.assertTrue(mv.validate([path]).errors, text)


class RepositoryManifestsTest(unittest.TestCase):
    """The CI command: every open fakegame manifest, with its ownership."""

    def test_fakegame_manifests_validate_as_ci_runs_them(self):
        fakegame = REPO / "manifests" / "fakegame"
        files = sorted(fakegame.glob("*.toml"))
        if not files or not (REPO / ".ownership").is_dir():
            self.skipTest("no fakegame manifests in this checkout")
        report = mv.validate(files, mv.Options(fakegame=True, allow_placeholders=True,
                                               ownership=mv.Ownership.load(REPO / ".ownership")))
        self.assertEqual(report.errors, [], "\n".join(map(str, report.errors)))
        self.assertEqual(len(report.manifests), len(files))


if __name__ == "__main__":
    unittest.main()
