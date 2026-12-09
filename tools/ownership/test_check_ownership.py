import subprocess
import tempfile
import unittest
from pathlib import Path

from check_ownership import (
    check_files,
    find_map_and_lane,
    is_path_allowed,
    load_ownership_map,
    main,
    normalize_path,
    resolve_lane_from_branch,
)

SAMPLE_TOML = """
wave = 1

[lanes.W1-L1]
branch = "w1/W1-L1"
owned = [
  "core/boot/",
  "launcher/",
  "README.md",
]
excluded = [
  "launcher/fetch/",
]

[lanes.W1-L2]
branch_pattern = "w1/L2-*"
owned = [
  "core/runtime/",
  "core/patching/",
]
"""


class TestCheckOwnership(unittest.TestCase):
    def setUp(self) -> None:
        self.tmpdir = tempfile.TemporaryDirectory()
        self.root = Path(self.tmpdir.name)
        self.map_path = self.root / "wave-1.toml"
        self.map_path.write_text(SAMPLE_TOML, encoding="utf-8")

    def tearDown(self) -> None:
        self.tmpdir.cleanup()

    def test_normalize_path(self) -> None:
        self.assertEqual(normalize_path("./core\\boot\\init.cpp"), "core/boot/init.cpp")
        self.assertEqual(normalize_path("/launcher/main.cpp"), "launcher/main.cpp")
        with self.assertRaises(ValueError):
            normalize_path("core/../secret.txt")

    def test_prefix_and_exact_matching(self) -> None:
        owned = ["core/boot/", "README.md"]
        self.assertTrue(is_path_allowed("core/boot/stage2.cpp", owned))
        self.assertTrue(is_path_allowed("core/boot/sub/file.h", owned))
        self.assertFalse(is_path_allowed("core/boot2/stage2.cpp", owned))
        self.assertTrue(is_path_allowed("README.md", owned))
        self.assertFalse(is_path_allowed("README.md.bak", owned))

    def test_excluded_subpath(self) -> None:
        data = load_ownership_map(self.map_path)
        violations = check_files(
            data,
            "W1-L1",
            ["launcher/main.cpp", "launcher/fetch/manifest.cpp"],
        )
        self.assertEqual(violations, ["launcher/fetch/manifest.cpp"])

    def test_branch_resolution(self) -> None:
        data = load_ownership_map(self.map_path)
        self.assertEqual(resolve_lane_from_branch(data, "w1/W1-L1"), "W1-L1")
        self.assertEqual(resolve_lane_from_branch(data, "w1/L2-hooks"), "W1-L2")
        self.assertIsNone(resolve_lane_from_branch(data, "w1/L9-unknown"))

    def test_cli_pass_and_fail(self) -> None:
        rc_pass = main([
            "--map",
            str(self.map_path),
            "--lane",
            "W1-L1",
            "--files",
            "core/boot/main.cpp",
            "README.md",
        ])
        self.assertEqual(rc_pass, 0)

        rc_fail = main([
            "--map",
            str(self.map_path),
            "--lane",
            "W1-L1",
            "--files",
            "core/runtime/host.cpp",
        ])
        self.assertEqual(rc_fail, 1)

        rc_unknown = main([
            "--map",
            str(self.map_path),
            "--lane",
            "W1-L99",
            "--files",
            "README.md",
        ])
        self.assertEqual(rc_unknown, 2)

    def test_auto_map_resolution(self) -> None:
        matched_map, matched_lane = find_map_and_lane(self.root, "w1/L2-patching")
        self.assertEqual(matched_map, self.map_path)
        self.assertEqual(matched_lane, "W1-L2")

        rc_skip = main([
            "--auto-map",
            str(self.root),
            "--branch",
            "w0/unmapped",
            "--files",
            "CMakeLists.txt",
        ])
        self.assertEqual(rc_skip, 0)

    def test_git_staged_integration(self) -> None:
        repo = self.root / "repo"
        repo.mkdir()
        subprocess.run(["git", "init", "-q", str(repo)], check=True)
        (repo / "core" / "boot").mkdir(parents=True)
        (repo / "core" / "boot" / "boot.cpp").write_text("int main() { return 0; }\n", encoding="utf-8")
        subprocess.run(["git", "-C", str(repo), "add", "core/boot/boot.cpp"], check=True)

        rc_pass = main([
            "--map",
            str(self.map_path),
            "--lane",
            "W1-L1",
            "--staged",
            "--repo",
            str(repo),
        ])
        self.assertEqual(rc_pass, 0)

        (repo / "core" / "runtime").mkdir(parents=True)
        (repo / "core" / "runtime" / "rt.cpp").write_text("int f() { return 1; }\n", encoding="utf-8")
        subprocess.run(["git", "-C", str(repo), "add", "core/runtime/rt.cpp"], check=True)

        rc_fail = main([
            "--map",
            str(self.map_path),
            "--lane",
            "W1-L1",
            "--staged",
            "--repo",
            str(repo),
        ])
        self.assertEqual(rc_fail, 1)


if __name__ == "__main__":
    unittest.main()
