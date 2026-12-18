#!/usr/bin/env python3
"""Prepare unmodified LiberNT SDKs for standalone PS4OpenNT component builds."""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
PIN = (ROOT / "integration/libernt/LIBERNT_REVISION").read_text(
    encoding="ascii"
).strip()

COMMON_SDK_TARGETS = (
    "host-tools",
    "sdk_compat_headers",
    "psdk",
    "xdk",
    "d3d_idl_headers",
    "advapi32",
    "combase",
    "d3d9",
    "d3d11",
    "d3d12",
    "dxva2",
    "gdi32",
    "kernel32",
    "mfplat",
    "msvcrt",
    "msvcrtex",
    "mfuuid",
    "ntdll",
    "ole32",
    "oleaut32",
    "opengl32",
    "user32",
    "uuid",
    "dxguid",
    "wine",
    "wine_dll_register",
    "pseh",
    "setjmp",
    "loadconfig",
    "memcmp",
)

AMD64_SDK_TARGETS = (
    "ntoskrnl",
    "hal",
    "ndis",
    "storport",
    "usbport",
    "sdbuslib",
    "displib",
    "wdmguid",
    "ntos/CMakeFiles/libntoskrnl.dir/libntoskrnl.a",
    "ntos/CMakeFiles/libntoskrnl.dir/libntoskrnl_thunks.a",
    "hal/halx86/CMakeFiles/libhal.dir/libhal.a",
    "hal/halx86/CMakeFiles/libhal.dir/libhal_thunks.a",
    "drivers/network/ndis/CMakeFiles/libndis.dir/libndis.a",
    "drivers/network/ndis/CMakeFiles/libndis.dir/libndis_thunks.a",
    "drivers/storage/port/storport/CMakeFiles/libstorport.dir/libstorport.a",
    "drivers/storage/port/storport/CMakeFiles/libstorport.dir/libstorport_thunks.a",
    "drivers/usb/usbport/CMakeFiles/libusbport.dir/libusbport.a",
    "drivers/usb/usbport/CMakeFiles/libusbport.dir/libusbport_thunks.a",
    "fdtdrv",
    "fdtnode",
    "sptilib",
    "usbdex",
    "wdfdriverentry",
    "wdmsec",
)

COMMON_IMPORTS = (
    "advapi32",
    "combase",
    "d3d9",
    "d3d11",
    "d3d12",
    "dxva2",
    "gdi32",
    "kernel32",
    "mfplat",
    "msvcrt",
    "ntdll",
    "ole32",
    "oleaut32",
    "opengl32",
    "user32",
)

AMD64_IMPORTS = (
    "ntoskrnl",
    "hal",
    "ndis",
    "storport",
    "usbport",
    "usbd",
    "wmilib",
    "wdfldr",
    "portcls",
)


def run(args: list[str], cwd: Path | None = None) -> None:
    subprocess.run(args, cwd=cwd, check=True)


def output_name(arch: str) -> str:
    return f"output-Clang-{arch}-release"


def import_library_targets(build: Path, imports: tuple[str, ...]) -> list[str]:
    graph = subprocess.check_output(
        ["ninja", "-C", str(build), "-t", "targets", "all"], text=True
    )
    targets: dict[str, str] = {}
    wanted = {f"lib{name}.a" for name in imports}
    wanted.update(f"lib{name}_thunks.a" for name in imports)
    for line in graph.splitlines():
        target = line.partition(":")[0]
        if target.startswith("/") or "_wow64_" in target or "host-tools/" in target:
            continue
        name = Path(target).name
        if name in wanted:
            targets.setdefault(name, target)
    missing = sorted(wanted - targets.keys())
    if missing:
        raise RuntimeError(
            "missing LiberNT import-library targets: " + ", ".join(missing)
        )
    return sorted(targets.values())


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--libernt-source",
        default=os.environ.get(
            "LIBERNT_SOURCE", "https://github.com/LiberNT/LiberNT.git"
        ),
    )
    parser.add_argument(
        "--work-dir", type=Path, default=ROOT / "out/libernt-sdk-work"
    )
    parser.add_argument(
        "--output", type=Path, default=ROOT / "out/libernt-sdk"
    )
    parser.add_argument(
        "--arch",
        action="append",
        choices=("amd64", "i386"),
        help="SDK architecture; repeat for both (default: amd64)",
    )
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    args = parser.parse_args()

    work = args.work_dir.resolve()
    source = work / "LiberNT"
    sdk_output = args.output.resolve()
    if work.exists():
        parser.error(f"refusing to reuse existing work directory: {work}")
    architectures = args.arch or ["amd64"]
    if sdk_output.exists() and not sdk_output.is_dir():
        parser.error(f"SDK output is not a directory: {sdk_output}")
    for arch in architectures:
        if (sdk_output / arch).exists():
            parser.error(f"refusing to reuse existing SDK: {sdk_output / arch}")
    work.mkdir(parents=True)
    sdk_output.mkdir(parents=True, exist_ok=True)
    run(["git", "clone", "--no-checkout", args.libernt_source, str(source)])
    run(["git", "-C", str(source), "checkout", "--detach", PIN])
    if subprocess.check_output(
        ["git", "-C", str(source), "status", "--porcelain"], text=True
    ).strip():
        raise RuntimeError("fresh LiberNT checkout is not clean")

    for arch in architectures:
        run(
            ["./configure.sh", "-a", arch, "--release"],
            cwd=source,
        )
        build = source / output_name(arch)
        targets = list(COMMON_SDK_TARGETS)
        imports = COMMON_IMPORTS
        if arch == "amd64":
            targets.extend(AMD64_SDK_TARGETS)
            imports += AMD64_IMPORTS
        run(
            ["ninja", "-C", str(build), "-j", str(args.jobs), *targets],
            cwd=ROOT,
        )
        run(
            [
                "ninja",
                "-C",
                str(build),
                "-j",
                str(args.jobs),
                *import_library_targets(build, imports),
            ],
            cwd=ROOT,
        )
        run(
            [
                sys.executable,
                str(ROOT / "tools/export-libernt-sdk.py"),
                "--build-dir",
                str(build),
                "--output",
                str(sdk_output / arch),
            ],
            cwd=ROOT,
        )

    print(f"prepared clean LiberNT SDKs under {sdk_output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
