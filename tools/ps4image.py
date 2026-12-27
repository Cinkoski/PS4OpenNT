#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
r"""Assemble the persistent USB disk image from a LiberNT build and a driver package.

The image has an MBR and two partitions:

  1  64 MiB FAT32, label LIBERNTBOOT: the stub as bzImage, initramfs.cpio.gz and
     bootargs.txt in \, \2-libernt and \debugfix, and the EFI boot files
  2  NTFS, label LiberNT: image 2 of boot.wim with the PS4 HAL, drivers and
     firmware in it, and free space

LiberNT's host tools write both filesystems; Python does the rest, so this needs
no make, cpio, wimlib or hivex.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "boot/uefi")]
import build_stub  # noqa: E402
import regf  # noqa: E402
from diskimage import SECTOR, cpio_archive, ntfs_partition_mb, write_mbr_image  # noqa: E402

BUNDLE = ROOT / "boot/uefi/bundle"
FAT_START, FAT_SECTORS, NTFS_START = 2048, 131072, 133120
DISK_SIGNATURE = 0x4C4E5455
CMDLINE = "amdgpu.dc=0 console=uart8250,mmio32,0xC890E000 console=tty0 usbroot warmboot"
SYSTEM_HIVE = "Windows/system32/config/system"
# ISO name in lower case: name in the initramfs.
BOOT_FILES = {"efi/boot/bootx64.efi": "EFI/BOOT/BOOTX64.EFI",
              "efi/libernt/boot/bcd": "EFI/LiberNT/Boot/BCD",
              "efi/libernt/boot/winload.efi": "EFI/LiberNT/Boot/winload.efi"}
BCD_LOADER = r"Objects\{354fa6e5-5e45-49af-91bf-1fd2754e470a}\Elements"
BCD_BOOTMGR = r"Objects\{9dea862c-5cdd-4e70-acc1-f32b344d4795}\Elements"
# Environment variable, default folder below the home folder, file names. The
# drivers read these from C:\FW; missing files are left out.
FIRMWARE = (
    ("MT7668_FW", "fw-ps4",
     ("mt7668_patch_e1_hdr.bin", "mt7668_patch_e2_hdr.bin", "WIFI_RAM_CODE_MT7668.bin",
      "WIFI_RAM_CODE2_SDIO_MT7668.bin", "EEPROM_MT7668_e1.bin", "EEPROM_MT7668.bin")),
    ("MT7668_BT_FW", "linux/extra_firmware/mediatek", ("mt7668pr2h.bin",)),
    ("AMDGPU_FW", "linux/extra_firmware/amdgpu",
     ("liverpool_pfp.bin", "liverpool_me.bin", "liverpool_ce.bin", "liverpool_mec.bin",
      "liverpool_mec2.bin", "liverpool_rlc.bin", "liverpool_sdma.bin", "liverpool_sdma1.bin",
      "gladius_a_pfp.bin", "gladius_a_me.bin", "gladius_a_ce.bin", "gladius_a_mec.bin",
      "gladius_a_mec2.bin", "gladius_b_pfp.bin", "gladius_b_me.bin", "gladius_b_ce.bin",
      "gladius_b_mec.bin", "gladius_b_mec2.bin", "gladius_rlc.bin", "gladius_sdma.bin",
      "gladius_sdma1.bin", "liverpool_refresh_uvd.bin")),
)


def run(*args: object) -> None:
    subprocess.run([str(arg) for arg in args], check=True)


def boot_files(listing: Path) -> dict[str, Path]:
    """Return the ISO files the image needs, by lower-case name, from LiberNT's list."""
    result = {}
    for line in listing.read_text(encoding="utf-8").splitlines():
        name, separator, source = line.partition("=")
        name = name.strip("/").lower()
        if separator and (name == "boot.wim" or name in BOOT_FILES):
            result.setdefault(name, Path(source))
    missing = sorted({"boot.wim", *BOOT_FILES} - set(result))
    if missing:
        raise RuntimeError(f"{listing} does not name: " + ", ".join(missing))
    return result


