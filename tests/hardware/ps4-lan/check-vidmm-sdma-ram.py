#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import sys


PROBE_BYTES = 3 * 1024 * 1024
LARGE_PROBE_BYTES = 8 * 1024 * 1024
PHASES = ("kmd_read_system_segment", "kmd_write_system_segment")


def wc_startup_copy(size):
    return (rf"ps4gpu: VIDMM_DIRECT_WC bytes={size} fence=[1-9]\d* "
            r"cpu_100ns=\d+ map_100ns=\d+ dma_100ns=[1-9]\d* unmap_100ns=\d+")


def check_recovered_startup(gpu, size):
    events = (
        r"ps4gpu: SDMA1 fence timeout \(want=1, done=0, wbFence=0, rptrWB=0x0, rptr=0x0, wptr=[^)\r\n]+\)",
        r"ps4gpu: WDDM_DMA: VidMm staging quarantined \(upload=1 fence=1 status=0xc00000b5\)",
        r"ps4gpu: SDMA1 recovered VidMm fence=1 completed=0 cancelled=1",
        r"ps4gpu: WDDM_DMA: retrying VidMm SDMA qualification after fence=1 cancelled=1",
        wc_startup_copy(size),
        r"ps4gpu: WDDM_DMA: post-qualification drain result=0x00000000",
        r"ps4gpu: WDDM_DMA: VidMm SDMA1 GART-to-GART full-page upload/download PASSED",
        r"ps4gpu: WDDM_DMA: direct WC uploads enabled for VidMm RAM",
    )
    offsets = []
    for event in events:
        matches = list(re.finditer(r"^" + event + r"[ \t\r]*$", gpu, re.M))
        if len(matches) != 1:
            raise ValueError("expected one matched sequence for SDMA1 startup fence cancellation")
        offsets.append(matches[0].start())
    if offsets != sorted(offsets) or any(gpu.count(marker) != 1 for marker in (
        "SDMA1 fence timeout", "VidMm staging quarantined", "SDMA1 recovered VidMm fence=",
    )):
        raise ValueError("unexpected DMA quarantine or out-of-order SDMA1 startup recovery")
    return gpu[offsets[-1]:]


def check(probe, kernel, gpu, *, exact_first=False, download_only=False, direct_wc=False,
          recovered_startup=False, large=False):
    if large and not direct_wc:
        raise ValueError("the 8 MiB probe requires direct WC mode")
    size = LARGE_PROBE_BYTES if large else PROBE_BYTES
    if recovered_startup and not direct_wc:
        raise ValueError("recovered startup requires direct WC mode")
    pids = re.findall(r"^D3DFEAT_BEGIN factory_hr=0x00000000 pid=([1-9]\d*)\s*$", probe, re.M)
    if len(pids) != 1:
        raise ValueError("expected one successful d3dfeat launch with a PID")
    placements = re.findall(
        r"^D3DFEAT_RAM_EVICT before=(\d+) placed=(\d+) evicted=(\d+) restored=(\d+)\s*$",
        probe, re.M,
    )
    results = re.findall(r"^D3DFEAT_RAM_EVICT step=(\w+) nt=(0x[0-9a-fA-F]+) result=(\w+)\s*$",
                         probe, re.M)
    if len(placements) != 1 or results != [("compare", "0x00000000", "pass")]:
        raise ValueError("RAM eviction did not finish with a successful full-pattern comparison")
    before, placed, evicted, restored = map(int, placements[0])
    if placed - before != size or evicted != before or restored != placed:
        raise ValueError(f"RAM residency did not complete the expected {size} byte round trip")

    overflows = re.findall(r"\bDXGK_PRODUCER_COUNTS contexts=\d+ overflow=(\d+)\s*$", kernel, re.M)
    if overflows != ["0"]:
        raise ValueError("expected exactly one complete producer capture without overflow")
    timings = re.findall(
        r"\bDXGK_PRODUCER_TIMING pid=" + pids[0]
        + r" context=00000000 node=4294967295 phase=(\w+) entered=(\d+) completed=(\d+)"
          r" unfinished=(\d+) failed=(\d+).*? bytes=(\d+) wc_stream_bytes=\d+\s*$",
        kernel, re.M,
    )
    expected = {phase: (1, 1, 0, 0, size) for phase in PHASES}
    if download_only:
        expected["kmd_write_system_segment"] = (1, 1, 0, 1, 0)
        expected["cpu_write_system_segment"] = (1, 1, 0, 0, PROBE_BYTES)
    for phase, counters in expected.items():
        stats = [tuple(map(int, row[1:])) for row in timings if row[0] == phase]
        if stats != [counters]:
            raise ValueError(f"{phase}: unexpected transfer counts for PID {pids[0]}")

    if "VidMm SDMA1 GART-to-GART full-page upload/download PASSED" not in gpu:
        raise ValueError("missing SDMA1 RAM startup qualification")
    if any(marker in gpu for marker in ("VidMm direct upload retained source", "ResetFromTimeout")):
        raise ValueError("unexpected DMA quarantine or adapter reset in the qualification boot")
    live_gpu = gpu
    if recovered_startup:
        live_gpu = check_recovered_startup(gpu, size)
    elif "VidMm staging quarantined" in gpu:
        raise ValueError("unexpected DMA quarantine in the qualification boot")
    elif large:
        if "SDMA1 fence timeout" in gpu:
            raise ValueError("unexpected SDMA1 timeout in the 8 MiB qualification boot")
        startup = list(re.finditer(r"^" + wc_startup_copy(size) + r"[ \t\r]*$", gpu, re.M))
        enable = list(re.finditer(r"^ps4gpu: WDDM_DMA: direct WC uploads enabled for VidMm RAM[ \t\r]*$",
                                  gpu, re.M))
        if len(startup) != 1 or len(enable) != 1 or startup[0].end() > enable[0].start():
            raise ValueError("missing 8 MiB WC startup qualification before enablement")
        live_gpu = gpu[enable[0].start():]
    # The miniport logs the first download for the segment, not for the probe PID.
    first_size = str(size) if exact_first else r"[1-9]\d*"
    if download_only:
        if "VidMm RAM policy download=SDMA1 upload=CPU" not in gpu:
            raise ValueError("missing SDMA1 RAM download-only policy")
        if re.search(r"completed first VidMm SDMA upload \([^\r\n]+ segment=1\)", gpu):
            raise ValueError("unexpected SDMA1 RAM upload in download-only mode")
    if direct_wc:
        if "direct WC uploads enabled for VidMm RAM" not in gpu:
            raise ValueError("missing direct WC startup qualification")
        upload = re.compile(rf"\bVIDMM_DIRECT_WC_UPLOAD pid={pids[0]} bytes={size} "
                            r"fence=[1-9]\d* total_100ns=[1-9]\d*[ \t\r]*$", re.M)
        if len(upload.findall(gpu)) != 1 or not upload.search(live_gpu):
            raise ValueError(f"expected one completed {size} byte direct WC upload for the probe PID")
        if re.search(r"completed first VidMm SDMA upload \([^\r\n]+ segment=1\)", gpu):
            raise ValueError("unexpected staging upload to RAM in direct WC mode")
    for direction in (("download",) if download_only or direct_wc else ("download", "upload")):
        if not re.search(rf"completed first VidMm SDMA {direction} "
                         rf"\({first_size} bytes, engine=1, fence=[1-9]\d*, reset=0 segment=1\)", live_gpu):
            raise ValueError(f"missing completed SDMA1 RAM {direction} before any reset")
    return pids[0]


