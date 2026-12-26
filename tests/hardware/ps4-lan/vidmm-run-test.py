#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
from decimal import Decimal
import importlib.util
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest


SPEC = importlib.util.spec_from_file_location("runner", Path(__file__).with_name("vidmm-run.py"))
runner = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(runner)


class RunnerTest(unittest.TestCase):
    def test_only_definitive_failure_ends_an_incomplete_window(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frames"
            path.write_text("ready 127.0.0.1:1\n10.000000 frame=1 pixel_ok=1\n"
                            "11.000000 frame=2 pixel_ok=1\n", encoding="utf-8")
            start = Decimal("9")
            on_limit = runner.animation.window_metrics(path, start, Decimal("14"))
            beyond_limit = runner.animation.window_metrics(path, start, Decimal("14.000001"))
            self.assertEqual(runner.window_state(on_limit, False), "pending")
            self.assertEqual(runner.window_state(beyond_limit, False), "fail")
            self.assertEqual(runner.window_state(on_limit, True), "pass")
            with path.open("a", encoding="utf-8") as log:
                log.write("13.000000 frame=3 pixel_ok=0\n")
            bad_pixels = runner.animation.window_metrics(path, start, Decimal("14"))
            self.assertEqual(runner.window_state(bad_pixels, False), "fail")

    def test_window_logs_browser_timing_for_same_gap_not_for_open_boundary(self):
        instance = runner.Run.__new__(runner.Run)
        instance.status = {}
        with tempfile.TemporaryDirectory() as directory:
            instance.root = Path(directory)
            path = instance.root / "frames"
            path.write_text("11.000000 frame=15 pixel_ok=1 callback_us=1000 read_us=1200 ready_us=1500\n"
                            "15.000000 frame=30 pixel_ok=1 callback_us=901000 read_us=902000 ready_us=3902000\n",
                            encoding="utf-8")
            start = Decimal("10")
            end = Decimal("16")
            metrics = runner.animation.window_metrics(path, start, end)
            self.assertEqual(metrics[4], {"start": "11.000000", "end": "15.000000",
                                          "first_frame": 15, "last_frame": 30,
                                          "browser_callback_gap_us": 900000,
                                          "browser_ready_gap_us": 3900500,
                                          "ending_readback_us": 3000000})
            instance.record_window("mixed", start, end, True, metrics)
            self.assertIn('"max_gap_detail":', (instance.root / "windows.jsonl").read_text())
            self.assertEqual(instance.status["mixed"], "fail")
            boundary = runner.animation.window_metrics(path, Decimal("12"), Decimal("20"))
            self.assertEqual(boundary[:4], (1, Decimal("5"), 0, True))
            self.assertEqual(boundary[4], {"start": "15.000000", "end": "20", "first_frame": 30,
                                           "last_frame": None, "observed_pair": metrics[4]})

    def test_raf_detail_requires_matching_browser_sample_pair(self):
        first = "11.000000 frame=15 pixel_ok=1 callback_us=1000 read_us=1200 ready_us=1500\n"
        last = ("15.000000 frame=30 pixel_ok=1 callback_us=4010000 read_us=4010100 ready_us=4010200 "
                "from_frame=15 raf_gap_us=3800000 raf_end_us=4000000 prior_work_us=5000 timer_ticks=35 hidden=0\n")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frames"
            path.write_text(first + last, encoding="utf-8")
            start, end = Decimal("10"), Decimal("16")
            detail = runner.animation.window_metrics(path, start, end)[4]
            self.assertEqual(detail["worst_raf"], {"from_frame": 15, "raf_gap_us": 3800000,
                                                   "raf_end_us": 4000000, "prior_work_us": 5000,
                                                   "timer_ticks": 35, "hidden": 0})
            path.write_text(first + last.replace("from_frame=15", "from_frame=29"), encoding="utf-8")
            self.assertNotIn("worst_raf", runner.animation.window_metrics(path, start, end)[4])
            path.write_text(first + last.replace("prior_work_us=5000", "prior_work_us=4000000"),
                            encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "invalid browser animation timing at line 2"):
                runner.animation.window_metrics(path, start, end)

    def test_pair_only_complete_exact_session(self):
        old = ("DXGK_PRODUCER_COUNTS contexts=1 overflow=0\n"
               "DXGK_PRODUCER_TIMING pid=111\n"
               "DXGK_PIN_COUNTS session=123 samples=0 lost=0\n")
        current = ("DXGK_PRODUCER_COUNTS contexts=1 overflow=0\n"
                   "DXGK_PRODUCER_TIMING pid=222\n"
                   "DXGK_CPU_UPLOAD pid=222 cutoff=3145728 over_count=1 over_bytes=4194304\n"
                   "unrelated KD message\n"
                   "DXGK_PIN_COUNTS session=12 samples=1 lost=0\n")
        self.assertIsNone(runner.kernel_group(old, "12"))
        self.assertIsNone(runner.kernel_group(old + current, "12"))
        pin = "DXGK_PIN_FAILURE pid=222\n"
        group = runner.kernel_group(old + current + pin + "\x00" * 10, "12")
        self.assertIn("pid=222", group)
        self.assertIn("DXGK_CPU_UPLOAD pid=222", group)
        self.assertNotIn("pid=111", group)
        self.assertNotIn("unrelated", group)
        self.assertIsNone(runner.kernel_group(current + pin + current + pin, "12"))

    def test_expected_unimplemented_domain_does_not_hide_a_kernel_failure(self):
        profile = ("DWM_CAPTURE_BEGIN version=4 session=143 available=5\n"
                   "DWM_CAPTURE_DOMAIN id=0 status=00000000 pid=1\n"
                   "DWM_CAPTURE_DOMAIN id=1 status=80004001 pid=0\n"
                   "DWM_CAPTURE_DOMAIN id=2 status=00000000 pid=0\n"
                   "DWM_CAPTURE_END result=2\n")
        self.assertEqual(runner.capture_session(profile, 2), "143")
        with self.assertRaises(RuntimeError):
            runner.capture_session(profile.replace("id=2 status=00000000",
                                                   "id=2 status=80004001"), 2)

    def test_layout_matches_session_and_rejects_missing_ranges(self):
        begin = "DXGK_PIN_LAYOUT_BEGIN session=12 limit=8192 ranges=2 omitted=0\n"
        first = "DXGK_PIN_LAYOUT_RANGE session=12 index=0 offset=0 bytes=4096 kind=17\n"
        second = "DXGK_PIN_LAYOUT_RANGE session=12 index=1 offset=0 bytes=4096 kind=16\n"
        end = "DXGK_PIN_LAYOUT_END session=12\n"
        layout = begin + first + second + end
        self.assertEqual(runner.kernel_layout(layout.replace("=12", "=123") + layout, "12"), layout)
        self.assertIsNone(runner.kernel_layout(begin + second + end, "12"))
        self.assertIsNone(runner.kernel_layout(begin + first + second, "12"))

    def test_annotated_layout_preserves_secondary_policy_and_rejects_truncation(self):
        begin = "DXGK_PIN_LAYOUT_BEGIN session=12 ranges=1 omitted=0\n"
        entry = "DXGK_PIN_LAYOUT_RANGE session=12 index=0 offset=0 bytes=4096 kind=1 after_transient=5\n"
        end = "DXGK_PIN_LAYOUT_END session=12\n"
        self.assertEqual(runner.kernel_layout(begin + entry + end, "12"), begin + entry + end)
        self.assertIsNone(runner.kernel_layout(begin + entry.replace("=5\n", "=\n") + end, "12"))

    def test_separate_kernel_capture_does_not_overwrite_or_reuse_mixed_trace(self):
        instance = runner.Run.__new__(runner.Run)
        sessions = iter(("143", "247"))
        current = None

        def capture_log(session):
            return ("DXGK_PRODUCER_COUNTS contexts=1 overflow=0\n"
                    f"DXGK_PRODUCER_TIMING pid={session}\n"
                    f"DXGK_PIN_COUNTS session={session} samples=0 lost=0\n")

        def remote(_, command, **kwargs):
            nonlocal current
            if command == "dwmprof start":
                current = next(sessions)
                return f"DWM_CAPTURE_STARTED session={current};\n", 0
            if command == "dwmprof stop " + current:
                return (f"DWM_CAPTURE_BEGIN version=4 session={current} available=5\n"
                        "DWM_CAPTURE_DOMAIN id=0 status=00000000 pid=1\n"
                        "DWM_CAPTURE_DOMAIN id=1 status=80004001 pid=0\n"
                        "DWM_CAPTURE_DOMAIN id=2 status=00000000 pid=1\n"
                        "DWM_CAPTURE_END result=2\n"), 2
            self.assertEqual(command, "boot-log")
            return capture_log("143") + (capture_log("247") if current == "247" else ""), 0

        instance.remote = remote
        with tempfile.TemporaryDirectory() as directory:
            instance.root = Path(directory)
            with instance.capture_kernel():
                self.assertEqual(current, "143")
            with instance.capture_kernel("dcomp-"):
                self.assertEqual(current, "247")
            self.assertEqual((instance.root / "kernel-session.log").read_text(), capture_log("143"))
            self.assertEqual((instance.root / "dcomp-kernel-session.log").read_text(), capture_log("247"))

    def test_full_physical_requires_the_automatic_discard_phase(self):
        instance = runner.Run.__new__(runner.Run)
        instance.args = SimpleNamespace(profile="full", remote_dir="C:\\PS4-Tests", vram_mib=32,
                                        owned_reclaim=False)
        instance.status = {}
        instance.record_timing = lambda *_: None
        phases = ["ram_evict", "vram_evict", "local_reclaim", "ram_fallback",
                  "vsync", "gpustats", "damageprobe", "glprimaryprobe", "blurprobe", "overlapprobe"]

        def remote(_, command, *, on_line, **kwargs):
            self.assertEqual(command,
                             r'set "D3DFEAT_PS4_VRAM_MIB=32" && C:\PS4-Tests\vidmm-qualification.cmd full'
                             + (" owned" if instance.args.owned_reclaim else ""))
            for phase in phases:
                for event in ("start", "end"):
                    on_line(f"VIDMM_TIMER name={phase} event={event}".encode())
            return "VIDMM_QUALIFICATION failed=0\n", 0

        instance.remote = remote
        instance.physical()
        self.assertEqual(instance.status["physical"], "fail")
        phases.append("pressure_discard")
        instance.physical()
        self.assertEqual(instance.status["physical"], "pass")
        instance.args.owned_reclaim = True
        instance.physical()
        self.assertEqual(instance.status["physical"], "fail")
        phases[phases.index("local_reclaim")] = "local_reclaim_owned"
        instance.physical()
        self.assertEqual(instance.status["physical"], "pass")

    def test_full_physical_uses_reported_vram_by_default(self):
        instance = runner.Run.__new__(runner.Run)
        instance.args = SimpleNamespace(profile="full", remote_dir="C:\\PS4-Tests",
                                        vram_mib=None, owned_reclaim=False)
        instance.status = {}
        instance.record_timing = lambda *_: None
        phases = ("ram_evict", "vram_evict", "local_reclaim", "ram_fallback",
                  "pressure_discard", "vsync", "gpustats", "damageprobe",
                  "glprimaryprobe", "blurprobe", "overlapprobe")

        def remote(_, command, *, on_line, **kwargs):
            self.assertEqual(
                command,
                r'set "D3DFEAT_PS4_VRAM_MIB=" && C:\PS4-Tests\vidmm-qualification.cmd full')
            for phase in phases:
                for event in ("start", "end"):
                    on_line(f"VIDMM_TIMER name={phase} event={event}".encode())
            return "VIDMM_QUALIFICATION failed=0\n", 0

        instance.remote = remote
        instance.physical()
        self.assertEqual(instance.status["physical"], "pass")

    def test_cleanup_rescans_new_test_children_without_killing_other_processes(self):
        instance = runner.Run.__new__(runner.Run)
        snapshots = iter((
            {17: runner.CHROME, 19: "dwm.exe"},
            {23: runner.CHROME, 19: "dwm.exe"},
            {19: "dwm.exe"},
            {19: "dwm.exe"},
        ))
        commands = []
        instance.modules = lambda _: (next(snapshots), {})

        def remote(_, command, **kwargs):
            commands.append(command)
            return "", 0

        instance.remote = remote
        instance.stop_apps([runner.CHROME])
        self.assertEqual(commands, ["taskkill /F /PID 17", "taskkill /F /PID 23"])

    def test_cleanup_exit_one_checks_if_targets_are_gone(self):
        instance = runner.Run.__new__(runner.Run)
        started = {runner.CHROME, runner.WEBHELPER}
        targets = {17: runner.CHROME, 23: runner.WEBHELPER}
        for survivor in (False, True):
            with self.subTest(survivor=survivor):
                snapshots = iter((targets, {23: runner.WEBHELPER} if survivor else {},
                                  {}, {}))
                instance.modules = lambda _: (next(snapshots), {})

                def remote(_, command, *, ok):
                    self.assertEqual(command, "taskkill /F /PID 17 /PID 23")
                    self.assertIn(1, ok)
                    return "", 1

                instance.remote = remote
                if survivor:
                    with self.assertRaisesRegex(RuntimeError, "still running: 23"):
                        instance.stop_apps(started)
                else:
                    instance.stop_apps(started)

    def test_pressure_reports_valid_readback_with_partial_residency(self):
        log = ("before=8/8\nheld=81/88 low=1\nduring=8/8 held=66/88\n"
               "page_in index=0 Map=00000000 pixel=ff5a0077 expected=ff5a0077\nafter=8/8\n")
        self.assertTrue(runner.pressure_passed(log, 0, 88))
        self.assertFalse(runner.pressure_passed(log.replace("Map=00000000", "Map=887a000a"), 0, 88))
        self.assertFalse(runner.pressure_passed(log.replace("expected=ff5a0077", "expected=ff5a0078"), 0, 88))
        self.assertFalse(runner.pressure_passed(log.replace("held=66/88", "held=81/88"), 0, 88))

    def test_large_vram_isolated_pressure_changes_texture_count_not_mixed_workload(self):
        instance = runner.Run.__new__(runner.Run)
        instance.args = SimpleNamespace(pressure="pressure.exe", vram_mib=320)
        instance.status = {}
        isolated = ("before=8/8\nheld=107/120 low=1\nduring=8/8 held=99/120\n"
                    "page_in index=40 Map=00000000 pixel=ff5a0077 expected=ff5a0077\nafter=8/8\n")

        def remote(name, command, **kwargs):
            if name == "dcomp-only":
                self.assertEqual(command, "pressure.exe 120 low")
                return isolated, 0
            self.assertEqual(command, "pressure.exe 88 low")
            return isolated, 1

        instance.remote = remote
        instance.pressure("dcomp-only")
        self.assertEqual(instance.status["dcomp-only"], "pass")
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "frames"
            path.write_text("", encoding="utf-8")
            instance.record_window = lambda *_: None
            instance.pressure("dcomp-mixed", path)
        self.assertEqual(instance.status["dcomp-mixed"], "fail")
        self.assertFalse(runner.pressure_passed(isolated, 0, 88))
        self.assertFalse(runner.pressure_passed(isolated.replace("held=99/120", "held=99/88"), 0, 120))
        self.assertFalse(runner.pressure_passed(isolated.replace("index=40", "index=120"), 0, 120))
        self.assertFalse(runner.pressure_passed(isolated.replace("page_in ", "skipped "), 0, 120))


if __name__ == "__main__":
    unittest.main()
