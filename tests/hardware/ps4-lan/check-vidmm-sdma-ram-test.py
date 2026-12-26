#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
from pathlib import Path
import runpy
import unittest


verifier = runpy.run_path(Path(__file__).with_name("check-vidmm-sdma-ram.py"))
check = verifier["check"]
check_wc_upload = verifier["check_wc_upload"]

PROBE = """D3DFEAT_BEGIN factory_hr=0x00000000 pid=1492
D3DFEAT_RAM_EVICT before=0 placed=3145728 evicted=0 restored=3145728
D3DFEAT_RAM_EVICT step=compare nt=0x00000000 result=pass
"""
KERNEL = """DXGK_PRODUCER_COUNTS contexts=1 overflow=0
DXGK_PRODUCER_TIMING pid=1492 context=00000000 node=4294967295 phase=kmd_read_system_segment entered=1 completed=1 unfinished=0 failed=0 total_us=200 avg_us=200 max_us=200 bytes=3145728 wc_stream_bytes=0
DXGK_PRODUCER_TIMING pid=1492 context=00000000 node=4294967295 phase=kmd_write_system_segment entered=1 completed=1 unfinished=0 failed=0 total_us=300 avg_us=300 max_us=300 bytes=3145728 wc_stream_bytes=0
"""
GPU = """ps4gpu: WDDM_DMA: VidMm SDMA1 GART-to-GART full-page upload/download PASSED
ps4gpu: WDDM_DMA: completed first VidMm SDMA download (4096 bytes, engine=1, fence=119, reset=0 segment=1)
ps4gpu: WDDM_DMA: completed first VidMm SDMA upload (3145728 bytes, engine=1, fence=120, reset=0 segment=1)
"""
WC_BASELINE = ("ps4gpu: VIDMM_RAM_TIMING direction=upload count=1 bytes=3145728 "
               "lock_100ns=4 copy_100ns=690411 fence_100ns=3307 total_100ns=785547\n")
WC_TIMINGS = """ps4gpu: VIDMM_RAM_TIMING direction=download count=1 bytes=3145728 wc_stream_bytes=0 lock_100ns=8 copy_100ns=8102 fence_100ns=3609 total_100ns=105943
ps4gpu: VIDMM_RAM_TIMING direction=upload count=1 bytes=3145728 wc_stream_bytes=3145728 lock_100ns=4 copy_100ns=27500 fence_100ns=3307 total_100ns=100000
"""


