#!/usr/bin/env python3
"""Unit tests for package_release.py (run: python3 -m unittest discover -s tools/release -v)."""

from __future__ import annotations

import io
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package_release as pr  # noqa: E402

RELEASE_DIR = Path(__file__).resolve().parent
SAMPLE = RELEASE_DIR / "sample" / "OpenLoader.toml"
# Release inputs the fixture repository takes from this checkout.
SOURCES = (pr.SAMPLE_CONFIG, pr.GUIDE) + tuple(f"{pr.SCRIPTS_DIR}/{name}" for name in pr.SCRIPTS)

REPO_FILES = {
    "README.md": "# OpenLoader\n\nOffline plugin framework.\n",
    "LICENSE": "Test license text.\n",
    "THIRD_PARTY_NOTICES.md": "# Third-party notices\n",
    "docs/user/guide/getting-started.md": "# Getting started\n",
    "docs/integration/host-attach.md": "# Host attach\n",
    "docs/d2rgs/README.md": "# d2rgs\n",
    "data/stash/openloader_stash_tab_body.json": "{\"type\": \"UnitDefinition\"}\n",
    "docs/design/internal.md": "# Not shipped\n",
    "sdk/include/openloader/api.h": "#pragma once\n",
    "sdk/include/openloader/LICENSE": "MIT\n",
    "sdk/cmake/OpenLoaderConfig.cmake": "# config\n",
    "sdk/docs/cmake-package.md": "# CMake package\n",
    "sdk/templates/plugin.c": "/* not shipped */\n",
    "samples/hello_c/hello.c": "int main(void) { return 0; }\n",
    "tests/conformance/gameplay/roundtrip_test.cpp": "int main() { return 0; }\n",
    "tests/conformance/core_semantics_test.cpp": "int main() { return 0; }\n",
    "backend/server_ref/README.md": "# server_ref\n",
    "manifests/fakegame/fakegame.toml": "schema_version = 1\n",
    "tests/fakegame/host/fakehost.cpp": "int main() { return 0; }\n",
}


def fake_pe(tag: str) -> bytes:
    """Smallest byte string is_pe_image accepts, made unique per binary."""
    return b"MZ" + bytes(0x3A) + struct.pack("<I", 0x40) + b"PE\0\0" + tag.encode()


def fake_pe_with_debug(
    pdb_path: bytes = b"OpenLoaderCore.pdb",
    *,
    cv_magic: bytes = b"RSDS",
    payload: bytes = b"",
    pe32: bool = False,
    size_of_data: int | None = None,
    nul_terminate_pdb: bool = True,
    ptr_raw_override: int | None = None,
) -> bytes:
    """Minimal PE32/PE32+ image with a mapped CodeView Debug Directory entry and optional payload."""
    pe_offset = 0x40
    opt_size = 224 if pe32 else 240
    sec_raw_ptr = 0x200
    sec_rva = 0x1000
    cv_header = cv_magic + (bytes(20) if cv_magic == b"RSDS" else bytes(12))
    cv_record = cv_header + pdb_path + (b"\0" if nul_terminate_pdb else b"")
    advertised_size = len(cv_record) if size_of_data is None else size_of_data
    raw_ptr = (sec_raw_ptr + 28) if ptr_raw_override is None else ptr_raw_override
    dbg_entry = struct.pack(
        "<IIHHIIII", 0, 0, 0, 0, pr.IMAGE_DEBUG_TYPE_CODEVIEW, advertised_size, sec_rva + 28, raw_ptr,
    )
    rdata = dbg_entry + cv_record + (b"\0" + payload + b"\0" if payload else (b"\0\0" if nul_terminate_pdb else b""))
    dos = b"MZ" + bytes(0x3A) + struct.pack("<I", pe_offset)
    coff = b"PE\0\0" + struct.pack("<HHIIIHH", 0x14C if pe32 else 0x8664, 1, 0, 0, 0, opt_size, 0x2002)
    opt = bytearray(opt_size)
    struct.pack_into("<H", opt, 0, 0x10B if pe32 else 0x20B)
    num_rva_off, dd_off = (92, 96) if pe32 else (108, 112)
    struct.pack_into("<I", opt, num_rva_off, 16)
    struct.pack_into("<II", opt, dd_off + pr.IMAGE_DIRECTORY_ENTRY_DEBUG * 8, sec_rva, 28)
    section = b".rdata\0\0" + struct.pack("<IIIIIIHHI", len(rdata), sec_rva, len(rdata), sec_raw_ptr, 0, 0, 0, 0, 0x40000040)
    headers = dos + coff + bytes(opt) + section
    return headers + bytes(sec_raw_ptr - len(headers)) + rdata


def git(repo: Path, *args: str) -> None:
    subprocess.run(
        ["git", "-C", str(repo), "-c", "user.name=release-test", "-c", "user.email=release-test@example.invalid",
         "-c", "commit.gpgsign=false", "-c", f"core.hooksPath={repo / '.no-hooks'}", *args],
        check=True, capture_output=True,
    )


class ReleaseFixture(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="rel-pkg-test-"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.repo = self.tmp / "repo"
        self.build = self.tmp / "build"
        self.out = self.tmp / "out"
        files = dict(REPO_FILES)
        files.update({rel: (pr.REPO_ROOT / rel).read_text(encoding="utf-8") for rel in SOURCES})
        self.write_repo(files)
        for binary in pr.BINARIES:
            path = self.build / binary.build_subdir / binary.name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(fake_pe(binary.name))

    def write_repo(self, files: dict) -> None:
        self.repo.mkdir(parents=True, exist_ok=True)
        if not (self.repo / ".git").exists():
            git(self.repo, "init", "-q")
        for rel, text in files.items():
            path = self.repo / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode("utf-8"))
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-q", "-m", "fixture")

    def package(self, out: Path = None, allow_missing: bool = False) -> dict:
        with redirect_stderr(io.StringIO()):
            return pr.package(self.build, out or self.out, self.repo, "HEAD", allow_missing)

    def members(self, archive: str, out: Path = None) -> dict:
        with zipfile.ZipFile((out or self.out) / archive) as zf:
            return {info.filename: zf.read(info) for info in zf.infolist()}

    def rewrite(self, archive: str, members: dict) -> None:
        """Replace an archive with new members and update SHA256SUMS.txt so only the member checks can fail."""
        data = pr.zip_bytes(members, (b.member for b in pr.BINARIES))
        (self.out / archive).write_bytes(data)
        sums, _ = pr.parse_sums((self.out / pr.SUMS_FILE).read_text())
        sums[archive] = pr.sha256_hex(data)
        (self.out / pr.SUMS_FILE).write_text("".join(f"{sums[n]}  {n}\n" for n in sorted(sums)))


class ReproducibleTests(ReleaseFixture):
    def test_two_runs_are_byte_identical(self) -> None:
        first = self.package(self.tmp / "run1")
        second = self.package(self.tmp / "run2")
        self.assertEqual(first, second)
        for name in pr.ARCHIVES + (pr.SUMS_FILE,):
            self.assertEqual((self.tmp / "run1" / name).read_bytes(), (self.tmp / "run2" / name).read_bytes(), name)

    def test_members_are_sorted_with_fixed_metadata(self) -> None:
        self.package()
        for archive in pr.ARCHIVES:
            with zipfile.ZipFile(self.out / archive) as zf:
                infos = zf.infolist()
                self.assertEqual([i.filename for i in infos], sorted(i.filename for i in infos))
                for info in infos:
                    self.assertEqual(info.date_time, pr.ZIP_TIMESTAMP)
                    self.assertEqual(info.create_system, pr.ZIP_CREATE_SYSTEM)

    def test_working_tree_edits_do_not_change_the_package(self) -> None:
        first = self.package(self.tmp / "run1")
        (self.repo / pr.GUIDE).write_text("uncommitted edit\n")
        (self.repo / "docs/user/untracked.md").write_text("untracked\n")
        self.assertEqual(first, self.package(self.tmp / "run2"))


