#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate H.264/NV12 reference data and check PS4 captures on the host."""

import argparse
import json
import math
from pathlib import Path
import subprocess
import sys


WIDTH, HEIGHT, FRAMES = 320, 180, 12
BITSTREAM_ALIGNMENT = 128
Y_BYTES = WIDTH * HEIGHT
FRAME_BYTES = Y_BYTES * 3 // 2
RAW_BYTES = FRAME_BYTES * FRAMES
VECTORS = ("intra", "reordered")
PLANES = ("Y", "Cb", "Cr")


def run(tool, *args):
    return subprocess.check_output([tool, "-v", "error", *args])


def synthetic_nv12():
    data = bytearray()
    for frame in range(FRAMES):
        data.extend(
            32 + 11 * frame + 64 * (32 <= (x - 18 * frame) % WIDTH < 104 and 40 <= y < 120)
            for y in range(HEIGHT) for x in range(WIDTH)
        )
        for y in range(HEIGHT // 2):
            for x in range(WIDTH // 2):
                data.extend((48 + 48 * (((x + 7 * frame) // 24) % 2),
                             192 - 48 * (((y + 3 * frame) // 18) % 2)))
    return data


def encode_h264(raw, vector):
    reordered = vector == "reordered"
    return run(
        "ffmpeg", "-nostdin", "-xerror", "-f", "rawvideo", "-pixel_format", "nv12",
        "-video_size", f"{WIDTH}x{HEIGHT}", "-framerate", "30", "-i", str(raw),
        "-c:v", "libx264", "-threads", "1", "-profile:v", "main" if reordered else "baseline",
        "-g", str(FRAMES if reordered else 1), "-bf", "2" if reordered else "0",
        "-crf", "16", "-x264-params", "b-adapt=0:scenecut=0", "-f", "h264", "pipe:1",
    )


def decode_h264(stream, vector=None):
    frames = json.loads(run(
        "ffprobe", "-f", "h264", "-select_streams", "v:0", "-show_frames", "-show_entries",
        "frame=width,height,pix_fmt,pict_type,pkt_pos,pkt_size", "-of", "json", str(stream),
    ))["frames"]
    if len(frames) != FRAMES:
        raise ValueError(f"{stream}: expected {FRAMES} H.264 frames, got {len(frames)}")
    for index, frame in enumerate(frames):
        if (frame["width"], frame["height"], frame["pix_fmt"]) != (WIDTH, HEIGHT, "yuv420p"):
            raise ValueError(f"{stream}: frame {index}: expected {WIDTH}x{HEIGHT} yuv420p, "
                             f"got {frame['width']}x{frame['height']} {frame['pix_fmt']}")
    types = {frame["pict_type"] for frame in frames}
    if (vector == "intra" and types != {"I"}) or (vector == "reordered" and types != {"I", "P", "B"}):
        raise ValueError(f"{stream}: unexpected picture types for {vector}: {sorted(types)}")

    data = run(
        "ffmpeg", "-nostdin", "-xerror", "-err_detect", "explode", "-f", "h264",
        "-c:v", "h264", "-threads", "1", "-i", str(stream), "-vsync", "0",
        "-pix_fmt", "nv12", "-f", "rawvideo", "pipe:1",
    )
    if len(data) != RAW_BYTES:
        raise ValueError(f"{stream}: decoded {len(data)} NV12 bytes, expected {RAW_BYTES}")
    return data, frames


def annex_b_manifest(bitstream, frames):
    pictures = []
    for display_index, frame in enumerate(frames):
        try:
            offset, size = int(frame["pkt_pos"]), int(frame["pkt_size"])
        except (KeyError, TypeError, ValueError) as error:
            raise ValueError(f"frame {display_index}: missing or invalid Annex B packet range") from error
        pictures.append({
            "offset": offset,
            "bytes": size,
            "padded_bytes": (size + BITSTREAM_ALIGNMENT - 1) // BITSTREAM_ALIGNMENT * BITSTREAM_ALIGNMENT,
            "display_index": display_index,
            "picture_type": frame["pict_type"],
        })

    pictures.sort(key=lambda picture: picture["offset"])
    next_offset = 0
    for picture in pictures:
        offset, size = picture["offset"], picture["bytes"]
        if (offset != next_offset or size <= 0 or size > len(bitstream) - offset or
                not bitstream.startswith((b"\0\0\1", b"\0\0\0\1"), offset, offset + size)):
            raise ValueError(f"frame {picture['display_index']}: invalid or noncontiguous Annex B packet range")
        next_offset += size
    if next_offset != len(bitstream):
        raise ValueError("picture packet ranges do not cover the complete Annex B stream")
    return pictures


def generate(directory):
    directory.mkdir(parents=True, exist_ok=True)
    source = directory / "input.nv12"
    source.write_bytes(synthetic_nv12())
    for vector in VECTORS:
        stream = directory / f"{vector}.h264"
        bitstream = encode_h264(source, vector)
        stream.write_bytes(bitstream)
        nv12, frames = decode_h264(stream, vector)
        pictures = annex_b_manifest(bitstream, frames)
        (directory / f"{vector}.nv12").write_bytes(nv12)
        (directory / f"{vector}.json").write_text(json.dumps(pictures, indent=2) + "\n", encoding="utf-8")
    print(f"Generated {FRAMES} frames per vector ({WIDTH}x{HEIGHT}) in {directory}")


def read_nv12(path):
    with path.open("rb") as file:
        data = file.read(RAW_BYTES)
        if len(data) != RAW_BYTES or file.read(1):
            raise ValueError(f"{path}: expected exactly {RAW_BYTES} bytes of packed NV12")
    return data


def read_linear_nv12(path, pitch, chroma_offset, frame_bytes):
    if pitch < WIDTH or pitch % 2:
        raise ValueError(f"linear NV12 pitch must be even and at least {WIDTH} bytes")
    if chroma_offset < pitch * HEIGHT or chroma_offset % pitch:
        raise ValueError("linear NV12 chroma offset must start on a row after visible Y")
    if frame_bytes < chroma_offset + pitch * (HEIGHT // 2):
        raise ValueError("linear NV12 frame size does not contain all visible chroma rows")

    data = bytearray()
    capture_bytes = frame_bytes * FRAMES
    with path.open("rb") as file:
        if file.seek(0, 2) != capture_bytes:
            raise ValueError(f"{path}: expected exactly {capture_bytes} bytes of linear NV12")
        for frame in range(FRAMES):
            start = frame * frame_bytes
            for offset, rows in ((0, HEIGHT), (chroma_offset, HEIGHT // 2)):
                for row in range(rows):
                    file.seek(start + offset + row * pitch)
                    visible = file.read(WIDTH)
                    if len(visible) != WIDTH:
                        raise ValueError(f"{path}: truncated linear NV12 in frame {frame}")
                    data.extend(visible)
    return data


def nv12_planes(data):
    for start in range(0, RAW_BYTES, FRAME_BYTES):
        chroma = start + Y_BYTES
        yield (data[start:chroma], data[chroma:start + FRAME_BYTES:2],
               data[chroma + 1:start + FRAME_BYTES:2])


def read_display_order(path):
    pictures = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(pictures, list) or any(not isinstance(picture, dict) for picture in pictures):
        raise ValueError(f"{path}: expected an Annex B picture list")
    order = [picture.get("display_index") for picture in pictures]
    if any(type(index) is not int for index in order) or sorted(order) != list(range(FRAMES)):
        raise ValueError(f"{path}: display indices must include every frame exactly once")
    return order


def check_decode(directory, vector, capture, linear_layout=None, decode_order=False):
    reference = read_nv12(directory / f"{vector}.nv12")
    actual = read_nv12(capture) if linear_layout is None else read_linear_nv12(capture, *linear_layout)
    order = read_display_order(directory / f"{vector}.json") if decode_order else range(FRAMES)
    reference_planes = list(nv12_planes(reference))
    for frame, observed in zip(order, nv12_planes(actual)):
        expected = reference_planes[frame]
        for plane, original, decoded in zip(PLANES, expected, observed):
            if original != decoded:
                i = next(i for i, (a, b) in enumerate(zip(original, decoded)) if a != b)
                pitch = WIDTH if plane == "Y" else WIDTH // 2
                y, x = divmod(i, pitch)
                raise ValueError(f"frame {frame}, {plane} ({x},{y}): expected {original[i]}, got {decoded[i]}")
    print(f"{vector}: {FRAMES} NV12 frames match byte for byte")


def check_encode(directory, capture, minimum_psnr):
    reference = read_nv12(directory / "input.nv12")
    actual, _ = decode_h264(capture)
    worst = [(math.inf, 0)] * len(PLANES)
    for frame, (expected, observed) in enumerate(zip(nv12_planes(reference), nv12_planes(actual))):
        for i, (original, decoded) in enumerate(zip(expected, observed)):
            error = sum((a - b) ** 2 for a, b in zip(original, decoded))
            if error:
                psnr = 10 * math.log10(255 ** 2 * len(original) / error)
                worst[i] = min(worst[i], (psnr, frame))
    scores = ", ".join(f"{plane}={score:.2f} dB (frame {frame})"
                       for plane, (score, frame) in zip(PLANES, worst))
    if any(score < minimum_psnr for score, _ in worst):
        raise ValueError(f"worst per-frame PSNR below {minimum_psnr:g} dB: {scores}")
    print(f"{FRAMES} H.264 frames; worst per-frame PSNR: {scores}")


def positive_db(value):
    value = float(value)
    if not math.isfinite(value) or value <= 0:
        raise argparse.ArgumentTypeError("minimum PSNR must be a positive finite number")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("generate").add_argument("directory", type=Path)
    decode = commands.add_parser("check-decode")
    decode.add_argument("directory", type=Path)
    decode.add_argument("vector", choices=VECTORS)
    decode.add_argument("capture", type=Path)
    decode.add_argument("--linear-layout", nargs=3, type=int, metavar=("PITCH", "CHROMA_OFFSET", "FRAME_BYTES"),
                        help="compare the visible upper-left area of a padded linear NV12 capture")
    decode.add_argument("--decode-order", action="store_true",
                        help="use the vector's JSON manifest for captures in bitstream order")
    encode = commands.add_parser("check-encode")
    encode.add_argument("directory", type=Path)
    encode.add_argument("capture", type=Path)
    encode.add_argument("--min-psnr-db", type=positive_db, required=True)
    args = parser.parse_args()
    try:
        if args.command == "generate":
            generate(args.directory)
        elif args.command == "check-decode":
            check_decode(args.directory, args.vector, args.capture, args.linear_layout, args.decode_order)
        else:
            check_encode(args.directory, args.capture, args.min_psnr_db)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