def patch_bcd(data: bytes, debug: bool) -> bytes:
    """Make a LiberNT BCD start the installation on the NTFS partition.

    The application device stays the boot volume, because winload.efi is in the
    initramfs and on the FAT partition. KDGPUONLY keeps debug output off the slow UART.
    """
    # BcdDeviceMbrPartition, as bootloader/lib/bcd.c reads it: options GUID; type,
    # reserved, size, reserved; partition offset; local, MBR style, disk signature.
    device = struct.pack("<16xIIII QQ III28x", 6, 0, 0x48, 0, NTFS_START * SECTOR, 0,
                         0, 1, DISK_SIGNATURE)
    options = "KDWATCHDOG=0 " + ("DEBUG DEBUGPORT=COM1 SOS" if debug else "KDGPUONLY=1")
    binary = regf.REG_BINARY
    changes = {
        rf"{BCD_LOADER}\21000001": (binary, device),
        rf"{BCD_LOADER}\12000030": (regf.REG_SZ, regf.string(options)),
        rf"{BCD_BOOTMGR}\25000004": (binary, bytes(8)),  # timeout
    }
    hive = regf.Hive(data)
    if hive.child(hive.key(BCD_LOADER), "26000022") is not None:
        changes[rf"{BCD_LOADER}\26000022"] = (binary, b"\0")  # WinPE mode
    if debug:
        changes[rf"{BCD_BOOTMGR}\16000010"] = (binary, b"\1")  # boot manager debugger
    for path, (kind, value) in changes.items():
        hive.set_values(hive.key(path), [("Element", kind, value)])
    result = hive.save()

    hive = regf.Hive(result)
    for path, value in changes.items():
        if hive.values(hive.key(path)) != [("Element", *value)]:
            raise RuntimeError(f"the BCD element {path} was not written")
    application = hive.get_value(hive.key(rf"{BCD_LOADER}\11000001"), "Element")[1]
    if application[16:20] != struct.pack("<I", 5):
        raise RuntimeError("the BCD does not load winload.efi from the boot volume")
    return result


def extract_wim(wimage: Path, wim: Path) -> Path:
    """Extract image 2 of a WIM once and return the cached folder."""
    root = Path(os.environ.get("PS4_WIM_CACHE_ROOT") or ROOT / "out/wim-cache").resolve()
    root.mkdir(parents=True, exist_ok=True)
    with wim.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    cache = root / digest
    stage, marker = cache / "stage", cache / "wim.sha256"
    if stage.is_dir() and marker.is_file() and marker.read_text("ascii").strip() == digest:
        print(f"image: reused the extracted WIM {digest}", flush=True)
        return stage
    print(f"image: extracting image 2 of {wim}", flush=True)
    shutil.rmtree(cache, ignore_errors=True)
    with tempfile.TemporaryDirectory(prefix=".extract-", dir=root) as temporary:
        extracted = Path(temporary, "stage")
        run(wimage, "extract", wim, 2, f"--dest-dir={extracted}")
        cache.mkdir()
        extracted.replace(stage)
    marker.write_text(digest + "\n", encoding="ascii")
    return stage


class VolumeTree:
    """The files of a volume. Names ignore case and keep their first spelling."""

    def __init__(self, root: Path):
        self.names = {"": ""}
        self.files: dict[str, Path] = {}
        self.root = root
        for folder, folders, files in os.walk(root):
            relative = Path(folder).relative_to(root)
            for name in folders:
                self._name((relative / name).as_posix())
            for name in files:
                path = (relative / name).as_posix()
                if path.lower() in self.files:
                    raise RuntimeError(f"the WIM holds {path} twice")
                self.add(path, Path(folder, name))

    def _name(self, path: str) -> str:
        parent, _, name = path.rpartition("/")
        key = path.lower()
        if key not in self.names:
            parent = self._name(parent)
            self.names[key] = f"{parent}/{name}" if parent else name
        return self.names[key]

    def add(self, path: str, source: Path) -> None:
        self._name(path)
        self.files[path.lower()] = source

    def write_list(self, output: Path) -> int:
        """Write the list ntfsimg reads and return the number of folders."""
        folders = set(self.names) - set(self.files) - {""}
        empty = folders - {key.rpartition("/")[0] for key in self.names}
        entries = {**self.files, **dict.fromkeys(empty, self.root)}
        with output.open("w", encoding="utf-8", newline="\n") as stream:
            for key in sorted(entries):
                stream.write(f"{self.names[key]}={entries[key]}\n")
        return len(folders)


def firmware() -> list[Path]:
    result = []
    for variable, default, names in FIRMWARE:
        folder = Path(os.environ.get(variable) or Path.home() / default)
        result += [folder / name for name in names if (folder / name).is_file()]
    return result


def write_fat(fatten: Path, partition: Path, work: Path, stub: Path,
              boot: dict[str, Path]) -> None:
    bootargs = work / "bootargs.txt"
    bootargs.write_bytes(CMDLINE.encode("ascii") + b"\n")
    initramfs = {}
    for debug in (False, True):
        bcd = work / f"BCD{debug:d}"
        bcd.write_bytes(patch_bcd(boot["efi/libernt/boot/bcd"].read_bytes(), debug))
        initramfs[debug] = work / f"initramfs{debug:d}.cpio"
        initramfs[debug].write_bytes(cpio_archive({
            target: bcd if target.endswith("/BCD") else boot[name]
            for name, target in BOOT_FILES.items()}))

    # fatten creates the parent folders.
    files = {"EFI/BOOT/BOOTX64.EFI": boot["efi/boot/bootx64.efi"],
             "EFI/LiberNT/Boot/bootmgfw.efi": boot["efi/boot/bootx64.efi"],
             "EFI/LiberNT/Boot/winload.efi": boot["efi/libernt/boot/winload.efi"],
             "EFI/LiberNT/Boot/BCD": work / "BCD0"}
    for folder in ("", "2-libernt/", "debugfix/"):
        files |= {f"{folder}bzImage": stub, f"{folder}bootargs.txt": bootargs,
                  f"{folder}initramfs.cpio.gz": initramfs[folder == "debugfix/"]}
    listing = work / "fat.lst"
    listing.write_text("".join(f"{name}={source}\n" for name, source in files.items()),
                       encoding="utf-8", newline="\n")
    print("image: writing the FAT32 boot partition", flush=True)
    run(fatten, partition, "-format", FAT_SECTORS, "fat32", "LIBERNTBOOT")
    run(fatten, partition, "-addfiles", listing)