class PackageTests(ReleaseFixture):
    def test_full_package_and_verify(self) -> None:
        sums = self.package()
        self.assertEqual(pr.ARCHIVES, (pr.RUNTIME_ZIP,))
        self.assertFalse(hasattr(pr, "SDK_ZIP"))
        self.assertEqual(set(sums), {pr.RUNTIME_ZIP})
        self.assertFalse((self.out / "OpenLoader-SDK.zip").exists())
        self.assertEqual(sorted(p.name for p in self.out.iterdir()), sorted([pr.RUNTIME_ZIP, pr.SUMS_FILE]))
        lines = (self.out / pr.SUMS_FILE).read_text().splitlines()
        self.assertEqual(lines, [f"{sums[pr.RUNTIME_ZIP]}  {pr.RUNTIME_ZIP}"])
        self.assertEqual(pr.verify(self.out), [])

        packaged = self.members(pr.RUNTIME_ZIP)
        self.assertEqual(sorted(packaged), sorted([
            "LICENSE", "OpenLoader.toml.example", "OpenLoaderCompatCore.dll", "OpenLoaderCore.dll", "README.md",
            "THIRD_PARTY_NOTICES.md", "backend/server_ref/README.md",
            "data/stash/openloader_stash_tab_body.json", "docs/d2rgs/README.md",
            "docs/integration/host-attach.md", "docs/user/guide/getting-started.md",
            "install_openloader.bat", "launch_openloader.bat", "ol_fakehost.exe",
            "ol_mapper_launch.exe", "ol_private_host.dll", "ol_private_launch.exe",
            "ol_tls_host.dll", "openloader-dump.exe", "plugins/openloader-lua.dll",
            "samples/hello_c/hello.c", "sdk/cmake/OpenLoaderConfig.cmake",
            "sdk/docs/cmake-package.md", "sdk/include/openloader/LICENSE",
            "sdk/include/openloader/api.h", "tests/conformance/gameplay/roundtrip_test.cpp",
            "uninstall_openloader.bat",
        ]))
        self.assertEqual(packaged["OpenLoader.toml.example"], SAMPLE.read_bytes().replace(b"\r\n", b"\n"))
        self.assertEqual(packaged["README.md"], (RELEASE_DIR / "README.md").read_bytes().replace(b"\r\n", b"\n"))
        for name in pr.SCRIPTS:
            self.assertEqual(packaged[name], pr.crlf((RELEASE_DIR / "scripts" / name).read_bytes()), name)

    def test_optional_files_shipped_only_when_present(self) -> None:
        self.package()
        before = self.members(pr.RUNTIME_ZIP)
        for rel in ("COPYING", "bindings/d2r-91923-clean.toml", "data-builds.toml"):
            self.assertNotIn(rel, before)
        self.assertEqual(pr.verify(self.out), [])

        self.write_repo({
            "COPYING": "GPL text\n",
            "bindings/d2r-91923-clean.toml": "schema_version = 1\n",
            "data-builds.toml": "schema_version = 1\n",
            "bindings/CMakeLists.txt": "# build file not packaged\n",
            "bindings/src/table.cpp": "int table() { return 0; }\n",
            "bindings/evidence/notes.txt": "internal evidence\n",
        })
        self.package()
        after = self.members(pr.RUNTIME_ZIP)
        for rel in ("COPYING", "bindings/d2r-91923-clean.toml", "data-builds.toml"):
            self.assertIn(rel, after)
        for rel in ("bindings/CMakeLists.txt", "bindings/src/table.cpp", "bindings/evidence/notes.txt"):
            self.assertNotIn(rel, after)
        self.assertEqual(pr.verify(self.out), [])

    def test_optional_binaries_may_be_absent(self) -> None:
        optional = (
            ("compat/d2rcore/OpenLoaderCompatCore.dll", "OpenLoaderCompatCore.dll"),
            ("host/ol_private_host.dll", "ol_private_host.dll"),
            ("host/ol_private_launch.exe", "ol_private_launch.exe"),
            ("tests/fakegame/ol_fakehost.exe", "ol_fakehost.exe"),
        )
        for rel, _member in optional:
            (self.build / rel).unlink()
        self.package()
        packaged = self.members(pr.RUNTIME_ZIP)
        for _rel, member in optional:
            self.assertNotIn(member, packaged)
        self.assertEqual(pr.verify(self.out), [])

    def test_optional_binaries_collected_from_fallback_subdirs(self) -> None:
        cases = (
            ("OpenLoaderCompatCore.dll", "compat/d2rcore", ("host", "bin", "host/bin")),
            ("ol_private_host.dll", "host", ("bin", "host/bin")),
            ("ol_private_launch.exe", "host", ("bin", "host/bin")),
        )
        for name, primary, fallbacks in cases:
            primary_path = self.build / primary / name
            primary_bytes = primary_path.read_bytes()
            primary_path.unlink()
            for subdir in fallbacks:
                with self.subTest(binary=name, fallback=subdir):
                    fallback_path = self.build / subdir / name
                    fallback_path.parent.mkdir(parents=True, exist_ok=True)
                    expected = fake_pe(f"{name}:{subdir}")
                    fallback_path.write_bytes(expected)
                    self.package()
                    self.assertEqual(self.members(pr.RUNTIME_ZIP)[name], expected)
                    self.assertEqual(pr.verify(self.out), [])
                    fallback_path.unlink()
            primary_path.write_bytes(primary_bytes)

    def test_missing_required_binary_fails_in_release_mode(self) -> None:
        (self.build / "plugins/openloader-lua/openloader-lua.dll").unlink()
        with self.assertRaisesRegex(pr.ReleaseError, "openloader-lua.dll is missing"):
            self.package()
        self.assertFalse((self.out / pr.RUNTIME_ZIP).exists())
        with redirect_stderr(io.StringIO()), redirect_stdout(io.StringIO()):
            rc = pr.main(["--build-dir", str(self.build), "--out-dir", str(self.out), "--repo", str(self.repo)])
        self.assertEqual(rc, 1)

    def test_allow_missing_binaries_is_a_dry_run_only(self) -> None:
        shutil.rmtree(self.build)
        self.package(allow_missing=True)
        self.assertNotIn("OpenLoaderCore.dll", self.members(pr.RUNTIME_ZIP))
        self.assertTrue(any("OpenLoaderCore.dll is missing" in p for p in pr.verify(self.out)))
        self.assertEqual(pr.verify(self.out, allow_missing_binaries=True), [])

    def test_binary_must_be_a_pe_image(self) -> None:
        (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(b"not a PE image")
        with self.assertRaisesRegex(pr.ReleaseError, "OpenLoaderCore.dll: not a PE image"):
            self.package()

    def test_forbidden_tracked_file_in_shipped_tree_refuses_to_package(self) -> None:
        for rel in (
            "docs/user/fakegame.md",
            "samples/manifests/image.toml",
            "docs/d2rgs/D2R.exe",
            "docs/d2rgs/D2R-91923-CLEAN.EXE",
            "docs/user/evidence/notes.md",
            "samples/oracle/trace.txt",
            "samples/Gen_Clean91923_Patches.py",
            "docs/user/clean91923.olpatch",
            "samples/Custom.OLPATCH",
        ):
            with self.subTest(rel=rel):
                self.write_repo({rel: "x\n"})
                with self.assertRaisesRegex(pr.ReleaseError, "refusing to package"):
                    self.package()
                git(self.repo, "rm", "-q", rel)
                git(self.repo, "commit", "-q", "-m", "drop")

    def test_scrub_findings_in_shipped_docs_refuse_to_package(self) -> None:
        (self.repo / "docs/user/image.md").write_bytes(fake_pe("image"))
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-q", "-m", "image")
        with self.assertRaisesRegex(pr.ReleaseError, "docs/user/image.md: BIN-EXECUTABLE"):
            self.package()

    def test_olpatch_files_refused_from_package_and_verify(self) -> None:
        self.assertEqual(pr.denylist_problem("clean91923.olpatch"), "denied name '*.olpatch'")
        self.assertEqual(pr.denylist_problem("docs/user/CUSTOM.OLPATCH"), "denied name '*.olpatch'")
        self.package()
        original = self.members(pr.RUNTIME_ZIP)
        for name in ("clean91923.olpatch", "docs/user/CUSTOM.OLPATCH"):
            with self.subTest(verify_member=name):
                self.rewrite(pr.RUNTIME_ZIP, {**original, name: b"OLPT" + bytes(116)})
                problems = pr.verify(self.out)
                self.assertTrue(any(name in p and "denied name '*.olpatch'" in p for p in problems), problems)
        self.rewrite(pr.RUNTIME_ZIP, original)
        self.assertEqual(pr.verify(self.out), [])

        self.write_repo({"docs/user/clean91923.olpatch": "OLPT\n"})
        with self.assertRaisesRegex(pr.ReleaseError, r"denied name '\*\.olpatch'"):
            self.package()


class VerifyTests(ReleaseFixture):
    def setUp(self) -> None:
        super().setUp()
        self.package()

    def test_cli_verify_passes(self) -> None:
        with redirect_stderr(io.StringIO()), redirect_stdout(io.StringIO()) as out:
            self.assertEqual(pr.main(["--verify", str(self.out)]), 0)
        self.assertIn("verify ok", out.getvalue())

    def test_tampered_zip_fails(self) -> None:
        path = self.out / pr.RUNTIME_ZIP
        data = bytearray(path.read_bytes())
        data[len(data) // 2] ^= 0xFF
        path.write_bytes(bytes(data))
        problems = pr.verify(self.out)
        self.assertTrue(any("SHA-256 does not match" in p for p in problems), problems)
        with redirect_stderr(io.StringIO()), redirect_stdout(io.StringIO()):
            self.assertEqual(pr.main(["--verify", str(self.out)]), 1)

    def test_tampered_member_with_updated_sums_fails(self) -> None:
        members = self.members(pr.RUNTIME_ZIP)
        members["OpenLoaderCore.dll"] = b"tampered"
        self.rewrite(pr.RUNTIME_ZIP, members)
        self.assertIn("OpenLoader.zip:OpenLoaderCore.dll: not a PE image", pr.verify(self.out))

    def test_tampered_sums_file_fails(self) -> None:
        sums = self.out / pr.SUMS_FILE
        original = sums.read_text()
        sums.write_text(original.replace("OpenLoader.zip", "Other.zip"))
        problems = pr.verify(self.out)
        self.assertTrue(any("must list exactly" in p for p in problems), problems)

        sums.write_text(original + f"{'0' * 64}  OpenLoader-SDK.zip\n")
        problems = pr.verify(self.out)
        self.assertTrue(any("must list exactly" in p for p in problems), problems)

    def test_stray_archive_in_out_dir_fails(self) -> None:
        for stray_name in ("OpenLoader-SDK.zip", "Extra.ZIP"):
            with self.subTest(stray_name=stray_name):
                stray = self.out / stray_name
                stray.write_bytes(b"PK\x05\x06" + bytes(18))
                problems = pr.verify(self.out)
                self.assertTrue(any(stray_name in p and "unexpected archive" in p for p in problems), problems)
                stray.unlink()
        self.assertEqual(pr.verify(self.out), [])

    def test_missing_sums_file_fails(self) -> None:
        (self.out / pr.SUMS_FILE).unlink()
        self.assertTrue(pr.verify(self.out))

    def test_injected_forbidden_member_fails(self) -> None:
        injections = (
            ("manifests/builds/image.toml", b"schema_version = 1\n", "denied path segment 'manifests'"),
            ("manifests/fakegame/fakegame.toml", b"schema_version = 1\n", "denied path segment 'manifests'"),
            ("Manifests/fakegame/fakegame.toml", b"schema_version = 1\n", "denied path segment 'manifests'"),
            ("fakegame.exe", fake_pe("fakegame"), "denied name 'fakegame*'"),
            ("tests/fakegame/fakegame.exe", fake_pe("fakegame"), "denied name 'fakegame*'"),
            ("D2R.exe", fake_pe("game"), "denied name 'd2r.exe'"),
            ("d2r-00000.exe", fake_pe("game"), "denied name 'd2r-*.exe'"),
            ("D2R-00000.EXE", fake_pe("game"), "denied name 'd2r-*.exe'"),
            ("d2r-91923-clean.exe", fake_pe("game"), "denied name 'd2r-*.exe'"),
            ("D2R-91923-CLEAN.EXE", fake_pe("game"), "denied name 'd2r-*.exe'"),
            ("olp_parity_driver.dll", fake_pe("driver"), "denied name '*parity_driver*'"),
            ("OLP_PARITY_DRIVER.DLL", fake_pe("driver"), "denied name '*parity_driver*'"),
            ("gen_clean91923_patches.py", b"print(1)\n", "denied name 'gen_clean91923_patches.py'"),
            ("Gen_Clean91923_Patches.py", b"print(1)\n", "denied name 'gen_clean91923_patches.py'"),
            ("clean91923.olpatch", b"OLPT" + bytes(116), "denied name '*.olpatch'"),
            ("docs/user/CLEAN91923.OLPATCH", b"OLPT" + bytes(116), "denied name '*.olpatch'"),
            ("bindings/evidence/notes.txt", b"x\n", "denied path segment 'evidence'"),
            ("EVIDENCE/notes.txt", b"x\n", "denied path segment 'evidence'"),
            ("tools/oracle/trace.txt", b"x\n", "denied path segment 'oracle'"),
            ("Oracle/trace.txt", b"x\n", "denied path segment 'oracle'"),
            ("host/parity/olp_parity_driver.cpp", b"int main() { return 0; }\n", "denied path segment 'parity'"),
            ("PARITY/notes.txt", b"x\n", "denied path segment 'parity'"),
            ("docs/user/anchors/a.toml", b"x = 1\n", "denied path segment 'anchors'"),
            ("Anchors/a.toml", b"x = 1\n", "denied path segment 'anchors'"),
            ("docs/user/scan-runs/run1.json", b"{}\n", "denied path segment 'scan-runs'"),
            ("Scan-Runs/run1.json", b"{}\n", "denied path segment 'scan-runs'"),
            ("owner-manifests/d2r.toml", b"schema_version = 1\n", "denied path segment 'owner-manifests'"),
            ("Owner-Manifests/d2r.toml", b"schema_version = 1\n", "denied path segment 'owner-manifests'"),
            ("OpenLoaderCore.pdb", b"pdb", "denied file type '.pdb'"),
            ("OpenLoaderCore.PDB", b"pdb", "denied file type '.pdb'"),
            ("OpenLoaderCore.lib", b"lib", "denied file type '.lib'"),
            ("OpenLoaderCore.exp", b"exp", "denied file type '.exp'"),
            ("private/notes.md", b"x\n", "denied path segment 'private'"),
            ("Private/notes.md", b"x\n", "denied path segment 'private'"),
            ("tools/upx/readme.md", b"x\n", "PACKER-PATH"),
            ("docs/user/extra.dll", fake_pe("extra"), "BIN-EXECUTABLE"),
            ("notes.md", b"x\n", "not on the OpenLoader.zip allowlist"),
            ("OpenLoader.toml", b"[core]\n", "not on the OpenLoader.zip allowlist"),
            ("openloader-lua.dll", fake_pe("lua"), "not on the OpenLoader.zip allowlist"),
            ("launch_openloader.bat", b"@echo off\n", "does not use CRLF line endings"),
        )
        original = self.members(pr.RUNTIME_ZIP)
        for name, data, expected in injections:
            with self.subTest(name=name):
                self.rewrite(pr.RUNTIME_ZIP, {**original, name: data})
                problems = pr.verify(self.out)
                self.assertTrue(any(name in p and expected in p for p in problems), problems)
        self.rewrite(pr.RUNTIME_ZIP, original)
        self.assertEqual(pr.verify(self.out), [])

    def test_repo_only_paths_excluded_and_rejected_if_injected(self) -> None:
        repo_only = (
            ".ci/check.sh",
            ".githooks/pre-commit",
            ".ownership/rules.toml",
            "docs/specs/core.md",
            "docs/design/internal.md",
            "docs/oracle-trace-format.md",
            "tests/oracle/trace_test.py",
            "tools/oracle/run.py",
            "compat/parity/driver.cpp",
            "tools/parity/check.py",
            "tools/ownership/check.py",
            "tools/datacompat/check.py",
            "tools/x6/run.py",
            "tools/scrub/scrub.py",
            "tools/scanner/scan.py",
            "tools/manifest_validate/check.py",
            "tools/inspect/dump.py",
            "manifests/fakegame/fakegame.toml",
        )
        self.write_repo({rel: "internal\n" for rel in repo_only})
        self.package()
        packaged = self.members(pr.RUNTIME_ZIP)
        for rel in repo_only:
            self.assertNotIn(rel, packaged)
        self.assertEqual(pr.verify(self.out), [])

        for rel in repo_only:
            with self.subTest(injected=rel):
                self.rewrite(pr.RUNTIME_ZIP, {**packaged, rel: b"internal\n"})
                problems = pr.verify(self.out)
                self.assertTrue(any(rel in p for p in problems), problems)
        self.rewrite(pr.RUNTIME_ZIP, packaged)
        self.assertEqual(pr.verify(self.out), [])

    def test_packer_section_in_binary_fails(self) -> None:
        members = self.members(pr.RUNTIME_ZIP)
        # Split so the repository scrub does not flag this fixture's source.
        members["plugins/openloader-lua.dll"] = fake_pe("lua") + b"\0UPX" + b"0\0"
        self.rewrite(pr.RUNTIME_ZIP, members)
        self.assertTrue(any("PACKER-SECTION" in p for p in pr.verify(self.out)))

    def test_non_reproducible_metadata_fails(self) -> None:
        members = self.members(pr.RUNTIME_ZIP)
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as zf:
            for name in sorted(members):
                zf.writestr(zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0)), members[name])
        (self.out / pr.RUNTIME_ZIP).write_bytes(buf.getvalue())
        self.rewrite_sums_only(pr.RUNTIME_ZIP)
        self.assertTrue(any("reproducible value" in p for p in pr.verify(self.out)))

    def rewrite_sums_only(self, archive: str) -> None:
        sums, _ = pr.parse_sums((self.out / pr.SUMS_FILE).read_text())
        sums[archive] = pr.sha256_hex((self.out / archive).read_bytes())
        (self.out / pr.SUMS_FILE).write_text("".join(f"{sums[n]}  {n}\n" for n in sorted(sums)))


