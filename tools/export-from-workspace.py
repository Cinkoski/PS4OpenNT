#!/usr/bin/env python3
import argparse
import shutil
import subprocess
from pathlib import Path


BASE = "1ade5009aa9b3f3d5735a828e712846a5befcaf9"

DIRECTORY_MAPS = (
    ("drivers/directx/ps4gpu", "drivers/gpu/ps4gpu"),
    ("dll/directx/ps4d3d11", "drivers/gpu/ps4d3d11"),
    ("dll/directx/ps4d3d9", "drivers/gpu/ps4d3d9"),
    ("dll/directx/ps4mft", "drivers/gpu/ps4mft"),
    ("dll/opengl/ps4ogl", "drivers/gpu/ps4ogl"),
    ("sdk/lib/ps4kmt", "drivers/gpu/ps4kmt"),
    ("sdk/include/ps4", "drivers/gpu/include"),
    ("drivers/network/dd/ps4gbe", "drivers/ethernet/ps4gbe"),
    ("drivers/network/dd/mt7668", "drivers/wifi/mt7668"),
    ("drivers/bluetooth/btmtksdio", "drivers/bluetooth/btmtksdio"),
    ("drivers/platform/ps4icc", "drivers/icc/ps4icc"),
    ("base/applications/cmdutils/ps4ctl", "drivers/icc/ps4ctl"),
)

FILE_MAPS = (
    ("media/inf/ps4gbe.inf", "drivers/ethernet/ps4gbe.inf"),
    ("media/inf/ps4icc.inf", "drivers/icc/ps4icc.inf"),
    ("media/inf/ps4sb.inf", "platform/ps4/ps4sb.inf"),
    ("ntos/ke/amd64/ps4restart.c", "platform/ps4/ps4restart.c"),
    ("sdk/include/libernt/drivers/ps4restart.h", "platform/ps4/ps4restart.h"),
    ("sdk/include/libernt/drivers/ps4warmdma.h", "platform/ps4/ps4warmdma.h"),
    ("tools/ps4gpu-package-manifest.py", "tools/ps4gpu-package-manifest.py"),
)

HOST_TEST_PREFIXES = (
    "submodules/host-tests/ps4d3d11/",
    "submodules/host-tests/ps4d3d9/",
    "submodules/host-tests/ps4gpu-dma/",
    "submodules/host-tests/ps4ogl/",
    "submodules/host-tests/ps4video/",
    "submodules/host-tests/dxva2/",
    "submodules/host-tests/dxgkrnl/",
    "submodules/host-tests/storport/",
    "submodules/host-tests/usb/",
    "submodules/host-tests/ke/",
)

HOST_TEST_FILES = (
    "submodules/host-tests/ps4gpu-dto-test.py",
    "submodules/host-tests/ps4gpu-hpd-test.py",
    "submodules/host-tests/ps4gpu-package-manifest-test.py",
)


def git(repo: Path, *args: str, binary: bool = False) -> bytes | str:
    result = subprocess.run(
        ["git", "-C", str(repo), *args],
        check=True,
        stdout=subprocess.PIPE,
    )
    return result.stdout if binary else result.stdout.decode("utf-8", errors="replace")


def copy_tree(source: Path, destination: Path) -> None:
    if destination.exists():
        shutil.rmtree(destination)
    shutil.copytree(
        source,
        destination,
        ignore=shutil.ignore_patterns(".git", "__pycache__", "*.pyc"),
    )


