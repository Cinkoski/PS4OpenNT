#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from decimal import Decimal, InvalidOperation
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import time
from urllib.parse import parse_qs, urlsplit


TIMING_FIELDS = ("callback_us", "read_us", "ready_us")
RAF_FIELDS = ("from_frame", "raf_gap_us", "raf_end_us", "prior_work_us", "timer_ticks", "hidden")
TIMING_PATTERN = r"[0-9]{1,16}"


def fields_pattern(fields):
    return "".join(rf" {field}=(?P<{field}>{TIMING_PATTERN})" for field in fields)


SAMPLE = re.compile(r"([0-9]+\.[0-9]+) frame=([0-9]{1,10}) pixel_ok=([01])"
                    + "(?:" + fields_pattern(TIMING_FIELDS) + "(?:" + fields_pattern(RAF_FIELDS) + ")?)?")
MAX_GAP = Decimal("3")


def valid_raf(raf, frame, callback):
    return (raf["from_frame"] < frame
            and raf["prior_work_us"] <= raf["raf_gap_us"] <= raf["raf_end_us"] <= callback
            and raf["hidden"] in (0, 1))


def gap_detail(left, right):
    gap = {"start": str(left[0]), "end": str(right[0]), "first_frame": left[1], "last_frame": right[1]}
    previous, current = left[3], right[3]
    if previous is not None and current is not None and left[1] < right[1] and previous[2] <= current[0]:
        gap.update(browser_callback_gap_us=current[0] - previous[0],
                   browser_ready_gap_us=current[2] - previous[2])
        raf = right[4]
        if (raf is not None and raf["from_frame"] == left[1]
                and raf["raf_end_us"] - raf["raf_gap_us"] >= previous[0] - 1):
            gap["worst_raf"] = raf
    if current is not None:
        gap["ending_readback_us"] = current[2] - current[1]
    return gap


def window_metrics(path, start, end, *, live=False):
    if not start.is_finite() or not end.is_finite() or start < 0 or start >= end:
        raise ValueError("expected finite monotonic timestamps with 0 <= START < END")

    observed = []
    lines = path.read_text(encoding="utf-8").splitlines(keepends=True)
    for line_number, line in enumerate(lines, 1):
        if live and line_number == len(lines) and not line.endswith("\n"):
            break
        line = line.strip()
        if line_number == 1 and line.startswith("ready "):
            continue
        match = SAMPLE.fullmatch(line)
        if match is None:
            raise ValueError(f"invalid animation sample at line {line_number}")
        timestamp = Decimal(match[1])
        frame = int(match[2])
        timing = tuple(int(match[name]) for name in TIMING_FIELDS) if match["callback_us"] is not None else None
        if timing is not None and not timing[0] <= timing[1] <= timing[2]:
            raise ValueError(f"invalid browser timing at line {line_number}")
        raf = {name: int(match[name]) for name in RAF_FIELDS} if match["from_frame"] is not None else None
        if raf is not None and not valid_raf(raf, frame, timing[0]):
            raise ValueError(f"invalid browser animation timing at line {line_number}")
        observed.append((timestamp, frame, match[3] == "1", timing, raf))

    observed.sort(key=lambda item: item[:2])
    samples = [sample for sample in observed if start <= sample[0] <= end]
    points = [(start, None, None, None, None), *samples, (end, None, None, None, None)]
    left, right = max(zip(points, points[1:]), key=lambda pair: pair[1][0] - pair[0][0])
    max_gap = right[0] - left[0]
    gap = gap_detail(left, right)
    if left[1] is None or right[1] is None:
        # Separately attribute the longest gap with both samples observed, even across a window edge.
        pairs = ((a, b) for a, b in zip(observed, observed[1:])
                 if a[0] < b[0] and a[0] < end and start < b[0])
        pair = max(pairs, key=lambda p: min(p[1][0], end) - max(p[0][0], start), default=None)
        if pair is not None:
            gap["observed_pair"] = gap_detail(*pair)
    pixel_failures = sum(not sample[2] for sample in samples)
    advances = all(a[0] < b[0] and a[1] < b[1] for a, b in zip(samples, samples[1:]))
    return len(samples), max_gap, pixel_failures, advances, gap


def check_window(path, start, end):
    count, max_gap, pixel_failures, advances, _ = window_metrics(path, start, end)
    passed = count >= 2 and max_gap <= MAX_GAP and pixel_failures == 0 and advances
    print(f"VIDMM_ANIMATION {'PASS' if passed else 'FAIL'} samples={count} "
          f"max_gap_s={max_gap:f} pixel_failures={pixel_failures} "
          f"frames_in_order={int(advances)}")
    return 0 if passed else 1


def main():
    parser = argparse.ArgumentParser(description="Serve or check the PS4 VidMm animation probe")
    parser.add_argument("--bind")
    parser.add_argument("--client")
    parser.add_argument("--port", type=int)
    parser.add_argument("--check-window", nargs=2, metavar=("START", "END"),
                        help="check a sample log between host monotonic timestamps")
    parser.add_argument("input", type=Path, help="animation HTML page, or captured log for --check-window")
    args = parser.parse_args()
    if args.check_window:
        if args.bind is not None or args.client is not None or args.port is not None:
            parser.error("--check-window cannot be combined with server options")
        try:
            start, end = map(Decimal, args.check_window)
            return check_window(args.input, start, end)
        except (InvalidOperation, ValueError, OSError) as error:
            parser.error(str(error) or "invalid monotonic timestamp")
    if args.bind is None or args.client is None:
        parser.error("--bind and --client are required when serving a page")
    port = args.port if args.port is not None else 18769
    page = args.input.read_bytes()

    class ProbeHandler(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            url = urlsplit(self.path)
            if self.client_address[0] != args.client or url.path != "/vidmm-animation.html":
                self.send_error(404)
                return
            query = parse_qs(url.query)
            if "frame" in query:
                frame = query["frame"][0]
                color = query.get("rgb", [""])[0]
                timing = [query.get(field, [""])[0] for field in TIMING_FIELDS]
                raf_values = [query.get(field, [""])[0] for field in RAF_FIELDS]
                if not re.fullmatch(r"[0-9]{1,10}", frame) or not all(
                    re.fullmatch(TIMING_PATTERN, value) for value in timing + raf_values
                ):
                    self.send_error(400)
                    return
                callback, read, ready = map(int, timing)
                raf = dict(zip(RAF_FIELDS, map(int, raf_values)))
                if not callback <= read <= ready or not valid_raf(raf, int(frame), callback):
                    self.send_error(400)
                    return
                expected = "118-186-49-255" if int(frame) % 2 else "51-90-172-255"
                print(f"{time.monotonic():.6f} frame={frame} pixel_ok={int(color == expected)} "
                      f"callback_us={callback} read_us={read} ready_us={ready}" +
                      "".join(f" {key}={value}" for key, value in raf.items()), flush=True)
                self.send_response(204)
                self.end_headers()
                return
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(page)))
            self.end_headers()
            self.wfile.write(page)

    with ThreadingHTTPServer((args.bind, port), ProbeHandler) as server:
        print(f"ready {args.bind}:{server.server_port}", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    raise SystemExit(main())
