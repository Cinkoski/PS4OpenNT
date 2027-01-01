#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare unmodified LiberNT SDKs for standalone PS4OpenNT component builds."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
PIN = (ROOT / "integration/libernt/LIBERNT_REVISION").read_text(
    encoding="ascii"
).strip()
# The same as in export-libernt-sdk.py.
SDK_FORMAT = 2

# The SDK builds none of the optional source feeds or prebuilt payloads.
SDK_CONFIGURE_OPTIONS = (
    "--no-feeds-update",
    "-DENABLE_FFMPEG=OFF",
    "-DENABLE_MESA_LLVMPIPE=OFF",
    "-DSOFTGPU_D3D_PAYLOAD=OFF",
)

# Headers, host tools and static libraries only. Import libraries come from
# COMMON_IMPORTS/AMD64_IMPORTS; naming a module target such as ntoskrnl here
# would build most of the operating system.
COMMON_SDK_TARGETS = (
    "host-tools",
    "sdk_compat_headers",
    "psdk",
    "xdk",
    "d3d_idl_headers",
    "mfuuid",
    "msvcrtex",
    "uuid",
    "dxguid",
    "dx10guid",
    "wine",
    "wine_dll_register",
    "pseh",
    "setjmp",
    "loadconfig",
    "memcmp",
    "sdk/lib/crt/CMakeFiles/oldnames.dir/oldnames.a",
)

I386_SDK_TARGETS = (
    "chkstk",
)

AMD64_SDK_TARGETS = (
    "libcntpr",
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
    "d3dcompiler_47",
    "dxgi",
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


def parse_cache(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if ":" not in line or "=" not in line:
            continue
        key, rest = line.split(":", 1)
        _, _, value = rest.partition("=")
        values[key] = value
    return values


def cache_markers_current(work: Path, source: Path) -> bool:
    marker = work / ".ps4opennt-libernt-cache.json"
    if not marker.is_file():
        return True
    try:
        data = json.loads(marker.read_text(encoding="utf-8"))
        return (
            data.get("revision") == PIN
            and Path(data.get("source", "")).resolve() == source.resolve()
        )
    except (OSError, json.JSONDecodeError):
        return True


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
        "--work-dir", type=Path, default=ROOT / f"out/libernt-{PIN}"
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
    parser.add_argument(
        "--force",
        action="store_true",
        help="re-export SDK directories even when their manifest already matches the pin",
    )
    args = parser.parse_args()

    work = args.work_dir.resolve()
    source = work / "LiberNT"
    sdk_output = args.output.resolve()
    architectures = args.arch or ["amd64"]
    if sdk_output.exists() and not sdk_output.is_dir():
        parser.error(f"SDK output is not a directory: {sdk_output}")
    work.mkdir(parents=True, exist_ok=True)
    sdk_output.mkdir(parents=True, exist_ok=True)
    if not cache_markers_current(work, source):
        raise RuntimeError(
            f"refusing to reuse stale LiberNT cache: {work}; "
            "remove it or select a pin-specific work directory"
        )
    if source.exists():
        actual = subprocess.check_output(
            ["git", "-C", str(source), "rev-parse", "HEAD"], text=True
        ).strip()
        if actual != PIN:
            raise RuntimeError(
                f"LiberNT cache HEAD is {actual}, expected pinned revision {PIN}"
            )
        if subprocess.check_output(
            ["git", "-C", str(source), "status", "--porcelain"], text=True
        ).strip():
            raise RuntimeError(
                f"LiberNT SDK source cache is dirty: {source}"
            )
    else:
        run(["git", "clone", "--no-checkout", args.libernt_source, str(source)])
        run(["git", "-C", str(source), "checkout", "--detach", PIN])
        if subprocess.check_output(
            ["git", "-C", str(source), "status", "--porcelain"], text=True
        ).strip():
            raise RuntimeError("fresh LiberNT checkout is not clean")

    marker = work / ".ps4opennt-libernt-cache.json"
    marker.write_text(
        json.dumps(
            {
                "revision": PIN,
                "source": str(source),
            },
            indent=2,
            sort_keys=True,
        )
        + "\n",
        encoding="utf-8",
    )

    for arch in architectures:
        build = source / output_name(arch)
        cache_path = build / "CMakeCache.txt"
        if cache_path.is_file():
            cache = parse_cache(cache_path)
            cached_source = Path(cache.get("CMAKE_HOME_DIRECTORY", "")).resolve()
            cached_arch = cache.get("ARCH", "")
            cache_valid = (
                cached_source == source.resolve()
                and cached_arch == arch
            )
        else:
            cache_valid = False
        if not cache_valid:
            if build.exists():
                shutil.rmtree(build)
            # Configure requires the Vulkan headers of this feed.
            run(["./scripts/feeds", "update", "mesa"], cwd=source)
            run(
                ["./configure.sh", "-a", arch, "--release", *SDK_CONFIGURE_OPTIONS],
                cwd=source,
            )
        targets = list(COMMON_SDK_TARGETS)
        imports = COMMON_IMPORTS
        if arch == "amd64":
            targets.extend(AMD64_SDK_TARGETS)
            imports += AMD64_IMPORTS
        else:
            targets.extend(I386_SDK_TARGETS)
        run(["ninja", "-C", str(build), *targets], cwd=ROOT)
        run(
            [
                "ninja",
                "-C",
                str(build),
                *import_library_targets(build, imports),
            ],
            cwd=ROOT,
        )
        sdk_arch_output = sdk_output / arch
        sdk_current = False
        manifest_path = sdk_arch_output / "manifest.json"
        if manifest_path.is_file() and not args.force:
            try:
                manifest = json.loads(
                    manifest_path.read_text(encoding="utf-8")
                )
                sdk_current = (
                    manifest.get("format") == SDK_FORMAT
                    and manifest.get("revision") == PIN
                    and manifest.get("arch") == arch
                )
            except (OSError, json.JSONDecodeError):
                sdk_current = False
        if not sdk_current:
            export_args = [
                sys.executable,
                str(ROOT / "tools/export-libernt-sdk.py"),
                "--build-dir",
                str(build),
                "--output",
                str(sdk_arch_output),
            ]
            if sdk_arch_output.exists():
                export_args.append("--force")
            run(export_args, cwd=ROOT)
        else:
            print(f"reused LiberNT SDK {PIN} ({arch}) at {sdk_arch_output}")

    print(
        f"prepared clean LiberNT SDK cache {PIN} under {sdk_output}"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