class PePathLeakTests(ReleaseFixture):
    def test_clean_pe_with_bare_pdb_and_relative_or_benign_strings_passes(self) -> None:
        benign_payload = b"\0".join([
            b"core/host/src/families/item_game.cpp",
            b'Point --image at "C:\\Program Files (x86)\\Diablo II Resurrected\\D2R.exe".',
            b"C:\\Windows\\System32\\kernel32.dll",
            b"https://github.com/WyrdGames/D2R-OpenLoader/issues",
            b"minkernel\\crts\\ucrt\\inc\\corecrt_internal_strtox.h",
            b"/scripts/",
            b"/d2rloader/",
        ])
        for pdb_name, pe32 in ((b"OpenLoaderCore.pdb", False), (b"%_PDB%", False), (b"OpenLoaderCore.pdb", True)):
            with self.subTest(pdb_name=pdb_name, pe32=pe32):
                image = fake_pe_with_debug(pdb_name, payload=benign_payload, pe32=pe32)
                self.assertEqual(pr.pe_path_leak_problems(image), [])
        (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(
            fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=benign_payload)
        )
        self.package()
        self.assertEqual(pr.verify(self.out), [])

    def test_posix_rsds_pdb_path_fails_package_and_verify(self) -> None:
        self.package()
        leaked = fake_pe_with_debug(b"/work/wt/repo/build/core/compose/OpenLoaderCore.pdb")
        (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(leaked)
        with self.assertRaisesRegex(pr.ReleaseError, "OpenLoaderCore.dll: PE CodeView PDB path"):
            self.package(self.tmp / "out-leaked")
        members = self.members(pr.RUNTIME_ZIP)
        members["OpenLoaderCore.dll"] = leaked
        self.rewrite(pr.RUNTIME_ZIP, members)
        problems = pr.verify(self.out)
        self.assertTrue(any("OpenLoaderCore.dll: PE CodeView PDB path" in p for p in problems), problems)

    def test_windows_and_relative_codeview_pdb_paths_fail(self) -> None:
        cases = (
            ("win_gha_rsds", fake_pe_with_debug(b"D:\\a\\OpenLoader\\build\\OpenLoaderCore.pdb")),
            ("win_users_rsds", fake_pe_with_debug(b"C:\\Users\\dev\\build\\OpenLoaderCore.pdb")),
            ("rel_subdir_rsds", fake_pe_with_debug(b"build/OpenLoaderCore.pdb")),
            ("win_nb10", fake_pe_with_debug(b"C:\\Users\\dev\\build\\OpenLoaderCore.pdb", cv_magic=b"NB10")),
            ("raw_rsds_overlay", fake_pe("core") + b"RSDS" + bytes(20) + b"C:\\Users\\dev\\build\\OpenLoaderCore.pdb\0"),
        )
        for label, image in cases:
            with self.subTest(label=label):
                problems = pr.pe_path_leak_problems(image)
                self.assertTrue(any("PE CodeView PDB path" in p for p in problems), problems)
                (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(image)
                with self.assertRaisesRegex(pr.ReleaseError, "PE CodeView PDB path"):
                    self.package(self.tmp / f"out-{label}")

    def test_embedded_posix_source_and_build_paths_fail(self) -> None:
        self.package()
        cases = (
            b"/Users/dev/OpenLoader/core/host/src/families/item_game.cpp",
            b"/work/wt/repo/core/host/src/families/item_game.cpp",
            b"/tmp/build/OpenLoaderCore.pdb",
            b"/opt/xwin/include/winnt.h",
            b"/runner/work/repo/sdk/include/openloader/api.h",
        )
        for raw_path in cases:
            with self.subTest(path=raw_path.decode("ascii")):
                image = fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=raw_path)
                problems = pr.pe_path_leak_problems(image)
                self.assertTrue(any("leaked ASCII POSIX path" in p for p in problems), problems)
                (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(image)
                with self.assertRaisesRegex(pr.ReleaseError, "leaked ASCII POSIX path"):
                    self.package(self.tmp / "out-posix")
        members = self.members(pr.RUNTIME_ZIP)
        members["OpenLoaderCore.dll"] = fake_pe_with_debug(
            b"OpenLoaderCore.pdb", payload=b"/Users/dev/OpenLoader/core/host/src/families/item_game.cpp",
        )
        self.rewrite(pr.RUNTIME_ZIP, members)
        problems = pr.verify(self.out)
        self.assertTrue(any("leaked ASCII POSIX path" in p for p in problems), problems)

    def test_embedded_windows_source_paths_ascii_and_utf16le_fail(self) -> None:
        self.package()
        ascii_cases = (
            b"C:\\Users\\dev\\repo\\core\\host\\src\\families\\item_game.cpp",
            b"z:/work/wt/repo/core/host/src/families/item_game.cpp",
            b"D:\\a\\OpenLoader\\build\\OpenLoaderCore.pdb",
            b"C:\\Documents and Settings\\dev\\build\\foo.obj",
        )
        for raw_path in ascii_cases:
            with self.subTest(encoding="ascii", path=raw_path.decode("ascii")):
                image = fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=raw_path)
                problems = pr.pe_path_leak_problems(image)
                self.assertTrue(any("leaked ASCII Windows path" in p for p in problems), problems)
                (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(image)
                with self.assertRaisesRegex(pr.ReleaseError, "leaked ASCII Windows path"):
                    self.package(self.tmp / "out-win-ascii")

        utf16_path = "C:\\Users\\dev\\repo\\core\\host\\src\\families\\item_game.cpp".encode("utf-16le")
        utf16_image = fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=utf16_path)
        self.assertTrue(any("leaked UTF-16LE Windows path" in p for p in pr.pe_path_leak_problems(utf16_image)))
        (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(utf16_image)
        with self.assertRaisesRegex(pr.ReleaseError, "leaked UTF-16LE Windows path"):
            self.package(self.tmp / "out-win-utf16")
        members = self.members(pr.RUNTIME_ZIP)
        members["OpenLoaderCore.dll"] = utf16_image
        self.rewrite(pr.RUNTIME_ZIP, members)
        problems = pr.verify(self.out)
        self.assertTrue(any("leaked UTF-16LE Windows path" in p for p in problems), problems)

    def test_malformed_or_truncated_codeview_records_fail_closed(self) -> None:
        self.package()
        header_only = fake_pe_with_debug(b"build/foo.pdb", size_of_data=24)
        problems = pr.pe_path_leak_problems(header_only)
        self.assertTrue(any("truncated" in p for p in problems), problems)
        self.assertTrue(any("PE CodeView PDB path leaks directory or drive: build/foo.pdb" in p for p in problems), problems)
        (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(header_only)
        with self.assertRaisesRegex(pr.ReleaseError, "PE CodeView"):
            self.package(self.tmp / "out-header-only")
        members = self.members(pr.RUNTIME_ZIP)
        members["OpenLoaderCore.dll"] = header_only
        self.rewrite(pr.RUNTIME_ZIP, members)
        self.assertTrue(any("build/foo.pdb" in p for p in pr.verify(self.out)))

        cases = (
            ("oob_size", fake_pe_with_debug(b"OpenLoaderCore.pdb", size_of_data=99999), "malformed or out of bounds"),
            ("oob_ptr", fake_pe_with_debug(b"OpenLoaderCore.pdb", ptr_raw_override=99999), "malformed or out of bounds"),
            (
                "unterminated_clean",
                fake_pe_with_debug(b"OpenLoaderCore.pdb", size_of_data=24 + len(b"OpenLoaderCore.pdb")),
                "unterminated",
            ),
            (
                "unterminated_leaked",
                fake_pe_with_debug(b"build/foo.pdb", size_of_data=24 + len(b"build/foo.pdb")),
                "build/foo.pdb",
            ),
            (
                "unterminated_eof",
                fake_pe_with_debug(b"OpenLoaderCore.pdb", size_of_data=24 + len(b"OpenLoaderCore.pdb"), nul_terminate_pdb=False),
                "unterminated",
            ),
            ("empty_pdb", fake_pe_with_debug(b""), "empty"),
            (
                "header_only_nb10",
                fake_pe_with_debug(b"build/foo.pdb", cv_magic=b"NB10", size_of_data=16),
                "build/foo.pdb",
            ),
            (
                "raw_unterminated_rsds",
                fake_pe("core") + b"RSDS" + bytes(20) + b"build/foo.pdb",
                "truncated or unterminated",
            ),
        )
        for label, image, expected in cases:
            with self.subTest(label=label):
                found = pr.pe_path_leak_problems(image)
                self.assertTrue(any(expected in p for p in found), found)

    def test_unc_and_extended_windows_paths_fail_closed(self) -> None:
        self.package()
        cases = (
            (
                "unc_ascii",
                b"\\\\buildbox\\share\\repo\\core\\host\\src\\families\\item_game.cpp",
                "leaked ASCII UNC path",
            ),
            (
                "unc_utf16le",
                "\\\\buildbox\\share\\repo\\core\\host\\src\\families\\item_game.cpp".encode("utf-16le"),
                "leaked UTF-16LE UNC path",
            ),
            (
                "unc_fwd_ascii",
                b"//buildbox/share/build/OpenLoaderCore.pdb",
                "leaked ASCII UNC path",
            ),
            (
                "unc_fwd_utf16le",
                "//buildbox/share/build/OpenLoaderCore.pdb".encode("utf-16le"),
                "leaked UTF-16LE UNC path",
            ),
            (
                "ext_unc_ascii",
                b"\\\\?\\UNC\\buildbox\\share\\build\\OpenLoaderCore.pdb",
                "leaked ASCII UNC path",
            ),
            (
                "ext_unc_utf16le",
                "\\\\?\\UNC\\buildbox\\share\\build\\OpenLoaderCore.pdb".encode("utf-16le"),
                "leaked UTF-16LE UNC path",
            ),
            (
                "ext_win_ascii",
                b"\\\\?\\C:\\Users\\dev\\repo\\item.cpp",
                "leaked ASCII Windows path",
            ),
            (
                "ext_win_utf16le",
                "\\\\?\\C:\\Users\\dev\\repo\\item.cpp".encode("utf-16le"),
                "leaked UTF-16LE Windows path",
            ),
        )
        for label, payload, expected in cases:
            with self.subTest(label=label):
                image = fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=payload)
                problems = pr.pe_path_leak_problems(image)
                self.assertTrue(any(expected in p for p in problems), problems)
        members = self.members(pr.RUNTIME_ZIP)
        members["OpenLoaderCore.dll"] = fake_pe_with_debug(
            b"OpenLoaderCore.pdb",
            payload="\\\\buildbox\\share\\repo\\core\\host\\src\\families\\item_game.cpp".encode("utf-16le"),
        )
        self.rewrite(pr.RUNTIME_ZIP, members)
        self.assertTrue(any("leaked UTF-16LE UNC path" in p for p in pr.verify(self.out)))

    def test_unicode_utf16le_and_utf8_paths_fail_closed(self) -> None:
        self.package()
        cases = (
            (
                "utf16le_cjk",
                "C:\\Users\\太郎\\repo\\core\\host\\src\\families\\item_game.cpp".encode("utf-16le"),
                "leaked UTF-16LE Windows path",
            ),
            (
                "utf16le_accented",
                "C:\\Users\\José\\build\\OpenLoaderCore.pdb".encode("utf-16le"),
                "leaked UTF-16LE Windows path",
            ),
            (
                "utf8_posix_cjk",
                "/Users/太郎/repo/core/host/src/families/item_game.cpp".encode("utf-8"),
                "leaked UTF-8 POSIX path",
            ),
        )
        for label, payload, expected in cases:
            with self.subTest(label=label):
                image = fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=payload)
                problems = pr.pe_path_leak_problems(image)
                self.assertTrue(any(expected in p for p in problems), problems)
                (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(image)
                with self.assertRaisesRegex(pr.ReleaseError, expected):
                    self.package(self.tmp / f"out-{label}")

    def test_benign_device_and_install_strings_pass(self) -> None:
        payload = b"\0\0".join([
            b"\\\\.\\PIPE\\openloader",
            b"\\\\.\\NUL",
            b"\\\\?\\GLOBALROOT",
            b"\\\\?\\C:\\Program Files (x86)\\Diablo II Resurrected\\D2R.exe",
            b"C:\\Program Files (x86)\\Diablo II Resurrected\\D2R.exe",
            b"\\\\PANEL\\\\Options\\\\FrontEndOptionsBG",
            "\\\\.\\PIPE\\openloader".encode("utf-16le"),
            "\\\\.\\NUL".encode("utf-16le"),
            "C:\\Program Files (x86)\\Diablo II Resurrected\\D2R.exe".encode("utf-16le"),
        ])
        image = fake_pe_with_debug(b"OpenLoaderCore.pdb", payload=payload)
        self.assertEqual(pr.pe_path_leak_problems(image), [])


class ScriptLintTests(unittest.TestCase):
    def scripts(self) -> dict:
        return {name: (RELEASE_DIR / "scripts" / name).read_text(encoding="ascii") for name in pr.SCRIPTS}

    def commands(self, text: str) -> list:
        lines = [line.strip() for line in text.splitlines()]
        return [line for line in lines if line and not line.lower().startswith("rem ")]

    def test_scripts_are_ascii_and_set_up_utf8(self) -> None:
        for name, text in self.scripts().items():  # read as ASCII: cmd mis-parses other bytes around chcp
            with self.subTest(name=name):
                self.assertEqual(self.commands(text)[:3],
                                 ["@echo off", "setlocal EnableExtensions DisableDelayedExpansion",
                                  "chcp 65001 >nul 2>&1"])

    def test_path_expansions_are_quoted(self) -> None:
        # %VAR:~n,m% substrings and the argument list %* are not paths.
        expansion = re.compile(
            r"%(?:SRC|DEST|GAME_DIR|TARGET|SELF|SELF_DIR|SELF_FILE|SELF_ESC|CHECK_DIR|PARENT_DIR|CAND_TMP|CAND_ABS|TMP_ROOT|TREE_DST|COPY|MISSING)%"
            r"|%~f\d|%%~fI|%~dp0|%%[FD](?![~\w])"
        )
        for name, text in self.scripts().items():
            for line in self.commands(text):
                line = re.sub(r"%%\w in \([^\"]*\)", "", line)  # a loop variable's declaration is not a path
                for match in expansion.finditer(line):
                    with self.subTest(name=name, line=line):
                        self.assertEqual(line[:match.start()].count('"') % 2, 1, match.group())

    def test_delayed_expansion_is_only_used_for_the_confirmation_answer(self) -> None:
        for name, text in self.scripts().items():
            with self.subTest(name=name):
                for used in re.findall(r"!(\w+)!", text):
                    self.assertEqual((name, used), ("uninstall_openloader.bat", "ANSWER"))

    def test_scripts_avoid_wine10_incompatible_constructs(self) -> None:
        for name, text in self.scripts().items():
            for line in self.commands(text):
                with self.subTest(name=name, line=line):
                    self.assertNotRegex(line.lower(), r"\bxcopy\b")
                    self.assertNotRegex(line.lower(), r"\bfor\s+/d\s+/r\b")
                    self.assertNotRegex(line.lower(), r"\bfor\s+/r\s+/d\b")

    def test_scripts_and_guide_pass_the_scrub_rules(self) -> None:
        scrubber = pr.scrub.Scrubber()
        for rel in SOURCES:
            with self.subTest(rel=rel):
                self.assertEqual(scrubber.check_file(rel, (pr.REPO_ROOT / rel).read_bytes()), [])

    def test_installer_requires_every_required_member(self) -> None:
        text = self.scripts()["install_openloader.bat"]
        required = " ".join(re.findall(r'^set "REQUIRED=(.*)"$', text, re.MULTILINE)).replace("%REQUIRED% ", "")
        expected = {b.member.replace("/", "\\") for b in pr.binaries_for(pr.RUNTIME_ZIP) if b.required}
        expected |= {"launch_openloader.bat", "uninstall_openloader.bat", pr.CONFIG_MEMBER, "README.md"}
        self.assertEqual(set(required.split()), expected)


def find_cmd() -> list:
    """The command that runs a batch file here: cmd.exe on Windows, Wine's elsewhere."""
    if os.name == "nt":
        return ["cmd.exe", "/d", "/c"]
    wine = shutil.which("wine")
    return [wine, "cmd", "/d", "/c"] if wine else []


CMD = find_cmd()
REQUIRE_BAT_TESTS = os.environ.get("OPENLOADER_REQUIRE_BAT_TESTS") == "1"


@unittest.skipUnless(CMD or REQUIRE_BAT_TESTS, "no cmd.exe or wine to run the release scripts")
class InstallScriptTests(ReleaseFixture):
    """Runs the packaged .bat files against a mock game folder with a space, parentheses and non-ASCII letters."""

    @classmethod
    def setUpClass(cls) -> None:
        if not CMD:
            raise AssertionError("OPENLOADER_REQUIRE_BAT_TESTS=1 but neither cmd.exe nor wine is available")
        cls.env = dict(os.environ)
        cls.env.pop("OPENLOADER_NO_DIALOGS", None)
        cls.wine_prefix = None
        if os.name != "nt":
            prefix = tempfile.mkdtemp(prefix="rel-pkg-wine-")
            cls.wine_prefix = Path(prefix)
            cls.env.update(WINEPREFIX=prefix, WINEDEBUG="-all", DISPLAY="", LC_ALL="C.UTF-8",
                           WINEDLLOVERRIDES="mscoree,mshtml=")
            cls.addClassCleanup(shutil.rmtree, prefix, ignore_errors=True)
            wineserver = shutil.which("wineserver")
            if wineserver:
                cls.addClassCleanup(subprocess.run, [wineserver, "-k"], env=cls.env, capture_output=True)

    def setUp(self) -> None:
        super().setUp()
        root = self.tmp / "Diablo II Resurrected (テスト) café"
        self.game = root / "Diablo II Resurrected"
        self.loader = self.game / "OpenLoader"
        for rel, data in {
            "D2R.exe": fake_pe("retail"),
            ".build.info": b"Branch!STRING:0\n",
            "Data/data/data.000": b"casc",
            "D2RLoader.exe": fake_pe("d2rloader"),
            "d2rloader/config/d2rloader.toml": b"[d2rloader.advanced]\nentity_pool_mb = 140\n",
            "d2rloader/plugins/other.dll": fake_pe("other"),
        }.items():
            self.write(self.game / rel, data)
        self.release = root / "Release (new) 1"
        self.extract(self.release)

    def write(self, path: Path, data: bytes) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def extract(self, to: Path) -> dict:
        self.package()
        with zipfile.ZipFile(self.out / pr.RUNTIME_ZIP) as zf:
            zf.extractall(to)
        return self.members(pr.RUNTIME_ZIP)

    def hashes(self, root: Path, skip: Path = None) -> dict:
        return {
            path.relative_to(root).as_posix(): pr.sha256_hex(path.read_bytes())
            for path in root.rglob("*") if path.is_file() and (skip is None or skip not in path.parents)
        }

    def retail(self) -> dict:
        return self.hashes(self.game, skip=self.loader)

    def win(self, path: Path) -> str:
        return str(path) if os.name == "nt" else "Z:" + str(path).replace("/", "\\")

    def run_script(self, script: Path, *args, env: dict = None, stdin: bytes = b"") -> tuple:
        # By name from its own folder: cmd /c strips the quotes off a quoted script path, and Wine's call loses exit codes.
        command = CMD + [script.name] + [self.win(a) if isinstance(a, Path) else a for a in args]
        done = subprocess.run(command, input=stdin, capture_output=True, timeout=180, env={**self.env, **(env or {})},
                              cwd=script.parent)
        return done.returncode, (done.stdout + done.stderr).decode("utf-8", errors="replace")

    def install(self, release: Path, *args) -> str:
        code, out = self.run_script(release / "install_openloader.bat", *(args or (self.game, "--no-pause")))
        self.assertEqual(code, 0, out)
        return out

    def assert_removed(self, out: str) -> None:
        self.assertEqual(self.hashes(self.loader), {}, out)
        if os.name == "nt":  # Wine keeps the running script open, which can leave its empty folder behind.
            self.assertFalse(self.loader.exists(), out)

    def test_install_upgrade_uninstall_keeps_user_and_retail_files(self) -> None:
        retail = self.retail()
        packaged = self.members(pr.RUNTIME_ZIP)
        out = self.install(self.release)
        self.assertIn("Created OpenLoader.toml", out)
        self.assertIn("reads its settings and never writes it", out)
        installed = self.hashes(self.loader)
        self.assertEqual(installed.pop("OpenLoader.toml"), pr.sha256_hex(packaged[pr.CONFIG_MEMBER]))
        runtime_files = {
            "OpenLoaderCore.dll", "OpenLoaderCompatCore.dll", "openloader-dump.exe",
            "ol_mapper_launch.exe", "ol_tls_host.dll", "plugins/openloader-lua.dll",
            "install_openloader.bat", "launch_openloader.bat", "uninstall_openloader.bat",
            pr.CONFIG_MEMBER, "README.md", "LICENSE", "THIRD_PARTY_NOTICES.md", "COPYING",
        }
        expected_installed = {
            name: pr.sha256_hex(data)
            for name, data in packaged.items()
            if name in runtime_files or name.startswith(("data/", "docs/"))
        }
        self.assertEqual(installed, expected_installed)
        self.assertEqual(self.retail(), retail)

        self.write(self.loader / "OpenLoader.toml", b"[core]\r\nlog_level = \"debug\" # mine\r\n")
        self.write(self.loader / "plugins" / "mine.dll", fake_pe("mine"))
        mine = {name: self.hashes(self.loader)[name] for name in ("OpenLoader.toml", "plugins/mine.dll")}
        (self.build / "core/compose/OpenLoaderCore.dll").write_bytes(fake_pe("core-v2"))
        newer = self.tmp / "newer"
        self.extract(newer)
        out = self.install(newer, "--no-pause", "--game-dir", self.game)
        self.assertIn("[upgrade] Preserving existing OpenLoader.toml", out)
        upgraded = self.hashes(self.loader)
        self.assertEqual({name: upgraded[name] for name in mine}, mine)
        self.assertEqual(upgraded["OpenLoaderCore.dll"], pr.sha256_hex(fake_pe("core-v2")))
        self.assertEqual(self.retail(), retail)

        # From the installed copy, so the script relocates to TEMP, deletes its own folder, and cleans up the temp copy.
        temp_dir = self.tmp / "temp dir"
        temp_dir.mkdir()
        code, out = self.run_script(
            self.loader / "uninstall_openloader.bat",
            "--yes",
            "--no-pause",
            env={"TEMP": self.win(temp_dir), "TMP": self.win(temp_dir)},
        )
        self.assertEqual(code, 0, out)
        self.assertNotIn("The system cannot find the path specified", out)
        self.assertIn("were not modified or deleted", out)
        self.assertIn("Kept: d2rloader", out)
        self.assert_removed(out)
        self.assertEqual(list(temp_dir.glob("ol_uninstall_*.bat")), [], out)
        if self.wine_prefix is not None:
            self.assertEqual(list(self.wine_prefix.rglob("ol_uninstall_*.bat")), [], out)
        self.assertEqual(self.retail(), retail)

    def test_installer_run_from_the_installed_folder_succeeds(self) -> None:
        self.install(self.release)
        (self.loader / "OpenLoader.toml").unlink()
        self.assertIn("Created OpenLoader.toml", self.install(self.loader))

    def test_uninstall_needs_confirmation(self) -> None:
        self.install(self.release)
        script = self.release / "uninstall_openloader.bat"
        for args, env, stdin in (
            (("--no-pause",), None, b"y\r\n"),
            ((), {"OPENLOADER_NO_DIALOGS": "1"}, b"y\r\n"),
            ((), None, b""),
            ((), None, b"n\r\n"),
        ):
            with self.subTest(args=args, env=env, stdin=stdin):
                code, out = self.run_script(script, self.game, *args, env=env, stdin=stdin)
                self.assertEqual(code, 1, out)
                self.assertTrue((self.loader / "OpenLoaderCore.dll").is_file(), out)
        code, out = self.run_script(script, self.game, stdin=b"y\r\n")
        self.assertEqual(code, 0, out)
        self.assert_removed(out)

    def test_refusals_change_nothing(self) -> None:
        incomplete = self.tmp / "incomplete"
        self.extract(incomplete)
        (incomplete / "ol_tls_host.dll").unlink()
        empty = self.tmp / "not a game (x)"
        empty.mkdir()
        no_data = self.tmp / "no data"
        self.write(no_data / "D2R.exe", fake_pe("retail"))
        foreign = self.tmp / "foreign"
        self.write(foreign / "OpenLoader" / "notes.txt", b"not ours")
        game_named = self.tmp / "game named"
        self.write(game_named / "OpenLoader" / "D2R.exe", fake_pe("retail"))
        self.write(game_named / "OpenLoader" / "OpenLoaderCore.dll", fake_pe("core"))
        installer = self.release / "install_openloader.bat"
        uninstaller = self.release / "uninstall_openloader.bat"
        cases = (
            (installer, (empty,), 3, empty),
            (installer, (no_data,), 3, no_data),
            (installer, (), 2, self.game),
            (installer, (self.game, "--bogus"), 2, self.game),
            (incomplete / "install_openloader.bat", (self.game,), 4, self.game),
            (uninstaller, (self.game, "--yes"), 3, self.game),
            (uninstaller, (foreign, "--yes"), 3, foreign),
            (uninstaller, (game_named, "--yes"), 3, game_named),
            (uninstaller, ("--yes",), 2, self.game),
        )
        for script, args, expected, root in cases:
            with self.subTest(script=script.name, args=args):
                before = sorted(p.as_posix() for p in root.rglob("*"))
                code, out = self.run_script(script, *args, "--no-pause")
                self.assertEqual(code, expected, out)
                self.assertEqual(sorted(p.as_posix() for p in root.rglob("*")), before, out)

    def test_upgrade_reports_a_file_it_cannot_replace(self) -> None:
        self.install(self.release)
        locked = self.loader / "OpenLoaderCore.dll"
        locked.chmod(0o444)
        self.addCleanup(lambda: locked.exists() and locked.chmod(0o644))
        code, out = self.run_script(self.release / "install_openloader.bat", self.game, "--no-pause")
        self.assertEqual(code, 4, out)
        self.assertIn("could not copy every file", out)

    def test_package_extracted_into_the_game_folder_is_refused(self) -> None:
        self.extract(self.game)
        code, out = self.run_script(self.game / "install_openloader.bat", self.game, "--no-pause")
        self.assertEqual(code, 3, out)
        self.assertFalse(self.loader.exists(), out)

    def test_launch_reports_failures_and_keeps_the_exit_code(self) -> None:
        self.install(self.release)
        script = self.loader / "launch_openloader.bat"
        # The run must fail. Windows may raise a modal dialog for the fixture's fake image, so it gets where.exe there.
        if os.name == "nt":
            shutil.copyfile(Path(os.environ["SystemRoot"]) / "System32" / "where.exe", self.loader / "ol_mapper_launch.exe")
        code, out = self.run_script(script, "--no-dialogs")
        self.assertNotEqual(code, 0, out)
        self.assertIn("did not start the game", out)
        (self.game / "D2R.exe").unlink()
        code, out = self.run_script(script, "--no-dialogs")
        self.assertEqual(code, 3, out)
        self.assertIn("D2R.exe", out)

    def test_uninstall_refuses_protected_entries_inside_target(self) -> None:
        uninstaller = self.release / "uninstall_openloader.bat"
        nested_cases = (
            ("Data/dummy.casc", b"casc"),
            ("Data/data/data.000", b"casc"),
            ("D2RLoader.exe", fake_pe("d2rloader")),
            ("d2rloader/config/d2rloader.toml", b"[d2rloader]\n"),
            ("nested/D2R.exe", fake_pe("retail")),
            ("nested/.build.info", b"Branch!STRING:0\n"),
            ("nested/d2rloader/plugins/a.dll", fake_pe("plug")),
            ("%TEMP%/D2R.exe", fake_pe("retail")),
        )
        for idx, (rel, content) in enumerate(nested_cases):
            with self.subTest(protected=rel):
                game = self.tmp / f"protected-case-{idx}"
                loader = game / "OpenLoader"
                self.write(loader / "OpenLoaderCore.dll", fake_pe("core"))
                self.write(loader / rel, content)
                before = self.hashes(game)
                code, out = self.run_script(uninstaller, game, "--yes", "--no-pause")
                self.assertEqual(code, 3, out)
                self.assertEqual(self.hashes(game), before, out)

        for idx, rel_dir in enumerate(("Data/extra_dir", "Data/stash/extra_dir")):
            with self.subTest(protected_dir=rel_dir):
                game = self.tmp / f"protected-dir-{idx}"
                loader = game / "OpenLoader"
                self.write(loader / "OpenLoaderCore.dll", fake_pe("core"))
                (loader / rel_dir).mkdir(parents=True, exist_ok=True)
                code, out = self.run_script(uninstaller, game, "--yes", "--no-pause")
                self.assertEqual(code, 3, out)
                self.assertTrue((loader / rel_dir).is_dir(), out)

        if os.name != "nt":
            # Verify symlinked subtrees and unreadable subtrees fail closed without deleting anything.
            outside = self.tmp / "symlink-outside"
            self.write(outside / "keep.txt", b"untouched")
            sym_game = self.tmp / "protected-symlink"
            sym_loader = sym_game / "OpenLoader"
            self.write(sym_loader / "OpenLoaderCore.dll", fake_pe("core"))
            os.symlink(outside, sym_loader / "linked")
            code, out = self.run_script(uninstaller, sym_game, "--yes", "--no-pause")
            self.assertEqual(code, 3, out)
            self.assertTrue((sym_loader / "OpenLoaderCore.dll").is_file(), out)
            self.assertTrue((outside / "keep.txt").is_file(), out)

            locked_game = self.tmp / "protected-unreadable"
            locked_loader = locked_game / "OpenLoader"
            self.write(locked_loader / "OpenLoaderCore.dll", fake_pe("core"))
            locked_sub = locked_loader / "unreadable"
            self.write(locked_sub / "D2R.exe", fake_pe("retail"))
            locked_sub.chmod(0o000)
            self.addCleanup(lambda: locked_sub.exists() and locked_sub.chmod(0o755))
            code, out = self.run_script(uninstaller, locked_game, "--yes", "--no-pause")
            self.assertEqual(code, 3, out)
            self.assertTrue((locked_loader / "OpenLoaderCore.dll").is_file(), out)

    def test_relocated_uninstall_cleans_up_temp_script_on_nonzero_exit(self) -> None:
        self.install(self.release)
        temp_dir = self.tmp / "nonzero temp"
        temp_dir.mkdir()
        held = None
        locked_sub = None
        if os.name == "nt":
            held = open(self.loader / "OpenLoaderCore.dll", "rb")
            self.addCleanup(held.close)
        else:
            locked_sub = self.loader / "locked_sub"
            self.write(locked_sub / "held.bin", b"lock")
            locked_sub.chmod(0o555)
            self.addCleanup(lambda: locked_sub.exists() and locked_sub.chmod(0o755))
        code, out = self.run_script(
            self.loader / "uninstall_openloader.bat",
            "--yes",
            "--no-pause",
            env={"TEMP": self.win(temp_dir), "TMP": self.win(temp_dir)},
        )
        if held is not None:
            held.close()
        self.assertEqual(code, 5, out)
        self.assertIn("could not remove all of", out)
        self.assertNotIn("The system cannot find the path specified", out)
        self.assertEqual(list(temp_dir.glob("ol_uninstall_*.bat")), [], out)
        if self.wine_prefix is not None:
            self.assertEqual(list(self.wine_prefix.rglob("ol_uninstall_*.bat")), [], out)

    def test_inherited_delayed_expansion_preserves_bang_paths(self) -> None:
        # Run under cmd /v:on to ensure inherited delayed expansion does not strip !literal! segments.
        bang_cmd = ["cmd.exe", "/d", "/v:on", "/c"] if os.name == "nt" else [CMD[0], "cmd", "/d", "/v:on", "/c"]
        bang_game = self.tmp / "Game !literal! (x86)"
        bang_loader = bang_game / "OpenLoader"
        for rel, data in {
            "D2R.exe": fake_pe("retail"),
            ".build.info": b"Branch!STRING:0\n",
            "Data/data/data.000": b"casc",
        }.items():
            self.write(bang_game / rel, data)
        retail_before = self.hashes(bang_game)

        bang_temp = self.tmp / "bang !tmp! dir"
        bang_temp.mkdir()

        def run_v_on(script: Path, *args) -> tuple:
            command = bang_cmd + [script.name] + [self.win(a) if isinstance(a, Path) else a for a in args]
            env = {**self.env, "TEMP": self.win(bang_temp), "TMP": self.win(bang_temp)}
            done = subprocess.run(command, capture_output=True, timeout=180, env=env, cwd=script.parent)
            return done.returncode, (done.stdout + done.stderr).decode("utf-8", errors="replace")

        code, out = run_v_on(self.release / "install_openloader.bat", bang_game, "--no-pause")
        self.assertEqual(code, 0, out)
        self.assertNotIn("The system cannot find the path specified", out)
        self.assertTrue((bang_loader / "OpenLoader.toml").is_file(), out)
        code, out = run_v_on(bang_loader / "uninstall_openloader.bat", "--yes", "--no-pause")
        self.assertEqual(code, 0, out)
        self.assertNotIn("The system cannot find the path specified", out)
        self.assertEqual(list(bang_temp.glob("ol_uninstall_*.bat")), [], out)
        if self.wine_prefix is not None:
            self.assertEqual(list(self.wine_prefix.rglob("ol_uninstall_*.bat")), [], out)
        self.assertEqual(self.hashes(bang_game), retail_before, out)


if __name__ == "__main__":
    unittest.main()
