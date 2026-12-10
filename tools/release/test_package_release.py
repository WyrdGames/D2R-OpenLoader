#!/usr/bin/env python3
"""Unit tests for package_release.py (run: python3 -m unittest discover -s tools/release -v)."""

from __future__ import annotations

import io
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

SAMPLE = Path(__file__).resolve().parent / "sample" / "OpenLoader.toml"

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


def git(repo: Path, *args: str) -> None:
    subprocess.run(
        ["git", "-C", str(repo), "-c", "user.name=release-test", "-c", "user.email=release-test@example.invalid",
         "-c", "commit.gpgsign=false", "-c", f"core.hooksPath={repo / '.no-hooks'}", *args],
        check=True, capture_output=True,
    )


class ReleaseFixture(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="rel-pkg-test-"))
        self.repo = self.tmp / "repo"
        self.build = self.tmp / "build"
        self.out = self.tmp / "out"
        files = dict(REPO_FILES)
        files[pr.SAMPLE_CONFIG] = SAMPLE.read_text(encoding="utf-8")
        self.write_repo(files)
        for binary in pr.BINARIES:
            path = self.build / binary.build_subdir / binary.name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(fake_pe(binary.name))

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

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
        data = pr.zip_bytes(members, (b.name for b in pr.BINARIES))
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
        (self.repo / "README.md").write_text("uncommitted edit\n")
        (self.repo / "docs/user/untracked.md").write_text("untracked\n")
        self.assertEqual(first, self.package(self.tmp / "run2"))