class QualificationTest(unittest.TestCase):
    def test_round_trip_accepts_unrelated_first_transfer_size(self):
        self.assertEqual(check(PROBE, KERNEL, GPU), "1492")

    def test_download_only_requires_cpu_upload_and_no_sdma_upload(self):
        cpu = KERNEL.splitlines()[-1]
        kernel = KERNEL.replace(cpu, cpu.replace("failed=0", "failed=1")
                                .replace("bytes=3145728", "bytes=0"))
        hybrid = kernel + cpu.replace("kmd_write_system_segment", "cpu_write_system_segment") + "\n"
        gpu = GPU[:GPU.index("ps4gpu: WDDM_DMA: completed first VidMm SDMA upload")]
        gpu += "ps4gpu: WDDM_DMA: VidMm RAM policy download=SDMA1 upload=CPU\n"
        self.assertEqual(check(PROBE, hybrid, gpu, download_only=True), "1492")
        with self.assertRaisesRegex(ValueError, "cpu_write_system_segment"):
            check(PROBE, kernel, gpu, download_only=True)
        with self.assertRaisesRegex(ValueError, "unexpected SDMA1 RAM upload"):
            check(PROBE, hybrid, gpu + GPU, download_only=True)
        with self.assertRaisesRegex(ValueError, "kmd_write_system_segment"):
            check(PROBE, KERNEL, gpu, download_only=True)

    def test_wc_gate_requires_matching_first_transfers_and_faster_upload(self):
        with self.assertRaisesRegex(ValueError, "completed SDMA1 RAM download"):
            check(PROBE, KERNEL, GPU, exact_first=True)
        self.assertEqual(check(PROBE, KERNEL, GPU.replace("(4096 bytes", "(3145728 bytes"),
                               exact_first=True), "1492")
        self.assertEqual(check_wc_upload(WC_TIMINGS, WC_BASELINE), (690411, 27500))
        with self.assertRaisesRegex(ValueError, "did not improve"):
            check_wc_upload(WC_TIMINGS.replace("27500", "690411").replace("100000", "785547"),
                            WC_BASELINE)

    def test_direct_wc_requires_the_actual_probe_upload(self):
        gpu = GPU[:GPU.index("ps4gpu: WDDM_DMA: completed first VidMm SDMA upload")]
        gpu += "ps4gpu: WDDM_DMA: direct WC uploads enabled for VidMm RAM\n"
        upload = "ps4gpu: VIDMM_DIRECT_WC_UPLOAD pid=1492 bytes=3145728 fence=120 total_100ns=14000\n"
        self.assertEqual(check(PROBE, KERNEL, gpu + upload, direct_wc=True), "1492")
        for record in ("", upload.replace("1492", "1493"), upload.replace("3145728", "4096"),
                       upload + upload):
            with self.subTest(record=record), self.assertRaisesRegex(ValueError, "probe PID"):
                check(PROBE, KERNEL, gpu + record, direct_wc=True)
        with self.assertRaisesRegex(ValueError, "unexpected staging upload"):
            check(PROBE, KERNEL, GPU + gpu + upload, direct_wc=True)
        with self.assertRaisesRegex(ValueError, "DMA quarantine"):
            check(PROBE, KERNEL, gpu + upload + "VidMm direct upload retained source", direct_wc=True)

    def test_direct_wc_after_one_verified_startup_cancellation(self):
        timeout = "ps4gpu: SDMA1 fence timeout (want=1, done=0, wbFence=0, rptrWB=0x0, rptr=0x0, wptr=0x30)\n"
        quarantine = "ps4gpu: WDDM_DMA: VidMm staging quarantined (upload=1 fence=1 status=0xc00000b5)\n"
        cancel = "ps4gpu: SDMA1 recovered VidMm fence=1 completed=0 cancelled=1\n"
        retry = "ps4gpu: WDDM_DMA: retrying VidMm SDMA qualification after fence=1 cancelled=1\n"
        bulk = "ps4gpu: VIDMM_DIRECT_WC bytes=3145728 fence=8 cpu_100ns=685127 map_100ns=1747 dma_100ns=11195 unmap_100ns=89\n"
        drain = "ps4gpu: WDDM_DMA: post-qualification drain result=0x00000000\n"
        qualify, download, _ = (line + "\n" for line in GPU.splitlines())
        enable = "ps4gpu: WDDM_DMA: direct WC uploads enabled for VidMm RAM\n"
        upload = "ps4gpu: VIDMM_DIRECT_WC_UPLOAD pid=1492 bytes=3145728 fence=120 total_100ns=14000\n"
        recovered = timeout + quarantine + cancel + retry + bulk + drain + qualify + enable
        self.assertEqual(check(PROBE, KERNEL, recovered + download + upload,
                               direct_wc=True, recovered_startup=True), "1492")
        with self.assertRaisesRegex(ValueError, "DMA quarantine"):
            check(PROBE, KERNEL, recovered + download + upload, direct_wc=True)
        for log in (
            recovered.replace(timeout, timeout.replace("rptr=0x0", "rptr=0x4")) + download + upload,
            recovered.replace(cancel, "") + download + upload,
            recovered.replace(cancel, cancel.replace("fence=1", "fence=2")) + download + upload,
            cancel + recovered.replace(cancel, "") + download + upload,
            recovered + download + upload + quarantine,
            recovered + download + upload + timeout.replace("want=1", "want=2"),
            recovered + download + upload + "VidMm direct upload retained source\n",
            recovered.replace(drain, "") + download + upload,
            recovered + download + upload + "ResetFromTimeout\n",
            upload + recovered + download,
            upload + recovered + download + upload,
        ):
            with self.subTest(log=log), self.assertRaises(ValueError):
                check(PROBE, KERNEL, log, direct_wc=True, recovered_startup=True)

    def test_wc_gate_rejects_mixed_samples_and_inexact_streamed_bytes(self):
        for log in (
            WC_TIMINGS + WC_TIMINGS,
            WC_TIMINGS.replace("wc_stream_bytes=3145728", "wc_stream_bytes=3141632"),
            WC_TIMINGS.replace("wc_stream_bytes=0", "wc_stream_bytes=3145728"),
            WC_TIMINGS.replace("direction=download count=1", "direction=download count=128"),
            WC_TIMINGS.replace("total_100ns=100000", "total_100ns=27000"),
        ):
            with self.subTest(log=log):
                with self.assertRaises(ValueError):
                    check_wc_upload(log, WC_BASELINE)
        with self.assertRaisesRegex(ValueError, "transfer size"):
            check_wc_upload(WC_TIMINGS, WC_BASELINE.replace("3145728", "4096"))

    def test_8m_requires_large_startup_and_matching_live_download_and_upload(self):
        probe = PROBE.replace("3145728", "8388608")
        kernel = KERNEL.replace("3145728", "8388608")
        qualify, download, _ = (line + "\n" for line in GPU.splitlines())
        startup = ("ps4gpu: VIDMM_DIRECT_WC bytes=8388608 fence=7 cpu_100ns=1400000 "
                   "map_100ns=3000 dma_100ns=10000 unmap_100ns=90\n")
        enable = "ps4gpu: WDDM_DMA: direct WC uploads enabled for VidMm RAM\n"
        upload = "ps4gpu: VIDMM_DIRECT_WC_UPLOAD pid=1492 bytes=8388608 fence=120 total_100ns=14000\n"
        good = startup + qualify + enable + download + upload
        self.assertEqual(check(probe, kernel, good, direct_wc=True, large=True), "1492")
        for bad in (good.replace(startup, startup.replace("8388608", "3145728")),
                    good.replace(download, ""),
                    good.replace(download, download.replace("4096 bytes", "0 bytes")),
                    good.replace(upload, upload.replace("1492", "1493")),
                    qualify + enable + startup + download + upload):
            with self.subTest(log=bad), self.assertRaises(ValueError):
                check(probe, kernel, bad, direct_wc=True, large=True)
        with self.assertRaisesRegex(ValueError, "kmd_read_system_segment"):
            check(probe, kernel.replace("bytes=8388608", "bytes=3145728", 1), good,
                  direct_wc=True, large=True)

    def test_rejects_successful_cpu_fallback_or_other_pid(self):
        for log in (
            KERNEL.replace("kmd_read_system_segment", "cpu_read_system_segment"),
            KERNEL.replace("pid=1492", "pid=1493", 1),
            KERNEL.replace("failed=0", "failed=1", 1).replace("bytes=3145728", "bytes=0", 1),
        ):
            with self.subTest(log=log):
                with self.assertRaisesRegex(ValueError, "kmd_read_system_segment"):
                    check(PROBE, log, GPU)

    def test_rejects_mixed_capture_or_incomplete_restore(self):
        with self.assertRaisesRegex(ValueError, "exactly one"):
            check(PROBE, KERNEL + KERNEL, GPU)
        with self.assertRaisesRegex(ValueError, "kmd_write_system_segment"):
            check(PROBE, KERNEL.replace("write_system_segment entered=1 completed=1 unfinished=0",
                                        "write_system_segment entered=1 completed=0 unfinished=1"), GPU)

    def test_rejects_bad_data_and_wrong_engine_or_segment(self):
        with self.assertRaisesRegex(ValueError, "full-pattern"):
            check(PROBE.replace("result=pass", "result=fail"), KERNEL, GPU)
        with self.assertRaisesRegex(ValueError, "RAM residency"):
            check(PROBE.replace("restored=3145728", "restored=0"), KERNEL, GPU)
        for log in (GPU.replace("segment=1", "segment=2"), GPU.replace("engine=1", "engine=0")):
            with self.subTest(log=log):
                with self.assertRaisesRegex(ValueError, "completed SDMA1 RAM download"):
                    check(PROBE, KERNEL, log)
        with self.assertRaisesRegex(ValueError, "adapter reset"):
            check(PROBE, KERNEL, GPU + "ps4gpu: WDDM_DMA: ResetFromTimeout #1\n")


if __name__ == "__main__":
    unittest.main()
