"""Unit tests for scripts/release.py: python3 scripts/test_release.py"""

from __future__ import annotations

import hashlib
import json
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))

import release  # noqa: E402


class TestRelease(unittest.TestCase):
    def test_release_meta_needs_both_games_to_agree(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b = Path(tmp) / "a.json", Path(tmp) / "b.json"
            rel = {"name": "Layered-PC"}
            a.write_text(json.dumps({"version": "0.1", "release": rel}))
            b.write_text(json.dumps({"version": "0.1", "release": rel}))
            self.assertEqual(release.load_release_meta((a, b))["version"], "0.1")
            b.write_text(json.dumps({"version": "0.2", "release": rel}))
            with self.assertRaises(SystemExit) as caught:
                release.load_release_meta((a, b))
            self.assertIn("version", str(caught.exception))

    def test_repository_game_jsons_agree(self):
        meta = release.load_release_meta()
        self.assertEqual(meta["release"]["name"], "Layered-PC")

    def test_parse_targets(self):
        parser = release.build_parser()
        self.assertEqual(release.parse_targets(parser.parse_args([])), {"linux", "windows"})
        self.assertEqual(release.parse_targets(parser.parse_args(["--linux-only"])), {"linux"})
        self.assertEqual(release.parse_targets(parser.parse_args(["--windows-only"])), {"windows"})
        with self.assertRaises(SystemExit):
            release.parse_targets(parser.parse_args(["--linux-only", "--windows-only"]))

    def test_write_checksums_includes_only_release_archives(self):
        with tempfile.TemporaryDirectory() as tmp:
            rel = Path(tmp)
            (rel / "Layered-PC-0.1-windows-x64.zip").write_bytes(b"zip-bytes")
            (rel / "Layered-PC-0.1-linux-x64.tar.gz").write_bytes(b"tar-bytes")
            (rel / "Layered-PC-0.1-linux-x64.AppImage").write_bytes(b"app-bytes")
            (rel / "notes.md").write_text("ignore me\n")
            lines = release.write_checksums(rel).read_text().splitlines()
            self.assertEqual(len(lines), 3)
            self.assertTrue(lines[0].endswith("  Layered-PC-0.1-linux-x64.AppImage"))
            self.assertTrue(lines[2].startswith(hashlib.sha256(b"zip-bytes").hexdigest() + "  "))

    @unittest.skipIf(sys.platform == "win32", "POSIX executable stub")
    def test_verify_appimage_checks_layout(self):
        with tempfile.TemporaryDirectory() as tmp:
            good = Path(tmp) / "good.AppImage"
            execs = " ".join(release.APPIMAGE_REQUIRED_EXECS)
            files = " ".join(release.APPIMAGE_REQUIRED_FILES)
            good.write_text(
                "#!/bin/sh\nset -e\n"
                '[ "$1" = "--appimage-extract" ]\n'
                f"for f in {execs} {files}; do mkdir -p \"squashfs-root/$(dirname $f)\"; "
                'printf "x\\n" > "squashfs-root/$f"; chmod +x "squashfs-root/$f"; done\n')
            good.chmod(good.stat().st_mode | stat.S_IXUSR)
            release.verify_appimage(good)

            bad = Path(tmp) / "bad.AppImage"
            bad.write_text("#!/bin/sh\nmkdir -p squashfs-root\n")
            bad.chmod(bad.stat().st_mode | stat.S_IXUSR)
            with self.assertRaises(SystemExit) as caught:
                release.verify_appimage(bad)
            self.assertIn("AppImage missing executable", str(caught.exception))

    def test_dry_run_builds_avx2_and_sse4_for_both_platforms(self):
        recorded: list[str] = []
        with mock.patch.object(release, "run_cmd", side_effect=lambda cmd, **kw: recorded.append(" ".join(cmd))):
            self.assertEqual(release.main(["--dry-run", "--jobs", "4"]), 0)
        docker = [c for c in recorded if c.startswith("docker run")]
        self.assertEqual(len(docker), 1)
        self.assertIn("-DPS2HOST_AVX2=ON", docker[0])
        self.assertIn("-DPS2HOST_AVX2=OFF", docker[0])
        self.assertIn("libphonon.so", docker[0])
        windows = [c for c in recorded if "toolchain-win64.cmake" in c]
        self.assertEqual(len(windows), 2)
        self.assertTrue(any("-DPS2HOST_AVX2=OFF" in c for c in windows))


if __name__ == "__main__":
    unittest.main()