class PackageTests(ReleaseFixture):
    def test_full_package_and_verify(self) -> None:
        sums = self.package()
        self.assertEqual(set(sums), set(pr.ARCHIVES))
        lines = (self.out / pr.SUMS_FILE).read_text().splitlines()
        self.assertEqual(lines, [f"{sums[n]}  {n}" for n in sorted(sums)])
        self.assertEqual(pr.verify(self.out), [])

        runtime = self.members(pr.RUNTIME_ZIP)
        self.assertEqual(sorted(runtime), sorted([
            "LICENSE", "OpenLoader.toml", "OpenLoaderCompatCore.dll", "OpenLoaderCore.dll", "README.md",
            "THIRD_PARTY_NOTICES.md", "data/stash/openloader_stash_tab_body.json", "docs/d2rgs/README.md",
            "docs/integration/host-attach.md",
            "docs/user/guide/getting-started.md", "ol_mapper_launch.exe", "ol_tls_host.dll",
            "openloader-dump.exe", "openloader-lua.dll",
        ]))
        self.assertEqual(runtime["OpenLoader.toml"], SAMPLE.read_bytes().replace(b"\r\n", b"\n"))
        sdk = self.members(pr.SDK_ZIP)
        self.assertEqual(sorted(sdk), sorted([
            "LICENSE", "THIRD_PARTY_NOTICES.md", "backend/server_ref/README.md", "ol_fakehost.exe",
            "samples/hello_c/hello.c", "sdk/cmake/OpenLoaderConfig.cmake", "sdk/docs/cmake-package.md",
            "sdk/include/openloader/LICENSE", "sdk/include/openloader/api.h",
            "tests/conformance/gameplay/roundtrip_test.cpp",
        ]))

    def test_copying_is_shipped_in_both_archives_when_present(self) -> None:
        self.write_repo({"COPYING": "GPL text\n"})
        self.package()
        self.assertIn("COPYING", self.members(pr.RUNTIME_ZIP))
        self.assertIn("COPYING", self.members(pr.SDK_ZIP))
        self.assertEqual(pr.verify(self.out), [])

    def test_optional_binaries_may_be_absent(self) -> None:
        (self.build / "compat/d2rcore/OpenLoaderCompatCore.dll").unlink()
        (self.build / "tests/fakegame/ol_fakehost.exe").unlink()
        self.package()
        self.assertNotIn("OpenLoaderCompatCore.dll", self.members(pr.RUNTIME_ZIP))
        self.assertNotIn("ol_fakehost.exe", self.members(pr.SDK_ZIP))
        self.assertEqual(pr.verify(self.out), [])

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
        for rel in ("docs/user/fakegame.md", "samples/manifests/image.toml", "docs/d2rgs/D2R.exe"):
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
        sums.write_text(sums.read_text().replace("OpenLoader-SDK.zip", "Other.zip"))
        problems = pr.verify(self.out)
        self.assertTrue(any("must list exactly" in p for p in problems), problems)

    def test_missing_sums_file_fails(self) -> None:
        (self.out / pr.SUMS_FILE).unlink()
        self.assertTrue(pr.verify(self.out))

    def test_injected_forbidden_member_fails(self) -> None:
        cases = {
            pr.RUNTIME_ZIP: (
                ("manifests/builds/image.toml", b"schema_version = 1\n", "denied path segment 'manifests'"),
                ("manifests/fakegame/fakegame.toml", b"schema_version = 1\n", "denied path segment 'manifests'"),
                ("fakegame.exe", fake_pe("fakegame"), "denied name 'fakegame*'"),
                ("D2R.exe", fake_pe("game"), "denied name 'd2r.exe'"),
                ("OpenLoaderCore.pdb", b"pdb", "denied file type '.pdb'"),
                ("OpenLoaderCore.lib", b"lib", "denied file type '.lib'"),
                ("OpenLoaderCore.exp", b"exp", "denied file type '.exp'"),
                ("private/notes.md", b"x\n", "denied path segment 'private'"),
                ("tools/upx/readme.md", b"x\n", "PACKER-PATH"),
                ("docs/user/extra.dll", fake_pe("extra"), "BIN-EXECUTABLE"),
                ("notes.md", b"x\n", "not on the OpenLoader.zip allowlist"),
            ),
            pr.SDK_ZIP: (
                ("tests/fakegame/fakegame.exe", fake_pe("fakegame"), "denied name 'fakegame*'"),
                ("OpenLoaderCore.dll", fake_pe("core"), "not on the OpenLoader-SDK.zip allowlist"),
            ),
        }
        for archive, injections in cases.items():
            original = self.members(archive)
            for name, data, expected in injections:
                with self.subTest(archive=archive, name=name):
                    self.rewrite(archive, {**original, name: data})
                    problems = pr.verify(self.out)
                    self.assertTrue(any(name in p and expected in p for p in problems), problems)
            self.rewrite(archive, original)
            self.assertEqual(pr.verify(self.out), [])

    def test_packer_section_in_binary_fails(self) -> None:
        members = self.members(pr.RUNTIME_ZIP)
        # Split so the repository scrub does not flag this fixture's source.
        members["openloader-lua.dll"] = fake_pe("lua") + b"\0UPX" + b"0\0"
        self.rewrite(pr.RUNTIME_ZIP, members)
        self.assertTrue(any("PACKER-SECTION" in p for p in pr.verify(self.out)))

    def test_non_reproducible_metadata_fails(self) -> None:
        members = self.members(pr.SDK_ZIP)
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as zf:
            for name in sorted(members):
                zf.writestr(zipfile.ZipInfo(name, date_time=(2020, 1, 1, 0, 0, 0)), members[name])
        (self.out / pr.SDK_ZIP).write_bytes(buf.getvalue())
        self.rewrite_sums_only(pr.SDK_ZIP)
        self.assertTrue(any("reproducible value" in p for p in pr.verify(self.out)))

    def rewrite_sums_only(self, archive: str) -> None:
        sums, _ = pr.parse_sums((self.out / pr.SUMS_FILE).read_text())
        sums[archive] = pr.sha256_hex((self.out / archive).read_bytes())
        (self.out / pr.SUMS_FILE).write_text("".join(f"{sums[n]}  {n}\n" for n in sorted(sums)))


if __name__ == "__main__":
    unittest.main()