def write_ntfs(ntfsimg: Path, partition: Path, work: Path, tree: VolumeTree,
               security: Path, free_mb: int) -> None:
    listing = work / "ntfs.lst"
    folders = tree.write_list(listing)
    size = ntfs_partition_mb((path.stat().st_size for path in tree.files.values()),
                             folders, free_mb)
    print(f"image: writing the {size} MiB NTFS partition, {free_mb} MiB free", flush=True)
    run(ntfsimg, "--format", partition, size * 2048, NTFS_START, 8, "LiberNT")
    run(ntfsimg, "--addfiles", partition, listing)
    run(ntfsimg, "--apply-security", partition, security)
    run(ntfsimg, "--check", partition)


def build_image(output: Path, tree: Path, build: Path, files: dict[str, Path], *,
                native_drvdb: bool = False, free_mb: int = 1024, cc: str = "clang",
                ld: str = "ld.lld", objcopy: str = "llvm-objcopy") -> None:
    """Build the image from a LiberNT source tree, its build and {volume path: file}.

    native_drvdb keeps LiberNT's own driver for the GPU, for images without ps4gpu.
    """
    output = output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    suffix = ".exe" if os.name == "nt" else ""
    fatten, ntfsimg, wimage = (build / f"host-tools/bin/{name}{suffix}"
                               for name in ("fatten", "ntfsimg", "wimage"))
    boot = boot_files(build / "boot/bootcd.effective.lst")
    volume = VolumeTree(extract_wim(wimage, boot["boot.wim"]))
    volume.add("Windows/system32/hal.dll", build / "hal/halx86/hal.dll")
    volume.add("Windows/inf/ps4sb.inf", ROOT / "platform/ps4/ps4sb.inf")
    for path, source in files.items():
        volume.add(path, source)
    volume.add("FW/README.txt", BUNDLE / "FW-README.txt")
    for source in firmware():
        volume.add(f"FW/{source.name}", source)

    # The partitions need several GiB, more than a tmpfs /tmp may have.
    with tempfile.TemporaryDirectory(prefix=".ps4image-", dir=output.parent,
                                     ignore_cleanup_errors=True) as temporary:
        work = Path(temporary)
        if not native_drvdb:
            hive = work / "system"
            script = (BUNDLE / "ps4gpu-drvdb.hivexsh").read_text(encoding="utf-8")
            hive.write_bytes(regf.apply_script(
                volume.files[SYSTEM_HIVE.lower()].read_bytes(), script))
            volume.add(SYSTEM_HIVE, hive)
        stub = build_stub.build(work / "stub", cc, ld, objcopy, os.cpu_count() or 1)
        write_fat(fatten, work / "fat.img", work, stub, boot)
        write_ntfs(ntfsimg, work / "ntfs.img", work, volume,
                   tree / "image/data/filesecurity.txt", free_mb)
        print(f"image: writing {output}", flush=True)
        write_mbr_image(output, DISK_SIGNATURE, [(work / "fat.img", FAT_START, 0x0C),
                                                 (work / "ntfs.img", NTFS_START, 0x07)])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--libernt", type=Path, required=True,
                        help="LiberNT source tree, as prepared by build-libernt-ps4.sh")
    parser.add_argument("--build", type=Path,
                        help="its build folder; default: output-Clang-amd64-release in it")
    parser.add_argument("--package", type=Path, required=True,
                        help="driver package made by package-ps4-components.py")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--native-drvdb", action="store_true",
                        help="for a package without ps4gpu: keep LiberNT's GPU driver")
    parser.add_argument("--free-mb", type=int, default=1024)
    args = parser.parse_args()
    package = args.package.resolve()
    files = {path.relative_to(package).as_posix(): path
             for path in sorted((package / "Windows").rglob("*")) if path.is_file()}
    tree = args.libernt.resolve()
    build = (args.build or tree / "output-Clang-amd64-release").resolve()
    try:
        if not files:
            raise RuntimeError(f"no drivers in {package}")
        build_image(args.output, tree, build, files, native_drvdb=args.native_drvdb,
                    free_mb=args.free_mb)
    except (OSError, RuntimeError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
