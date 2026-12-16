import base64
import contextlib
import io
import os
import struct
import subprocess
import sys
import tempfile
import zlib
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))

import scrub  # noqa: E402

GOOD_NAME = scrub.REQUIRED_AUTHOR_NAME
GOOD_EMAIL = scrub.REQUIRED_AUTHOR_EMAIL
SCRUB_PY = Path(scrub.__file__).resolve()



def png_chunk(ctype, body):
    return struct.pack(">I", len(body)) + ctype + body + struct.pack(">I", zlib.crc32(ctype + body))


def make_png(extra=(), trailing=b""):
    head = png_chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 0, 0, 0, 0))
    idat = png_chunk(b"IDAT", zlib.compress(b"\0\0"))
    middle = b"".join(png_chunk(t, d) for t, d in extra)
    return b"\x89PNG\r\n\x1a\n" + head + idat + middle + png_chunk(b"IEND", b"") + trailing


PNG_BYTES = make_png()
VALID_MANIFEST = (
    "schema_version = 1\n\n[build]\ntimestamp = 1700000000\nsize = 123456\nkey = \"b1700000000_123456\"\n\n"
    "[[anchors]]\nname = \"client_tick\"\nside = \"client\"\nrva = 4096\nlength = 16\n"
    "mask = \"FF FF FF 00 00 FF FF FF\"\nsha256 = \"" + "ab" * 32 + "\"\nkind = \"function\"\n"
    "section = \".text\"\nnotes = \"entry of the client tick\"\n\n"
    "[[entries]]\nname = \"packet_in\"\nside = \"client\"\nrva = 8192\nlength = 8\nmask = \"xx??xxxx\"\n"
    "sha256 = \"" + "cd" * 32 + "\"\n"
)
ICO_BYTES = b"\x00\x00\x01\x00\x01\x00" + b"\0" * 32
def make_pe(pe_offset=0x80, size=0x90):
    data = bytearray((i * 37 + 11) % 251 + 1 for i in range(size))
    data[0:2] = b"MZ"
    data[0x3C:0x40] = struct.pack("<I", pe_offset)
    data[pe_offset:pe_offset + 4] = b"PE\0\0"
    return bytes(data)


def c_byte_list(count, first=0x41):
    return "{" + ", ".join(f"0x{(first + i) % 256:02x}" for i in range(count)) + "}"


def wrapped(text, width=76):
    return "\n".join(text[i:i + width] for i in range(0, len(text), width))


NOISE_BYTES = bytes((i * 53 + 7) % 256 for i in range(300))
PE_BYTES = b"MZ" + b"\0" * 0x3A + (0x80).to_bytes(4, "little") + b"\0" * 0x40 + b"PE\0\0" + b"\0" * 16

BASE_ENV = {
    "GIT_CONFIG_GLOBAL": os.devnull,
    "GIT_CONFIG_NOSYSTEM": "1",
    "GIT_AUTHOR_NAME": GOOD_NAME,
    "GIT_AUTHOR_EMAIL": GOOD_EMAIL,
    "GIT_COMMITTER_NAME": GOOD_NAME,
    "GIT_COMMITTER_EMAIL": GOOD_EMAIL,
}
DROP_ENV = (
    "GIT_DIR", "GIT_INDEX_FILE", "GIT_WORK_TREE", "GIT_OBJECT_DIRECTORY", "SCRUB_PRIVATE_PATTERNS", "CI", "GITHUB_ACTIONS",
)


class ScrubTestCase(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.dict(os.environ, BASE_ENV)
        patcher.start()
        self.addCleanup(patcher.stop)
        for name in DROP_ENV:
            os.environ.pop(name, None)
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.root = self.tmp / "repo"
        self.root.mkdir()

    def write(self, rel, content, root=None):
        path = (root or self.root) / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content if isinstance(content, bytes) else content.encode())
        return path

    def run_scrub(self, *argv):
        buf = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(err):
            code = scrub.main(list(argv))
        return code, buf.getvalue(), err.getvalue()

    def scan(self, *extra):
        return self.run_scrub("--repo", str(self.root), *extra)

    def rules_hit(self, files, *extra):
        for rel, content in files.items():
            self.write(rel, content)
        code, out, _ = self.scan(*extra)
        hits = [line.split(": ")[1] for line in out.splitlines() if ":" in line and not line.startswith("scrub:")]
        return code, hits, out

    def git(self, *args, env=None, cwd=None, check=True):
        full_env = dict(os.environ)
        full_env.update(env or {})
        proc = subprocess.run(
            ["git", "-c", "core.hooksPath=/dev/null", "-c", "commit.gpgsign=false", *args],
            cwd=cwd or self.root, env=full_env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        if check and proc.returncode != 0:
            raise AssertionError(f"git {args} failed: {proc.stderr}")
        return proc.stdout

    def init_repo(self):
        self.git("init", "-q", "-b", "main")

    def commit(self, message="work", files=None, env=None):
        for rel, content in (files or {}).items():
            self.write(rel, content)
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message, env=env)


PUBLIC_CASES = {
    "BAN-DECOMPILED": "// from the decompiled output",
    "BAN-GHIDRA": "# exported by Ghidra",
    "BAN-DASM": "see DASM listing",
    "BAN-COOKIE": "uses the session cookie",
    "BAN-VOLSERIAL": "reads volserial",
    "BAN-NOCOOKIE": "flag -nocookie",
    "BAN-REIMAGINED": "built for Reimagined",
    "BAN-D2RRCORE": "links D2RRCore",
    "BAN-REIMAGINEDRUNTIME": "loads ReimaginedRuntime",
    "BAN-REIMAGINEDHOST": "talks to ReimaginedHost",
    "BAN-RL-PREFIX": "#define RL_INIT 1",
    "BAN-COAUTHOR": "Co-Authored-By: someone",
    "BAN-GMAIL": "mail me at someone@gmail.com",
    "BAN-HOME-PATH": "path /home/user/work",
    "BAN-D2WORK": "root /d2work/slots",
    "BAN-MAHO": "opens plugin.maho",
    "BAN-D2RSYM": "loads names.d2rsym",
    "BAN-WINLICENSE": "WinLicense protected",
    "BAN-BNET-PATCHES": "[bnet-patches]",
    "BAN-WERDEGAMES": "see git.werdegames.com/x",
    "NAME-OD2R": "int od2r_open();",
    "NAME-OPEN-D2R": '#include "open_d2r_api.h"',
    "NAME-OPEND2R": "namespace OpenD2R {}",
    "NAME-D2RL": "void d2rl_start();",
}
HEX_MZ_BYTES = b"MZ\x90\x00\x03"
NEW_CASES = {
    "BAN-KOISHI": "loads plugin.koishi",
    "BAN-DASM-DECODE": "calls dasm_decode(buf)",
    "NAME-D2ROPENLOADER": "namespace D2ROpenLoader {}",
    "NAME-D2RCORE": "extern int D2RCore_Init();",
    "DECOMP-NAME": "// FUN_c0ffee1234: foo",
    "DECOMP-IDA-NAME": "// calls sub_401000",
    "DECOMP-TYPE": "// returns undefined4",
    "PACKER-SECTION": "section named UPX0 in the dump",
    "IMG-HEX-BLOB": "static const unsigned char k[] = " + c_byte_list(40) + ";",
    "IMG-HEX-MZ": "static const unsigned char k[] = {" + ", ".join(f"0x{b:02x}" for b in HEX_MZ_BYTES) + "};",
}
SPEC_FILE = "docs/specs/group/spec.md"
SPEC_CASES = {
    "SPEC-DECOMPILER-NAME": "the handler FUN_6fab1234 reads it",
    "SPEC-DECOMPILER-VAR": "the value param_1 is read",
    "SPEC-ADDRESS": "stored at 0x14012ab30 in memory",
    "SPEC-ADDRESS-LABELLED": "rva: 1a2b3c4d is the entry",
    "SPEC-STRUCT-OFFSET": "the field sits at +0x1c in the record",
}
PATH_CASES = {
    "PACKER-PATH": "tools/upx/notes.txt",
    "MANIFEST-REALIMAGE": "manifests/builds/b1/hooks.toml",
    "PATH-PRIVATE-DIR": "owner-manifests/d2r-91923-clean/image.toml",
}
STRUCTURAL_CASES = ("IMG-B64-BLOB", "IMG-EMBEDDED-PE")
BUILD_CASES = {
    "PACKER": ("CMakeLists.txt", "add_custom_command(COMMAND upx --best $<TARGET_FILE:app>)"),
    "MANIFEST-RAWBYTES": ("manifests/fakegame/b1/hooks.toml", 'expected_bytes = "48 8B"'),
    "MANIFEST-HEXRUN": ("manifests/fakegame/b1/hooks.toml", 'sig = "48 8b 05 11 22 33 44 55"'),
}


class PublicPatternTests(ScrubTestCase):
    def assert_flags(self, rule_id, rel, line):
        code, hits, out = self.rules_hit({rel: f"ok line\n{line}\nok line\n"})
        self.assertEqual(code, 1, out)
        self.assertIn(rule_id, hits, out)
        self.assertIn(f"{rel}:2: {rule_id}:", out)

    def test_every_public_rule_has_a_negative_test(self):
        covered = set(PUBLIC_CASES) | set(BUILD_CASES) | set(NEW_CASES) | set(SPEC_CASES) | {"PACKER-PATH"}
        self.assertEqual({r.id for r in scrub.PUBLIC_RULES}, covered)

    def test_every_structural_rule_has_a_negative_test(self):
        covered = set(STRUCTURAL_CASES) | {"MANIFEST-REALIMAGE", "PATH-PRIVATE-DIR"}
        self.assertEqual(set(scrub.STRUCTURAL_RULE_IDS), covered)

    def test_clean_repo_passes(self):
        code, hits, out = self.rules_hit({
            "src/main.cpp": "int main() { return 0; }\n",
            "README.md": "# OpenLoader\nPlain text.\n",
            "CMakeLists.txt": "project(OpenLoader)\n",
            "manifests/fakegame/b1/hooks.toml": VALID_MANIFEST,
        })
        self.assertEqual((code, hits), (0, []), out)
        self.assertIn("scrub: OK", out)

    def test_violation_output_is_file_line_rule(self):
        code, out = self.rules_hit({"a/b.txt": "x\ny\nghidra\n"})[::2]
        self.assertEqual(code, 1)
        self.assertIn("a/b.txt:3: BAN-GHIDRA: ", out)

    def test_output_never_echoes_the_offending_line(self):
        _, _, out = self.rules_hit({"a.txt": "secret ghidra payload-xyz\n"})
        self.assertNotIn("payload-xyz", out)

    def test_banned_term_in_path_is_flagged(self):
        code, hits, out = self.rules_hit({"docs/ghidra_notes.txt": "fine\n"})
        self.assertIn("BAN-GHIDRA", hits, out)
        self.assertIn("docs/ghidra_notes.txt:0:", out)

    def test_case_insensitive_matching(self):
        _, hits, _ = self.rules_hit({"a.txt": "GHIDRA and Reimagined and WINLICENSE\n"})
        self.assertTrue({"BAN-GHIDRA", "BAN-REIMAGINED", "BAN-WINLICENSE"} <= set(hits))

    def test_rl_prefix_is_case_sensitive_and_word_bounded(self):
        code, hits, _ = self.rules_hit({"a.h": "#define OL_INIT 1\nURL_BASE\nCURL_X\nrl_ok\n"})
        self.assertEqual((code, hits), (0, []))

    def test_rl_prefix_after_underscore_still_flagged(self):
        _, hits, _ = self.rules_hit({"a.h": "#define MY_RL_INIT 1\n"})
        self.assertIn("BAN-RL-PREFIX", hits)

    def test_dasm_is_word_bounded(self):
        code, hits, _ = self.rules_hit({"a.txt": "disasm and pdasm and dasmx\n"})
        self.assertEqual((code, hits), (0, []))

    def test_the_public_scrubber_carries_no_build_stamp_rules(self):
        ids = {r.id for r in scrub.PUBLIC_RULES}
        self.assertFalse({i for i in ids if i.startswith("BAN-BUILD")})
        code, hits, out = self.rules_hit({"a.txt": "build = 0x11223344\nstamp 11223344\n"})
        self.assertEqual((code, hits), (0, []), out)

    def test_od2r_without_underscore_is_flagged(self):
        _, hits, _ = self.rules_hit({"a.cpp": "od2r::init();\n"})
        self.assertIn("NAME-OD2R", hits)

    def test_d2rl_wire_magic_without_underscore_is_not_flagged(self):
        code, hits, _ = self.rules_hit({"a.cpp": 'const char magic[] = "D2RL";\n'})
        self.assertEqual((code, hits), (0, []))

    def test_scan_only_reports_each_rule_once_per_line(self):
        _, _, out = self.rules_hit({"a.txt": "ghidra ghidra ghidra\n"})
        self.assertEqual(out.count("BAN-GHIDRA"), 1)

    def test_crlf_line_numbers(self):
        _, _, out = self.rules_hit({"a.txt": "a\r\nb\r\nghidra\r\n"})
        self.assertIn("a.txt:3: BAN-GHIDRA", out)

    def test_non_utf8_text_is_still_scanned(self):
        _, hits, _ = self.rules_hit({"a.txt": b"caf\xe9 ghidra\n"})
        self.assertIn("BAN-GHIDRA", hits)

    def test_walk_mode_skips_dot_git(self):
        self.write(".git/config", "ghidra\n")
        self.write("a.txt", "fine\n")
        code, _, out = self.scan()
        self.assertEqual(code, 0, out)

    def test_git_mode_skips_ignored_files(self):
        self.init_repo()
        self.write(".gitignore", "build/\n")
        self.write("build/out.txt", "ghidra\n")
        self.write("a.txt", "fine\n")
        code, _, out = self.scan()
        self.assertEqual(code, 0, out)

    def test_untracked_files_are_scanned_in_git_mode(self):
        self.init_repo()
        self.write("new.txt", "ghidra\n")
        code, _, out = self.scan()
        self.assertEqual(code, 1, out)


def _make_public_case(rule_id, rel, line):
    def test(self):
        self.assert_flags(rule_id, rel, line)
    test.__name__ = "test_negative_" + rule_id.lower().replace("-", "_")
    return test


for _rule, _line in PUBLIC_CASES.items():
    _t = _make_public_case(_rule, "src/sample.txt", _line)
    setattr(PublicPatternTests, _t.__name__, _t)
for _rule, (_rel, _line) in BUILD_CASES.items():
    _t = _make_public_case(_rule, _rel, _line)
    setattr(PublicPatternTests, _t.__name__, _t)
for _rule, _line in NEW_CASES.items():
    _t = _make_public_case(_rule, "src/sample.txt", _line)
    setattr(PublicPatternTests, _t.__name__, _t)
for _rule, _line in SPEC_CASES.items():
    _t = _make_public_case(_rule, SPEC_FILE, _line)
    setattr(PublicPatternTests, _t.__name__, _t)


class PackerRuleTests(ScrubTestCase):
    def test_packer_name_in_non_build_file_is_not_flagged(self):
        code, hits, _ = self.rules_hit({"docs/notes.md": "we never run upx\n"})
        self.assertEqual((code, hits), (0, []))

    def test_each_packer_family_is_caught_in_a_yaml_workflow(self):
        for name in ("themida", "vmprotect", "enigma protector", "pyarmor", "Obsidium"):
            with self.subTest(name=name):
                self.write(".github/workflows/ci.yml", f"run: {name} app.exe\n")
                code, out = self.scan()[:2]
                self.assertEqual(code, 1, out)
                self.assertIn("PACKER", out)

    def test_packer_name_inside_a_longer_word_is_not_flagged(self):
        code, hits, _ = self.rules_hit({"CMakeLists.txt": "target_link_libraries(app compress xupxy)\n"})
        self.assertEqual((code, hits), (0, []))