def first_copy_time(gpu, direction, streamed_bytes):
    rows = re.findall(
        rf"\bVIDMM_RAM_TIMING direction={direction} count=1 bytes=(\d+)"
        r"(?: wc_stream_bytes=(\d+))? lock_100ns=(\d+) copy_100ns=(\d+)"
        r" fence_100ns=(\d+) total_100ns=(\d+)[ \t\r]*$",
        gpu, re.M,
    )
    if len(rows) != 1:
        raise ValueError(f"{direction}: expected exactly one first SDMA1 RAM timing")
    size, streamed, lock, copy, fence, total = rows[0]
    if int(size) != PROBE_BYTES or (int(streamed) if streamed else None) != streamed_bytes:
        raise ValueError(f"{direction}: unexpected transfer size or streamed WC bytes")
    lock, copy, fence, total = map(int, (lock, copy, fence, total))
    if copy <= 0 or lock + copy + fence > total:
        raise ValueError(f"{direction}: inconsistent SDMA1 RAM timing")
    return copy


def check_wc_upload(gpu, baseline):
    # Pre-callback builds did not report wc_stream_bytes.
    before = first_copy_time(baseline, "upload", None)
    first_copy_time(gpu, "download", 0)
    after = first_copy_time(gpu, "upload", PROBE_BYTES)
    if after >= before:
        raise ValueError(f"WC upload staging did not improve: {after} >= {before} (100 ns)")
    return before, after


def main():
    parser = argparse.ArgumentParser(description="Check an isolated PS4 VidMm SDMA1 RAM round trip")
    parser.add_argument("probe", type=Path, help="stdout of one d3dfeat RAM probe")
    parser.add_argument("kernel", type=Path, help="boot-log or UART excerpt for one dwmprof capture")
    parser.add_argument("gpu", type=Path, help="gpu-log from that fresh qualification boot")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--wc-baseline", type=Path,
                      help="also require faster WC upload against the pre-callback 3 MiB gpu-log")
    mode.add_argument("--download-only", action="store_true",
                      help="require SDMA1 download and CPU upload (mode 5)")
    mode.add_argument("--direct-wc", action="store_true",
                      help="require a direct WC upload on SDMA1 matching the probe PID (mode 8)")
    mode.add_argument("--direct-wc-8m", action="store_true",
                      help="require an 8 MiB startup qualification and matching runtime upload (mode 9)")
    parser.add_argument("--recovered-startup", action="store_true",
                        help="with a direct WC mode, require a single verified startup fence cancellation")
    args = parser.parse_args()
    try:
        probe, kernel, gpu = (path.read_text(encoding="utf-8", errors="replace")
                              for path in (args.probe, args.kernel, args.gpu))
        pid = check(probe, kernel, gpu, exact_first=args.wc_baseline is not None,
                    download_only=args.download_only, direct_wc=args.direct_wc or args.direct_wc_8m,
                    recovered_startup=args.recovered_startup, large=args.direct_wc_8m)
        timing = ""
        if args.wc_baseline is not None:
            before, after = check_wc_upload(
                gpu, args.wc_baseline.read_text(encoding="utf-8", errors="replace"))
            timing = f" upload_copy_100ns={after} baseline_upload_copy_100ns={before}"
    except (OSError, ValueError) as error:
        print(f"VIDMM_SDMA_RAM result=fail: {error}", file=sys.stderr)
        return 1
    size = LARGE_PROBE_BYTES if args.direct_wc_8m else PROBE_BYTES
    print(f"VIDMM_SDMA_RAM result=pass pid={pid} bytes_each_direction={size}{timing}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
