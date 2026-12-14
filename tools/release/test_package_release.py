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
        self.assertEqual(set(sums), set(pr.ARCHIVES))
        lines = (self.out / pr.SUMS_FILE).read_text().splitlines()
        self.assertEqual(lines, [f"{sums[n]}  {n}" for n in sorted(sums)])
        self.assertEqual(pr.verify(self.out), [])

        runtime = self.members(pr.RUNTIME_ZIP)
        self.assertEqual(sorted(runtime), sorted([
            "LICENSE", "OpenLoader.toml.example", "OpenLoaderCompatCore.dll", "OpenLoaderCore.dll", "README.md",
            "THIRD_PARTY_NOTICES.md", "data/stash/openloader_stash_tab_body.json", "docs/d2rgs/README.md",
            "docs/integration/host-attach.md",
            "docs/user/guide/getting-started.md", "ol_mapper_launch.exe", "ol_tls_host.dll",
            "openloader-dump.exe", "plugins/openloader-lua.dll", "install_openloader.bat", "launch_openloader.bat",
            "uninstall_openloader.bat",
        ]))
        self.assertEqual(runtime["OpenLoader.toml.example"], SAMPLE.read_bytes().replace(b"\r\n", b"\n"))
        self.assertEqual(runtime["README.md"], (RELEASE_DIR / "README.md").read_bytes().replace(b"\r\n", b"\n"))
        for name in pr.SCRIPTS:
            self.assertEqual(runtime[name], pr.crlf((RELEASE_DIR / "scripts" / name).read_bytes()), name)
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
                ("OpenLoader.toml", b"[core]\n", "not on the OpenLoader.zip allowlist"),
                ("openloader-lua.dll", fake_pe("lua"), "not on the OpenLoader.zip allowlist"),
                ("launch_openloader.bat", b"@echo off\n", "does not use CRLF line endings"),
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
        members["plugins/openloader-lua.dll"] = fake_pe("lua") + b"\0UPX" + b"0\0"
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
        expansion = re.compile(r"%(?:SRC|DEST|GAME_DIR|TARGET|SELF|SELF_DIR|COPY|MISSING)%|%~f\d|%%~fI|%~dp0|%%[FD](?![~\w])")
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
        if os.name != "nt":
            prefix = tempfile.mkdtemp(prefix="rel-pkg-wine-")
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
        self.assertEqual(installed, {name: pr.sha256_hex(data) for name, data in packaged.items()})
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

        # From the installed copy, so the script deletes its own folder.
        code, out = self.run_script(self.loader / "uninstall_openloader.bat", "--yes", "--no-pause")
        self.assertEqual(code, 0, out)
        self.assertIn("were not modified or deleted", out)
        self.assertIn("Kept: d2rloader", out)
        self.assert_removed(out)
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

        def run_v_on(script: Path, *args) -> tuple:
            command = bang_cmd + [script.name] + [self.win(a) if isinstance(a, Path) else a for a in args]
            done = subprocess.run(command, capture_output=True, timeout=180, env=self.env, cwd=script.parent)
            return done.returncode, (done.stdout + done.stderr).decode("utf-8", errors="replace")

        code, out = run_v_on(self.release / "install_openloader.bat", bang_game, "--no-pause")
        self.assertEqual(code, 0, out)
        self.assertTrue((bang_loader / "OpenLoader.toml").is_file(), out)
        code, out = run_v_on(self.release / "uninstall_openloader.bat", bang_game, "--yes", "--no-pause")
        self.assertEqual(code, 0, out)
        self.assertEqual(self.hashes(bang_game), retail_before, out)


if __name__ == "__main__":
    unittest.main()
