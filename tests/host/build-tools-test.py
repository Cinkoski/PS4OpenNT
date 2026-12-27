#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify build cache and media staging entry points."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest import mock


ROOT = Path(__file__).resolve().parents[2]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_tool(name: str):
    spec = importlib.util.spec_from_file_location(
        name.replace("-", "_"), ROOT / f"tools/{name}.py"
    )
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def check_prepare_rerun(root: Path) -> None:
    """A second SDK preparation must accept the existing work directory."""
    prepare = load_tool("prepare-libernt-sdk")

    upstream = root / "upstream"
    upstream.mkdir(parents=True)
    configure = upstream / "configure.sh"
    configure.write_text("#!/bin/sh\n", encoding="utf-8")
    configure.chmod(0o755)
    git = ["git", "-C", str(upstream)]
    identity = ["-c", "user.name=test", "-c", "user.email=test@invalid"]
    subprocess.run([*git, "init", "--quiet"], check=True)
    subprocess.run([*git, "add", "configure.sh"], check=True)
    subprocess.run(
        [*git, *identity, "commit", "--quiet", "-m", "fixture"], check=True
    )
    prepare.PIN = subprocess.check_output(
        [*git, "rev-parse", "HEAD"], text=True
    ).strip()

    sdk = root / "sdk"
    (sdk / "amd64").mkdir(parents=True)
    (sdk / "amd64/manifest.json").write_text(
        json.dumps({"revision": prepare.PIN, "arch": "amd64"}),
        encoding="utf-8",
    )
    # Git runs for real; the LiberNT configure and Ninja steps do not.
    real_run = prepare.run
    prepare.run = lambda args, cwd=None: (
        real_run(args, cwd) if args[0] == "git" else None
    )
    prepare.import_library_targets = lambda build, imports: []
    argv = [
        "prepare-libernt-sdk.py",
        "--libernt-source", str(upstream),
        "--work-dir", str(root / "work"),
        "--output", str(sdk),
    ]
    with mock.patch.object(sys, "argv", argv):
        assert prepare.main() == 0
        assert prepare.main() == 0


def check_host_tools(root: Path) -> None:
    """The SDK names its tools alike on both hosts and takes no other files."""
    export = load_tool("export-libernt-sdk")
    root.mkdir()
    for name in ("widl", "widl.exe", "build.ninja"):
        (root / name).touch(mode=0o644 if name == "build.ninja" else 0o755)
    names = lambda: [export.host_tool_name(path) for path in sorted(root.iterdir())]
    with mock.patch.object(export.hostenv, "WINDOWS", True):
        assert names() == [None, None, "widl"]
    with mock.patch.object(export.hostenv, "WINDOWS", False):
        assert names() == [None, "widl", "widl.exe"]


def check_import_targets(root: Path) -> None:
    """Only relative targets of the main build count, also next to C:/ paths."""
    prepare = load_tool("prepare-libernt-sdk")
    graph = "".join(f"{target}: rule\n" for target in (
        "C:/b/dll/libhal.a", "/b/dll/libhal.a", "x/_wow64_i386/libhal.a",
        "hal/libhal.a", "hal/libhal_thunks.a"))
    with mock.patch.object(prepare.subprocess, "check_output", return_value=graph):
        assert prepare.import_library_targets(root, ("hal",)) == [
            "hal/libhal.a", "hal/libhal_thunks.a"]