class ExtensionTests(ScrubTestCase):
    def test_every_banned_extension_is_rejected(self):
        for suffix in scrub.BANNED_SUFFIXES:
            with self.subTest(suffix=suffix):
                root = self.tmp / ("r" + suffix.replace(".", "_"))
                root.mkdir()
                self.write("thing" + suffix, "text content\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn(f"thing{suffix}:0: EXT-BANNED", out)

    def test_named_banned_extensions_from_the_brief(self):
        for suffix in (".exe", ".dll", ".pe", ".bin", ".dmp", ".pdb", ".gpr", ".decompiled.c", ".tsv"):
            self.assertIn(suffix, scrub.BANNED_SUFFIXES)

    def test_extension_match_is_case_insensitive(self):
        _, hits, _ = self.rules_hit({"Tool.EXE": "x\n"})
        self.assertIn("EXT-BANNED", hits)

    def test_extension_in_the_middle_of_a_name_is_fine(self):
        code, hits, _ = self.rules_hit({"notes.exe.txt": "x\n", "dll.md": "x\n"})
        self.assertEqual((code, hits), (0, []))

    def test_tsv_dump_is_rejected(self):
        _, hits, _ = self.rules_hit({"data/items.tsv": "a\tb\n"})
        self.assertIn("EXT-BANNED", hits)

    def test_tsv_in_the_explicit_allowlist_passes(self):
        self.write("tests/fixtures/tiny.tsv", "a\tb\n")
        scrubber = scrub.Scrubber(ext_exempt=("tests/fixtures/*.tsv",))
        violations, _ = scrub.scan_tree(scrubber, self.root, None)
        self.assertEqual(violations, [])

    def test_windows_executable_renamed_to_txt_is_rejected(self):
        _, hits, _ = self.rules_hit({"readme.txt": PE_BYTES})
        self.assertIn("BIN-EXECUTABLE", hits)

    def test_elf_is_rejected(self):
        _, hits, _ = self.rules_hit({"tool": b"\x7fELF" + b"\0" * 60})
        self.assertIn("BIN-EXECUTABLE", hits)

    def test_text_starting_with_mz_is_not_an_executable(self):
        code, hits, _ = self.rules_hit({"a.txt": "MZ is a prefix in this note\n"})
        self.assertEqual((code, hits), (0, []))

    def test_unknown_binary_is_rejected(self):
        _, hits, _ = self.rules_hit({"blob.dat": b"abc\0def"})
        self.assertIn("BIN-NOTALLOWED", hits)

    def test_icon_and_png_on_the_allowlist_pass(self):
        code, hits, out = self.rules_hit({"assets/app.ico": ICO_BYTES, "docs/shot.png": PNG_BYTES})
        self.assertEqual((code, hits), (0, []), out)

    def test_png_with_wrong_magic_is_rejected(self):
        _, hits, _ = self.rules_hit({"docs/shot.png": b"notapng\0\0\0"})
        self.assertIn("BIN-NOTALLOWED", hits)

    def test_oversized_png_is_rejected(self):
        _, hits, _ = self.rules_hit({"docs/big.png": make_png(trailing=b"\0" * (300 * 1024))})
        self.assertIn("BIN-NOTALLOWED", hits)

    def test_pe_disguised_as_png_is_rejected(self):
        _, hits, _ = self.rules_hit({"docs/shot.png": PE_BYTES})
        self.assertIn("BIN-EXECUTABLE", hits)

    def test_printable_text_inside_an_allowed_icon_is_scanned(self):
        _, hits, out = self.rules_hit({"assets/app.ico": ICO_BYTES + b"\0\0 ghidra \0"})
        self.assertIn("BAN-GHIDRA", hits)
        self.assertIn("assets/app.ico:0: BAN-GHIDRA", out)

    def test_oversized_file_is_rejected(self):
        with mock.patch.object(scrub, "MAX_FILE_BYTES", 10):
            _, hits, _ = self.rules_hit({"big.txt": "x" * 100})
        self.assertIn("FILE-TOO-LARGE", hits)


class ManifestTests(ScrubTestCase):
    def test_expected_bytes_key_in_toml_is_rejected(self):
        _, hits, out = self.rules_hit({"manifests/fakegame/b1/a.toml": 'name = "x"\nexpected_bytes = "AA"\n'})
        self.assertIn("MANIFEST-RAWBYTES", hits)
        self.assertIn("a.toml:2: MANIFEST-RAWBYTES", out)

    def test_expected_bytes_key_in_json_is_rejected(self):
        _, hits, _ = self.rules_hit({"manifests/fakegame/b1/a.json": '{"expected_bytes": "AA"}\n'})
        self.assertIn("MANIFEST-RAWBYTES", hits)

    def test_raw_bytes_key_is_rejected(self):
        _, hits, _ = self.rules_hit({"manifests/fakegame/b1/a.toml": "raw_bytes = [1, 2]\n"})
        self.assertIn("MANIFEST-RAWBYTES", hits)

    def test_hyphenated_and_bare_bytes_keys_are_rejected(self):
        for key in ("expected-bytes", "original_bytes", "bytes"):
            with self.subTest(key=key):
                root = self.tmp / ("m_" + key.replace("-", "_"))
                root.mkdir()
                self.write(f"manifests/fakegame/b1/a.toml", f"{key} = 'AA'\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)

    def test_indented_nested_table_key_is_rejected(self):
        _, hits, _ = self.rules_hit({"manifests/fakegame/b1/a.toml": "[[site]]\n  expected_bytes = 'AA'\n"})
        self.assertIn("MANIFEST-RAWBYTES", hits)

    def test_hash_only_manifest_passes(self):
        code, hits, out = self.rules_hit({"manifests/fakegame/b1/a.toml": VALID_MANIFEST})
        self.assertEqual((code, hits), (0, []), out)

    def test_spaced_hex_byte_run_is_rejected(self):
        _, hits, _ = self.rules_hit({"manifests/fakegame/b1/a.json": '{"sig": "48 8B 05 11 22 33 44 55 66"}\n'})
        self.assertIn("MANIFEST-HEXRUN", hits)

    def test_c_style_byte_list_is_rejected(self):
        _, hits, _ = self.rules_hit({"manifests/fakegame/b1/a.toml": "sig = [0x48, 0x8b, 0x05, 0x11, 0x22, 0x33, 0x44, 0x55]\n"})
        self.assertIn("MANIFEST-HEXRUN", hits)

    def test_escaped_byte_string_is_rejected(self):
        _, hits, _ = self.rules_hit({"manifests/fakegame/b1/a.toml": 'sig = "\\x48\\x8b\\x05\\x11\\x22\\x33\\x44\\x55"\n'})
        self.assertIn("MANIFEST-HEXRUN", hits)

    def test_rule_does_not_apply_outside_the_manifest_directories(self):
        code, hits, _ = self.rules_hit({"docs/sample.toml": "expected_bytes = 'AA'\n", "manifests/schema/x.toml": "bytes = 1\n"})
        self.assertEqual((code, hits), (0, []))

    def test_nested_manifests_builds_directory_is_covered(self):
        _, hits, _ = self.rules_hit({"pkg/manifests/builds/b/x.toml": "raw_bytes = 1\n"})
        self.assertIn("MANIFEST-RAWBYTES", hits)
        self.assertIn("MANIFEST-REALIMAGE", hits)


class AllowlistTests(ScrubTestCase):
    def test_third_party_notices_may_name_the_vendored_sdk_path(self):
        code, hits, out = self.rules_hit({"THIRD_PARTY_NOTICES.md": "PluginSDK lives in third_party/d2rl_pluginsdk/ (MIT)\n"})
        self.assertEqual((code, hits), (0, []), out)

    def test_third_party_notices_allowlist_is_line_scoped(self):
        _, hits, _ = self.rules_hit({"THIRD_PARTY_NOTICES.md": "other d2rl_helper name\n"})
        self.assertIn("NAME-D2RL", hits)

    def test_third_party_notices_allowlist_covers_only_the_naming_rule(self):
        _, hits, _ = self.rules_hit({"THIRD_PARTY_NOTICES.md": "third_party/d2rl_pluginsdk and ghidra\n"})
        self.assertEqual(hits, ["BAN-GHIDRA"])

    def test_kept_legacy_paths_may_use_d2rl(self):
        files = {
            "compat/abi4/a.h": "void d2rl_a();\n",
            "compat/abi5/a.h": "void d2rl_b();\n",
            "compat/tests/t.cpp": "d2rl_c();\n",
            "third_party/d2rl_pluginsdk/x.h": "d2rl_d();\n",
        }
        code, hits, out = self.rules_hit(files)
        self.assertEqual((code, hits), (0, []), out)

    def test_d2rl_outside_kept_paths_is_flagged(self):
        _, hits, _ = self.rules_hit({"core/x.cpp": "d2rl_x();\n", "compat/abi6/x.h": "d2rl_y();\n"})
        self.assertEqual(hits.count("NAME-D2RL"), 2)

    def test_kept_paths_do_not_excuse_other_rules(self):
        _, hits, _ = self.rules_hit({"compat/abi4/a.h": "d2rl_a(); // ghidra\n"})
        self.assertEqual(hits, ["BAN-GHIDRA"])

    def test_scrubber_own_files_may_contain_patterns(self):
        code, hits, out = self.rules_hit({
            "tools/scrub/scrub.py": "ghidra\n", "tools/scrub/test_scrub.py": "ghidra\n", "tools/scrub/README.md": "ghidra\n",
        })
        self.assertEqual((code, hits), (0, []), out)

    def test_other_files_in_the_scrubber_directory_are_not_exempt(self):
        _, hits, _ = self.rules_hit({"tools/scrub/extra.txt": "ghidra\n"})
        self.assertEqual(hits, ["BAN-GHIDRA"])

    def test_hooks_may_name_the_trailer_but_not_other_terms(self):
        _, hits, _ = self.rules_hit({".githooks/commit-msg": "grep -i 'Co-Authored-By' $1\n# ghidra\n"})
        self.assertEqual(hits, ["BAN-GHIDRA"])

    def test_the_trailer_is_flagged_in_ordinary_sources(self):
        _, hits, _ = self.rules_hit({"src/a.txt": "Co-Authored-By: x\n"})
        self.assertEqual(hits, ["BAN-COAUTHOR"])

    def test_the_scrubber_source_itself_scans_clean(self):
        scrubber = scrub.Scrubber()
        for name in ("scrub.py", "test_scrub.py", "README.md"):
            path = SCRUB_PY.parent / name
            if path.exists():
                with self.subTest(name=name):
                    self.assertEqual(scrubber.check_file(f"tools/scrub/{name}", path.read_bytes()), [])


class PrivatePatternTests(ScrubTestCase):
    def private_file(self, text):
        path = self.tmp / "private-patterns.txt"
        path.write_text(text, encoding="utf-8")
        return path

    def test_literal_private_pattern_is_flagged_case_insensitively(self):
        priv = self.private_file("# comment\n\nZorblaxQuux\n")
        self.write("a.txt", "x\nthe zorblaxquux was here\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1)
        self.assertIn("a.txt:2: PRIV-001:", out)

    def test_regex_private_pattern(self):
        priv = self.private_file("re:flarp[0-9]{3}\n")
        self.write("a.txt", "flarp123\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1)
        self.assertIn("PRIV-001", out)

    def test_private_literal_is_not_treated_as_a_regex(self):
        priv = self.private_file("a.c\n")
        self.write("a.txt", "abc\n")
        code, _, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 0)

    def test_pattern_ids_follow_the_pattern_order(self):
        priv = self.private_file("# c\nfirstone\n\nsecondone\n")
        self.write("a.txt", "secondone\n")
        _, out, _ = self.scan("--private-patterns", str(priv))
        self.assertIn("PRIV-002", out)
        self.assertNotIn("PRIV-001", out)

    def test_private_pattern_text_never_reaches_the_output(self):
        priv = self.private_file("ZorblaxQuux\nre:Hidden[A-Z]+Name\n")
        self.write("notes.txt", "contains ZorblaxQuux and HiddenXYName\n")
        code, out, err = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1)
        for secret in ("ZorblaxQuux", "HiddenXYName", "Hidden[A-Z]"):
            self.assertNotIn(secret.lower(), (out + err).lower())

    def test_private_pattern_matches_a_file_name(self):
        priv = self.private_file("zorblax\n")
        self.write("zorblax.txt", "clean\n")
        code, out, err = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1)
        self.assertIn("PRIV-001", out)
        self.assertNotIn("zorblax", (out + err).lower())
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:0: PRIV-001")

    def test_private_term_in_a_directory_name_redacts_every_violation_on_that_path(self):
        priv = self.private_file("zorblax\n")
        self.write("zorblax/src/a.txt", "ghidra\n")
        _, out, _ = self.scan("--private-patterns", str(priv))
        self.assertNotIn("zorblax", out.lower())
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:1: BAN-GHIDRA")

    def test_private_term_in_a_history_blob_path_is_redacted_but_keeps_the_blob_id(self):
        priv = self.private_file("zorblax\n")
        self.init_repo()
        self.commit("add", {"zorblax.txt": "x\n"})
        _, out, _ = self.scan("--history-content", "--private-patterns", str(priv))
        self.assertNotIn("zorblax", out.lower())
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}@[0-9a-f]{7}:0: PRIV-001")

    def test_private_term_in_a_tag_name_is_redacted(self):
        priv = self.private_file("zorblax\n")
        self.init_repo()
        self.commit("add", {"a.txt": "x\n"})
        self.git("tag", "-a", "zorblax-v1", "-m", "release")
        _, out, _ = self.scan("--history", "--private-patterns", str(priv))
        self.assertNotIn("zorblax", out.lower())
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:0: PRIV-001")

    def test_empty_regex_private_pattern_is_a_usage_error(self):
        for body in ("re:\n", "re:   \n", "re:a*\n", "re:^\n", "re:(?:)\n", "re:x|\n"):
            with self.subTest(body=body):
                priv = self.private_file(body)
                code, _, err = self.scan("--private-patterns", str(priv))
                self.assertEqual(code, 2)
                self.assertIn("empty string", err)

    def test_clean_repo_passes_with_private_patterns(self):
        priv = self.private_file("zorblax\n")
        self.write("a.txt", "clean\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 0, out)
        self.assertIn("1 private pattern(s) loaded", out)

    def test_private_patterns_are_not_applied_without_the_flag(self):
        self.write("a.txt", "zorblax\n")
        self.assertEqual(self.scan()[0], 0)

    def test_env_var_supplies_the_private_file(self):
        priv = self.private_file("zorblax\n")
        self.write("a.txt", "zorblax\n")
        with mock.patch.dict(os.environ, {"SCRUB_PRIVATE_PATTERNS": str(priv)}):
            code, out, _ = self.scan()
        self.assertEqual(code, 1)
        self.assertIn("PRIV-001", out)

    def test_missing_private_file_is_a_usage_error(self):
        code, _, err = self.scan("--private-patterns", str(self.tmp / "nope.txt"))
        self.assertEqual(code, 2)
        self.assertIn("not found", err)

    def test_private_file_with_zero_patterns_is_a_usage_error(self):
        for body in ("", "\n\n", "# only a comment\n", "[stamps]\n# header only\n"):
            with self.subTest(body=body):
                priv = self.private_file(body)
                code, out, err = self.scan("--private-patterns", str(priv))
                self.assertEqual(code, 2, out)
                self.assertIn("loaded 0 patterns", err)

    def test_require_private_without_a_file_is_a_usage_error(self):
        self.write("a.txt", "clean\n")
        code, out, err = self.scan("--require-private")
        self.assertEqual(code, 2, out)
        self.assertIn("SCRUB_PRIVATE_PATTERNS", err)
        self.assertNotIn("private pattern(s) loaded", out)

    def test_require_private_with_a_file_reports_the_count(self):
        priv = self.private_file("zorblax\n[names]\nre:quux[0-9]+\n")
        self.write("a.txt", "clean\n")
        code, out, _ = self.scan("--require-private", "--private-patterns", str(priv))
        self.assertEqual(code, 0, out)
        self.assertIn("2 private pattern(s) loaded", out)

    def test_require_private_accepts_the_environment_variable(self):
        priv = self.private_file("zorblax\n")
        self.write("a.txt", "zorblax\n")
        with mock.patch.dict(os.environ, {"SCRUB_PRIVATE_PATTERNS": str(priv)}):
            code, out, _ = self.scan("--require-private")
        self.assertEqual(code, 1)
        self.assertIn("PRIV-001", out)

    def test_require_private_is_refused_with_img_free(self):
        code, _, err = self.scan("--img-free", "--require-private")
        self.assertEqual(code, 2)
        self.assertIn("--img-free cannot be combined", err)

    def test_utf8_bom_and_crlf_in_the_private_file_do_not_disable_the_first_pattern(self):
        priv = self.tmp / "private-patterns.txt"
        priv.write_bytes(b"\xef\xbb\xbfzorblax\r\n[names]\r\nre:quux[0-9]+\r\n")
        self.write("a.txt", "zorblax\nquux7\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("2 private pattern(s) loaded", out)
        self.assertIn("a.txt:1: PRIV-001", out)
        self.assertIn("a.txt:2: PRIV-002", out)

    def test_invalid_private_regex_is_a_usage_error_without_echo(self):
        priv = self.private_file("re:([unclosed\n")
        code, _, err = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 2)
        self.assertNotIn("unclosed", err)

    def test_private_file_inside_the_repo_is_refused(self):
        inside = self.write("private.txt", "zorblax\n")
        code, _, err = self.scan("--private-patterns", str(inside))
        self.assertEqual(code, 2)
        self.assertIn("outside the repository", err)

    def test_private_patterns_apply_to_commit_messages(self):
        priv = self.private_file("zorblax\n")
        self.init_repo()
        self.commit("tell zorblax about it", {"a.txt": "clean\n"})
        code, out, _ = self.scan("--history", "--private-patterns", str(priv))
        self.assertEqual(code, 1)
        self.assertRegex(out, r"commit/[0-9a-f]{12}/message:1: PRIV-001")

    def test_private_patterns_apply_to_staged_blobs(self):
        priv = self.private_file("zorblax\n")
        self.init_repo()
        self.write("a.txt", "zorblax\n")
        self.git("add", "a.txt")
        code, out, _ = self.scan("--staged", "--private-patterns", str(priv))
        self.assertEqual(code, 1)
        self.assertIn("a.txt:1: PRIV-001", out)

    def test_private_patterns_apply_to_commit_identity(self):
        priv = self.private_file("someone-private\n")
        self.init_repo()
        self.commit("work", {"a.txt": "x\n"})
        self.write("b.txt", "y\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "second", env={"GIT_COMMITTER_NAME": "someone-private"})
        _, out, err = self.scan("--history", "--private-patterns", str(priv))
        self.assertIn("/committer:0: PRIV-001", out)
        self.assertNotIn("someone-private", out + err)


class StagedTests(ScrubTestCase):
    def test_staged_violation_is_reported(self):
        self.init_repo()
        self.write("ok.txt", "fine\n")
        self.write("bad.txt", "ghidra\n")
        self.git("add", "-A")
        code, out, _ = self.scan("--staged")
        self.assertEqual(code, 1)
        self.assertIn("bad.txt:1: BAN-GHIDRA", out)

    def test_unstaged_changes_are_ignored(self):
        self.init_repo()
        self.write("ok.txt", "fine\n")
        self.git("add", "-A")
        self.write("later.txt", "ghidra\n")
        code, out, _ = self.scan("--staged")
        self.assertEqual(code, 0, out)

    def test_staged_mode_reads_the_index_not_the_working_tree(self):
        self.init_repo()
        self.write("a.txt", "ghidra\n")
        self.git("add", "a.txt")
        self.write("a.txt", "fixed\n")
        self.assertEqual(self.scan("--staged")[0], 1)

    def test_clean_index_passes_even_if_working_tree_is_dirty(self):
        self.init_repo()
        self.write("a.txt", "fine\n")
        self.git("add", "a.txt")
        self.write("a.txt", "ghidra\n")
        self.assertEqual(self.scan("--staged")[0], 0)

    def test_staged_banned_extension(self):
        self.init_repo()
        self.write("x.exe", PE_BYTES)
        self.git("add", "-A")
        code, out, _ = self.scan("--staged")
        self.assertEqual(code, 1)
        self.assertIn("x.exe:0: EXT-BANNED", out)

    def test_staged_modification_after_a_clean_commit(self):
        self.init_repo()
        self.commit("first", {"a.txt": "fine\n"})
        self.write("a.txt", "fine\ncookie\n")
        self.git("add", "a.txt")
        code, out, _ = self.scan("--staged")
        self.assertIn("a.txt:2: BAN-COOKIE", out)
        self.assertEqual(code, 1)

    def test_staged_deletion_is_not_scanned(self):
        self.init_repo()
        self.commit("first", {"a.txt": "fine\n"})
        self.git("rm", "-q", "a.txt")
        self.assertEqual(self.scan("--staged")[0], 0)

    def test_staged_with_wrong_configured_author_fails(self):
        self.init_repo()
        self.write("a.txt", "fine\n")
        self.git("add", "a.txt")
        with mock.patch.dict(os.environ, {"GIT_AUTHOR_EMAIL": "x@example.org"}):
            code, out, _ = self.scan("--staged")
        self.assertEqual(code, 1)
        self.assertIn("HIST-AUTHOR", out)
        self.assertNotIn("x@example.org", out)

    def test_staged_outside_git_is_a_usage_error(self):
        code, _, err = self.scan("--staged")
        self.assertEqual(code, 2)
        self.assertIn("git repository", err)


class HistoryTests(ScrubTestCase):
    def test_empty_repository_history_passes(self):
        self.init_repo()
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 0, out)

    def test_clean_history_passes(self):
        self.init_repo()
        self.commit("add readme", {"README.md": "hello\n"})
        self.commit("more work\n\nBody text.", {"a.txt": "x\n"})
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 0, out)
        self.assertIn("2 commit(s) audited", out)

    def test_bad_author_name_is_flagged(self):
        self.init_repo()
        self.commit("work", {"a.txt": "x\n"}, env={"GIT_AUTHOR_NAME": "Someone Else"})
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 1)
        self.assertRegex(out, r"commit/[0-9a-f]{12}/author:0: HIST-AUTHOR")
        self.assertNotIn("Someone Else", out)

    def test_bad_author_email_is_flagged_without_echoing_it(self):
        self.init_repo()
        self.commit("work", {"a.txt": "x\n"}, env={"GIT_AUTHOR_EMAIL": "private.person@example.org"})
        code, out, err = self.scan("--history")
        self.assertEqual(code, 1)
        self.assertIn("HIST-AUTHOR", out)
        self.assertNotIn("private.person", out + err)

    def test_only_the_bad_commit_is_named(self):
        self.init_repo()
        self.commit("good", {"a.txt": "x\n"})
        self.commit("bad", {"b.txt": "y\n"}, env={"GIT_AUTHOR_NAME": "Other"})
        bad = self.git("rev-parse", "HEAD").strip()[:12]
        good = self.git("rev-parse", "HEAD~1").strip()[:12]
        _, out, _ = self.scan("--history")
        self.assertIn(bad, out)
        self.assertNotIn(good, out)

    def test_other_branches_are_audited(self):
        self.init_repo()
        self.commit("good", {"a.txt": "x\n"})
        self.git("checkout", "-q", "-b", "side")
        self.commit("bad", {"b.txt": "y\n"}, env={"GIT_AUTHOR_NAME": "Other"})
        self.git("checkout", "-q", "main")
        self.assertEqual(self.scan("--history")[0], 1)

    def test_co_authored_by_trailer_is_flagged(self):
        self.init_repo()
        self.commit("work\n\nCo-Authored-By: A Tool <noreply@example.org>", {"a.txt": "x\n"})
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 1)
        self.assertRegex(out, r"commit/[0-9a-f]{12}/message:3: HIST-TRAILER")

    def test_trailer_check_is_case_and_spacing_insensitive(self):
        self.init_repo()
        self.commit("work\n\nco-authored-by: x", {"a.txt": "x\n"})
        self.assertEqual(self.scan("--history")[0], 1)

    def test_tool_attribution_trailers_are_flagged(self):
        samples = (
            "Generated with [Claude Code](https://claude.com/claude-code)",
            "Generated-by: some tool",
            "Assisted-by: an assistant",
            "Generated by ChatGPT",
            "noreply@anthropic.com",
        )
        for i, sample in enumerate(samples):
            with self.subTest(sample=sample):
                root = self.tmp / f"h{i}"
                root.mkdir()
                self.git("init", "-q", "-b", "main", cwd=root)
                self.write("a.txt", "x\n", root=root)
                self.git("add", "-A", cwd=root)
                self.git("commit", "-q", "-m", f"work\n\n{sample}", cwd=root)
                code, out, _ = self.run_scrub("--repo", str(root), "--history")
                self.assertEqual(code, 1, out)
                self.assertIn("HIST-TRAILER", out)

    def test_ordinary_message_mentioning_authors_is_fine(self):
        self.init_repo()
        self.commit("Rename author field\n\nSigned-off-by: Nugwa628 <x@y.z>", {"a.txt": "x\n"})
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 0, out)

    def test_banned_term_in_commit_message_is_flagged(self):
        self.init_repo()
        self.commit("import the ghidra export", {"a.txt": "x\n"})
        _, out, _ = self.scan("--history")
        self.assertRegex(out, r"commit/[0-9a-f]{12}/message:1: BAN-GHIDRA")

    def test_committer_identity_need_not_match(self):
        self.init_repo()
        self.commit("work", {"a.txt": "x\n"}, env={"GIT_COMMITTER_NAME": "GitHub", "GIT_COMMITTER_EMAIL": "noreply@github.com"})
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 0, out)

    def test_banned_term_in_committer_email_is_flagged(self):
        self.init_repo()
        self.commit("work", {"a.txt": "x\n"}, env={"GIT_COMMITTER_EMAIL": "person@gmail.com"})
        _, out, _ = self.scan("--history")
        self.assertRegex(out, r"/committer:0: BAN-GMAIL")
        self.assertNotIn("person@", out)

    def test_history_outside_git_is_a_usage_error(self):
        code, _, err = self.scan("--history")
        self.assertEqual(code, 2)
        self.assertIn("git repository", err)

    def test_history_content_finds_a_blob_deleted_in_a_later_commit(self):
        self.init_repo()
        self.commit("add", {"a.txt": "ghidra export\n"})
        self.git("rm", "-q", "a.txt")
        self.git("commit", "-q", "-m", "remove")
        self.assertEqual(self.scan()[0], 0)
        code, out, _ = self.scan("--history-content")
        self.assertEqual(code, 1)
        self.assertRegex(out, r"a\.txt@[0-9a-f]{7}:1: BAN-GHIDRA")

    def test_history_content_finds_a_banned_extension_in_old_history(self):
        self.init_repo()
        self.commit("add", {"tool.exe": "text\n"})
        self.git("rm", "-q", "tool.exe")
        self.git("commit", "-q", "-m", "remove")
        _, out, _ = self.scan("--history-content")
        self.assertRegex(out, r"tool\.exe@[0-9a-f]{7}:0: EXT-BANNED")

    def test_history_content_clean(self):
        self.init_repo()
        self.commit("add", {"a.txt": "fine\n"})
        code, out, _ = self.scan("--history-content")
        self.assertEqual(code, 0, out)

    def test_history_content_honours_the_allowlist(self):
        self.init_repo()
        self.commit("add", {"tools/scrub/scrub.py": "ghidra\n", "third_party/d2rl_pluginsdk/a.h": "d2rl_x\n"})
        self.assertEqual(self.scan("--history-content")[0], 0)


class MessageFileTests(ScrubTestCase):
    def message(self, text):
        path = self.tmp / "MSG"
        path.write_text(text)
        return str(path)

    def test_clean_message_passes(self):
        self.init_repo()
        code, out, _ = self.scan("--message-file", self.message("Add the thing\n"))
        self.assertEqual(code, 0, out)

    def test_trailer_in_message_file_is_flagged(self):
        self.init_repo()
        code, out, _ = self.scan("--message-file", self.message("x\n\nCo-Authored-By: y\n"))
        self.assertEqual(code, 1)
        self.assertIn("commit-message:3: HIST-TRAILER", out)

    def test_wrong_identity_is_flagged_for_message_file(self):
        self.init_repo()
        with mock.patch.dict(os.environ, {"GIT_AUTHOR_NAME": "Other"}):
            code, out, _ = self.scan("--message-file", self.message("fine\n"))
        self.assertEqual(code, 1)
        self.assertIn("HIST-AUTHOR", out)

    def test_message_file_mode_does_not_scan_the_tree(self):
        self.init_repo()
        self.write("a.txt", "ghidra\n")
        self.assertEqual(self.scan("--message-file", self.message("fine\n"))[0], 0)

    def test_unreadable_message_file_is_a_usage_error(self):
        self.init_repo()
        self.assertEqual(self.scan("--message-file", str(self.tmp / "none"))[0], 2)


