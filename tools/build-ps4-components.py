#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build PS4OpenNT components against staged LiberNT SDKs."""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
from pathlib import Path

# The tests load this file by its path, which leaves its folder out.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hostenv  # noqa: E402


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "package/components.json"
PIN = (ROOT / "integration/libernt/LIBERNT_REVISION").read_text(
    encoding="ascii"
).strip()


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def pe_machine(path: Path, arch: str) -> str:
    """Return the format name objdump uses, after checking the COFF machine field."""
    if path.suffix.lower() not in {".sys", ".dll", ".exe"}:
        return ""
    machine, expected = (0x8664, "pei-x86-64") if arch == "amd64" else (0x014C, "pei-i386")
    with path.open("rb") as stream:
        header = stream.read(0x40)
        signature = b""
        if len(header) == 0x40 and header[:2] == b"MZ":
            stream.seek(int.from_bytes(header[0x3C:], "little"))
            signature = stream.read(6)
    if signature != b"PE\0\0" + machine.to_bytes(2, "little"):
        raise RuntimeError(f"{path} is not a {arch} PE image")
    return expected


def build_key(
    component: dict[str, object],
    arch: str,
    sdk: Path,
    wdk_displib: Path | None,
    configure_extra: list[str],
) -> dict[str, object]:
    sdk_manifest = sdk / "manifest.json"
    key: dict[str, object] = {
        "component": component["id"],
        "source": component["source"],
        "arch": arch,
        "sdk_manifest_sha256": sha256(sdk_manifest),
        "cmake": configure_extra,
    }
    if wdk_displib is not None:
        key["wdk_displib_sha256"] = sha256(wdk_displib)
    return key


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--sdk-root", type=Path, default=ROOT / "out/libernt-sdk"
    )
    parser.add_argument(
        "--output-root", type=Path, default=ROOT / "out/components"
    )
    parser.add_argument(
        "--arch",
        action="append",
        choices=("amd64", "i386"),
        help="build only this architecture; repeatable",
    )
    parser.add_argument(
        "--component",
        action="append",
        help="build only this component id; repeatable",
    )
    parser.add_argument(
        "--wdk-displib",
        type=Path,
        help="link ps4gpu against the Microsoft WDK displib.lib",
    )
    parser.add_argument(
        "--fresh",
        action="store_true",
        help="discard existing build directories before configuring",
    )
    args = parser.parse_args()

    sdk_root = args.sdk_root.resolve()
    output_root = args.output_root.resolve()
    hostenv.activate(output_root)
    output_root.mkdir(parents=True, exist_ok=True)
    selected = set(args.component or ())
    architectures = set(args.arch or ("amd64",))
    data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    components = data["components"]
    known = {component["id"] for component in components}
    unknown = sorted(selected - known)
    if unknown:
        parser.error("unknown components: " + ", ".join(unknown))
    wdk_displib = args.wdk_displib.resolve() if args.wdk_displib else None
    if wdk_displib is not None and not wdk_displib.is_file():
        parser.error(f"WDK displib not found: {wdk_displib}")

    built: list[dict[str, object]] = []
    for component in components:
        component_id = component["id"]
        if selected and component_id not in selected:
            continue
        for arch in component["architectures"]:
            if arch not in architectures:
                continue
            sdk = sdk_root / arch
            if not (sdk / "manifest.json").is_file():
                raise RuntimeError(f"missing {arch} SDK: {sdk}")
            sdk_manifest = json.loads(
                (sdk / "manifest.json").read_text(encoding="utf-8")
            )
            if sdk_manifest.get("revision") != PIN:
                raise RuntimeError(
                    f"{sdk} is for LiberNT revision "
                    f"{sdk_manifest.get('revision')}, expected {PIN}"
                )
            build = output_root / f"{component_id}-{arch}"
            configure = [
                "cmake",
                "-S",
                str(ROOT / component["source"]),
                "-B",
                str(build),
                "-G",
                "Ninja",
                f"-DPS4OPENNT_ARCH={arch}",
                f"-DLIBERNT_SDK_ROOT={sdk.as_posix()}",
                "-DCMAKE_BUILD_TYPE=Release",
            ]
            configure_extra = list(component.get("cmake", []))
            if args.fresh:
                configure.insert(1, "--fresh")
            configure.extend(configure_extra)
            if component_id == "ps4gpu" and wdk_displib is not None:
                wdk_extra = [
                    "-DPS4GPU_USE_WDK_DISPLIB=ON",
                    f"-DPS4GPU_WDK_DISPLIB={wdk_displib.as_posix()}",
                ]
                configure_extra.extend(wdk_extra)
                configure.extend(wdk_extra)
            elif component_id == "ps4gpu":
                wdk_extra = [
                    "-DPS4GPU_USE_WDK_DISPLIB=OFF",
                    "-DPS4GPU_WDK_DISPLIB=",
                ]
                configure_extra.extend(wdk_extra)
                configure.extend(wdk_extra)
            key_path = build / ".ps4opennt-build.json"
            key = build_key(
                component,
                arch,
                sdk,
                wdk_displib if component_id == "ps4gpu" else None,
                configure_extra,
            )
            configure_current = False
            if (build / "CMakeCache.txt").is_file() and key_path.is_file():
                try:
                    configure_current = (
                        json.loads(
                            key_path.read_text(encoding="utf-8")
                        ) == key
                    )
                except (OSError, json.JSONDecodeError):
                    configure_current = False
            if args.fresh or not configure_current:
                subprocess.run(configure, cwd=ROOT, check=True)
            subprocess.run(
                ["cmake", "--build", str(build)],
                cwd=ROOT,
                check=True,
            )
            key_path.write_text(
                json.dumps(key, indent=2, sort_keys=True) + "\n",
                encoding="utf-8",
            )
            artifacts: list[dict[str, str]] = []
            for name in component["artifacts"]:
                artifact = build / name
                if not artifact.is_file():
                    raise RuntimeError(
                        f"{component_id}-{arch} did not produce {artifact}"
                    )
                artifacts.append(
                    {
                        "name": name,
                        "path": artifact.relative_to(output_root).as_posix(),
                        "sha256": sha256(artifact),
                        "machine": pe_machine(artifact, arch),
                    }
                )
            install_key = component.get(f"install_{arch}", component.get("install"))
            record: dict[str, object] = {
                "id": component_id,
                "arch": arch,
                "source": component["source"],
                "artifacts": artifacts,
                "install": install_key,
            }
            if component_id == "ps4gpu":
                record["runtime_binding"] = (
                    "windows-wdk"
                    if wdk_displib is not None
                    else "libernt-private"
                )
                if wdk_displib is not None:
                    record["wdk_displib_sha256"] = sha256(wdk_displib)
            if component.get("inf"):
                inf = ROOT / component["inf"]
                if not inf.is_file():
                    raise RuntimeError(f"missing INF: {inf}")
                record["inf"] = component["inf"]
                record["inf_sha256"] = sha256(inf)
            built.append(record)

    if not built:
        raise RuntimeError("no components selected for the requested architectures")
    previous: list[dict[str, object]] = []
    manifest_path = output_root / "manifest.json"
    if manifest_path.is_file():
        previous = json.loads(
            manifest_path.read_text(encoding="utf-8")
        ).get("components", [])
    replaced = {
        (str(component["id"]), str(component["arch"]))
        for component in built
    }
    previous = [
        component
        for component in previous
        if (str(component["id"]), str(component["arch"])) not in replaced
    ]
    built = previous + built
    built.sort(key=lambda component: (str(component["id"]), str(component["arch"])))
    manifest = {
        "format": 1,
        "components": built,
    }
    manifest_path.write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    print(f"built {len(built)} component variants; manifest: {manifest_path}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
