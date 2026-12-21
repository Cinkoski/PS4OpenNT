#!/usr/bin/env python3
"""Build PS4OpenNT components against staged LiberNT SDKs."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "package/components.json"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def pe_machine(path: Path, arch: str) -> str:
    if path.suffix.lower() not in {".sys", ".dll", ".exe"}:
        return ""
    objdump = shutil.which("objdump")
    if not objdump:
        raise RuntimeError("objdump is required to record component PE architectures")
    headers = subprocess.check_output(
        [objdump, "-f", str(path)], text=True, stderr=subprocess.STDOUT
    )
    expected = "pei-x86-64" if arch == "amd64" else "pei-i386"
    if f"file format {expected}" not in headers:
        raise RuntimeError(f"{path} is not a {arch} PE image")
    return expected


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
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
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
                f"-DLIBERNT_SDK_ROOT={sdk}",
                "-DCMAKE_BUILD_TYPE=Release",
            ]
            if args.fresh:
                configure.insert(1, "--fresh")
            configure.extend(component.get("cmake", []))
            if component_id == "ps4gpu" and wdk_displib is not None:
                configure.extend(
                    (
                        "-DPS4GPU_USE_WDK_DISPLIB=ON",
                        f"-DPS4GPU_WDK_DISPLIB={wdk_displib}",
                    )
                )
            elif component_id == "ps4gpu":
                configure.extend(
                    (
                        "-DPS4GPU_USE_WDK_DISPLIB=OFF",
                        "-DPS4GPU_WDK_DISPLIB=",
                    )
                )
            subprocess.run(configure, cwd=ROOT, check=True)
            subprocess.run(
                ["cmake", "--build", str(build), "--parallel", str(args.jobs)],
                cwd=ROOT,
                check=True,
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
