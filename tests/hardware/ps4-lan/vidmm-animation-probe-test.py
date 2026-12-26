#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


PROBE = Path(__file__).with_name("vidmm-animation-probe.py")


class CheckWindowTest(unittest.TestCase):
    def check(self, samples, status, summary, start="10", end="19"):
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "frames.log"
            log.write_text("ready localhost:18769\n" + samples, encoding="utf-8")
            result = subprocess.run(
                [sys.executable, str(PROBE), "--check-window", start, end, str(log)],
                capture_output=True, text=True, check=False,
            )
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        self.assertIn(summary, result.stdout + result.stderr)

    def test_inclusive_limit_ignores_samples_outside_window(self):
        self.check("9.000000 frame=99 pixel_ok=0\n"
                   "13.000000 frame=15 pixel_ok=1\n"
                   "16.000000 frame=30 pixel_ok=1\n"
                   "20.000000 frame=1 pixel_ok=0\n", 0, "samples=2 max_gap_s=3.000000")

    def test_counts_first_and_last_gaps(self):
        for first, last in (("13.000001", "16.000001"), ("12.999999", "15.999999")):
            with self.subTest(first=first, last=last):
                self.check(f"{first} frame=15 pixel_ok=1\n{last} frame=30 pixel_ok=1\n",
                           1, "max_gap_s=3.000001")

    def test_requires_valid_pixels_and_progress(self):
        self.check("13.000000 frame=15 pixel_ok=1\n16.000000 frame=30 pixel_ok=0\n",
                   1, "pixel_failures=1")
        self.check("13.000000 frame=15 pixel_ok=1\n16.000000 frame=15 pixel_ok=1\n",
                   1, "frames_in_order=0")
        self.check("", 1, "samples=0", end="11")

    def test_rejects_malformed_log_or_window(self):
        self.check("16.000000 frame=30 pixel_ok=\n", 2, "invalid animation sample at line 2")
        self.check("16.000000 frame=30 pixel_ok=1 callback_us=100 read_us=90 ready_us=120\n",
                   2, "invalid browser timing at line 2")
        self.check("", 2, "expected finite monotonic timestamps", start="NaN")


if __name__ == "__main__":
    unittest.main()