class ManifestSchemaTests(ScrubTestCase):
    def manifest(self, text, name="a.toml"):
        for old in (self.root / "manifests" / "fakegame" / "b1").glob("*"):
            old.unlink()
        self.write(f"manifests/fakegame/b1/{name}", text)
        code, out, _ = self.scan()
        return code, out

    def assert_rejected(self, text, name="a.toml"):
        code, out = self.manifest(text, name)
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"MANIFEST-(SCHEMA|FORMAT)")
        return out

    def test_full_valid_manifest_passes(self):
        code, out = self.manifest(VALID_MANIFEST)
        self.assertEqual(code, 0, out)

    def test_inline_table_form_passes(self):
        text = 'entries = [{name = "a", side = "client", rva = 4096, length = 5, sha256 = "' + "0f" * 32 + '"}]\n'
        self.assertEqual(self.manifest(text)[0], 0)

    def test_manifest_with_only_a_version_passes(self):
        self.assertEqual(self.manifest("schema_version = 2\n")[0], 0)

    def test_unknown_key_is_rejected_with_its_line(self):
        out = self.assert_rejected('[[entries]]\nname = "a"\nlength = 4\nsig = "4883ec28"\n')
        self.assertIn("a.toml:4: MANIFEST-SCHEMA", out)

    def test_contiguous_hex_under_an_unknown_key_is_rejected(self):
        self.assert_rejected('[[entries]]\nname = "a"\nsig = "488b0511223344556677"\n')

    def test_contiguous_hex_inside_a_free_text_field_is_rejected(self):
        for field in ("notes", "name", "kind", "section"):
            with self.subTest(field=field):
                self.assert_rejected(f'[[entries]]\n{field} = "488b0511223344556677"\n')

    def test_patch_bytes_key_is_rejected(self):
        out = self.assert_rejected('[[entries]]\nname = "a"\npatch_bytes = "90 90"\n')
        self.assertIn("a.toml:3: MANIFEST-SCHEMA", out)

    def test_decimal_array_is_rejected(self):
        self.assert_rejected("[[entries]]\npatch = [72, 139, 5, 17, 34, 51, 68, 85]\n")

    def test_decimal_list_in_notes_is_rejected(self):
        self.assert_rejected('[[entries]]\nnotes = "72 139 5 17 34 51 68 85"\n')

    def test_base64_blob_under_an_unknown_key_is_rejected(self):
        self.assert_rejected('[[entries]]\nblob = "SIsFESIzRFVmd4iZ"\n')

    def test_base64_blob_in_notes_is_rejected(self):
        self.assert_rejected('[[entries]]\nnotes = "SGVsbG8gd29ybGQ="\n')
        self.assert_rejected('[[entries]]\nnotes = "SIsFESIzRFVmd4iZqrvM3e7/"\n', name="b.toml")

    def test_numeric_array_under_a_known_key_is_rejected(self):
        self.assert_rejected("[[entries]]\nlength = [1, 2, 3]\n")

    def test_one_line_json_manifest_is_rejected(self):
        out = self.assert_rejected('{"entries":[{"name":"a","sig":"4883ec28"}]}\n', name="a.json")
        self.assertIn("MANIFEST-FORMAT", out)

    def test_one_line_json_with_expected_bytes_is_rejected_twice(self):
        out = self.assert_rejected('{"expected_bytes":"AA"}\n', name="a.json")
        self.assertIn("MANIFEST-RAWBYTES", out)
        self.assertIn("MANIFEST-FORMAT", out)

    def test_other_non_toml_files_are_rejected(self):
        for name in ("a.txt", "a.yaml", "a.bin.txt", "noext"):
            with self.subTest(name=name):
                root = self.tmp / ("nt_" + name.replace(".", "_"))
                root.mkdir()
                self.write(f"manifests/fakegame/b1/{name}", "x = 1\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("MANIFEST-FORMAT", out)

    def test_readme_beside_manifests_is_allowed(self):
        self.write("manifests/fakegame/README.md", "Hash-only manifests.\n")
        self.assertEqual(self.scan()[0], 0)

    def test_invalid_toml_is_rejected(self):
        out = self.assert_rejected('[[entries\nname = "a"\n')
        self.assertIn("not valid TOML", out)

    def test_non_utf8_manifest_is_rejected(self):
        self.write("manifests/fakegame/b1/a.toml", b'name = "\xff\xfe"\n')
        code, out, _ = self.scan()
        self.assertEqual(code, 1)
        self.assertIn("MANIFEST-FORMAT", out)

    def test_side_must_be_client(self):
        self.assert_rejected('[[entries]]\nside = "server"\n')

    def test_rva_and_length_must_be_plain_integers(self):
        for body in ('rva = "4096"', "rva = true", "rva = -1", "length = 0", "length = 1.5", "rva = 99999999999"):
            with self.subTest(body=body):
                self.assert_rejected(f"[[entries]]\n{body}\n")

    def test_sha256_must_be_exactly_64_hex_characters(self):
        for value in ("ab" * 31, "ab" * 33, "zz" * 32, ""):
            with self.subTest(value=value):
                self.assert_rejected(f'[[entries]]\nsha256 = "{value}"\n')

    def test_mask_accepts_only_00_ff_pairs_or_x_question_marks(self):
        for good in ("FF 00 ff 00", "ff00ff", "xx??x.", "XX??"):
            with self.subTest(good=good):
                code, out = self.manifest(f'[[entries]]\nmask = "{good}"\n')
                self.assertEqual(code, 0, out)
        for bad in ("48 8B 05 11", "ff 7f", "", "xx 1x", "AAAA"):
            with self.subTest(bad=bad):
                self.assert_rejected(f'[[entries]]\nmask = "{bad}"\n')

    def test_unknown_table_and_wrong_container_types_are_rejected(self):
        self.assert_rejected("[extra]\nname = 'a'\n")
        self.assert_rejected("[anchors]\nname = 'a'\n")
        self.assert_rejected("entries = [1, 2]\n")
        self.assert_rejected("build = 3\n")
        self.assert_rejected("[build]\nexpected_bytes = 'AA'\n")

    def test_notes_must_be_short_printable_ascii(self):
        self.assert_rejected('[[entries]]\nnotes = "' + "a " * 150 + '"\n')
        self.assert_rejected('[[entries]]\nnotes = "café"\n')

    def test_long_mixed_token_in_notes_is_rejected_but_plain_prose_passes(self):
        self.assert_rejected('[[entries]]\nnotes = "Zm9vYmFyYmF6cXV4MTIzNDU2Nzg5MA"\n')
        code, out = self.manifest('[[entries]]\nnotes = "Entry point of the client side tick handler."\n', name="b.toml")
        self.assertEqual(code, 0, out)

    def test_datetime_value_is_rejected(self):
        self.assert_rejected("[build]\ntimestamp = 2026-01-01T00:00:00Z\n")

    def test_schema_applies_only_under_the_fakegame_directory(self):
        self.write("docs/x.toml", "anything = 1\n")
        self.write("manifests/schema/x.toml", "anything = 1\n")
        self.assertEqual(self.scan()[0], 0)


class TypeChangeAndMergeTests(ScrubTestCase):
    def make_symlink_then_file(self):
        self.init_repo()
        self.commit("link", {"target.txt": "fine\n"})
        os.symlink("target.txt", self.root / "a")
        self.git("add", "a")
        self.git("commit", "-q", "-m", "add link")

    def replace_link_with_file(self, content):
        os.unlink(self.root / "a")
        self.write("a", content)
        self.git("add", "a")

    def test_staged_symlink_to_file_type_change_is_scanned(self):
        self.make_symlink_then_file()
        self.replace_link_with_file("ghidra\n")
        self.assertIn("T", self.git("diff", "--cached", "--name-status").split()[0])
        code, out, _ = self.scan("--staged")
        self.assertEqual(code, 1, out)
        self.assertIn("a:1: BAN-GHIDRA", out)

    def test_history_content_scans_a_type_change_blob(self):
        self.make_symlink_then_file()
        self.replace_link_with_file("ghidra\n")
        self.git("commit", "-q", "-m", "link becomes file")
        self.write("a", "clean now\n")
        self.git("add", "a")
        self.git("commit", "-q", "-m", "clean")
        code, out, _ = self.scan("--history-content")
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"a@[0-9a-f]{7}:1: BAN-GHIDRA")

    def test_history_content_scans_a_merge_only_blob(self):
        self.init_repo()
        self.commit("base", {"a.txt": "base\n"})
        self.git("checkout", "-q", "-b", "side")
        self.commit("side", {"a.txt": "side\n"})
        self.git("checkout", "-q", "main")
        self.commit("main", {"a.txt": "main\n"})
        self.git("merge", "side", check=False)
        self.write("a.txt", "resolved with ghidra\n")
        self.git("add", "a.txt")
        self.git("commit", "-q", "-m", "merge")
        self.write("a.txt", "clean\n")
        self.git("add", "a.txt")
        self.git("commit", "-q", "-m", "clean")
        code, out, _ = self.scan("--history-content")
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"a\.txt@[0-9a-f]{7}:1: BAN-GHIDRA")

    def test_history_content_scans_blobs_only_reachable_from_an_annotated_tag(self):
        self.init_repo()
        self.commit("base", {"a.txt": "fine\n"})
        proc = subprocess.run(["git", "hash-object", "-w", "--stdin"], cwd=self.root, input=b"ghidra\n",
                              stdout=subprocess.PIPE, env=dict(os.environ))
        blob = proc.stdout.decode().strip()
        self.git("tag", "-a", "blobtag", "-m", "tag a blob", blob)
        code, out, _ = self.scan("--history-content")
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"<unnamed>@[0-9a-f]{7}:1: BAN-GHIDRA")

    def test_unreadable_committed_blob_is_an_error_not_a_silent_pass(self):
        self.init_repo()
        self.commit("add", {"a.txt": "fine\n"})
        blob = self.git("rev-parse", "HEAD:a.txt").strip()
        (self.root / ".git" / "objects" / blob[:2] / blob[2:]).unlink()
        code, out, err = self.scan("--history-content")
        self.assertEqual(code, 2, out)
        self.assertIn("git rev-list failed", err)


class TrailerSpellingTests(ScrubTestCase):
    def check_message(self, message):
        self.init_repo()
        self.write("a.txt", "x\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", message)
        return self.scan("--history")

    def test_the_four_extra_spellings_are_rejected(self):
        for trailer in ("AI-assisted-by: Some Assistant", "Powered-by: tool", "Authored-with: tool", "Helped-by: tool"):
            with self.subTest(trailer=trailer):
                root = self.tmp / ("t_" + trailer.split(":")[0].replace("-", "_"))
                root.mkdir()
                self.git("init", "-q", "-b", "main", cwd=root)
                self.write("a.txt", "x\n", root=root)
                self.git("add", "-A", cwd=root)
                self.git("commit", "-q", "-m", f"work\n\n{trailer}", cwd=root)
                code, out, _ = self.run_scrub("--repo", str(root), "--history")
                self.assertEqual(code, 1, out)
                self.assertIn("message:3: HIST-TRAILER", out)

    def test_other_tool_attribution_spellings(self):
        for trailer in ("Generated with something", "Generated by a tool", "Co-developed-by: tool", "Created-by: x",
                        "Written-with: tool", "ai assisted by: x", "Reviewed-by: Claude <x>", "Tested-with: ChatGPT"):
            with self.subTest(trailer=trailer):
                root = self.tmp / ("o_" + str(abs(hash(trailer))))
                root.mkdir()
                self.git("init", "-q", "-b", "main", cwd=root)
                self.write("a.txt", "x\n", root=root)
                self.git("add", "-A", cwd=root)
                self.git("commit", "-q", "-m", f"work\n\n{trailer}", cwd=root)
                code, out, _ = self.run_scrub("--repo", str(root), "--history")
                self.assertEqual(code, 1, out)

    def test_ordinary_human_trailers_pass(self):
        code, out, _ = self.check_message("work\n\nReviewed-by: Ada Lovelace <ada@example.org>\nSigned-off-by: Nugwa628 <x@y.z>\nTested-with: gcc 14")
        self.assertEqual(code, 0, out)

    def test_hook_spellings_are_all_covered(self):
        for key in ("co-authored-by", "generated-by", "assisted-by", "ai-assisted-by", "powered-by", "authored-with"):
            with self.subTest(key=key):
                self.assertTrue(scrub.TRAILER_REGEX.search(f"{key}: x"), key)


class MessageFileCommentTests(ScrubTestCase):
    def message(self, text):
        path = self.tmp / "MSG"
        path.write_text(text)
        return str(path)

    def test_comment_lines_are_ignored(self):
        self.init_repo()
        text = "Add the thing\n\n# Co-Authored-By: shown in the template\n#\tnew file: ghidra.txt\n"
        code, out, _ = self.scan("--message-file", self.message(text))
        self.assertEqual(code, 0, out)

    def test_everything_below_the_scissors_line_is_ignored(self):
        self.init_repo()
        text = ("Add the thing\n\n# ------------------------ >8 ------------------------\n"
                "# Do not modify or remove the line above.\ndiff --git a/x b/x\n+Co-Authored-By: y\n+ghidra\n")
        code, out, _ = self.scan("--message-file", self.message(text))
        self.assertEqual(code, 0, out)

    def test_a_trailer_above_the_scissors_is_still_flagged_with_the_right_line(self):
        self.init_repo()
        text = "Add\n\nCo-Authored-By: y\n# comment\n# ------------------------ >8 ------------------------\n+ok\n"
        code, out, _ = self.scan("--message-file", self.message(text))
        self.assertEqual(code, 1)
        self.assertIn("commit-message:3: HIST-TRAILER", out)

    def test_line_numbers_survive_stripped_comment_lines(self):
        self.init_repo()
        text = "# first\nSubject ghidra\n"
        _, out, _ = self.scan("--message-file", self.message(text))
        self.assertIn("commit-message:2: BAN-GHIDRA", out)

    def test_strip_helper_keeps_line_count(self):
        text = "a\n# b\nc\n# ------------------------ >8 ------------------------\nd\ne"
        stripped = scrub.strip_git_comments(text)
        self.assertEqual(stripped.count("\n"), text.count("\n"))
        self.assertEqual(stripped.split("\n")[0::2][:2], ["a", "c"])


class PngTests(ScrubTestCase):
    def test_valid_png_passes(self):
        code, hits, out = self.rules_hit({"docs/a.png": make_png()})
        self.assertEqual((code, hits), (0, []), out)

    def test_text_chunk_with_a_banned_term_is_flagged_twice(self):
        _, hits, out = self.rules_hit({"docs/a.png": make_png(extra=[(b"tEXt", b"Comment\0exported by ghidra")])})
        self.assertIn("BAN-GHIDRA", hits)
        self.assertIn("BIN-PNG", hits)
        self.assertIn("docs/a.png:0: BAN-GHIDRA", out)

    def test_compressed_text_chunk_is_rejected(self):
        _, hits, _ = self.rules_hit({"a.png": make_png(extra=[(b"zTXt", b"k\0\0" + zlib.compress(b"hidden"))])})
        self.assertEqual(hits, ["BIN-PNG"])

    def test_data_after_iend_is_rejected_and_scanned(self):
        _, hits, _ = self.rules_hit({"a.png": make_png(trailing=b"\0\0\0\0 appended cookie jar")})
        self.assertEqual(sorted(hits), ["BAN-COOKIE", "BIN-PNG"])

    def test_bad_chunk_checksum_is_rejected(self):
        broken = bytearray(make_png())
        broken[-1] ^= 0xFF
        _, hits, _ = self.rules_hit({"a.png": bytes(broken)})
        self.assertIn("BIN-PNG", hits)

    def test_truncated_png_is_rejected(self):
        _, hits, _ = self.rules_hit({"a.png": make_png()[:-5]})
        self.assertIn("BIN-PNG", hits)

    def test_png_chunk_must_start_with_ihdr(self):
        data = b"\x89PNG\r\n\x1a\n" + png_chunk(b"IDAT", b"\0\0") + png_chunk(b"IEND", b"")
        _, hits, _ = self.rules_hit({"a.png": data})
        self.assertIn("BIN-PNG", hits)


class RobustnessTests(ScrubTestCase):
    def test_non_utf8_file_name_never_crashes_output(self):
        raw_name = os.path.join(os.fsencode(self.root), b"caf\xe9_ghidra.txt")
        with open(raw_name, "wb") as fh:
            fh.write(b"ok\n")
        stream = io.TextIOWrapper(io.BytesIO(), encoding="ascii")
        code = scrub.main(["--repo", str(self.root)], out=stream)
        stream.flush()
        text = stream.buffer.getvalue().decode("ascii")
        self.assertEqual(code, 1)
        self.assertIn("caf\\xe9_ghidra.txt:0: BAN-GHIDRA", text)

    def test_non_utf8_file_name_in_a_git_repository(self):
        self.init_repo()
        raw_name = os.path.join(os.fsencode(self.root), b"caf\xe9.txt")
        with open(raw_name, "wb") as fh:
            fh.write(b"ghidra\n")
        self.git("add", "-A")
        for mode in ("", "--staged", "--history-content"):
            with self.subTest(mode=mode):
                stream = io.TextIOWrapper(io.BytesIO(), encoding="ascii")
                argv = ["--repo", str(self.root)] + ([mode] if mode else [])
                code = scrub.main(argv, out=stream)
                stream.flush()
                self.assertEqual(code, 1)
                if mode != "--history-content":
                    self.assertIn("caf\\xe9.txt:1: BAN-GHIDRA", stream.buffer.getvalue().decode("ascii"))

    def test_non_ascii_name_is_escaped_in_output(self):
        self.write("café_cookie.txt", "ok\n")
        stream = io.TextIOWrapper(io.BytesIO(), encoding="ascii")
        scrub.main(["--repo", str(self.root)], out=stream)
        stream.flush()
        self.assertIn("caf\\xe9_cookie.txt", stream.buffer.getvalue().decode("ascii"))

    def test_control_characters_in_a_file_name_cannot_forge_output_lines(self):
        self.write("evil\nscrub: OK ghidra.txt", "x\n")
        _, out, _ = self.scan()
        self.assertNotIn("scrub: OK\n", out)
        self.assertEqual([ln for ln in out.splitlines() if ln.startswith("scrub: OK")], [])
        self.assertIn("evil\\x0ascrub: OK ghidra.txt:0: BAN-GHIDRA", out)

    def test_safe_text_helper(self):
        self.assertEqual(scrub.safe_text("a\tb\x7f"), "a\\x09b\\x7f")
        self.assertEqual(scrub.safe_text("ok"), "ok")


class TagAuditTests(ScrubTestCase):
    def setUp(self):
        super().setUp()
        self.init_repo()
        self.commit("work", {"a.txt": "x\n"})

    def test_good_annotated_tag_passes(self):
        self.git("tag", "-a", "v1", "-m", "release one")
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 0, out)

    def test_lightweight_tag_is_ignored(self):
        self.git("tag", "v1")
        self.assertEqual(self.scan("--history")[0], 0)

    def test_bad_tagger_is_flagged_without_echo(self):
        self.git("tag", "-a", "v1", "-m", "release", env={"GIT_COMMITTER_NAME": "Other Person", "GIT_COMMITTER_EMAIL": "o@example.org"})
        code, out, err = self.scan("--history")
        self.assertEqual(code, 1)
        self.assertIn("tag/v1/tagger:0: HIST-AUTHOR", out)
        self.assertNotIn("Other Person", out + err)
        self.assertNotIn("o@example.org", out + err)

    def test_trailer_in_tag_message_is_flagged(self):
        self.git("tag", "-a", "v1", "-m", "release\n\nCo-Authored-By: x")
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 1)
        self.assertIn("tag/v1/message:3: HIST-TRAILER", out)

    def test_banned_term_in_tag_message_and_name_is_flagged(self):
        self.git("tag", "-a", "ghidra-v1", "-m", "ghidra notes")
        _, out, _ = self.scan("--history")
        self.assertIn("tag/ghidra-v1:0: BAN-GHIDRA", out)
        self.assertIn("tag/ghidra-v1/message:1: BAN-GHIDRA", out)

    def test_nested_tag_is_audited(self):
        self.git("tag", "-a", "inner", "-m", "inner")
        self.git("tag", "-a", "outer", "-m", "Generated with a tool", "inner")
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 1)
        self.assertIn("tag/outer/message", out)

    def test_signed_off_tag_message_without_attribution_passes(self):
        self.git("tag", "-a", "v2", "-m", "Release two\n\nSigned-off-by: Nugwa628 <a@b.c>")
        self.assertEqual(self.scan("--history")[0], 0)


class CommandLineTests(ScrubTestCase):
    def cli(self, *argv, cwd=None):
        return subprocess.run(
            [sys.executable, "-I", str(SCRUB_PY), *argv], cwd=cwd, env=dict(os.environ),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )

    def test_exit_zero_when_clean(self):
        self.write("a.txt", "fine\n")
        proc = self.cli("--repo", str(self.root))
        self.assertEqual(proc.returncode, 0, proc.stdout)

    def test_exit_nonzero_with_file_line_and_rule(self):
        self.write("a.txt", "fine\ncookie\n")
        proc = self.cli("--repo", str(self.root))
        self.assertEqual(proc.returncode, 1)
        self.assertIn("a.txt:2: BAN-COOKIE:", proc.stdout)

    def test_default_repo_is_the_current_directory(self):
        self.write("a.txt", "ghidra\n")
        proc = self.cli(cwd=str(self.root))
        self.assertEqual(proc.returncode, 1)
        self.assertIn("a.txt:1: BAN-GHIDRA", proc.stdout)

    def test_usage_error_exit_code(self):
        proc = self.cli("--repo", str(self.tmp / "missing"))
        self.assertEqual(proc.returncode, 2)

    def test_unknown_flag_exits_non_zero(self):
        self.assertNotEqual(self.cli("--nope").returncode, 0)

    def test_pre_commit_style_invocation_from_the_repo_root(self):
        self.init_repo()
        self.write("a.txt", "volserial\n")
        self.git("add", "a.txt")
        proc = self.cli("--staged", cwd=str(self.root))
        self.assertEqual(proc.returncode, 1)
        self.assertIn("a.txt:1: BAN-VOLSERIAL", proc.stdout)


