#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test the Windows build environment. Runs on every host with made-up folders."""

from __future__ import annotations

import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import hostenv  # noqa: E402


def make_rosbe(root: Path) -> Path:
    for tool in hostenv.ROSBE_TOOLS:
        path = root / tool.replace("*", "1.2")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
    return root


class HostEnvTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.enterContext(mock.patch.object(hostenv, "WINDOWS", True))
        self.enterContext(mock.patch.object(hostenv, "git_root", return_value=self.root / "Git"))
        self.enterContext(mock.patch.object(hostenv, "long_paths_enabled", return_value=True))
        self.enterContext(mock.patch.object(hostenv, "PYTHON_MODULES", {}))

    def environment(self, **values):
        return mock.patch.dict(os.environ, {"SystemRoot": str(self.root / "Windows"), **values},
                               clear=True)

    def test_linux_is_left_alone(self):
        with mock.patch.object(hostenv, "WINDOWS", False), self.environment(CC="gcc"):
            before = dict(os.environ)
            self.assertEqual(hostenv.activate(self.root), [])
            self.assertEqual(dict(os.environ), before)
            self.assertEqual(hostenv.default_work_dir(Path("/r"), "0123456789"),
                             Path("/r/out/libernt-0123456789"))

    def test_finds_the_newest_complete_rosbe(self):
        packages = self.root / "RosBE/pkgs"
        make_rosbe(packages / "20260101")
        newest = make_rosbe(packages / "20261015")
        (packages / "20270101/llvm/bin").mkdir(parents=True)
        with self.environment(LOCALAPPDATA=str(self.root)):
            self.assertEqual(hostenv.find_rosbe(), newest)
        with self.environment(ROSBE_ROOT=str(packages / "20260101")):
            self.assertEqual(hostenv.find_rosbe(), packages / "20260101")
        with self.environment(ROSBE_ROOT=str(packages / "20270101")), \
                self.assertRaisesRegex(RuntimeError, "lacks .*clang.exe"):
            hostenv.find_rosbe()
        with self.environment(), self.assertRaisesRegex(RuntimeError, "RosBE not found"):
            hostenv.find_rosbe()

    def test_environment_replaces_path_and_is_stable(self):
        rosbe = make_rosbe(self.root / "20261015")
        with self.environment(ROSBE_ROOT=str(rosbe), PATH="elsewhere", CFLAGS="-m32", KEEP="1",
                              GIT_CONFIG_COUNT="1", GIT_CONFIG_KEY_0="user.name",
                              GIT_CONFIG_VALUE_0="me"):
            hostenv.activate(self.root)
            first = dict(os.environ)
            self.assertNotIn("elsewhere", first["PATH"])
            self.assertNotIn("CFLAGS", first)
            self.assertEqual(first["KEEP"], "1")
            self.assertEqual(first["GIT_CONFIG_COUNT"], "4")
            self.assertEqual(first["GIT_CONFIG_KEY_1"], "core.autocrlf")
            paths = first["PATH"].split(os.pathsep)
            self.assertIn(str(rosbe / "ninja-1.2"), paths)
            self.assertLess(paths.index(str(self.root / "Windows/System32")),
                            paths.index(str(self.root / "Git/usr/bin")))
            # The tools that ps4nt.py starts activate it again.
            hostenv.activate(self.root)
            self.assertEqual(dict(os.environ), first)

    def test_reports_problems(self):
        rosbe = make_rosbe(self.root / "with space")
        with self.environment(ROSBE_ROOT=str(rosbe)):
            errors, _ = hostenv.check(self.root / "a b")
            self.assertEqual(len(errors), 2, errors)
            with self.assertRaisesRegex(RuntimeError, "space in its path"):
                hostenv.activate(self.root)
        for name, expected in (("20260101", True), (hostenv.ROSBE_VERSION, False),
                               ("RosBE", False)):
            with self.environment(ROSBE_ROOT=str(make_rosbe(self.root / name))):
                errors, warnings = hostenv.check(self.root)
                self.assertEqual(errors, [])
                self.assertEqual(any("not RosBE" in text for text in warnings), expected)

    def test_configure(self):
        with mock.patch.object(hostenv, "WINDOWS", False):
            run = mock.Mock()
            hostenv.configure(self.root, "i386", ["--no-feeds-update", "-DA=1"], run)
            run.assert_called_once_with(
                ["./configure.sh", "-a", "i386", "--release", "--no-feeds-update", "-DA=1"],
                cwd=self.root)

        build = self.root / "output-Clang-amd64-release"
        (build / "amd64-cxx-runtime").mkdir(parents=True)
        (build / "amd64-cxx-runtime/reactos-runtime.json").touch()
        (build / "build.ninja").touch()
        cache = build / "CMakeCache.txt"

        def succeed(args, cwd):
            if args[0] == "cmd":
                cache.write_text("ARCH:STRING=amd64\n")
                (build / "build.ninja").touch()

        with self.environment(ROSBE_ROOT=str(make_rosbe(self.root / "rosbe"))):
            run = mock.Mock(side_effect=succeed)
            hostenv.configure(self.root, "amd64", ["-DA=1"], run)
            feeds, configure = (call.args[0] for call in run.call_args_list)
            self.assertIn("scripts/feeds", feeds)
            self.assertIn("/arch=amd64", configure)
            self.assertIn("-DA=1", configure)
            run.reset_mock()
            hostenv.configure(self.root, "amd64", ["--no-feeds-update"], run)
            self.assertNotIn("--no-feeds-update", run.call_args.args[0])
            self.assertEqual(run.call_count, 1)
            with self.assertRaisesRegex(RuntimeError, "cannot take"):
                hostenv.configure(self.root, "amd64", ["--no-feeds-update", "--other"], run)
            # Exit code 0 without a result, although an earlier build.ninja existed.
            with self.assertRaisesRegex(RuntimeError, "did not write"):
                hostenv.configure(self.root, "amd64", ["--no-feeds-update"], mock.Mock())
            self.assertFalse(cache.exists())


if __name__ == "__main__":
    unittest.main()