def export_boot(source: Path, destination: Path) -> None:
    if destination.exists():
        shutil.rmtree(destination)
    destination.mkdir(parents=True)
    excluded_roots = {".git", "build", "test", "docs"}
    excluded_files = {
        "RESUME.md",
        "bundle/patch-payload.c",
        "bundle/mkscatter.c",
    }
    excluded_suffixes = (".sys", ".dll", ".exe", ".patch", ".img", ".wim")
    for path in source.rglob("*"):
        relative = path.relative_to(source)
        if any(part in excluded_roots for part in relative.parts):
            continue
        relative_text = relative.as_posix()
        if path.name.startswith("README"):
            continue
        if relative_text in excluded_files:
            continue
        if relative_text.startswith("bundle/") and path.suffix in excluded_suffixes:
            continue
        target = destination / relative
        if path.is_dir():
            target.mkdir(parents=True, exist_ok=True)
        elif path.is_file():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, default=Path.home() / "PS4")
    parser.add_argument("--target", type=Path, default=Path.home() / "PS4OpenNT")
    args = parser.parse_args()
    source = args.source.resolve()
    target = args.target.resolve()
    libernt = source / "sources/libernt-ps4"
    stub = source / "sources/ps4-uefi-stub"
    target.mkdir(parents=True, exist_ok=True)

    mappings: list[tuple[str, str]] = []
    owned: set[str] = set()
    for original, exported in DIRECTORY_MAPS:
        copy_tree(libernt / original, target / exported)
        mappings.append((exported, original))
        owned.add(original.rstrip("/") + "/")
    for original, exported in FILE_MAPS:
        destination = target / exported
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(libernt / original, destination)
        mappings.append((exported, original))
        owned.add(original)

    tracked = git(libernt, "diff", "--name-only", BASE).splitlines()
    untracked = git(libernt, "ls-files", "--others", "--exclude-standard").splitlines()
    changed = list(dict.fromkeys(tracked + untracked))

    test_prefix = "submodules/host-tests/"
    mapped_tests: list[str] = []
    for path in changed:
        is_test = path in HOST_TEST_FILES or any(path.startswith(prefix) for prefix in HOST_TEST_PREFIXES)
        if not is_test:
            continue
        if not (libernt / path).is_file():
            continue
        relative = path[len(test_prefix):]
        destination = target / "tests/host" / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(libernt / path, destination)
        mappings.append((f"tests/host/{relative}", path))
        mapped_tests.append(path)

    copy_tree(stub / "test", target / "tests/emulator")
    export_boot(stub, target / "boot/uefi")

    tools_source = source / "tools/ps4-lan-tests"
    copy_tree(tools_source, target / "tests/hardware/ps4-lan")
    for generated in ("ssh_config", "build_ssh_config"):
        path = target / "tests/hardware/ps4-lan" / generated
        if path.exists():
            path.unlink()

    overlay_root = target / "integration/libernt/overlay"
    overlay_root.mkdir(parents=True, exist_ok=True)
    mapped_paths = set(mapped_tests)
    mapped_paths.update(path for path in tracked if any(path == prefix or path.startswith(prefix) for prefix in owned))
    mapped_paths.update(path for path in untracked if any(path == prefix or path.startswith(prefix) for prefix in owned))
    for path in untracked:
        if path in mapped_paths:
            continue
        source_path = libernt / path
        if not source_path.is_file():
            continue
        destination = overlay_root / path
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source_path, destination)

    patch_paths = []
    for path in tracked:
        if any(path == prefix or path.startswith(prefix) for prefix in owned):
            continue
        if path in mapped_tests:
            continue
        patch_paths.append(path)
    patch = git(libernt, "diff", "--binary", BASE, "--", *patch_paths, binary=True)
    patch_path = target / "integration/libernt/patches/001-libernt-ps4.patch"
    patch_path.parent.mkdir(parents=True, exist_ok=True)
    patch_path.write_bytes(patch)

    manifest = target / "integration/libernt/source-map.tsv"
    manifest.parent.mkdir(parents=True, exist_ok=True)
    with manifest.open("w", encoding="utf-8") as stream:
        for exported, original in mappings:
            stream.write(f"{exported}\t{original}\n")

    pin = target / "integration/libernt/LIBERNT_REVISION"
    pin.write_text(BASE + "\n", encoding="ascii")

    (target / "integration/libernt/untracked-overlay-files.txt").write_text(
        "\n".join(
            path.relative_to(overlay_root).as_posix()
            for path in sorted(overlay_root.rglob("*"))
            if path.is_file()
        )
        + "\n",
        encoding="utf-8",
    )


if __name__ == "__main__":
    main()
