#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate a deterministic ownership audit for the LiberNT integration patch."""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from pathlib import Path
import re
import sys


DIFF_RE = re.compile(r"^diff --git a/(.+) b/(.+)$")
HUNK_RE = re.compile(r"^@@ ")
PS4_RE = re.compile(r"PS4|Ps4|ps4")


@dataclass
class PatchFile:
    path: str
    additions: int = 0
    deletions: int = 0
    hunks: int = 0
    ps4_added_lines: int = 0
    patch_lines: list[int] = field(default_factory=list)


def parse_patch(path: Path) -> list[PatchFile]:
    files: list[PatchFile] = []
    current: PatchFile | None = None

    with path.open(encoding="utf-8") as stream:
        for line_number, line in enumerate(stream, 1):
            match = DIFF_RE.match(line)
            if match:
                if current is not None:
                    files.append(current)
                current = PatchFile(match.group(2))
                continue
            if current is None:
                continue
            if HUNK_RE.match(line):
                current.hunks += 1
                current.patch_lines.append(line_number)
            elif line.startswith("+") and not line.startswith("+++"):
                current.additions += 1
                if PS4_RE.search(line):
                    current.ps4_added_lines += 1
            elif line.startswith("-") and not line.startswith("---"):
                current.deletions += 1

    if current is not None:
        files.append(current)
    return files


def classify(path: str, ps4_added_lines: int) -> tuple[str, str, str, str]:
    if path.startswith(("modules/rostests/", "submodules/host-tests/")):
        return (
            "test",
            "PS4 tests",
            "source-map or PS4OpenNT tests",
            "Keep only tests for PS4 behavior or a retained generic LiberNT fix.",
        )
    if path.startswith("base/system/dwm/"):
        return (
            "generic LiberNT bug fix",
            "LiberNT DWM",
            "LiberNT base",
            "Retain generic present-retry and client-publication lifetime fixes.",
        )
    if path in (
        "subsystems/win/win32k/drivers/wddm/d3dkmt_stubs.c",
        "subsystems/win/win32k/gdi/ntgdi/d3dkmt.c",
    ):
        return (
            "generic LiberNT bug fix",
            "LiberNT Win32k WDDM",
            "LiberNT base",
            "Retain standard D3DKMT query and output-duplication contract fixes.",
        )
    if path.startswith("media/doc/"):
        return (
            "documentation",
            "PS4 integration",
            "PS4OpenNT documentation",
            "Move PS4 design notes out of the LiberNT integration patch.",
        )
    if path.startswith(("drivers/bus/", "drivers/storage/", "drivers/usb/")):
        return (
            "platform",
            "platform bus",
            "LiberNT, capability-gated",
            "Retain only topology, controller, or DMA behavior impossible above this layer.",
        )
    if path.startswith(("hal/", "ntos/", "drivers/bluetooth/bthmini/")):
        return (
            "platform",
            "platform kernel",
            "LiberNT, capability-gated",
            "Retain only confirmed system responsibility and a generic regression fix.",
        )
    if path.startswith(("drivers/directx/dxgkrnl/", "drivers/directx/dxgmms2/",
                        "sdk/lib/drivers/softgpu/")):
        return (
            "mixed WDDM",
            "PS4GPU and VidMm",
            "PS4GPU plus proven generic LiberNT fixes",
            "Move PS4 scheduling, transfer, and page-table policy into PS4GPU.",
        )
    if path.startswith(("dll/directx/", "dll/opengl/", "sdk/lib/3rdparty/vkd3d/")):
        destination = (
            "PS4 UMD plus generic runtime fixes"
            if ps4_added_lines
            else "LiberNT runtime after proof"
        )
        return (
            "mixed graphics runtime",
            "PS4 UMD",
            destination,
            "Move PS4KMT/UVD and device policy into the UMD; retain standard API fixes.",
        )
    if path.startswith(("dll/win32/mmdevapi/", "dll/win32/wdmaud.drv/",
                        "drivers/wdm/audio/")):
        return (
            "mixed audio",
            "PS4 audio and HDA",
            "PS4 HDA boundary plus generic audio fixes",
            "Move codec, HDMI, and transport policy into PS4 audio; retain API contracts.",
        )
    if path.startswith(("dll/win32/msmpeg2vdec/", "dll/win32/dxva2/",
                        "dll/directx/wine/winegstreamer/")):
        return (
            "mixed video",
            "PS4 video",
            "PS4 UMD/KMD plus generic multimedia fixes",
            "Move PS4 decode transport into owned code; retain standard media behavior.",
        )
    if path.startswith("sdk/include/"):
        return (
            "ABI or contract",
            "integration ABI",
            "private PS4 ABI or minimal public contract",
            "Keep only negotiated capabilities and ABI required across component boundaries.",
        )
    if path.endswith((".inf", "CMakeLists.txt", ".cmake")) or path == "ntos/ntos.cmake":
        return (
            "registration",
            "build and image",
            "source-map, overlay, or PS4-gated LiberNT",
            "Retain only component registration and platform-gated image integration.",
        )
    if ps4_added_lines:
        return (
            "PS4-specific",
            "PS4 component",
            "PS4-owned source",
            "Move device-specific policy out of the shared LiberNT file.",
        )
    return (
        "generic or mixed",
        "LiberNT subsystem",
        "generic LiberNT fix after reproduction",
        "Require an independent reproduction before retaining this hunk.",
    )


def render(files: list[PatchFile]) -> str:
    lines = [
        "\t".join(
            (
                "path",
                "category",
                "owner",
                "proposed_destination",
                "review_rationale",
                "additions",
                "deletions",
                "hunks",
                "ps4_added_lines",
                "patch_lines",
            )
        )
    ]
    for item in files:
        category, owner, destination, rationale = classify(
            item.path, item.ps4_added_lines
        )
        patch_lines = ",".join(str(line) for line in item.patch_lines)
        lines.append(
            "\t".join(
                (
                    item.path,
                    category,
                    owner,
                    destination,
                    rationale,
                    str(item.additions),
                    str(item.deletions),
                    str(item.hunks),
                    str(item.ps4_added_lines),
                    patch_lines,
                )
            )
        )
    return "\n".join(lines) + "\n"


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--patch",
        type=Path,
        default=root / "integration/libernt/patches/001-libernt-ps4.patch",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=root / "integration/libernt/patch-audit.tsv",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="fail instead of writing when the checked-in audit is stale",
    )
    args = parser.parse_args()

    expected = render(parse_patch(args.patch))
    if args.check:
        actual = args.output.read_text(encoding="utf-8")
        if actual != expected:
            print(f"{args.output}: stale patch audit; regenerate it", file=sys.stderr)
            return 1
        return 0

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(expected, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