def check_residual_refresh(root: Path) -> None:
    """A refresh must rewrite only the files whose residual input changed."""
    residual = load_tool("prepare-libernt-residual")
    upstream = root / "upstream"
    upstream.mkdir(parents=True)
    (upstream / "kept.c").write_bytes(b"kept\n")
    (upstream / "patched.c").write_bytes(b"old\n")
    git = ["git", "-C", str(upstream)]
    identity = ["-c", "user.name=test", "-c", "user.email=test@invalid"]
    subprocess.run([*git, "init", "--quiet"], check=True)
    subprocess.run([*git, "add", "."], check=True)
    subprocess.run(
        [*git, *identity, "commit", "--quiet", "-m", "fixture"], check=True
    )

    integration = root / "integration"
    (integration / "patches").mkdir(parents=True)
    (integration / "patches/001-fixture.patch").write_bytes(
        b"--- a/patched.c\n+++ b/patched.c\n@@ -1 +1 @@\n-old\n+new\n"
    )
    (integration / "residual-source-map.tsv").write_bytes(b"shared\tsdk/ps4\n")
    shared = root / "shared"
    shared.mkdir()
    (shared / "one.h").write_bytes(b"one\n")
    (shared / "two.h").write_bytes(b"two\n")
    residual.ROOT = root
    residual.INTEGRATION = integration
    residual.SOURCE_MAP = integration / "residual-source-map.tsv"
    residual.PIN = subprocess.check_output(
        [*git, "rev-parse", "HEAD"], text=True
    ).strip()

    tree = residual.prepare_residual_tree(root / "work", str(upstream))
    assert (tree / "patched.c").read_bytes() == b"new\n"
    assert (tree / "sdk/ps4/one.h").read_bytes() == b"one\n"

    (tree / "output.o").write_bytes(b"built")
    for path in tree.rglob("*.[cho]"):
        os.utime(path, (1, 1))
    (shared / "one.h").write_bytes(b"changed\n")
    (shared / "two.h").unlink()
    residual.prepare_residual_tree(root / "work", str(upstream))
    assert (tree / "sdk/ps4/one.h").read_bytes() == b"changed\n"
    assert (tree / "sdk/ps4/one.h").stat().st_mtime > 1
    assert not (tree / "sdk/ps4/two.h").exists()
    for name in ("kept.c", "patched.c", "output.o"):
        assert (tree / name).stat().st_mtime == 1, name
    assert not tree.with_name("LiberNT.new").exists()

    # Nothing changed, so the source is not needed.
    residual.prepare_residual_tree(root / "work", str(root / "missing"))


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    check_prepare_rerun(root / "prepare")
    check_host_tools(root / "tools")
    check_import_targets(root)
    check_residual_refresh(root / "residual")
    components = root / "components"
    output = root / "package"
    artifact = components / "fixture-amd64" / "fixture.sys"
    artifact.parent.mkdir(parents=True)
    artifact.write_bytes(b"fixture-v1")
    components_manifest = {
        "format": 1,
        "components": [
            {
                "id": "fixture",
                "arch": "amd64",
                "install": "Windows/System32/drivers",
                "artifacts": [
                    {
                        "name": "fixture.sys",
                        "path": "fixture-amd64/fixture.sys",
                        "sha256": sha256(artifact),
                        "machine": "pei-x86-64",
                    }
                ],
            }
        ],
    }
    components.mkdir(exist_ok=True)
    (components / "manifest.json").write_text(
        json.dumps(components_manifest),
        encoding="utf-8",
    )

    package_script = ROOT / "tools/package-ps4-components.py"
    subprocess.run(
        [
            sys.executable,
            str(package_script),
            "--components-root",
            str(components),
            "--output",
            str(output),
        ],
        check=True,
    )
    before = {
        path: path.stat().st_mtime_ns
        for path in output.rglob("*")
        if path.is_file()
    }
    reused = subprocess.run(
        [
            sys.executable,
            str(package_script),
            "--components-root",
            str(components),
            "--output",
            str(output),
        ],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    )
    assert "reused unchanged package" in reused.stdout
    after = {
        path: path.stat().st_mtime_ns
        for path in output.rglob("*")
        if path.is_file()
    }
    assert after == before

    artifact.write_bytes(b"fixture-v2")
    components_manifest["components"][0]["artifacts"][0]["sha256"] = sha256(artifact)
    (components / "manifest.json").write_text(
        json.dumps(components_manifest),
        encoding="utf-8",
    )
    subprocess.run(
        [
            sys.executable,
            str(package_script),
            "--components-root",
            str(components),
            "--output",
            str(output),
            "--force",
        ],
        check=True,
    )
    packaged = output / "Windows/System32/drivers/fixture.sys"
    assert packaged.read_bytes() == b"fixture-v2"

    stage = root / "stage"
    stage.mkdir()
    (stage / "one.bin").write_bytes(b"123456789")
    (stage / "empty").mkdir()
    filelist = root / "files.lst"
    size_result = subprocess.run(
        [
            sys.executable,
            str(ROOT / "tools/calculate-ntfs-image-size.py"),
            str(stage),
            str(filelist),
            "16",
        ],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    )
    assert int(size_result.stdout.strip()) >= 80
    filelist_text = filelist.read_text(encoding="utf-8")
    assert "one.bin=/" in filelist_text
    assert "empty=" in filelist_text

build_script = (ROOT / "tools/build-libernt-ps4.sh").read_text(encoding="utf-8")
assert "tools/prepare-libernt-residual.py" in build_script

residual_script = (
    ROOT / "tools/prepare-libernt-residual.py"
).read_text(encoding="utf-8")
assert "out/libernt-{PIN}" in residual_script
assert "residual/LiberNT" in residual_script

component_script = (
    ROOT / "tools/build-ps4-components.py"
).read_text(encoding="utf-8")
assert ".ps4opennt-build.json" in component_script

prepare_script = (
    ROOT / "tools/prepare-libernt-sdk.py"
).read_text(encoding="utf-8")
assert "hostenv.default_work_dir(ROOT, PIN)" in prepare_script

ram_script = (
    ROOT / "boot/uefi/bundle/build-ramimg.sh"
).read_text(encoding="utf-8")
assert "stage-wim-overlay.sh" in ram_script
assert "wimlib-imagex extract" not in ram_script

print("PASS: build caches and staged package/media helpers are incremental")
