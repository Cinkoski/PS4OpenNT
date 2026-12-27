#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage a read-only LiberNT SDK from an unmodified LiberNT build tree."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

# The tests load this file by its path, which leaves its folder out.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hostenv  # noqa: E402


ROOT = Path(__file__).resolve().parents[1]
PIN_FILE = ROOT / "integration/libernt/LIBERNT_REVISION"


def run(*args: str, cwd: Path | None = None) -> str:
    result = subprocess.run(
        args, cwd=cwd, check=True, text=True, stdout=subprocess.PIPE
    )
    return result.stdout.strip()


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_cache(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    pattern = re.compile(r"^([^:#=]+):[^=]*=(.*)$")
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = pattern.match(line)
        if match:
            values[match.group(1)] = match.group(2)
    return values


def copy_tree(source: Path, destination: Path) -> None:
    if not source.is_dir():
        raise RuntimeError(f"missing directory: {source}")
    shutil.copytree(source, destination, dirs_exist_ok=True)


def repack_archive(ar: str, source: Path, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.unlink(missing_ok=True)
    subprocess.run(
        [ar, "qcL", str(destination), str(source)],
        check=True,
    )


def archive_priority(path: Path) -> tuple[int, int, str]:
    relative = path.as_posix()
    priorities = (
        "amd64-cxx-runtime/",
        "i386-cxx-runtime/",
        "_wow64_i386/",
        "/CMakeFiles/",
        "/sdk/",
    )
    for index, token in enumerate(priorities):
        if token in relative:
            return index, len(path.parts), relative
    return len(priorities), len(path.parts), relative


def host_tool_name(path: Path) -> str | None:
    """Return the name of a host tool without .exe, or None for any other file."""
    if not path.is_file():
        return None
    if hostenv.WINDOWS:
        # Windows calls every file executable.
        return path.stem if path.suffix.lower() == ".exe" else None
    return path.name if os.access(path, os.X_OK) else None


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()

    build = args.build_dir.resolve()
    output = args.output.resolve()
    cache_path = build / "CMakeCache.txt"
    if not cache_path.is_file():
        parser.error(f"not a configured LiberNT build: {build}")
    cache = parse_cache(cache_path)
    source = Path(cache.get("CMAKE_HOME_DIRECTORY", "")).resolve()
    if not source.is_dir():
        parser.error("CMakeCache.txt has no valid CMAKE_HOME_DIRECTORY")

    expected = PIN_FILE.read_text(encoding="ascii").strip()
    actual = run("git", "-C", str(source), "rev-parse", "HEAD")
    if actual != expected:
        raise RuntimeError(f"LiberNT revision is {actual}, expected {expected}")
    dirty = run("git", "-C", str(source), "status", "--porcelain")
    if dirty:
        raise RuntimeError(
            "LiberNT source/build is not clean; SDK export cannot use a patched tree"
        )

    arch = cache.get("ARCH", "")
    if arch not in {"amd64", "i386"}:
        raise RuntimeError(f"unsupported LiberNT architecture: {arch!r}")
    ar = cache.get("CMAKE_AR", "")
    if not ar or not Path(ar).is_file():
        raise RuntimeError("CMakeCache.txt has no valid CMAKE_AR")

    if output.exists():
        if not args.force:
            raise RuntimeError(f"output already exists: {output}")
        if output == Path("/") or output == Path.home() or output == ROOT:
            raise RuntimeError(f"refusing to replace unsafe output: {output}")
        hostenv.remove_tree(output)
    output.mkdir(parents=True)

    include_source = output / "include/source"
    include_generated = output / "include/generated"
    include_pseh = output / "include/pseh"
    include_opengl = output / "include/runtime/opengl32"
    include_sptilib = output / "include/runtime/sptilib"
    library_root = output / "lib"
    tool_root = output / "bin"
    cmake_root = output / "cmake"
    runtime_root = output / "runtime/libernt"
    copy_tree(source / "sdk/include", include_source)
    copy_tree(build / "sdk/include", include_generated)
    copy_tree(source / "sdk/lib/pseh/include", include_pseh)
    include_opengl.mkdir(parents=True)
    shutil.copy2(
        source / "dll/opengl/opengl32/glfuncs.h",
        include_opengl / "glfuncs.h",
    )
    include_sptilib.mkdir(parents=True)
    shutil.copy2(
        source / "sdk/lib/drivers/sptilib/sptilib.h",
        include_sptilib / "sptilib.h",
    )
    library_root.mkdir()
    tool_root.mkdir()
    cmake_root.mkdir()
    runtime_root.mkdir(parents=True)
    for runtime_source in ("hostentry.c", "hostcheck.c"):
        shutil.copy2(
            source / "sdk/lib/crt/startup" / runtime_source,
            runtime_root / runtime_source,
        )

    archives: list[dict[str, str]] = []
    for archive in sorted(
        build.rglob("*.a"),
        key=lambda item: archive_priority(item.relative_to(build)),
    ):
        relative = archive.relative_to(build)
        if "_wow64_i386" in relative.parts:
            continue
        destination = library_root / relative
        repack_archive(ar, archive, destination)
        archives.append(
            {
                "name": archive.name,
                "path": destination.relative_to(output).as_posix(),
                "sha256": sha256(archive),
            }
        )

    by_name: dict[str, list[Path]] = {}
    for archive in (library_root).rglob("*.a"):
        by_name.setdefault(archive.name, []).append(archive.relative_to(output))
    manifest_archives: list[dict[str, str]] = []
    for name, paths in sorted(by_name.items()):
        path = min(
            paths,
            key=lambda item: archive_priority(
                Path(*item.parts[1:]) if item.parts and item.parts[0] == "lib" else item
            ),
        )
        manifest_archives.append(
            {
                "name": name,
                "path": path.as_posix(),
                "sha256": sha256(output / path),
            }
        )

    tools: list[dict[str, str]] = []
    host_tools = build / "host-tools/bin"
    if not host_tools.is_dir():
        raise RuntimeError(f"missing host tools: {host_tools}")
    for tool in sorted(host_tools.iterdir()):
        name = host_tool_name(tool)
        if name is None:
            continue
        destination = tool_root / tool.name
        shutil.copy2(tool, destination)
        tools.append(
            {
                "name": name,
                "path": destination.relative_to(output).as_posix(),
                "sha256": sha256(tool),
            }
        )

    shutil.copy2(ROOT / "cmake/LiberNTSdkConfig.cmake", cmake_root)
    manifest = {
        "format": 1,
        "revision": actual,
        "arch": arch,
        "build_type": cache.get("CMAKE_BUILD_TYPE", ""),
        "compiler": cache.get("CMAKE_C_COMPILER", ""),
        "wddm_level": cache.get("REACTOS_WDDM_LEVEL", ""),
        "archives": manifest_archives,
        "tools": tools,
    }
    (output / "manifest.json").write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    print(
        f"exported LiberNT SDK {actual} ({arch}) with "
        f"{len(manifest_archives)} archives and {len(tools)} tools to {output}"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