class NewPublicPatternTests(ScrubTestCase):
    def flagged(self, files):
        code, hits, out = self.rules_hit(files)
        return code, set(hits), out

    def test_packer_name_in_a_path_is_flagged_on_line_zero(self):
        code, hits, out = self.flagged({PATH_CASES["PACKER-PATH"]: "notes\n"})
        self.assertEqual(code, 1)
        self.assertIn("PACKER-PATH", hits)
        self.assertIn(f"{PATH_CASES['PACKER-PATH']}:0: PACKER-PATH", out)

    def test_packer_path_ignores_ordinary_names_and_commit_messages(self):
        code, hits, out = self.flagged({"docs/compress.md": "x\n", "src/xupxy/a.cpp": "x\n"})
        self.assertEqual((code, hits), (0, set()), out)
        self.assertEqual(scrub.Scrubber().check_message("drop the upx step", "m"), [])

    def test_packer_section_names_are_flagged_in_any_file(self):
        for marker in ("UPX1", "UPX!", ".vmp0", ".themida", ".enigma1", ".aspack", ".mpress2", ".nsp0"):
            with self.subTest(marker=marker):
                root = self.tmp / ("ps_" + marker.strip(".!").lower())
                root.mkdir()
                self.write("docs/a.txt", f"sections: {marker}\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("PACKER-SECTION", out)

    def test_packer_section_needs_a_word_boundary(self):
        code, hits, out = self.flagged({"docs/a.txt": "UPX10 and myUPX0 and .vmp and .vmpx\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_dasm_decode_spellings_are_flagged(self):
        for spelling in ("dasm_decode", "DasmDecode", "dasm-decode", "DASM_DECODE_ALL"):
            with self.subTest(spelling=spelling):
                root = self.tmp / ("dd_" + str(abs(hash(spelling))))
                root.mkdir()
                self.write("src/a.cpp", f"call {spelling}(x);\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("BAN-DASM-DECODE", out)

    def test_koishi_is_flagged_in_content_and_in_a_path(self):
        _, hits, out = self.flagged({"src/a.txt": "uses Koishi here\n", "mods/x.koishi": "fine\n"})
        self.assertIn("BAN-KOISHI", hits)
        self.assertIn("mods/x.koishi:0: BAN-KOISHI", out)

    def test_retired_openloader_name_is_flagged_but_the_repo_name_is_not(self):
        _, hits, _ = self.flagged({"a.cpp": "// D2ROpenLoader\n"})
        self.assertIn("NAME-D2ROPENLOADER", hits)

    def test_the_repository_name_is_not_a_retired_name(self):
        code, hits, out = self.flagged({"b.md": "# D2R-OpenLoader\nD2R OpenLoader\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_d2rcore_is_allowed_only_in_the_kept_paths(self):
        files = {
            "compat/d2rcore/api.h": "int D2RCore_Init();\n",
            "docs/specs/d2rcore-compat/group.md": "The D2RCore export table.\n",
            "third_party/d2rl_pluginsdk/sdk.h": "// D2RCore header\n",
        }
        code, hits, out = self.flagged(files)
        self.assertEqual((code, hits), (0, set()), out)

    def test_d2rcore_elsewhere_is_flagged(self):
        files = {
            "core/a.cpp": "D2RCore_Init();\n",
            "compat/abi5/a.h": "// D2RCORE\n",
            "docs/specs/other.md": "D2RCore\n",
            "docs/design/notes.md": "D2RCore\n",
        }
        code, hits, out = self.flagged(files)
        self.assertEqual(code, 1)
        self.assertEqual(out.count("NAME-D2RCORE"), 4, out)

    def test_d2rcore_directory_names_are_not_flagged_but_other_rules_still_apply_there(self):
        code, hits, out = self.flagged({
            "CMakeLists.txt": "add_subdirectory(compat/d2rcore)\nadd_subdirectory(tests/d2rcore)\n",
            "compat/d2rcore/a.cpp": "// ghidra\n",
        })
        self.assertEqual(hits, {"BAN-GHIDRA"}, out)

    def test_d2rcore_is_allowed_in_commit_messages(self):
        self.assertEqual(scrub.Scrubber().check_message("add D2RCore group 02", "m"), [])

    def test_hex_blob_forms(self):
        forms = {
            "c_list": c_byte_list(32),
            "escaped": "".join(f"\\x{i:02x}" for i in range(0x41, 0x41 + 32)),
            "spaced": " ".join(f"{i:02x}" for i in range(0x41, 0x41 + 32)),
            "contiguous": "".join(f"{(i * 7 + 3) % 256:02x}" for i in range(128)),
        }
        for name, blob in forms.items():
            with self.subTest(form=name):
                root = self.tmp / ("hb_" + name)
                root.mkdir()
                self.write("src/a.txt", f"data = {blob}\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("IMG-HEX-BLOB", out)

    def test_short_hex_runs_and_hashes_are_not_hex_blobs(self):
        short = "data = " + c_byte_list(31) + "\n"
        sha = "sha256 = " + "ab" * 32 + "\nsha512 = " + "cd" * 64 + "\n"
        fingerprint = "fp = " + ":".join(f"{i:02X}" for i in range(0x41, 0x41 + 32)) + "\n"
        code, hits, out = self.flagged({"docs/a.txt": short + sha + fingerprint})
        self.assertEqual((code, hits), (0, set()), out)

    def test_zero_padding_is_not_a_hex_blob(self):
        code, hits, out = self.flagged({"docs/a.txt": "pad = " + c_byte_list(0).replace("{}", "{" + ", ".join(["0x00"] * 40) + "}") + "\n" + "0" * 300 + "\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_hex_mz_header_forms(self):
        forms = {
            "c_list": "{" + ", ".join(f"0x{b:02x}" for b in HEX_MZ_BYTES) + "}",
            "contiguous": "".join(f"{b:02x}" for b in HEX_MZ_BYTES),
            "escaped": "".join(f"\\x{b:02x}" for b in HEX_MZ_BYTES),
            "spaced": " ".join(f"{b:02X}" for b in HEX_MZ_BYTES),
        }
        for name, blob in forms.items():
            with self.subTest(form=name):
                root = self.tmp / ("hm_" + name)
                root.mkdir()
                self.write("src/a.txt", f"hdr = {blob}\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("IMG-HEX-MZ", out)

    def test_hex_mz_needs_a_header_shape(self):
        code, hits, out = self.flagged({"docs/a.txt": "ids 4d5a 4d5a77 and ab4d5a90 and 0x4d,0x5b,0x90\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_embedded_pe_in_a_binary_blob_is_flagged(self):
        _, hits, out = self.flagged({"data/blob.dat": b"header\0" + make_pe()})
        self.assertIn("IMG-EMBEDDED-PE", hits)
        self.assertIn("data/blob.dat:0: IMG-EMBEDDED-PE", out)

    def test_pe_appended_to_an_allowed_png_is_flagged(self):
        _, hits, _ = self.flagged({"docs/shot.png": PNG_BYTES + make_pe()})
        self.assertIn("IMG-EMBEDDED-PE", hits)

    def test_pe_appended_to_text_is_flagged(self):
        _, hits, _ = self.flagged({"docs/a.txt": b"plain text\n" + make_pe()})
        self.assertIn("IMG-EMBEDDED-PE", hits)

    def test_mz_without_a_pe_header_is_not_an_embedded_image(self):
        fake = bytearray(make_pe())
        fake[0x80:0x84] = b"XXXX"
        code, hits, out = self.flagged({"docs/a.txt": b"text MZ here\n" + bytes(fake).replace(b"\0", b"\x01")})
        self.assertNotIn("IMG-EMBEDDED-PE", hits, out)

    def test_base64_embedded_pe_is_flagged_even_when_short(self):
        encoded = base64.b64encode(b"prefix bytes" + make_pe()).decode()
        self.assertLess(len(encoded), scrub.B64_BLOB_CHARS)
        _, hits, out = self.flagged({"src/a.cpp": f'static const char k[] = "{encoded}";\n'})
        self.assertIn("IMG-EMBEDDED-PE", hits)
        self.assertNotIn("IMG-B64-BLOB", hits, out)

    def test_wrapped_base64_embedded_pe_is_flagged_with_its_first_line(self):
        encoded = base64.b64encode(make_pe(0x100, 0x180)).decode()
        quoted = "\n".join(f'    "{line}"' for line in wrapped(encoded, 60).split("\n"))
        _, hits, out = self.flagged({"src/a.cpp": f"// image\nstatic const char k[] =\n{quoted};\n"})
        self.assertIn("IMG-EMBEDDED-PE", hits)
        self.assertIn("src/a.cpp:3: IMG-EMBEDDED-PE", out)

    def test_large_base64_blob_is_flagged_inline_and_wrapped(self):
        encoded = base64.b64encode(NOISE_BYTES).decode()
        self.assertGreaterEqual(len(encoded), scrub.B64_BLOB_CHARS)
        for name, text in (("inline", f"blob = '{encoded}'\n"), ("wrapped", wrapped(encoded) + "\n")):
            with self.subTest(form=name):
                root = self.tmp / ("b64_" + name)
                root.mkdir()
                self.write("docs/a.txt", text, root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("IMG-B64-BLOB", out)

    def test_ordinary_encoded_looking_text_is_not_a_base64_blob(self):
        hashes = "\n".join(("%064x" % (i * 0x1234567)) for i in range(1, 8))
        text = "\n".join((
            "/" * 80, "=" * 80, "-" * 80, "a" * 300,
            "token = " + base64.b64encode(NOISE_BYTES[:60]).decode(),
            hashes, "https://example.com/" + "a-b/" * 20,
        ))
        code, hits, out = self.flagged({"docs/a.txt": text + "\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_base64_blob_rules_are_not_allowlisted_in_the_scrubber_directory(self):
        encoded = base64.b64encode(NOISE_BYTES).decode()
        _, hits, _ = self.flagged({"tools/scrub/extra.md": f"{encoded}\n"})
        self.assertIn("IMG-B64-BLOB", hits)


class SpecPatternTests(ScrubTestCase):
    def spec(self, text, rel=SPEC_FILE):
        self.write(rel, text)
        code, out, _ = self.scan()
        hits = {line.split(": ")[1] for line in out.splitlines() if ": " in line and not line.startswith("scrub:")}
        return code, hits, out

    def assert_hit(self, rule, text):
        code, hits, out = self.spec(text)
        self.assertEqual(code, 1, out)
        self.assertIn(rule, hits, out)

    def test_decompiler_name_prefixes(self):
        for name in ("FUN_6fab1234", "DAT_6fab1234", "LAB_6fab1234", "PTR_FUN_6fab1234", "PTR_DAT_1400a"):
            with self.subTest(name=name):
                self.assert_hit("SPEC-DECOMPILER-NAME", f"see {name}\n")

    def test_decompiler_name_is_case_sensitive_and_prefix_bounded(self):
        code, hits, out = self.spec("fun_x data_y LAB DAT FUNCTION_ID PIDAT_X MY_FUN_X\n")
        self.assertEqual((code, hits), (0, set()), out)

    def test_decompiler_parameter_and_local_names(self):
        for name in ("param_1", "param_12", "local_1c", "local_8"):
            with self.subTest(name=name):
                self.assert_hit("SPEC-DECOMPILER-VAR", f"the value {name} is read\n")

    def test_code_wide_decompiler_rules_also_apply_to_specs(self):
        for rule, name in (("DECOMP-NAME", "DAT_14012ab30"), ("DECOMP-IDA-NAME", "sub_401000"), ("DECOMP-TYPE", "uVar1")):
            with self.subTest(rule=rule):
                self.assert_hit(rule, f"the value {name} is read\n")

    def test_plain_words_that_resemble_decompiler_names_pass(self):
        code, hits, out = self.spec("the behaviour is undefined; local_name and param_x and pVarious differ\n")
        self.assertEqual((code, hits), (0, set()), out)

    def test_address_shaped_hex_values(self):
        for value in ("0x14012ab30", "0x7ff6a1b20000", "0x1234abc", "0x00401000", "0x6FAB1234", "0x12345"):
            with self.subTest(value=value):
                self.assert_hit("SPEC-ADDRESS", f"value {value} here\n")

    def test_masks_flags_and_small_constants_are_not_addresses(self):
        text = "\n".join(f"value {v}" for v in (
            "0xFFFFFFFF", "0x7fffffff", "0x80000000", "0x00010000", "0xFFFF", "0x1000", "0x400", "0xFF",
            "0x00000000", "0xffffffffffffffff", "0x3ffff",
        ))
        code, hits, out = self.spec(text + "\n")
        self.assertEqual((code, hits), (0, set()), out)

    def test_labelled_bare_hex_addresses(self):
        for text in ("rva: 1a2b3c4d", "address = 6fab1234", "offset 00401a2c", "ptr@7ff612ab", "base (14012ab30"):
            with self.subTest(text=text):
                self.assert_hit("SPEC-ADDRESS-LABELLED", f"the {text}\n")

    def test_labelled_values_that_are_not_hex_addresses_pass(self):
        code, hits, out = self.spec("offset 100000 and base 12345678 and address deadbeef and rva: 1a2b\n")
        self.assertEqual((code, hits), (0, set()), out)

    def test_struct_offset_shapes(self):
        shapes = (
            "field at +0x1c", "[ebx + 0x20]", "offsetof(Item, id)", "| 0x10 | u32 | owner |", "| +4 | u32 | id |",
            "u32 id; /* 0x04 */", "offset 0x44 holds it", "offset: 0x8",
        )
        for shape in shapes:
            with self.subTest(shape=shape):
                self.assert_hit("SPEC-STRUCT-OFFSET", f"{shape}\n")

    def test_spec_rules_apply_to_nested_spec_directories(self):
        code, hits, out = self.spec("FUN_6fab1234\n", rel="docs/specs/d2rcore-compat/vectors/x/a.txt")
        self.assertIn("SPEC-DECOMPILER-NAME", hits, out)

    def test_spec_rules_do_not_apply_outside_docs_specs(self):
        text = "0x14012ab30 rva: 1a2b3c4d +0x1c offsetof(A, b) param_1 local_1c FUN_ DAT_\n"
        code, hits, out = self.spec(text, rel="docs/design/notes.md")
        self.assertEqual((code, hits), (0, set()), out)
        code, hits, out = self.spec(text, rel="docs/specs.md")
        self.assertEqual((code, hits), (0, set()), out)

    def test_clean_spec_prose_passes(self):
        text = (
            "# Group 02\n\nThe export `plugin_init` takes a version number and returns 0 on success.\n"
            "| field | type |\n|---|---|\n| id | u32 |\n\nThe limit is 4096 bytes (0x1000) and flags use 0x80000000.\n"
        )
        code, hits, out = self.spec(text)
        self.assertEqual((code, hits), (0, set()), out)


class DecompilerNameTests(ScrubTestCase):
    def one(self, rel, text):
        root = self.tmp / ("dn_" + str(abs(hash((rel, text)))))
        root.mkdir()
        self.write(rel, text + "\n", root=root)
        code, out, _ = self.run_scrub("--repo", str(root))
        hits = {line.split(": ")[1] for line in out.splitlines() if ": " in line and not line.startswith("scrub:")}
        return code, hits, out

    def test_ghidra_style_names_fail_in_code_comments_anywhere(self):
        for rel in ("core/host/src/a.cpp", "services/net/b.h", "CMakeLists.txt", "docs/design/c.md", "tools/x/d.py"):
            for name in ("FUN_c0ffee1234", "DAT_140abc12", "PTR_6fab1234", "LAB_6fab1234", "SUB_14000a3b0",
                         "PTR_FUN_140001000", "thunk_FUN_140001000", "Catch_All_@140001000", "switchD_14000a3b0"):
                with self.subTest(rel=rel, name=name):
                    code, hits, out = self.one(rel, f"// {name}: foo")
                    self.assertEqual(code, 1, out)
                    self.assertIn("DECOMP-NAME", hits, out)

    def test_the_brief_example_fails_with_its_line_and_rule(self):
        code, hits, out = self.one("core/host/src/a.cpp", "// FUN_c0ffee1234: foo")
        self.assertIn("core/host/src/a.cpp:1: DECOMP-NAME", out)

    def test_ida_style_names_fail_anywhere(self):
        for name in ("sub_401000", "loc_7FF612AB", "dword_140ab12c", "unk_1400aa00", "byte_6FAB1234"):
            with self.subTest(name=name):
                code, hits, out = self.one("core/a.cpp", f"call {name}();")
                self.assertIn("DECOMP-IDA-NAME", hits, out)

    def test_decompiler_types_and_variables_fail_anywhere(self):
        for name in ("undefined1", "undefined4", "undefined8", "uVar1", "iVar12", "puVar3", "unaff_ESI", "in_EAX"):
            with self.subTest(name=name):
                code, hits, out = self.one("core/a.cpp", f"// {name} here")
                self.assertIn("DECOMP-TYPE", hits, out)

    def test_look_alikes_pass(self):
        text = "\n".join((
            "constexpr int DATA_SIZE = 4; constexpr int PTR_SIZE = 8; // LABEL_ and LABEL_X",
            "FUNCTION_ID FUN_x DAT_ADD SUB_TOTAL EXT_PORT UNK_KIND PTR_ABC",
            "sub_system dword_alignment word_facade off_by_one byte_stream loc_name",
            "the behaviour is undefined; undefined behaviour; local_name param_1 pVarious Variable1",
            "MY_DAT_FILE XDAT_12345 fun_c0ffee1234 dat_c0ffee12",
            "Catch_All_handler switchD_ caseD_ DAT_12 FUN_123",
        ))
        code, hits, out = self.one("core/host/src/a.cpp", text)
        self.assertEqual((code, hits), (0, set()), out)

    def test_hex_with_no_digit_is_not_an_address(self):
        code, hits, out = self.one("core/a.cpp", "FUN_deadbeef DAT_facade")
        self.assertEqual((code, hits), (0, set()), out)

    def test_the_scrubber_files_may_carry_decompiler_examples(self):
        scrubber = scrub.Scrubber()
        for name in ("scrub.py", "test_scrub.py", "README.md"):
            self.assertEqual(scrubber.check_file(f"tools/scrub/{name}", b"// FUN_c0ffee1234 sub_401000 undefined4\n"), [])
        self.assertTrue(scrubber.check_file("tools/scrub/other.txt", b"// FUN_c0ffee1234\n"))

    def test_address_and_offset_rules_stay_spec_only(self):
        text = "0x14012ab30 rva: 1a2b3c4d +0x1c offsetof(A, b) param_1 local_1c"
        code, hits, out = self.one("core/host/src/a.cpp", f"// {text}")
        self.assertEqual((code, hits), (0, set()), out)

    def test_names_in_a_commit_message_fail(self):
        self.assertTrue(scrub.Scrubber().check_message("fix FUN_c0ffee1234", "m"))

    def test_private_patterns_cover_a_synthetic_build_stamp(self):
        priv = self.tmp / "p.txt"
        priv.write_text("[stamps]\n0x11223344\n", encoding="utf-8")
        self.write("a.txt", "stamp = 0x11223344\n")
        code, out, _ = self.run_scrub("--repo", str(self.root), "--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("a.txt:1: PRIV-001: private pattern #1 [stamps] matched", out)


class RealImageManifestTests(ScrubTestCase):
    def flagged(self, files):
        code, hits, out = self.rules_hit(files)
        return code, set(hits), out

    def test_any_file_under_manifests_builds_is_flagged(self):
        for rel in ("manifests/builds/b1/hooks.toml", "manifests/builds/README.md", "manifests/builds/.gitkeep",
                    "manifests/builds/b1/a.json", "pkg/manifests/builds/b/x.toml"):
            with self.subTest(rel=rel):
                root = self.tmp / ("ri_" + rel.replace("/", "_").replace(".", "_"))
                root.mkdir()
                self.write(rel, VALID_MANIFEST, root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{rel}:0: MANIFEST-REALIMAGE", out)

    def test_a_valid_hash_only_build_manifest_still_fails(self):
        code, hits, out = self.flagged({"manifests/builds/b1700000000_123456/hooks.toml": VALID_MANIFEST})
        self.assertEqual((code, hits), (1, {"MANIFEST-REALIMAGE"}), out)

    def test_other_directories_and_loose_files_under_manifests_are_flagged(self):
        for rel in ("manifests/other/x.toml", "manifests/README.md", "manifests/x.toml", "manifests/schemas/a.json"):
            with self.subTest(rel=rel):
                root = self.tmp / ("ri2_" + rel.replace("/", "_").replace(".", "_"))
                root.mkdir()
                self.write(rel, "x = 1\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("MANIFEST-REALIMAGE", out)

    def test_schema_and_fakegame_directories_are_allowed(self):
        code, hits, out = self.flagged({
            "manifests/schema/manifest.schema.json": '{"type": "object"}\n',
            "manifests/schema/README.md": "Schema notes.\n",
            "manifests/fakegame/fake1/hooks.toml": VALID_MANIFEST,
            "manifests/fakegame/README.md": "Fakegame manifests.\n",
        })
        self.assertEqual((code, hits), (0, set()), out)

    def test_fakegame_manifests_stay_hash_only(self):
        _, hits, _ = self.flagged({"manifests/fakegame/f/a.toml": 'expected_bytes = "AA"\n'})
        self.assertTrue({"MANIFEST-RAWBYTES", "MANIFEST-SCHEMA"} <= hits)

    def test_manifest_directories_elsewhere_are_not_covered(self):
        code, hits, out = self.flagged({"docs/manifests/notes.md": "x\n", "sdk/manifests-guide.md": "x\n"})
        self.assertEqual((code, hits), (0, set()), out)


class ImgFreeModeTests(ScrubTestCase):
    EXPECTED = {
        "BAN-KOISHI", "BAN-MAHO", "BAN-D2RSYM", "BAN-DASM", "BAN-DASM-DECODE", "BAN-WINLICENSE", "BAN-BNET-PATCHES",
        "NAME-D2RCORE", "PACKER", "PACKER-PATH", "PACKER-SECTION",
        "IMG-HEX-BLOB", "IMG-HEX-MZ", "MANIFEST-RAWBYTES", "MANIFEST-HEXRUN",
    }

    def img_free(self, files, *extra):
        for rel, content in files.items():
            self.write(rel, content)
        code, out, err = self.scan("--img-free", *extra)
        hits = {line.split(": ")[1] for line in out.splitlines() if ": " in line and not line.startswith("scrub:")}
        return code, hits, out, err

    def test_the_public_rule_subset_is_the_image_related_one(self):
        subset = {r.id for r in scrub.Scrubber(img_free=True).public}
        self.assertEqual(subset, self.EXPECTED)

    def test_every_img_free_family_is_reported(self):
        files = {
            "src/a.txt": "loads plugin.koishi\n",
            "src/b.txt": "opens x.maho and names.d2rsym\n",
            "src/c.txt": "calls dasm_decode\n",
            "src/d.txt": "extern D2RCore_Init();\n",
            "src/e.txt": "section UPX0\n",
            "src/f.txt": "k = " + c_byte_list(40) + "\n",
            "src/g.txt": "k = " + "".join(f"{b:02x}" for b in HEX_MZ_BYTES) + "\n",
            "src/i.dat": b"x\0" + make_pe(),
            "src/j.txt": base64.b64encode(NOISE_BYTES).decode() + "\n",
            "src/k.exe": "text\n",
            "manifests/builds/b/a.toml": VALID_MANIFEST,
            "owner-manifests/d2r-91923-clean/image.toml": "x = 1\n",
            "tools/upx/n.txt": "x\n",
        }
        code, hits, out, _ = self.img_free(files)
        self.assertEqual(code, 1, out)
        for rule in ("BAN-KOISHI", "BAN-MAHO", "BAN-D2RSYM", "BAN-DASM-DECODE", "NAME-D2RCORE", "PACKER-SECTION",
                     "IMG-HEX-BLOB", "IMG-HEX-MZ", "IMG-EMBEDDED-PE",
                     "IMG-B64-BLOB", "EXT-BANNED", "MANIFEST-REALIMAGE", "PATH-PRIVATE-DIR", "PACKER-PATH", "BIN-NOTALLOWED"):
            self.assertIn(rule, hits, out)
        self.assertIn("scrub: img-free mode", out)

    def test_unrelated_rules_are_not_reported(self):
        code, hits, out, _ = self.img_free({
            "src/a.txt": "ghidra and cookie and Reimagined and mail a@gmail.com in /home/x\n",
            "src/b.cpp": "d2rl_start(); od2r(); OpenD2R\n",
            "docs/specs/a.md": "FUN_6fab1234 at 0x14012ab30\n",
        })
        self.assertEqual((code, hits), (0, set()), out)
        self.assertIn("scrub: OK", out)

    def test_the_same_tree_fails_the_normal_scan(self):
        self.write("src/a.txt", "ghidra\n")
        self.assertEqual(self.scan("--img-free")[0], 0)
        self.assertEqual(self.scan()[0], 1)

    def test_allowed_paths_hold_in_img_free_mode(self):
        code, hits, out, _ = self.img_free({"compat/d2rcore/a.h": "D2RCore\n", "docs/specs/d2rcore-compat/a.md": "D2RCore\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_img_free_scans_the_staged_blobs(self):
        self.init_repo()
        self.write("a.txt", "plugin.koishi\n")
        self.git("add", "-A")
        code, out, _ = self.scan("--staged", "--img-free")
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-KOISHI", out)

    def test_img_free_scans_history_content(self):
        self.init_repo()
        self.commit("add", {"a.txt": "plugin.koishi\n"})
        self.commit("remove", {"a.txt": "clean\n"})
        code, out, _ = self.scan("--img-free", "--history-content")
        self.assertEqual(code, 1, out)
        self.assertIn("a.txt@", out)

    def test_img_free_refuses_private_patterns_history_and_message_files(self):
        priv = self.tmp / "p.txt"
        priv.write_text("zzzz\n")
        msg = self.tmp / "msg.txt"
        msg.write_text("x\n")
        for extra in (("--private-patterns", str(priv)), ("--history",), ("--message-file", str(msg))):
            with self.subTest(extra=extra):
                code, _, err = self.scan("--img-free", *extra)
                self.assertEqual(code, 2, err)
                self.assertIn("--img-free", err)

    def test_img_free_refuses_the_private_pattern_environment_variable(self):
        priv = self.tmp / "p.txt"
        priv.write_text("zzzz\n")
        with mock.patch.dict(os.environ, {"SCRUB_PRIVATE_PATTERNS": str(priv)}):
            code, _, err = self.scan("--img-free")
        self.assertEqual(code, 2, err)

    def test_clean_tree_passes(self):
        code, hits, out, _ = self.img_free({"src/main.cpp": "int main() { return 0; }\n", "manifests/fakegame/f/a.toml": VALID_MANIFEST})
        self.assertEqual((code, hits), (0, set()), out)


class PrivateCategoryTests(ScrubTestCase):
    TEMPLATE = SCRUB_PY.parent / "private-patterns.template"

    def private_file(self, text):
        path = self.tmp / "private-patterns.txt"
        path.write_text(text, encoding="utf-8")
        return path

    def test_category_headers_label_the_message_and_keep_global_ids(self):
        priv = self.private_file("# note\n[stamps]\nzorblax1\n[rvas]\nre:quux[0-9]+\n[names]\nfrobnitz\n")
        self.write("a.txt", "zorblax1\nquux77\nfrobnitz\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("a.txt:1: PRIV-001: private pattern #1 [stamps] matched", out)
        self.assertIn("a.txt:2: PRIV-002: private pattern #2 [rvas] matched", out)
        self.assertIn("a.txt:3: PRIV-003: private pattern #3 [names] matched", out)
        self.assertIn("3 private pattern(s) loaded", out)

    def test_patterns_before_any_header_have_no_category_and_headers_are_case_insensitive(self):
        priv = self.private_file("plainterm\n[EMAILS]\nsomeone-at-nowhere\n")
        self.write("a.txt", "plainterm\nsomeone-at-nowhere\n")
        _, out, _ = self.scan("--private-patterns", str(priv))
        self.assertIn("a.txt:1: PRIV-001: private pattern #1 matched", out)
        self.assertIn("a.txt:2: PRIV-002: private pattern #2 [emails] matched", out)

    def test_a_bracketed_line_with_other_text_is_a_literal_pattern(self):
        priv = self.private_file("[not a header]\n")
        self.write("a.txt", "x [not a header] y\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-001", out)

    def test_output_never_prints_the_private_term_or_category_values(self):
        priv = self.private_file("[names]\nsecretzorp\n")
        self.write("a.txt", "secretzorp\n")
        _, out, _ = self.scan("--private-patterns", str(priv))
        self.assertNotIn("secretzorp", out)

    def test_private_patterns_are_refused_in_ci(self):
        priv = self.private_file("[names]\nzorp\n")
        for var in ("CI", "GITHUB_ACTIONS"):
            for value in ("true", "1", "yes"):
                with self.subTest(var=var, value=value), mock.patch.dict(os.environ, {var: value}):
                    code, out, err = self.scan("--private-patterns", str(priv))
                    self.assertEqual(code, 2, err)
                    self.assertIn("local-only", err)
                    self.assertEqual(out, "")

    def test_the_environment_variable_is_refused_in_ci_too(self):
        priv = self.private_file("zorp\n")
        with mock.patch.dict(os.environ, {"SCRUB_PRIVATE_PATTERNS": str(priv), "CI": "true"}):
            code, _, err = self.scan()
        self.assertEqual(code, 2, err)

    def test_falsey_ci_values_do_not_block_private_patterns(self):
        priv = self.private_file("zorp\n")
        for value in ("", "0", "false", "no"):
            with self.subTest(value=value), mock.patch.dict(os.environ, {"CI": value}):
                self.assertEqual(self.scan("--private-patterns", str(priv))[0], 0)

    def test_ci_without_private_patterns_still_runs_the_public_scan(self):
        self.write("a.txt", "ghidra\n")
        with mock.patch.dict(os.environ, {"CI": "true", "GITHUB_ACTIONS": "true"}):
            code, out, _ = self.scan()
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)

    def test_template_has_only_comments_and_category_headers(self):
        lines = [l.strip() for l in self.TEMPLATE.read_text(encoding="utf-8").splitlines() if l.strip()]
        headers = [l for l in lines if scrub.PRIVATE_CATEGORY_RE.fullmatch(l)]
        self.assertEqual(headers, ["[stamps]", "[rvas]", "[names]", "[emails]"])
        self.assertEqual([l for l in lines if not l.startswith("#") and l not in headers], [])

    def test_unfilled_template_copy_is_refused_as_zero_patterns(self):
        copy = self.tmp / "copy.template"
        copy.write_bytes(self.TEMPLATE.read_bytes())
        self.write("a.txt", "anything\n")
        code, _, err = self.scan("--private-patterns", str(copy))
        self.assertEqual(code, 2)
        self.assertIn("loaded 0 patterns", err)

    def test_template_scans_clean_as_part_of_the_repository(self):
        self.assertEqual(scrub.Scrubber().check_file("tools/scrub/private-patterns.template", self.TEMPLATE.read_bytes()), [])


class ProtocolNameTests(ScrubTestCase):
    def flagged(self, files):
        code, hits, out = self.rules_hit(files)
        return code, set(hits), out

    def test_plugin_sdk_protocol_names_pass_everywhere(self):
        lines = (
            "constexpr auto id = D2RL_PLUGIN_MANIFEST_RESOURCE_ID;",
            "if (v > D2RL_PLUGIN_ABI_VERSION || v < D2RL_PLUGIN_MIN_ABI_VERSION) {}",
            'GetProcAddress(m, D2RL_PLUGIN_GET_INFO_EXPORT);',
            "D2RL_PLUGIN_EXPORT int plugin_load();",
            "set(D2RL_PLUGIN_SDK_DIR ${CMAKE_SOURCE_DIR}/third_party/d2rl_pluginsdk)",
            "struct D2RLPluginInfo {};",
            "using D2RLPluginApi4 = int;",
        )
        for rel in ("core/host/src/manifest.cpp", "services/net/tests/fixtures/a.cpp", "core/patching/CMakeLists.txt"):
            with self.subTest(rel=rel):
                code, hits, out = self.flagged({rel: "\n".join(lines) + "\n"})
                self.assertEqual((code, hits), (0, set()), out)

    def test_plugin_sdk_cpp_namespace_passes_but_lowercase_fails(self):
        code, hits, out = self.flagged({"core/host/src/a.cpp": "D2RL::PluginInfo info; D2RL::Mutations::Apply(x);\n"})
        self.assertEqual((code, hits), (0, set()), out)
        _, hits, out = self.flagged({"core/host/src/a.cpp": "d2rl::core::Host h;\n"})
        self.assertEqual(hits, {"NAME-D2RL"}, out)

    def test_the_vendored_path_string_passes_everywhere(self):
        code, hits, out = self.flagged({"core/CMakeLists.txt": "add_subdirectory(${ROOT}/third_party/d2rl_pluginsdk sdk)\n"})
        self.assertEqual((code, hits), (0, set()), out)

    def test_other_d2rl_names_still_fail_outside_the_kept_paths(self):
        for text in ("d2rl_core_foo();", "D2RL_OTHER_THING", "d2rl::Plugin p;", "third_party/d2rl_pluginsdk_x",
                     "my_third_party/d2rl_pluginsdk", "XD2RL_PLUGIN_ABI_VERSION", "D2RL_PLUGIN_abi", "d2rl_plugin_abi_version"):
            with self.subTest(text=text):
                root = self.tmp / ("pn_" + str(abs(hash(text))))
                root.mkdir()
                self.write("core/a.cpp", text + "\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("a.cpp:1: NAME-D2RL", out)

    def test_an_allowed_name_does_not_excuse_another_name_on_the_same_line(self):
        _, hits, out = self.flagged({"core/a.cpp": "use(D2RL_PLUGIN_ABI_VERSION, d2rl_core_foo);\n"})
        self.assertEqual(hits, {"NAME-D2RL"}, out)

    def test_protocol_allowance_covers_only_the_naming_rule(self):
        _, hits, _ = self.flagged({"core/a.cpp": "D2RL_PLUGIN_ABI_VERSION // ghidra\n"})
        self.assertEqual(hits, {"BAN-GHIDRA"})

    def test_fixture_names_pass_in_core_host_cmake_and_the_kept_paths(self):
        text = "set(D2RL_FIXTURES a b)\nforeach(n ${D2RL_FIXTURES})\n  add_dependencies(t d2rl_fixture_${n})\nendforeach()\n"
        code, hits, out = self.flagged({
            "core/host/CMakeLists.txt": text,
            "compat/abi4/fixtures/CMakeLists.txt": text,
            "compat/tests/abi4/fixtures/CMakeLists.txt": text,
        })
        self.assertEqual((code, hits), (0, set()), out)

    def test_fixture_names_fail_elsewhere(self):
        for rel in ("services/net/CMakeLists.txt", "core/patching/CMakeLists.txt", "core/host/src/a.cpp", "core/host/tests/CMakeLists.txt"):
            for text in ("set(D2RL_FIXTURES a)", "add_dependencies(t d2rl_fixture_x)"):
                with self.subTest(rel=rel, text=text):
                    root = self.tmp / ("fx_" + str(abs(hash((rel, text)))))
                    root.mkdir()
                    self.write(rel, text + "\n", root=root)
                    code, out, _ = self.run_scrub("--repo", str(root))
                    self.assertEqual(code, 1, out)
                    self.assertIn("NAME-D2RL", out)

    def test_fixture_allowance_in_core_host_cmake_is_name_scoped(self):
        _, hits, _ = self.flagged({"core/host/CMakeLists.txt": "D2RL_FIXTURES d2rl_fixture_x d2rl_other\n"})
        self.assertEqual(hits, {"NAME-D2RL"})
        _, hits, _ = self.flagged({"core/host/CMakeLists.txt": "D2RL_FIXTURES_EXTRA\n"})
        self.assertEqual(hits, {"NAME-D2RL"})

    def test_every_protocol_allowance_is_listed_in_the_table(self):
        patterns = " ".join(a.pattern for a in scrub.PROTOCOL_NAME_ALLOW)
        for needle in ("D2RL_PLUGIN_", "D2RLPlugin", "D2RL_PLUGIN_SDK_DIR", "third_party/d2rl_pluginsdk", "D2RL_FIXTURES", "d2rl_fixture_"):
            self.assertIn(needle, patterns)


class PerformanceTests(ScrubTestCase):
    def test_many_clean_files_scan_quickly(self):
        import time
        for i in range(400):
            self.write(f"src/f{i}.cpp", "int f() { return 1; }\n" * 200)
        start = time.monotonic()
        code, out, _ = self.scan()
        self.assertEqual(code, 0, out)
        self.assertLess(time.monotonic() - start, 5.0)


class SchemaV2ManifestTests(ScrubTestCase):
    SAMPLE = (
        'schema_version = 2\n\n'
        '[image]\n'
        'key = "fakegame-v1"\n'
        'sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"\n\n'
        '[build]\n'
        'time_date_stamp = 0x60000001\n'
        'size_of_image = 0x10000\n\n'
        '[[entry]]\n'
        'name = "site_frame"\n'
        'side = "fakegame"\n'
        'kind = "inline"\n'
        'rva = 0x1200\n'
        'length = 16\n'
        'mask = "ffffffffffffffffffffffffffffffff"\n'
        'sha256 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"\n'
    )

    def test_valid_schema_v2_fakegame_manifest_passes(self):
        self.write("manifests/fakegame/core.toml", self.SAMPLE)
        code, out, _ = self.scan()
        self.assertEqual(code, 0, out)

    def test_schema_v2_rejects_client_side_in_fakegame_manifest(self):
        self.write("manifests/fakegame/core.toml", self.SAMPLE.replace('side = "fakegame"', 'side = "client"'))
        code, out, _ = self.scan()
        self.assertEqual(code, 1, out)
        self.assertIn("MANIFEST-SCHEMA", out)

    def test_schema_v2_rejects_unknown_image_key(self):
        self.write("manifests/fakegame/core.toml", self.SAMPLE.replace('key = "fakegame-v1"', 'key = "fakegame-v1"\nextra = "bad"'))
        code, out, _ = self.scan()
        self.assertEqual(code, 1, out)
        self.assertIn("MANIFEST-SCHEMA", out)

    def test_schema_v2_rejects_bad_image_sha256(self):
        self.write("manifests/fakegame/core.toml", self.SAMPLE.replace("0123456789abcdef" * 4, "not-a-hash"))
        code, out, _ = self.scan()
        self.assertEqual(code, 1, out)
        self.assertIn("MANIFEST-SCHEMA", out)


class IncrementalPushTests(ScrubTestCase):
    ZERO_SHA = "0" * 40

    def run_scrub_stdin(self, stdin_text, *argv):
        buf = io.StringIO()
        err = io.StringIO()
        with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(err):
            code = scrub.main(list(argv), stdin=io.StringIO(stdin_text))
        return code, buf.getvalue(), err.getvalue()

    def set_origin(self, ref="main", target="HEAD"):
        sha = self.git("rev-parse", target).strip()
        self.git("update-ref", f"refs/remotes/origin/{ref}", sha)
        return sha

    def write_private(self, content):
        priv = self.tmp / "private.patterns"
        priv.write_text(content, encoding="utf-8")
        return priv

    def test_range_scans_only_new_commits(self):
        self.init_repo()
        self.commit("legacy ghidra commit", {"old.txt": "ghidra\n"})
        self.set_origin("main")
        self.commit("clean addition", {"new.txt": "clean\n"})
        self.assertEqual(self.scan("--history", "--history-content")[0], 1)
        code, out, _ = self.scan("--history", "--history-content", "--range", "HEAD --not --remotes=origin")
        self.assertEqual(code, 0, out)
        self.assertIn("1 commit(s) audited", out)
        self.assertIn("1 historical file version(s) scanned", out)

    def test_range_catches_private_pattern_in_new_commit(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.commit("new work", {"b.txt": "contains secret_token_xyz\n"})
        priv = self.write_private("secret_token_xyz\n")
        code, out, _ = self.scan(
            "--history", "--history-content", "--private-patterns", str(priv),
            "--range", "HEAD --not --remotes=origin",
        )
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-001", out)
        self.assertNotIn("secret_token_xyz", out)

    def test_range_ignores_unrelated_local_branch(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.git("checkout", "-q", "-b", "other-lane")
        self.commit("bad ghidra work", {"bad.txt": "ghidra and secret_token_xyz\n"}, env={"GIT_AUTHOR_NAME": "Other"})
        self.git("checkout", "-q", "-b", "my-lane", "origin/main")
        self.commit("clean lane work", {"good.txt": "clean\n"})
        priv = self.write_private("secret_token_xyz\n")
        self.assertEqual(self.scan("--history", "--history-content", "--private-patterns", str(priv))[0], 1)
        code, out, _ = self.scan(
            "--history", "--history-content", "--private-patterns", str(priv),
            "--range", "HEAD --not --remotes=origin",
        )
        self.assertEqual(code, 0, out)
        self.assertIn("1 commit(s) audited", out)

    def test_range_catches_copied_allowlisted_blob_at_new_path(self):
        self.init_repo()
        self.commit("base", {"tools/scrub/scrub.py": "ghidra\n"})
        self.set_origin("main")
        self.commit("copy to non-allowlisted path", {"src/leaked.py": "ghidra\n"})
        code, out, _ = self.scan("--history-content", "--range", "HEAD --not --remotes=origin")
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)

    def test_range_works_with_img_free(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.git("checkout", "-q", "-b", "bad-other")
        self.commit("exe on other", {"bad.bin": PE_BYTES})
        self.git("checkout", "-q", "-b", "feat", "origin/main")
        self.commit("clean", {"b.txt": "ok\n"})
        code, out, _ = self.scan("--img-free", "--history-content", "--range", "HEAD --not --remotes=origin")
        self.assertEqual(code, 0, out)
        self.commit("exe on feat", {"feat.bin": PE_BYTES})
        code, out, _ = self.scan("--img-free", "--history-content", "--range", "HEAD --not --remotes=origin")
        self.assertEqual(code, 1, out)
        self.assertIn("BIN-EXECUTABLE", out)

    def test_range_usage_errors(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.assertEqual(self.scan("--range", "HEAD")[0], 2)
        self.assertEqual(self.scan("--staged", "--range", "HEAD")[0], 2)
        self.assertEqual(self.scan("--history", "--range", "")[0], 2)

    def test_pre_push_catches_private_pattern_in_new_commit(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.commit("add secret", {"secret.txt": "has private_needle_99\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-001", out)
        self.assertNotIn("private_needle_99", out)

    def test_pre_push_unrelated_local_branch_does_not_block_push(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.git("checkout", "-q", "-b", "broken-lane")
        self.commit("bad commit", {"bad.txt": "ghidra private_needle_99\n"}, env={"GIT_AUTHOR_NAME": "Other"})
        self.git("tag", "-a", "ghidra-unpushed", "-m", "bad tag")
        self.git("checkout", "-q", "-b", "clean-lane", "origin/main")
        self.commit("clean commit", {"ok.txt": "clean\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin = f"refs/heads/clean-lane {head} refs/heads/clean-lane {self.ZERO_SHA}\n"
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv))
        self.assertEqual(code, 0, out)
        self.assertIn("2 commit(s) audited", out)

    def test_pre_push_branch_deletion_scans_nothing(self):
        self.init_repo()
        self.commit("bad", {"bad.txt": "ghidra\n"})
        old = self.git("rev-parse", "HEAD").strip()
        stdin = f"(delete) {self.ZERO_SHA} refs/heads/old {old}\n"
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 0, out)
        self.assertIn("0 commit(s) audited", out)
        self.assertIn("0 historical file version(s) scanned", out)

    def test_pre_push_no_new_commits_scans_nothing(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        base = self.git("rev-parse", "HEAD").strip()
        stdin = f"refs/heads/feat {base} refs/heads/feat {base}\n"
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 0, out)
        self.assertIn("0 commit(s) audited", out)
        self.assertIn("0 historical file version(s) scanned", out)

    def test_pre_push_does_not_trust_stale_remote_tracking_refs(self):
        repo_root = SCRUB_PY.parents[2]
        hook_src = repo_root / ".githooks" / "pre-push"
        public_bare = self.tmp / "public.git"
        private_bare = self.tmp / "private.git"
        self.git("init", "--bare", "-q", str(public_bare), cwd=self.tmp)
        self.git("init", "--bare", "-q", str(private_bare), cwd=self.tmp)
        self.init_repo()
        self.write("tools/scrub/scrub.py", SCRUB_PY.read_bytes())
        hook_dst = self.write(".githooks/pre-push", hook_src.read_bytes())
        os.chmod(hook_dst, 0o755)
        self.commit("clean base", {"base.txt": "ok\n"})
        self.git("remote", "add", "origin", str(private_bare))
        self.git("remote", "set-url", "--push", "origin", str(public_bare))
        self.git("push", "-q", str(public_bare), "main")
        self.commit("private mirror commit", {"old.txt": "ghidra and private_needle_99\n"})
        bad_base = self.git("rev-parse", "HEAD").strip()
        self.git("push", "-q", str(private_bare), "main")
        self.git("fetch", "-q", "origin")
        self.git("checkout", "-q", "-b", "feat")
        self.commit("clean child", {"new.txt": "clean\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        # New branch without --remote-url must not trust refs/remotes/origin/main.
        stdin_new = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin_new, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("PRIV-001", out)
        # With pushurl pointing at public_bare, the real hook must query pushurl and reject the private mirror commit.
        env = dict(os.environ, SCRUB_PRIVATE_PATTERNS=str(priv))
        push_mismatch = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "push", "origin", "feat"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertNotEqual(push_mismatch.returncode, 0, push_mismatch.stdout + push_mismatch.stderr)
        self.assertIn("2 commit(s) audited", push_mismatch.stdout + push_mismatch.stderr)
        self.assertIn("BAN-GHIDRA", push_mismatch.stdout + push_mismatch.stderr)
        self.assertIn("PRIV-001", push_mismatch.stdout + push_mismatch.stderr)
        # Manually fetched local tracking ref not on the destination must also be ignored.
        self.git("remote", "set-url", "origin", str(public_bare))
        self.git("update-ref", "refs/remotes/origin/injected", bad_base)
        push_injected = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "push", "origin", "feat"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertNotEqual(push_injected.returncode, 0, push_injected.stdout + push_injected.stderr)
        self.assertIn("BAN-GHIDRA", push_injected.stdout + push_injected.stderr)
        self.assertIn("PRIV-001", push_injected.stdout + push_injected.stderr)
        # Updating an existing remote ref at bad_base excludes only bad_base (from stdin) and passes.
        stdin_update = f"refs/heads/feat {head} refs/heads/feat {bad_base}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin_update, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 0, out)
        self.assertIn("1 commit(s) audited", out)

    def test_pre_push_new_branch_catches_bad_commit_on_top_of_main(self):
        bare = self.tmp / "remote.git"
        self.git("init", "--bare", "-q", str(bare), cwd=self.tmp)
        self.init_repo()
        self.commit("base clean", {"base.txt": "ok\n"})
        self.git("push", "-q", str(bare), "main")
        self.git("checkout", "-q", "-b", "feat")
        self.commit("bad commit with ghidra", {"leak.txt": "ghidra and private_needle_99\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin, "--repo", str(self.root), "--pre-push", f"--remote-url={bare}", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("1 commit(s) audited", out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("PRIV-001", out)
        self.assertNotIn("private_needle_99", out)

    def test_pre_push_new_branch_does_not_rescan_bad_commit_already_on_main(self):
        bare = self.tmp / "remote.git"
        self.git("init", "--bare", "-q", str(bare), cwd=self.tmp)
        self.init_repo()
        self.commit("base bad", {"old.txt": "ghidra and private_needle_99\n"})
        bad_base = self.git("rev-parse", "HEAD").strip()
        self.git("push", "-q", str(bare), "main")
        # Add an un-fetched commit on the bare remote to verify non-local advertised OIDs are ignored cleanly.
        other = self.tmp / "other"
        self.git("clone", "-q", str(bare), str(other), cwd=self.tmp)
        self.write("remote_only.txt", "only on remote\n", root=other)
        self.git("add", "-A", cwd=other)
        self.git("commit", "-q", "-m", "remote only", cwd=other)
        self.git("push", "-q", "origin", "HEAD:refs/heads/other-lane", cwd=other)
        self.git("checkout", "-q", "-b", "feat")
        self.commit("clean child", {"new.txt": "clean\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin_new = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin_new, "--repo", str(self.root), "--pre-push", f"--remote-url={bare}", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 0, out)
        self.assertIn("1 commit(s) audited", out)
        stdin_update = f"refs/heads/feat {head} refs/heads/feat {bad_base}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin_update, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 0, out)
        self.assertIn("1 commit(s) audited", out)

    def test_pre_push_update_skips_public_commits_merged_from_another_branch(self):
        bare = self.tmp / "remote.git"
        self.git("init", "--bare", "-q", str(bare), cwd=self.tmp)
        self.init_repo()
        self.commit("clean base", {"base.txt": "clean\n"})
        self.git("push", "-q", str(bare), "main")
        self.git("checkout", "-q", "-b", "feat")
        self.commit("feat start", {"feat.txt": "clean\n"})
        feat_old = self.git("rev-parse", "HEAD").strip()
        self.git("push", "-q", str(bare), "feat")
        # A commit that is already public on the remote's main, with a message the private patterns match.
        self.git("checkout", "-q", "main")
        self.commit("public private_needle_99", {"main2.txt": "clean\n"})
        self.git("push", "-q", str(bare), "main")
        self.git("checkout", "-q", "feat")
        self.git("merge", "-q", "--no-edit", "main")
        self.commit("feat more", {"feat2.txt": "clean\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin = f"refs/heads/feat {head} refs/heads/feat {feat_old}\n"
        # Without the push URL the merged-in public commit is rescanned and flagged.
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        # With it, the remote already advertises that commit, so only the new ones are audited.
        code, out, _ = self.run_scrub_stdin(
            stdin, "--repo", str(self.root), "--pre-push", f"--remote-url={bare}", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 0, out)
        self.assertIn("2 commit(s) audited", out)
        # A new, unpublished commit with a private match is still caught on an update.
        self.commit("leak private_needle_99", {"feat3.txt": "clean\n"})
        head2 = self.git("rev-parse", "HEAD").strip()
        stdin2 = f"refs/heads/feat {head2} refs/heads/feat {feat_old}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin2, "--repo", str(self.root), "--pre-push", f"--remote-url={bare}", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertNotIn("private_needle_99", out)

    def test_pre_push_new_branch_fails_closed_when_ls_remote_fails(self):
        empty_bare = self.tmp / "empty.git"
        self.git("init", "--bare", "-q", str(empty_bare), cwd=self.tmp)
        unrelated_bare = self.tmp / "unrelated.git"
        self.git("init", "--bare", "-q", str(unrelated_bare), cwd=self.tmp)
        other = self.tmp / "other_repo"
        other.mkdir()
        self.git("init", "-q", "-b", "main", cwd=other)
        self.write("u.txt", "unrelated\n", root=other)
        self.git("add", "-A", cwd=other)
        self.git("commit", "-q", "-m", "unrelated", cwd=other)
        self.git("push", "-q", str(unrelated_bare), "main", cwd=other)
        self.init_repo()
        self.commit("base bad", {"old.txt": "ghidra and private_needle_99\n"})
        self.set_origin("main")
        self.git("checkout", "-q", "-b", "feat")
        self.commit("clean child", {"new.txt": "clean\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        # Omitted, empty, dash-prefixed, unreachable, empty-remote, and unrelated-remote URLs all fail closed.
        code, out, _ = self.run_scrub_stdin(
            stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("2 commit(s) audited", out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("PRIV-001", out)
        for bad_url in ("", "--all", str(self.tmp / "missing.git"), str(empty_bare), str(unrelated_bare)):
            code, out, _ = self.run_scrub_stdin(
                stdin, "--repo", str(self.root), "--pre-push", f"--remote-url={bad_url}", "--private-patterns", str(priv),
            )
            self.assertEqual(code, 1, (bad_url, out))
            self.assertIn("2 commit(s) audited", out)
        # ls-remote subprocess failure, timeout, and malformed output must all fail closed.
        orig_run = subprocess.run

        def make_ls_remote_mock(behavior):
            def wrapped(cmd, *a, **kw):
                if "ls-remote" in cmd:
                    return behavior(cmd)
                return orig_run(cmd, *a, **kw)
            return wrapped

        for behavior in (
            lambda cmd: subprocess.CompletedProcess(cmd, 128, b"", b"fatal: cannot read remote\n"),
            lambda cmd: (_ for _ in ()).throw(subprocess.TimeoutExpired(cmd, 60)),
            lambda cmd: subprocess.CompletedProcess(cmd, 0, b"not-a-valid-ls-remote-line\n", b""),
        ):
            with mock.patch.object(scrub.subprocess, "run", side_effect=make_ls_remote_mock(behavior)):
                code, out, _ = self.run_scrub_stdin(
                    stdin, "--repo", str(self.root), "--pre-push", "--remote-url=https://example.com/r.git",
                    "--private-patterns", str(priv),
                )
            self.assertEqual(code, 1, out)
            self.assertIn("2 commit(s) audited", out)

    def test_pre_push_and_history_audit_embedded_tag_header_names(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        base = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("secret_tag_hdr\n")
        self.git("tag", "-a", "secret_tag_hdr", "-m", "clean message")
        tag_sha = self.git("rev-parse", "refs/tags/secret_tag_hdr").strip()
        # Renamed destination ref looks clean, but embedded tag header carries the private term.
        stdin = f"refs/tags/secret_tag_hdr {tag_sha} refs/tags/clean-v1 {self.ZERO_SHA}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-001", out)
        self.assertNotIn("secret_tag_hdr", out)
        # Nested tag: outer tag name is clean, inner tag header carries a banned term.
        self.git("tag", "-d", "secret_tag_hdr")
        self.git("tag", "-a", "ghidra-inner", "-m", "inner clean")
        self.git("tag", "-a", "clean-outer", "-m", "outer clean", "ghidra-inner")
        outer_sha = self.git("rev-parse", "refs/tags/clean-outer").strip()
        stdin_nested = f"refs/tags/clean-outer {outer_sha} refs/tags/clean-outer {base}\n"
        code, out, _ = self.run_scrub_stdin(stdin_nested, "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 1, out)
        self.assertIn("tag/clean-outer:0: BAN-GHIDRA", out)
        # Delete the local inner ref so only the nested chain carries the inner tag header in full --history.
        self.git("tag", "-d", "ghidra-inner")
        code, out, _ = self.scan("--history")
        self.assertEqual(code, 1, out)
        self.assertIn("tag/clean-outer:0: BAN-GHIDRA", out)

    def test_tag_pointing_directly_at_tree_scans_all_tree_paths(self):
        self.init_repo()
        self.commit("base", {"tools/scrub/scrub.py": "ghidra\n", "ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        scrub_blob = self.git("rev-parse", "HEAD:tools/scrub/scrub.py").strip()
        clean_blob = self.git("rev-parse", "HEAD:ok.txt").strip()
        # Build a tree reusing existing blob SHAs under non-allowlisted / banned-extension paths.
        src_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {scrub_blob}\tleaked.py\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        root_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {clean_blob}\ttool.exe\n040000 tree {src_tree}\tsrc\n",
            stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        self.git("tag", "-a", "treetag", "-m", "tag a tree", root_tree)
        self.git("tag", "-a", "outer-treetag", "-m", "nested tree tag", "treetag")
        outer_sha = self.git("rev-parse", "refs/tags/outer-treetag").strip()
        # Even when base commit is excluded (so both blob SHAs exist on remote), the tree paths must be scanned.
        stdin = f"refs/tags/outer-treetag {outer_sha} refs/tags/outer-treetag {base}\n"
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 1, out)
        self.assertIn("src/leaked.py@", out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("tool.exe@", out)
        self.assertIn("EXT-BANNED", out)
        # Also verify lightweight tag directly pointing at a tree in --range and full --history-content.
        self.git("tag", "-d", "outer-treetag")
        self.git("tag", "-d", "treetag")
        self.git("update-ref", "refs/tags/lwtree", root_tree)
        code, out, _ = self.scan("--history-content", "--range", "refs/tags/lwtree")
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("EXT-BANNED", out)
        code, out, _ = self.scan("--history-content")
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("EXT-BANNED", out)

    def test_range_supports_tags_and_all_and_rejects_unsupported_flags(self):
        self.init_repo()
        self.commit("clean", {"a.txt": "ok\n"})
        self.git("tag", "-a", "v1.0", "-m", "bad\n\nCo-Authored-By: tool")
        code, out, _ = self.scan("--history", "--range=--tags")
        self.assertEqual(code, 1, out)
        self.assertIn("tag/v1.0/message:3: HIST-TRAILER", out)
        code, out, _ = self.scan("--history", "--range=--all")
        self.assertEqual(code, 1, out)
        self.assertIn("tag/v1.0/message:3: HIST-TRAILER", out)
        code, out, _ = self.scan("--history", "--range=--all --not --tags")
        self.assertEqual(code, 0, out)
        code, _, err = self.scan("--history", "--range=--exclude=refs/tags/v1.0 --tags")
        self.assertEqual(code, 2, err)
        self.assertIn("unsupported option in --range", err)

    def test_pre_push_audits_destination_branch_names(self):
        self.init_repo()
        self.commit("clean", {"a.txt": "ok\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_branch_needle\n")
        # Private term in destination branch name is caught and redacted even with 0 new commits.
        stdin_priv = f"refs/heads/clean {head} refs/heads/feat-private_branch_needle {head}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin_priv, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-001", out)
        self.assertIn("redacted-path-", out)
        self.assertNotIn("private_branch_needle", out)
        # Public banned term in destination branch name is caught.
        stdin_pub = f"refs/heads/clean {head} refs/heads/ghidra-import {head}\n"
        code, out, _ = self.run_scrub_stdin(stdin_pub, "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 1, out)
        self.assertIn("branch/ghidra-import:0: BAN-GHIDRA", out)
        # Clean destination branch passes even if local branch name has a banned term.
        stdin_ok = f"refs/heads/ghidra-local {head} refs/heads/clean-dest {head}\n"
        code, out, _ = self.run_scrub_stdin(
            stdin_ok, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 0, out)

    def test_deeply_nested_tags_and_broken_or_cyclic_tag_chains(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        clean_blob = self.git("rev-parse", "HEAD:ok.txt").strip()
        bad_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {clean_blob}\tdeep.exe\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        # Chain 20 nested annotated tags (past the old 16-level cap); level 1 carries a bad trailer and targets bad_tree.
        self.git("tag", "-a", "deep-01", "-m", "inner\n\nCo-Authored-By: tool", bad_tree)
        prev = "deep-01"
        for i in range(2, 21):
            cur = f"deep-{i:02d}"
            self.git("tag", "-a", cur, "-m", f"layer {i}", prev)
            self.git("tag", "-d", prev)
            prev = cur
        outer_sha = self.git("rev-parse", f"refs/tags/{prev}").strip()
        stdin = f"refs/tags/{prev} {outer_sha} refs/tags/{prev} {base}\n"
        code, out, _ = self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 1, out)
        self.assertIn("HIST-TRAILER", out)
        self.assertIn("deep.exe@", out)
        self.assertIn("EXT-BANNED", out)
        # Missing object in a tag chain must reject the push (exit 2).
        missing_oid = "1" * 40
        raw_tag = (
            f"object {missing_oid}\ntype blob\ntag dangling\n"
            f"tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n\ndangling\n"
        )
        dangling_sha = subprocess.run(
            ["git", "hash-object", "-t", "tag", "-w", "--stdin"],
            cwd=self.root, env=dict(os.environ), text=True, input=raw_tag, stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        code, _, err = self.run_scrub_stdin(
            f"refs/tags/dangling {dangling_sha} refs/tags/dangling {base}\n",
            "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 2, err)
        with self.assertRaises(scrub.ScrubError) as missing_ctx:
            scrub.read_tags(self.root, [("dangling", dangling_sha)])
        self.assertIn("missing object in tag chain", str(missing_ctx.exception))
        # Cyclic tag chain must reject the push (exit 2).
        cyc_a, cyc_b = "a" * 40, "b" * 40
        tag_a = f"object {cyc_b}\ntype tag\ntag ca\ntagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n\na\n".encode()
        tag_b = f"object {cyc_a}\ntype tag\ntag cb\ntagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n\nb\n".encode()

        class FakeCycleReader:
            def read_object(self, spec):
                return ("tag", tag_a) if spec == cyc_a else ("tag", tag_b)

        with self.assertRaises(scrub.ScrubError) as ctx:
            scrub.walk_tag_chain(FakeCycleReader(), cyc_a)
        self.assertIn("cycle in tag chain", str(ctx.exception))

    def test_tagged_tree_audits_subtrees_empty_dirs_and_submodules(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n", "manifests/fakegame/core.toml": VALID_MANIFEST})
        base = self.git("rev-parse", "HEAD").strip()
        clean_blob = self.git("rev-parse", "HEAD:ok.txt").strip()
        valid_tree = self.git("rev-parse", "HEAD^{tree}").strip()
        # A clean tagged tree containing manifests/fakegame/core.toml must pass without false-positive on parent dirs.
        self.git("tag", "-a", "clean-tree", "-m", "clean tree", valid_tree)
        clean_tag = self.git("rev-parse", "refs/tags/clean-tree").strip()
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/clean-tree {clean_tag} refs/tags/clean-tree {base}\n",
            "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 0, out)
        # Build a tagged tree with an empty bad dir, a forbidden manifests/builds dir, a private subdir, and a bad submodule.
        empty_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input="", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        priv_sub = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {clean_blob}\tclean.txt\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        manifests_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"040000 tree {empty_tree}\tbuilds\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        bad_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=(
                f"040000 tree {empty_tree}\tghidra_empty_dir\n"
                f"040000 tree {manifests_tree}\tmanifests\n"
                f"040000 tree {priv_sub}\tsecret_subdir\n"
                f"160000 commit {base}\tghidra_submod\n"
            ),
            stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        self.git("tag", "-a", "bad-tree", "-m", "bad tree", bad_tree)
        bad_tag = self.git("rev-parse", "refs/tags/bad-tree").strip()
        priv = self.write_private("re:^secret_subdir$\n")
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/bad-tree {bad_tag} refs/tags/bad-tree {base}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("ghidra_empty_dir@", out)
        self.assertIn("ghidra_submod@", out)
        self.assertIn("MANIFEST-REALIMAGE", out)
        self.assertIn("PRIV-001", out)
        self.assertIn("redacted-path-", out)
        self.assertNotIn("secret_subdir", out)

    def test_anchored_private_regex_redacts_branch_and_tag_diagnostics(self):
        self.init_repo()
        self.commit("clean", {"a.txt": "ok\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("re:^secret_branch$\nre:^secret_ghidra$\nre:^secret_tag$\n")
        # Anchored private regex matching bare destination branch name must redact the output.
        code, out, _ = self.run_scrub_stdin(
            f"refs/heads/clean {head} refs/heads/secret_branch {head}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-001", out)
        self.assertIn("redacted-path-", out)
        self.assertNotIn("secret_branch", out)
        # Branch matching both a public rule and an anchored private regex must redact EVERY diagnostic for that branch.
        code, out, _ = self.run_scrub_stdin(
            f"refs/heads/clean {head} refs/heads/secret_ghidra {head}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("PRIV-002", out)
        self.assertNotIn("secret_ghidra", out)
        # Tag matching an anchored private regex must redact tag, tagger, and message diagnostics too.
        self.git(
            "tag", "-a", "secret_tag", "-m", "bad\n\nCo-Authored-By: tool",
            env={"GIT_COMMITTER_NAME": "Other", "GIT_COMMITTER_EMAIL": "o@example.org"},
        )
        tsha = self.git("rev-parse", "refs/tags/secret_tag").strip()
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/secret_tag {tsha} refs/tags/secret_tag {head}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-003", out)
        self.assertIn("HIST-AUTHOR", out)
        self.assertIn("HIST-TRAILER", out)
        self.assertNotIn("secret_tag", out)

    def test_commit_and_staged_gitlink_paths_are_audited(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("re:^secret_submod$\n")
        self.git("update-index", "--add", "--cacheinfo", f"160000,{base},ghidra_submod")
        self.git("update-index", "--add", "--cacheinfo", f"160000,{base},secret_submod")
        code, out, _ = self.scan("--staged", "--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("ghidra_submod:0: BAN-GHIDRA", out)
        self.assertIn("PRIV-001", out)
        self.assertIn("redacted-path-", out)
        self.assertNotIn("secret_submod", out)
        self.git("commit", "-q", "-m", "add gitlinks")
        head = self.git("rev-parse", "HEAD").strip()
        for argv, stdin in (
            (["--repo", str(self.root), "--pre-push", "--private-patterns", str(priv)],
             f"refs/heads/main {head} refs/heads/main {base}\n"),
            (["--repo", str(self.root), "--history-content", "--range", f"{base}..HEAD", "--private-patterns", str(priv)],
             None),
        ):
            if stdin is not None:
                code, out, _ = self.run_scrub_stdin(stdin, *argv)
            else:
                code, out, _ = self.run_scrub(*argv)
            self.assertEqual(code, 1, out)
            self.assertIn(f"ghidra_submod@{base[:7]}:0: BAN-GHIDRA", out)
            self.assertIn("PRIV-001", out)
            self.assertIn(f"@{base[:7]}:0: PRIV-001", out)
            self.assertNotIn("secret_submod", out)

    def test_tag_with_unknown_or_duplicate_headers_is_rejected(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()

        def mk_raw_tag(raw_text, literally=False):
            cmd = ["git", "hash-object"] + (["--literally"] if literally else []) + ["-t", "tag", "-w", "--stdin"]
            return subprocess.run(
                cmd, cwd=self.root, env=dict(os.environ), text=True, input=raw_text, stdout=subprocess.PIPE, check=True,
            ).stdout.strip()

        extra_hdr = mk_raw_tag(
            f"object {base}\ntype commit\ntag v1\n"
            f"tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
            "x-extra secret-payload\n\nclean\n"
        )
        code, _, err = self.run_scrub_stdin(
            f"refs/tags/v1 {extra_hdr} refs/tags/v1 {base}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 2, err)
        self.assertIn("unsupported header in tag object", err)

        dup_hdr = mk_raw_tag(
            f"object {base}\ntype commit\ntag v1\ntag v1-smuggled\n"
            f"tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n\nclean\n",
            literally=True,
        )
        code, _, err = self.run_scrub_stdin(
            f"refs/tags/v1 {dup_hdr} refs/tags/v1 {base}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 2, err)
        self.assertIn("duplicate header in tag object", err)

        bad_cont = mk_raw_tag(
            f"object {base}\ntype commit\ntag v1\n smuggled\n"
            f"tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n\nclean\n",
            literally=True,
        )
        code, _, err = self.run_scrub_stdin(
            f"refs/tags/v1 {bad_cont} refs/tags/v1 {base}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 2, err)
        self.assertIn("malformed header continuation", err)

        signed_tag = mk_raw_tag(
            f"object {base}\ntype commit\ntag v-signed\n"
            f"tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
            "encoding UTF-8\n"
            "gpgsig -----BEGIN PGP SIGNATURE-----\n"
            " iQEzBAABCAAdFiEE\n"
            " -----END PGP SIGNATURE-----\n\nclean release\n"
        )
        code, out, err = self.run_scrub_stdin(
            f"refs/tags/v-signed {signed_tag} refs/tags/v-signed {base}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 0, out + err)

    def test_redaction_propagates_from_redacted_directory_to_children(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        bad_blob = subprocess.run(
            ["git", "hash-object", "-w", "--stdin"],
            cwd=self.root, env=dict(os.environ), text=True, input="ghidra\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        sub_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {bad_blob}\tchild.txt\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        root_tree = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"040000 tree {sub_tree}\tsecret_dir\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        self.git("tag", "-a", "dirtag", "-m", "tree with redacted dir", root_tree)
        tag_sha = self.git("rev-parse", "refs/tags/dirtag").strip()
        priv = self.write_private("re:^secret_dir$\n")
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/dirtag {tag_sha} refs/tags/dirtag {base}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertIn(f"@{sub_tree[:7]}:0: PRIV-001", out)
        self.assertIn(f"@{bad_blob[:7]}:1: BAN-GHIDRA", out)
        self.assertNotIn("secret_dir", out)
        # Verify _emit_result itself propagates redaction by underlying path even when parent and child have different OIDs.
        buf = io.StringIO()
        rc = scrub._emit_result(
            scrub.Scrubber(),
            [
                scrub.Violation("secret_dir", 0, "PRIV-001", "priv", oid="aaaaaaa", redact=True),
                scrub.Violation("secret_dir/child.txt", 1, "BAN-GHIDRA", "banned", oid="bbbbbbb", redact=False),
            ],
            buf,
        )
        self.assertEqual(rc, 1)
        self.assertRegex(buf.getvalue(), r"redacted-path-[0-9a-f]{8}@aaaaaaa:0: PRIV-001")
        self.assertRegex(buf.getvalue(), r"redacted-path-[0-9a-f]{8}@bbbbbbb:1: BAN-GHIDRA")
        self.assertNotIn("secret_dir", buf.getvalue())

    def test_at_hex_in_ref_or_filename_is_not_preserved_as_oid(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("re:secret\n")
        # Branch name ending in @<7-hex> must NOT leak the @<7-hex> suffix when redacted.
        code, out, _ = self.run_scrub_stdin(
            f"refs/heads/clean {base} refs/heads/secret@deadbee {base}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:0: PRIV-001")
        self.assertNotIn("@deadbee", out)
        self.assertNotIn("secret", out)
        # Tag name ending in @<7-hex> must NOT leak the @<7-hex> suffix when redacted.
        self.git("tag", "-a", "secret@1234567", "-m", "clean")
        tsha = self.git("rev-parse", "refs/tags/secret@1234567").strip()
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/secret@1234567 {tsha} refs/tags/secret@1234567 {base}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:0: PRIV-001")
        self.assertNotIn("@1234567", out)
        # Worktree file named secret@1234567 has no OID suffix; committed file keeps ONLY its real blob OID.
        self.write("secret@1234567", "clean\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:0: PRIV-001")
        self.assertNotIn("@1234567", out)
        self.commit("add at-hex file")
        head = self.git("rev-parse", "HEAD").strip()
        blob_oid = self.git("rev-parse", "HEAD:secret@1234567").strip()[:7]
        code, out, _ = self.run_scrub_stdin(
            f"refs/heads/main {head} refs/heads/main {base}\n",
            "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
        )
        self.assertEqual(code, 1, out)
        self.assertRegex(out, rf"redacted-path-[0-9a-f]{{8}}@{blob_oid}:0: PRIV-001")
        self.assertNotIn("@1234567", out)

    def test_accepted_tag_headers_text_is_scanned_incremental_and_full(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("iso-8859-1\npriv_sig_token\npriv_tagger\n")

        def mk_tag(name, extra_lines, tagger=f"{GOOD_NAME} <{GOOD_EMAIL}>"):
            raw = (
                f"object {base}\ntype commit\ntag {name}\n"
                f"tagger {tagger} 1700000000 +0000\n"
                f"{extra_lines}\nclean\n"
            )
            sha = subprocess.run(
                ["git", "hash-object", "-t", "tag", "-w", "--stdin"],
                cwd=self.root, env=dict(os.environ), text=True, input=raw, stdout=subprocess.PIPE, check=True,
            ).stdout.strip()
            self.git("update-ref", f"refs/tags/{name}", sha)
            return sha

        enc_sha = mk_tag("t-enc", "encoding iso-8859-1\n")
        sig_sha = mk_tag("t-sig", "gpgsig -----BEGIN PGP SIGNATURE-----\n ghidra priv_sig_token\n -----END PGP SIGNATURE-----\n")
        sig256_sha = mk_tag("t-sig256", "gpgsig-sha256 -----BEGIN PGP SIGNATURE-----\n ghidra\n -----END PGP SIGNATURE-----\n")
        tagger_sha = mk_tag("t-tagger", "", tagger="priv_tagger <x@gmail.com>")

        stdin = (
            f"refs/tags/t-enc {enc_sha} refs/tags/t-enc {base}\n"
            f"refs/tags/t-sig {sig_sha} refs/tags/t-sig {base}\n"
            f"refs/tags/t-sig256 {sig256_sha} refs/tags/t-sig256 {base}\n"
            f"refs/tags/t-tagger {tagger_sha} refs/tags/t-tagger {base}\n"
        )
        for code, out in (
            self.run_scrub_stdin(stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv))[:2],
            self.scan("--history", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn("tag/t-enc/encoding:1: PRIV-001", out)
            self.assertIn("tag/t-sig/gpgsig:2: BAN-GHIDRA", out)
            self.assertIn("tag/t-sig/gpgsig:2: PRIV-002", out)
            self.assertIn("tag/t-sig256/gpgsig-sha256:2: BAN-GHIDRA", out)
            self.assertIn("tag/t-tagger/tagger:0: HIST-AUTHOR", out)
            self.assertIn("tag/t-tagger/tagger:0: BAN-GMAIL", out)
            self.assertIn("tag/t-tagger/tagger:0: PRIV-003", out)
            for secret in ("iso-8859-1", "priv_sig_token", "priv_tagger"):
                self.assertNotIn(secret, out)

    def test_ordinary_commit_directory_paths_are_audited_incremental_and_full(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("re:^secret_dir$\nre:^empty_secret$\n")
        self.write("secret_dir/clean.txt", "clean\n")
        self.git("add", "secret_dir/clean.txt")
        # Staged and worktree scans catch the anchored directory name even though the file inside is clean.
        for extra in ((), ("--staged",)):
            code, out, _ = self.scan(*extra, "--private-patterns", str(priv))
            self.assertEqual(code, 1, out)
            self.assertIn("PRIV-001", out)
            self.assertIn("redacted-path-", out)
            self.assertNotIn("secret_dir", out)
        # Commit containing both secret_dir/clean.txt and an empty_secret subtree.
        clean_blob = self.git("rev-parse", "HEAD:ok.txt").strip()
        empty_t = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True, input="", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        sub_t = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {clean_blob}\tclean.txt\n", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        root_t = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=(
                f"100644 blob {clean_blob}\tok.txt\n"
                f"040000 tree {sub_t}\tsecret_dir\n"
                f"040000 tree {empty_t}\tempty_secret\n"
            ),
            stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        c2 = subprocess.run(
            ["git", "commit-tree", root_t, "-p", base, "-m", "add dirs"],
            cwd=self.root, env=dict(os.environ), text=True, stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        self.git("update-ref", "refs/heads/main", c2)
        for code, out in (
            self.run_scrub_stdin(
                f"refs/heads/main {c2} refs/heads/main {base}\n",
                "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )[:2],
            self.scan("--history-content", "--range", f"{base}..{c2}", "--private-patterns", str(priv))[:2],
            self.scan("--history-content", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn("PRIV-001", out)
            self.assertIn("PRIV-002", out)
            self.assertNotIn("secret_dir", out)
            self.assertNotIn("empty_secret", out)

    def test_commit_mergetag_and_extra_headers_are_audited_incremental_and_full(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        tree = self.git("rev-parse", "HEAD^{tree}").strip()
        priv = self.write_private("re:^secret_mtag$\npriv_mtag_sig\npriv_commit_sig\nsecret_custom_hdr\niso-8859-1\n")

        def mk_commit(extra_headers, parent=base):
            raw = (
                f"tree {tree}\nparent {parent}\n"
                f"author {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
                f"committer {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
                f"{extra_headers}\nclean merge\n"
            )
            return subprocess.run(
                ["git", "hash-object", "-t", "commit", "-w", "--stdin"],
                cwd=self.root, env=dict(os.environ), text=True, input=raw, stdout=subprocess.PIPE, check=True,
            ).stdout.strip()

        mtag_commit = mk_commit(
            f"mergetag object {base}\n"
            " type commit\n"
            " tag secret_mtag\n"
            " tagger Other <other@gmail.com> 1700000000 +0000\n"
            " encoding iso-8859-1\n"
            " gpgsig -----BEGIN PGP SIGNATURE-----\n"
            "  priv_mtag_sig\n"
            "  -----END PGP SIGNATURE-----\n"
            " \n"
            " tag body\n"
            " \n"
            " Co-Authored-By: tool\n"
        )
        hdr_commit = mk_commit(
            "encoding iso-8859-1\n"
            "gpgsig -----BEGIN PGP SIGNATURE-----\n"
            " priv_commit_sig\n"
            " -----END PGP SIGNATURE-----\n"
            "x-custom secret_custom_hdr\n",
            parent=mtag_commit,
        )
        self.git("update-ref", "refs/heads/main", hdr_commit)
        for code, out in (
            self.run_scrub_stdin(
                f"refs/heads/main {hdr_commit} refs/heads/main {base}\n",
                "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )[:2],
            self.scan("--history", "--range", f"{base}..{hdr_commit}", "--private-patterns", str(priv))[:2],
            self.scan("--history", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn(f"commit/{mtag_commit[:12]}/mergetag:0: PRIV-001", out)
            self.assertIn(f"commit/{mtag_commit[:12]}/mergetag/tagger:0: HIST-AUTHOR", out)
            self.assertIn(f"commit/{mtag_commit[:12]}/mergetag/tagger:0: BAN-GMAIL", out)
            self.assertIn(f"commit/{mtag_commit[:12]}/mergetag/encoding:1: PRIV-005", out)
            self.assertIn(f"commit/{mtag_commit[:12]}/mergetag/gpgsig:2: PRIV-002", out)
            self.assertIn(f"commit/{mtag_commit[:12]}/mergetag/message:3: HIST-TRAILER", out)
            self.assertIn(f"commit/{hdr_commit[:12]}/header/encoding:1: PRIV-005", out)
            self.assertIn(f"commit/{hdr_commit[:12]}/header/gpgsig:2: PRIV-003", out)
            self.assertIn(f"commit/{hdr_commit[:12]}/header/x-custom:1: PRIV-004", out)
            for secret in ("secret_mtag", "priv_mtag_sig", "priv_commit_sig", "secret_custom_hdr", "iso-8859-1"):
                self.assertNotIn(secret, out)

        # A mergetag carrying an unknown embedded tag header must be rejected (exit 2) in both incremental and full modes.
        bad_mtag_commit = mk_commit(
            f"mergetag object {base}\n"
            " type commit\n"
            " tag v-bad\n"
            f" tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
            " x-unknown smuggled\n"
            " \n"
            " ok\n"
        )
        self.git("update-ref", "refs/heads/bad-mtag", bad_mtag_commit)
        code, _, err = self.run_scrub_stdin(
            f"refs/heads/bad-mtag {bad_mtag_commit} refs/heads/bad-mtag {base}\n",
            "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 2, err)
        self.assertIn("unsupported header in tag object", err)
        code, _, err = self.scan("--history")
        self.assertEqual(code, 2, err)
        self.assertIn("unsupported header in tag object", err)

    def test_legacy_encoded_commit_and_tag_messages_incremental_and_full(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        tree = self.git("rev-parse", "HEAD^{tree}").strip()
        priv = self.write_private("café_secret\n")

        def mk_commit_bytes(encoding_hdr, body_bytes, parent=base):
            raw = (
                f"tree {tree}\nparent {parent}\n"
                f"author {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
                f"committer {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
                f"encoding {encoding_hdr}\n\n"
            ).encode("ascii") + body_bytes
            return subprocess.run(
                ["git", "hash-object", "-t", "commit", "-w", "--stdin"],
                cwd=self.root, env=dict(os.environ), input=raw, stdout=subprocess.PIPE, check=True,
            ).stdout.decode().strip()

        def mk_tag_bytes(name, encoding_hdr, body_bytes):
            raw = (
                f"object {base}\ntype commit\ntag {name}\n"
                f"tagger {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
                f"encoding {encoding_hdr}\n\n"
            ).encode("ascii") + body_bytes
            sha = subprocess.run(
                ["git", "hash-object", "-t", "tag", "-w", "--stdin"],
                cwd=self.root, env=dict(os.environ), input=raw, stdout=subprocess.PIPE, check=True,
            ).stdout.decode().strip()
            self.git("update-ref", f"refs/tags/{name}", sha)
            return sha

        # EBCDIC (cp037) commit message containing "ghidra" is invisible to UTF-8 decoding but caught when decoded properly.
        c_ebcdic = mk_commit_bytes("cp037", "ghidra\n".encode("cp037"))
        self.git("update-ref", "refs/heads/ebcdic", c_ebcdic)
        t_latin1 = mk_tag_bytes("t-latin1", "iso-8859-1", "café_secret\n".encode("iso-8859-1"))
        for code, out in (
            self.run_scrub_stdin(
                f"refs/heads/ebcdic {c_ebcdic} refs/heads/ebcdic {base}\n"
                f"refs/tags/t-latin1 {t_latin1} refs/tags/t-latin1 {base}\n",
                "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )[:2],
            self.scan("--history", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn(f"commit/{c_ebcdic[:12]}/message:1: BAN-GHIDRA", out)
            self.assertIn("tag/t-latin1/message:1: PRIV-001", out)

        # A legacy encoding header over bytes that are really UTF-8 still has its UTF-8 view scanned.
        c_mislabel = mk_commit_bytes("iso-8859-1", "café_secret\n".encode("utf-8"))
        self.git("update-ref", "refs/heads/mislabel", c_mislabel)
        for code, out in (
            self.run_scrub_stdin(
                f"refs/heads/mislabel {c_mislabel} refs/heads/mislabel {base}\n",
                "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )[:2],
            self.scan("--history", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn(f"commit/{c_mislabel[:12]}/message:", out)
            self.assertIn("PRIV-001", out)
        self.git("branch", "-D", "mislabel")

        # Unknown encoding, non-text codec, and undecodable bytes must all fail closed (exit 2) in both modes.
        self.git("branch", "-D", "ebcdic")
        self.git("tag", "-d", "t-latin1")
        for label, kind, enc, body, needle in (
            ("unknown-commit", "commit", "bogus-charset", b"clean\n", "unknown encoding"),
            ("nontext-tag", "tag", "base64", b"clean\n", "unknown encoding"),
            ("badbytes-commit", "commit", "utf-8", b"\xff\xfe\n", "cannot decode"),
        ):
            if kind == "commit":
                sha = mk_commit_bytes(enc, body)
                ref = f"refs/heads/{label}"
                self.git("update-ref", ref, sha)
            else:
                sha = mk_tag_bytes(label, enc, body)
                ref = f"refs/tags/{label}"
            code, _, err = self.run_scrub_stdin(
                f"{ref} {sha} {ref} {base}\n", "--repo", str(self.root), "--pre-push",
            )
            self.assertEqual(code, 2, (label, err))
            self.assertIn(needle, err)
            code, _, err = self.scan("--history")
            self.assertEqual(code, 2, (label, err))
            self.assertIn(needle, err)
            self.git("update-ref", "-d", ref)

    def test_custom_commit_header_keys_scanned_and_redacted_incremental_and_full(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        tree = self.git("rev-parse", "HEAD^{tree}").strip()
        priv = self.write_private("re:^x-secret-key$\n")
        raw = (
            f"tree {tree}\nparent {base}\n"
            f"author {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
            f"committer {GOOD_NAME} <{GOOD_EMAIL}> 1700000000 +0000\n"
            "x-ghidra-key clean-value\n"
            "x-secret-key ghidra\n"
            "\nclean\n"
        )
        c2 = subprocess.run(
            ["git", "hash-object", "-t", "commit", "-w", "--stdin"],
            cwd=self.root, env=dict(os.environ), text=True, input=raw, stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        self.git("update-ref", "refs/heads/main", c2)
        for code, out in (
            self.run_scrub_stdin(
                f"refs/heads/main {c2} refs/heads/main {base}\n",
                "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )[:2],
            self.scan("--history", "--range", f"{base}..{c2}", "--private-patterns", str(priv))[:2],
            self.scan("--history", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn(f"commit/{c2[:12]}/header/x-ghidra-key:0: BAN-GHIDRA", out)
            self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:0: PRIV-001")
            self.assertRegex(out, r"redacted-path-[0-9a-f]{8}:1: BAN-GHIDRA")
            self.assertNotIn("x-secret-key", out)

    def test_reused_empty_subtree_under_second_name_is_audited_incremental_and_full(self):
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        c1 = self.git("rev-parse", "HEAD").strip()
        bsha = self.git("rev-parse", "HEAD:ok.txt").strip()
        empty_t = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True, input="", stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        t2 = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=f"100644 blob {bsha}\tok.txt\n040000 tree {empty_t}\tclean_empty\n",
            stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        c2 = subprocess.run(
            ["git", "commit-tree", t2, "-p", c1, "-m", "add clean empty dir"],
            cwd=self.root, env=dict(os.environ), text=True, stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        # Reuse the exact same empty tree OID under two new bad names.
        t3 = subprocess.run(
            ["git", "mktree"], cwd=self.root, env=dict(os.environ), text=True,
            input=(
                f"100644 blob {bsha}\tok.txt\n"
                f"040000 tree {empty_t}\tclean_empty\n"
                f"040000 tree {empty_t}\tghidra_empty\n"
                f"040000 tree {empty_t}\tsecret_empty\n"
            ),
            stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        c3 = subprocess.run(
            ["git", "commit-tree", t3, "-p", c2, "-m", "reuse empty tree"],
            cwd=self.root, env=dict(os.environ), text=True, stdout=subprocess.PIPE, check=True,
        ).stdout.strip()
        self.git("update-ref", "refs/heads/main", c3)
        priv = self.write_private("re:^secret_empty$\n")
        for code, out in (
            self.run_scrub_stdin(
                f"refs/heads/main {c3} refs/heads/main {c2}\n",
                "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )[:2],
            self.scan("--history-content", "--range", f"{c2}..{c3}", "--private-patterns", str(priv))[:2],
            self.scan("--history-content", "--private-patterns", str(priv))[:2],
        ):
            self.assertEqual(code, 1, out)
            self.assertIn(f"ghidra_empty@{empty_t[:7]}:0: BAN-GHIDRA", out)
            self.assertRegex(out, rf"redacted-path-[0-9a-f]{{8}}@{empty_t[:7]}:0: PRIV-001")
            self.assertNotIn("secret_empty", out)

    def test_pre_push_force_push_cases(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        base = self.set_origin("main")
        self.git("checkout", "-q", "-b", "feat")
        self.commit("v1", {"b.txt": "v1\n"})
        v1 = self.set_origin("feat")
        self.git("reset", "--hard", "-q", base)
        self.commit("v2 clean", {"b.txt": "v2\n"})
        v2 = self.git("rev-parse", "HEAD").strip()
        code, out, _ = self.run_scrub_stdin(f"refs/heads/feat {v2} refs/heads/feat {v1}\n", "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 0, out)
        self.assertIn("1 commit(s) audited", out)
        # Rewinding force push back to origin/main scans nothing.
        code, out, _ = self.run_scrub_stdin(f"refs/heads/feat {base} refs/heads/feat {v1}\n", "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 0, out)
        self.assertIn("0 commit(s) audited", out)
        # Force push introducing a banned term is caught.
        self.commit("v3 bad", {"c.txt": "ghidra\n"})
        v3 = self.git("rev-parse", "HEAD").strip()
        code, out, _ = self.run_scrub_stdin(f"refs/heads/feat {v3} refs/heads/feat {v1}\n", "--repo", str(self.root), "--pre-push")
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)

    def test_pre_push_tags_audited(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.git("tag", "-a", "v1.0", "-m", "clean release")
        good_tag = self.git("rev-parse", "refs/tags/v1.0").strip()
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/v1.0 {good_tag} refs/tags/v1.0 {self.ZERO_SHA}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 0, out)
        self.git("tag", "-a", "v2.0", "-m", "bad\n\nCo-Authored-By: tool")
        bad_tag = self.git("rev-parse", "refs/tags/v2.0").strip()
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/v2.0 {bad_tag} refs/tags/v2.0 {self.ZERO_SHA}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 1, out)
        self.assertIn("tag/v2.0/message:3: HIST-TRAILER", out)
        proc = subprocess.run(["git", "hash-object", "-w", "--stdin"], cwd=self.root, input=b"ghidra\n",
                              stdout=subprocess.PIPE, env=dict(os.environ))
        blob = proc.stdout.decode().strip()
        self.git("tag", "-a", "blobtag", "-m", "tag blob", blob)
        btag = self.git("rev-parse", "refs/tags/blobtag").strip()
        code, out, _ = self.run_scrub_stdin(
            f"refs/tags/blobtag {btag} refs/tags/blobtag {self.ZERO_SHA}\n", "--repo", str(self.root), "--pre-push",
        )
        self.assertEqual(code, 1, out)
        self.assertIn("BAN-GHIDRA", out)

    def test_pre_push_uses_single_shared_git_read(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.set_origin("main")
        self.commit("new", {"b.txt": "ok\n", "c.txt": "ok2\n"})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("private_needle_99\n")
        stdin = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        git_calls = []
        orig_git_bytes = scrub.git_bytes
        blob_opens = []
        orig_blob_reader = scrub.BlobReader

        def tracked_git_bytes(top, *args, **kw):
            git_calls.append(args[0])
            return orig_git_bytes(top, *args, **kw)

        def tracked_blob_reader(top):
            blob_opens.append(top)
            return orig_blob_reader(top)

        with mock.patch.object(scrub, "git_bytes", side_effect=tracked_git_bytes), \
                mock.patch.object(scrub, "BlobReader", side_effect=tracked_blob_reader):
            code, out, _ = self.run_scrub_stdin(
                stdin, "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv),
            )
        self.assertEqual(code, 0, out)
        self.assertEqual(git_calls.count("rev-list"), 2, git_calls)
        self.assertEqual(git_calls.count("log"), 1, git_calls)
        self.assertEqual(len(blob_opens), 1)

    def test_pre_push_errors_and_ci_guard(self):
        self.init_repo()
        self.commit("base", {"a.txt": "ok\n"})
        self.assertEqual(self.run_scrub_stdin("bad line\n", "--repo", str(self.root), "--pre-push")[0], 2)
        self.assertEqual(self.run_scrub_stdin("", "--repo", str(self.root), "--pre-push", "--img-free")[0], 2)
        self.assertEqual(self.run_scrub_stdin("", "--repo", str(self.root), "--pre-push", "--range", "HEAD")[0], 2)
        self.assertEqual(self.scan("--remote-url", "https://example.com/repo.git")[0], 2)
        priv = self.write_private("secret\n")
        with mock.patch.dict(os.environ, {"CI": "true"}):
            self.assertEqual(
                self.run_scrub_stdin("", "--repo", str(self.root), "--pre-push", "--private-patterns", str(priv))[0], 2
            )

    def test_many_private_patterns_and_regex_features(self):
        patterns = [f"literal_secret_{i:04d}" for i in range(250)]
        patterns.append(r"re:(tok[0-9]+)-\1")
        patterns.append(r"re:(?<!ok_)forbidden_ctx")
        priv = self.write_private("\n".join(patterns) + "\n")
        self.write("clean.txt", "nothing secret here\nok_forbidden_ctx\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 0, out)
        self.write("hit1.txt", "prefix literal_secret_0249 suffix\n")
        self.write("hit2.txt", "tok42-tok42\n")
        self.write("hit3.txt", "bad_forbidden_ctx\n")
        code, out, _ = self.scan("--private-patterns", str(priv))
        self.assertEqual(code, 1, out)
        self.assertIn("PRIV-250", out)
        self.assertIn("PRIV-251", out)
        self.assertIn("PRIV-252", out)

    def test_blob_dedupe_and_literal_prefilter_preserve_findings(self):
        bare = self.tmp / "remote.git"
        self.git("init", "--bare", "-q", str(bare), cwd=self.tmp)
        self.init_repo()
        self.commit("base", {"ok.txt": "clean\n"})
        base = self.git("rev-parse", "HEAD").strip()
        self.git("push", "-q", str(bare), "main")
        payload = "ghidra and secret_\u212a_\u017f_\u0130\n"
        self.commit("reuse blob", {"tools/scrub/scrub.py": payload, "leaked.py": payload})
        head = self.git("rev-parse", "HEAD").strip()
        priv = self.write_private("re:(?<![a-z])secret_k_s_i(?![a-z])\n")
        stdin = f"refs/heads/feat {head} refs/heads/feat {self.ZERO_SHA}\n"
        priv_calls = 0
        orig_scan_text = scrub.Scrubber.scan_text

        def counted_scan(scrubber_self, text, rules, *a, **kw):
            nonlocal priv_calls
            rules_list = list(rules)
            if any(r.id.startswith("PRIV-") for r in rules_list) and text == payload:
                priv_calls += 1
            return orig_scan_text(scrubber_self, text, rules_list, *a, **kw)

        with mock.patch.object(scrub.Scrubber, "scan_text", autospec=True, side_effect=counted_scan):
            code, out, _ = self.run_scrub_stdin(
                stdin, "--repo", str(self.root), "--pre-push", f"--remote-url={bare}", "--private-patterns", str(priv),
            )
        self.assertEqual(code, 1, out)
        self.assertEqual(priv_calls, 1)
        self.assertIn("leaked.py@", out)
        self.assertIn("BAN-GHIDRA", out)
        self.assertIn("tools/scrub/scrub.py@", out)
        self.assertIn("PRIV-001", out)
        self.assertNotIn("secret_", out)
        self.assertNotEqual(head, base)

    def test_githooks_pre_push_end_to_end(self):
        repo_root = SCRUB_PY.parents[2]
        hook_src = repo_root / ".githooks" / "pre-push"
        bare = self.tmp / "remote.git"
        self.git("init", "--bare", "-q", str(bare), cwd=self.tmp)
        self.init_repo()
        self.write("tools/scrub/scrub.py", SCRUB_PY.read_bytes())
        hook_dst = self.write(".githooks/pre-push", hook_src.read_bytes())
        os.chmod(hook_dst, 0o755)
        self.commit("initial", {"a.txt": "clean\n"})
        self.git("remote", "add", "origin", str(bare))
        self.git("push", "-q", "origin", "main")
        self.git("checkout", "-q", "-b", "bad-other")
        self.commit("bad other", {"bad.txt": "ghidra private_hook_needle\n"}, env={"GIT_AUTHOR_NAME": "Other"})
        self.git("checkout", "-q", "-b", "good-push", "main")
        self.commit("clean feat", {"feat.txt": "clean\n"})
        priv = self.write_private("private_hook_needle\n")
        env = dict(os.environ, SCRUB_PRIVATE_PATTERNS=str(priv))
        push_clean = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "push", "origin", "good-push"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertEqual(push_clean.returncode, 0, push_clean.stdout + push_clean.stderr)
        self.assertIn("1 commit(s) audited", push_clean.stdout + push_clean.stderr)
        # Pushing a new branch directly to a bare URL also skips advertised commits.
        self.git("checkout", "-q", "-b", "bare-url-push", "main")
        self.commit("clean bare-url feat", {"bare_feat.txt": "clean\n"})
        push_url = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "push", str(bare), "bare-url-push"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertEqual(push_url.returncode, 0, push_url.stdout + push_url.stderr)
        self.assertIn("1 commit(s) audited", push_url.stdout + push_url.stderr)
        self.git("checkout", "-q", "good-push")
        self.commit("bad priv", {"leak.txt": "private_hook_needle\n"})
        push_bad = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "push", "origin", "good-push"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertNotEqual(push_bad.returncode, 0, push_bad.stdout + push_bad.stderr)
        self.assertIn("PRIV-001", push_bad.stdout + push_bad.stderr)
        push_delete = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "push", "origin", ":good-push"],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertEqual(push_delete.returncode, 0, push_delete.stdout + push_delete.stderr)


class GitHookPrivateRequirementTests(ScrubTestCase):
    def setUp(self):
        super().setUp()
        repo_root = SCRUB_PY.parents[2]
        self.init_repo()
        self.write("tools/scrub/scrub.py", SCRUB_PY.read_bytes())
        for name in ("pre-commit", "pre-push", "commit-msg"):
            os.chmod(self.write(f".githooks/{name}", (repo_root / ".githooks" / name).read_bytes()), 0o755)
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "base")
        self.bare = self.tmp / "remote.git"
        self.git("init", "--bare", "-q", str(self.bare), cwd=self.tmp)
        self.git("remote", "add", "origin", str(self.bare))
        self.good = self.tmp / "good.patterns"
        self.good.write_text("zorblax\n[names]\nre:quux[0-9]+\n", encoding="utf-8")

    def hook_git(self, *args, extra_env=None, unset=("SCRUB_PRIVATE_PATTERNS",)):
        env = dict(os.environ)
        for name in unset:
            env.pop(name, None)
        env.update(extra_env or {})
        env["GIT_AUTHOR_NAME"], env["GIT_AUTHOR_EMAIL"] = "Nugwa628", "112085691+Nugwa628@users.noreply.github.com"
        proc = subprocess.run(
            ["git", "-c", "core.hooksPath=.githooks", "-c", "commit.gpgsign=false", *args],
            cwd=self.root, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        return proc.returncode, proc.stdout + proc.stderr

    def stage_change(self):
        self.write("a.txt", "clean\n")
        self.git("add", "a.txt")

    def test_pre_commit_refuses_when_the_variable_is_unset(self):
        self.stage_change()
        code, out = self.hook_git("commit", "-q", "-m", "work")
        self.assertNotEqual(code, 0, out)
        self.assertIn("SCRUB_PRIVATE_PATTERNS", out)
        self.assertNotIn("scrub: OK", out)

    def test_pre_commit_refuses_an_assigned_but_unexported_variable(self):
        self.stage_change()
        proc = subprocess.run(
            ["bash", "-c", f'SCRUB_PRIVATE_PATTERNS="{self.good}"; git -c core.hooksPath=.githooks -c commit.gpgsign=false commit -q -m work'],
            cwd=self.root, env={k: v for k, v in os.environ.items() if k != "SCRUB_PRIVATE_PATTERNS"} | {
                "GIT_AUTHOR_NAME": "Nugwa628", "GIT_AUTHOR_EMAIL": "112085691+Nugwa628@users.noreply.github.com",
            },
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("SCRUB_PRIVATE_PATTERNS", proc.stdout + proc.stderr)

    def test_pre_commit_refuses_a_zero_pattern_file(self):
        self.stage_change()
        empty = self.tmp / "empty.patterns"
        empty.write_text("# nothing here\n[stamps]\n", encoding="utf-8")
        code, out = self.hook_git("commit", "-q", "-m", "work", extra_env={"SCRUB_PRIVATE_PATTERNS": str(empty)})
        self.assertNotEqual(code, 0, out)
        self.assertIn("loaded 0 patterns", out)

    def test_pre_commit_refuses_a_missing_file(self):
        self.stage_change()
        code, out = self.hook_git("commit", "-q", "-m", "work", extra_env={"SCRUB_PRIVATE_PATTERNS": str(self.tmp / "nope")})
        self.assertNotEqual(code, 0, out)
        self.assertIn("not found", out)

    def test_pre_commit_prints_the_loaded_count_and_commits(self):
        self.stage_change()
        code, out = self.hook_git("commit", "-q", "-m", "work", extra_env={"SCRUB_PRIVATE_PATTERNS": str(self.good)})
        self.assertEqual(code, 0, out)
        self.assertIn("2 private pattern(s) loaded", out)

    def test_pre_push_refuses_unset_missing_and_zero_pattern_files(self):
        empty = self.tmp / "empty.patterns"
        empty.write_text("", encoding="utf-8")
        cases = {
            "unset": ({}, "SCRUB_PRIVATE_PATTERNS"),
            "missing": ({"SCRUB_PRIVATE_PATTERNS": str(self.tmp / "nope")}, "not found"),
            "zero": ({"SCRUB_PRIVATE_PATTERNS": str(empty)}, "loaded 0 patterns"),
        }
        for name, (env, needle) in cases.items():
            with self.subTest(name):
                code, out = self.hook_git("push", "origin", "main", extra_env=env)
                self.assertNotEqual(code, 0, out)
                self.assertIn(needle, out)
                self.assertNotIn("scrub: OK", out)
        self.assertEqual(self.git("ls-remote", str(self.bare)).strip(), "")

    def test_pre_push_prints_the_loaded_count_and_pushes(self):
        code, out = self.hook_git("push", "origin", "main", extra_env={"SCRUB_PRIVATE_PATTERNS": str(self.good)})
        self.assertEqual(code, 0, out)
        self.assertIn("2 private pattern(s) loaded", out)
        self.assertIn("refs/heads/main", self.git("ls-remote", str(self.bare)))

    def test_commit_msg_refuses_when_the_variable_is_unset(self):
        msg = self.write("MSG", "work\n")
        proc = subprocess.run(
            ["bash", str(self.root / ".githooks" / "commit-msg"), str(msg)],
            cwd=self.root, env={k: v for k, v in os.environ.items() if k != "SCRUB_PRIVATE_PATTERNS"},
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("SCRUB_PRIVATE_PATTERNS", proc.stdout + proc.stderr)


class OpenHostAndBindingsAllowlistTests(ScrubTestCase):
    def test_d2rcore_allowed_in_host_and_bindings_but_rejected_elsewhere(self):
        allowed = {
            "host/hostdll/host.cpp": "int D2RCore_Init();\n",
            "host/README.md": "D2RCORE export map\n",
            "bindings/d2r-91923-clean.toml": "# D2RCore bindings\n",
            "bindings/tools/merge_groups.py": "# D2RCORE merge\n",
        }
        code, hits, out = self.rules_hit(allowed)
        self.assertEqual((code, hits), (0, []), out)
        code, _, out = self.scan("--img-free")
        self.assertEqual(code, 0, out)

        rejected = {
            "core/a.cpp": "D2RCore_Init();\n",
            "services/net/a.cpp": "// D2RCORE\n",
            "compat/abi5/a.h": "// D2RCore\n",
        }
        code, hits, out = self.rules_hit(rejected)
        self.assertEqual(code, 1, out)
        self.assertEqual(hits.count("NAME-D2RCORE"), 3, out)

    def test_bindings_tsv_exempt_paths_only(self):
        code, hits, out = self.rules_hit({
            "bindings/inventory.tsv": "group\tname\n",
            "bindings/tools/groups.tsv": "group\tname\n",
        })
        self.assertEqual((code, hits), (0, []), out)

        for bad in ("data/items.tsv", "bindings/other.tsv"):
            with self.subTest(path=bad):
                root = self.tmp / ("tsv_" + bad.replace("/", "_").replace(".", "_"))
                root.mkdir()
                self.write(bad, "a\tb\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{bad}:0: EXT-BANNED", out)

    def test_d2rsym_allowed_only_in_narrow_bindings_files(self):
        allowed = {
            "bindings/README.md": "Imports legacy .d2rsym names.\n",
            "bindings/tools/merge_groups.py": "# reads .d2rsym input\n",
        }
        code, hits, out = self.rules_hit(allowed)
        self.assertEqual((code, hits), (0, []), out)
        code, _, out = self.scan("--img-free")
        self.assertEqual(code, 0, out)

        for bad in ("bindings/d2r-91923-clean.toml", "bindings/tools/other.py", "host/hostdll/host.cpp", "core/a.cpp"):
            with self.subTest(path=bad):
                root = self.tmp / ("sym_" + bad.replace("/", "_").replace(".", "_"))
                root.mkdir()
                self.write(bad, "loads names.d2rsym\n", root=root)
                code, out, _ = self.run_scrub("--repo", str(root))
                self.assertEqual(code, 1, out)
                self.assertIn("BAN-D2RSYM", out)

    def test_clean91923_has_zero_exemptions(self):
        for entry in scrub.ALLOW:
            self.assertNotIn("IMG-HEX-BLOB", entry.rules, f"unexpected IMG-HEX-BLOB exemption: {entry}")
            if entry.glob.startswith("host/"):
                for forbidden in ("BAN-MAHO", "BAN-KOISHI"):
                    self.assertNotIn(forbidden, entry.rules, f"unexpected host exemption {forbidden}: {entry}")

        blob_line = "static const unsigned char k[] = " + c_byte_list(40) + ";\n"
        paths = (
            "host/clean91923/clean91923_bss_pe.hpp",
            "host/clean91923/clean91923_patches.cpp",
            "host/clean91923/clean91923_patches.hpp",
            "host/clean91923/clean91923_table.hpp",
            "host/clean91923/clean91923_table.gen.cpp",
            "host/clean91923/clean91923_loader.hpp",
            "host/clean91923/clean91923_loader.cpp",
            "host/tests/clean91923_patches_test.cpp",
            "host/tools/gen_clean91923_patches.py",
            "host/hostdll/host.cpp",
        )
        for path in paths:
            for rule, body in (
                ("IMG-HEX-BLOB", blob_line),
                ("BAN-MAHO", "// .maho\n"),
                ("BAN-KOISHI", "// koishi\n"),
            ):
                with self.subTest(path=path, rule=rule):
                    sub = self.tmp / ("noex_" + path.replace("/", "_").replace(".", "_") + "_" + rule)
                    sub.mkdir()
                    self.write(path, body, root=sub)
                    code, out, _ = self.run_scrub("--repo", str(sub))
                    self.assertEqual(code, 1, out)
                    self.assertIn(rule, out)
                    code_if, out_if, _ = self.run_scrub("--repo", str(sub), "--img-free")
                    self.assertEqual(code_if, 1, out_if)
                    self.assertIn(rule, out_if)

    def test_olpatch_hard_blocked_in_all_modes(self):
        self.assertIn(".olpatch", scrub.BANNED_SUFFIXES)
        self.assertIn("EXT-BANNED", scrub.IMG_FREE_RULES)
        olpt_bin = b"OLPT\x01\x00\x00\x00\x10\x20\x30\x40\x50\x60\x70\x80"
        olpt_txt = "OLPT clean text payload\n"
        cases = (
            ("clean91923.olpatch", "bin", olpt_bin),
            ("clean91923.olpatch", "txt", olpt_txt),
            ("FOO.OLPATCH", "bin", olpt_bin),
            ("FOO.OLPATCH", "txt", olpt_txt),
        )
        zero_sha = "0" * 40
        for idx, (rel, kind, payload) in enumerate(cases):
            with self.subTest(mode="worktree", path=rel, kind=kind):
                sub = self.tmp / f"olpatch_wt_{idx}"
                sub.mkdir()
                self.write(rel, payload, root=sub)
                code, out, _ = self.run_scrub("--repo", str(sub))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{rel}:0: EXT-BANNED", out)
                code_if, out_if, _ = self.run_scrub("--repo", str(sub), "--img-free")
                self.assertEqual(code_if, 1, out_if)
                self.assertIn(f"{rel}:0: EXT-BANNED", out_if)

            with self.subTest(mode="git", path=rel, kind=kind):
                sub = self.tmp / f"olpatch_git_{idx}"
                sub.mkdir()
                self.git("init", "-q", "-b", "main", cwd=sub)
                self.write(".gitignore", "*.olpatch\n", root=sub)
                self.write("ok.txt", "clean\n", root=sub)
                self.git("add", "-A", cwd=sub)
                self.git("commit", "-q", "-m", "base", cwd=sub)
                self.write(rel, payload, root=sub)
                self.git("add", "-f", rel, cwd=sub)
                code_s, out_s, _ = self.run_scrub("--repo", str(sub), "--staged")
                self.assertEqual(code_s, 1, out_s)
                self.assertIn(f"{rel}:0: EXT-BANNED", out_s)
                self.git("commit", "-q", "-m", "add olpatch", cwd=sub)
                head = self.git("rev-parse", "HEAD", cwd=sub).strip()
                code_hist, out_hist, _ = self.run_scrub("--repo", str(sub), "--history")
                self.assertEqual(code_hist, 1, out_hist)
                self.assertIn(f"{rel}:0: EXT-BANNED", out_hist)
                code_hc, out_hc, _ = self.run_scrub("--repo", str(sub), "--history-content")
                self.assertEqual(code_hc, 1, out_hc)
                self.assertIn("EXT-BANNED", out_hc)
                code_hc_if, out_hc_if, _ = self.run_scrub("--repo", str(sub), "--history-content", "--img-free")
                self.assertEqual(code_hc_if, 1, out_hc_if)
                self.assertIn("EXT-BANNED", out_hc_if)
                pp_out = io.StringIO()
                pp_err = io.StringIO()
                stdin = io.StringIO(f"refs/heads/main {head} refs/heads/main {zero_sha}\n")
                with contextlib.redirect_stdout(pp_out), contextlib.redirect_stderr(pp_err):
                    code_pp = scrub.main(["--repo", str(sub), "--pre-push"], stdin=stdin)
                self.assertEqual(code_pp, 1, pp_out.getvalue() + pp_err.getvalue())
                self.assertIn("EXT-BANNED", pp_out.getvalue())

        renamed = self.tmp / "olpatch_renamed_dat"
        renamed.mkdir()
        self.write("host/clean91923/table.dat", olpt_bin, root=renamed)
        code, out, _ = self.run_scrub("--repo", str(renamed))
        self.assertEqual(code, 1, out)
        self.assertIn("BIN-NOTALLOWED", out)
        code_if, out_if, _ = self.run_scrub("--repo", str(renamed), "--img-free")
        self.assertEqual(code_if, 1, out_if)
        self.assertIn("BIN-NOTALLOWED", out_if)

        ref_ok = self.tmp / "olpatch_source_ref_ok"
        ref_ok.mkdir()
        self.write(
            "host/clean91923/clean91923_loader.cpp",
            'const char* kDefaultPatchFile = "clean91923.olpatch";\n',
            root=ref_ok,
        )
        code, out, _ = self.run_scrub("--repo", str(ref_ok))
        self.assertEqual(code, 0, out)
        code_if, out_if, _ = self.run_scrub("--repo", str(ref_ok), "--img-free")
        self.assertEqual(code_if, 0, out_if)

    def test_content_allows_never_exempt_path_rules(self):
        cases = (
            ("BAN-MAHO", "host/clean91923/image.maho"),
            ("BAN-KOISHI", "host/clean91923/deep/koishi_dump.txt"),
            ("NAME-D2RCORE", "host/D2RCore_bad.cpp"),
            ("NAME-D2RCORE", "bindings/D2RCORE_bad.toml"),
            ("BAN-D2RSYM", "bindings/tools/bad.d2rsym"),
        )
        for idx, (rule, rel) in enumerate(cases):
            with self.subTest(rule=rule, path=rel):
                sub = self.tmp / f"path_no_allow_{idx}_{rule}"
                sub.mkdir()
                self.write(rel, "clean content\n", root=sub)
                code, out, _ = self.run_scrub("--repo", str(sub))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{rel}:0: {rule}", out)
                code_if, out_if, _ = self.run_scrub("--repo", str(sub), "--img-free")
                self.assertEqual(code_if, 1, out_if)
                self.assertIn(f"{rel}:0: {rule}", out_if)

    def test_private_directories_hard_blocked_in_normal_img_free_and_history(self):
        private_paths = (
            "owner-manifests/d2r-91923-clean/image.toml",
            "bindings/evidence/g00_base.evidence.toml",
            "notes/re.md",
            "anchors/d2r-91923-clean.anchors.toml",
            "scan-runs/out.log",
        )
        for idx, rel in enumerate(private_paths):
            with self.subTest(mode="worktree", path=rel):
                sub = self.tmp / f"privdir_wt_{idx}"
                sub.mkdir()
                self.write(rel, "clean = 1\n", root=sub)
                code, out, _ = self.run_scrub("--repo", str(sub))
                self.assertEqual(code, 1, out)
                self.assertIn(f"{rel}:0: PATH-PRIVATE-DIR", out)
                code_if, out_if, _ = self.run_scrub("--repo", str(sub), "--img-free")
                self.assertEqual(code_if, 1, out_if)
                self.assertIn(f"{rel}:0: PATH-PRIVATE-DIR", out_if)

        for idx, rel in enumerate(private_paths):
            with self.subTest(mode="git", path=rel):
                sub = self.tmp / f"privdir_git_{idx}"
                sub.mkdir()
                self.git("init", "-q", "-b", "main", cwd=sub)
                self.write(".gitignore", "owner-manifests/\nbindings/evidence/\nnotes/\nanchors/\nscan-runs/\n", root=sub)
                self.write("ok.txt", "clean\n", root=sub)
                self.git("add", "-A", cwd=sub)
                self.git("commit", "-q", "-m", "base", cwd=sub)
                self.write(rel, "clean = 1\n", root=sub)
                self.git("add", "-f", rel, cwd=sub)
                code_s, out_s, _ = self.run_scrub("--repo", str(sub), "--staged")
                self.assertEqual(code_s, 1, out_s)
                self.assertIn("PATH-PRIVATE-DIR", out_s)
                self.git("commit", "-q", "-m", "add private file", cwd=sub)
                code_h, out_h, _ = self.run_scrub("--repo", str(sub), "--history-content")
                self.assertEqual(code_h, 1, out_h)
                self.assertIn("PATH-PRIVATE-DIR", out_h)
                code_hif, out_hif, _ = self.run_scrub("--repo", str(sub), "--history-content", "--img-free")
                self.assertEqual(code_hif, 1, out_hif)
                self.assertIn("PATH-PRIVATE-DIR", out_hif)

        ok_root = self.tmp / "privdir_neighbors_ok"
        ok_root.mkdir()
        for rel in ("docs/notes.md", "notes.txt", "bindings/d2r-91923-clean.toml"):
            self.write(rel, "clean\n", root=ok_root)
        code, out, _ = self.run_scrub("--repo", str(ok_root))
        self.assertEqual(code, 0, out)
        code_if, out_if, _ = self.run_scrub("--repo", str(ok_root), "--img-free")
        self.assertEqual(code_if, 0, out_if)

    def test_host_and_bindings_still_reject_forbidden_rules(self):
        hex_mz_line = "static const unsigned char k[] = {" + ", ".join(f"0x{b:02x}" for b in HEX_MZ_BYTES) + "};\n"
        b64_blob_line = base64.b64encode(NOISE_BYTES).decode() + "\n"
        b64_pe_line = base64.b64encode(make_pe(size=0x120)).decode() + "\n"
        cases = (
            ("BIN-EXECUTABLE", "host/clean91923/bin.dat", PE_BYTES),
            ("BIN-EXECUTABLE", "bindings/bin.dat", PE_BYTES),
            ("IMG-EMBEDDED-PE", "host/clean91923/emb.cpp", b64_pe_line),
            ("IMG-HEX-MZ", "host/clean91923/mz.cpp", hex_mz_line),
            ("IMG-B64-BLOB", "host/clean91923/b64.cpp", b64_blob_line),
            ("MANIFEST-REALIMAGE", "host/manifests/builds/b1/hooks.toml", VALID_MANIFEST),
            ("MANIFEST-REALIMAGE", "bindings/manifests/builds/b1/hooks.toml", VALID_MANIFEST),
            ("BAN-COOKIE", "host/clean91923/a.cpp", "// session cookie\n"),
            ("BAN-VOLSERIAL", "host/hostdll/host.cpp", "// volserial\n"),
            ("BAN-NOCOOKIE", "bindings/a.toml", "# -nocookie\n"),
            ("BAN-WINLICENSE", "host/clean91923/a.cpp", "// WinLicense\n"),
            ("BAN-WINLICENSE", "bindings/a.toml", "# WinLicense\n"),
            ("BAN-BNET-PATCHES", "host/hostdll/host.cpp", "// bnet-patches\n"),
            ("BAN-BNET-PATCHES", "bindings/a.toml", "# bnet-patches\n"),
            ("BAN-HOME-PATH", "host/clean91923/a.cpp", "// /home/user/work\n"),
            ("BAN-HOME-PATH", "bindings/a.toml", "# /home/user/work\n"),
            ("BAN-D2WORK", "host/hostdll/host.cpp", "// /d2work/private\n"),
            ("BAN-D2WORK", "bindings/a.toml", "# /d2work/private\n"),
            ("BAN-GMAIL", "host/clean91923/a.cpp", "// someone@gmail.com\n"),
            ("BAN-GHIDRA", "host/clean91923/a.cpp", "// exported by ghidra\n"),
            ("BAN-REIMAGINED", "bindings/a.toml", "# Reimagined\n"),
        )
        for idx, (rule, rel, content) in enumerate(cases):
            with self.subTest(rule=rule, path=rel):
                sub = self.tmp / f"forbid_{idx}_{rule}"
                sub.mkdir()
                self.write(rel, content, root=sub)
                code, out, _ = self.run_scrub("--repo", str(sub))
                self.assertEqual(code, 1, out)
                self.assertIn(rule, out)


if __name__ == "__main__":
    unittest.main()
