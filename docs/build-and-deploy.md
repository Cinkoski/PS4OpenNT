# Build and deploy with one script

`tools/ps4nt.py` builds drivers and complete LiberNT systems and puts them on a
disk. It drives the existing tools and needs only Python's standard library.
It runs on Linux. On Windows it can [build the drivers](#building-drivers-on-windows)
and [write a ready image](#deploying-on-windows).
Every subcommand except `list` accepts `--dry-run`.

```sh
./tools/ps4nt.py list                                          # driver names
./tools/ps4nt.py build-drivers storahci                        # one driver
./tools/ps4nt.py build-drivers all                             # all drivers
./tools/ps4nt.py build-system all --format img                 # PS4 disk image
./tools/ps4nt.py build-system ps4gpu --format iso              # PC/VM medium
sudo ./tools/ps4nt.py deploy-drivers storahci --target /dev/sdb2
sudo ./tools/ps4nt.py deploy-drivers all --target /dev/sdb2
sudo ./tools/ps4nt.py deploy-system all --disk /dev/sdb        # erases the disk
sudo ./tools/ps4nt.py deploy-system --image out/images/LiberNT-ps4.img --disk /dev/sdb
```

Drivers are named by package or by component from `package/components.json`.
The build needs the RosBE Clang toolchain (`LIBERNT_CLANG_ROOT`), and an IMG
also needs `ld.lld` and `llvm-objcopy`.
Under `sudo`, builds still run as the user who called it.

## Building

`build-drivers` builds exactly the named drivers. The other commands also add
the drivers they depend on, and an IMG always receives the boot-critical
drivers, since a PS4 cannot reach its disk without them. `--exact` turns both
off.

Results of `build-system` are `out/images/LiberNT-ps4.img` and
`LiberNT-ps4.iso`. **A PS4 needs the IMG.** The ISO boots PCs and virtual
machines only: the PS4 loader reads a kernel and initramfs from a FAT volume.
Extra LiberNT options go through `--configure-arg`, for example
`--configure-arg=--no-feeds-update`.

Firmware is not in the repository, and an IMG builds without it. The drivers
read it from `C:\FW`: after writing the IMG to a disk, copy the files there,
named as in [its README](../boot/uefi/bundle/FW-README.txt). To put them in the
IMG instead, set `AMDGPU_FW`, `MT7668_FW` and `MT7668_BT_FW` to the folders
holding them. Without firmware the CPU draws the desktop, and Wi-Fi and
Bluetooth stay unavailable. An IMG has no SSH server; the LAN
tools need media prepared as described in [hardware testing](testing/hardware.md).

### Building drivers on Windows

`build-drivers` runs natively, without WSL, a virtual machine, MSYS2, Cygwin or
Visual Studio. `build-system` still needs Linux. Install once:

1. [Git for Windows](https://git-scm.com) and Python 3.12 or later, then the
   packages LiberNT needs:

   ```powershell
   python -m pip install mako pyyaml packaging
   ```

2. RosBE, the toolchain of LiberNT, with `rosbe.exe` from its
   [releases](https://github.com/LiberNT/libernt-build-toolchain/releases).
   `rosbe enable` is not needed.

   ```powershell
   $env:ROSBE_RELEASE_REPO = "LiberNT/libernt-build-toolchain"
   $env:ROSBE_DISABLE_ATTESTATION = "1"
   .\rosbe.exe install
   ```

   The build finds it in `%LOCALAPPDATA%\RosBE`; `ROSBE_ROOT` names another
   folder. The tested version is 20261015.
3. Long paths, in a terminal started with **Run as administrator**:

   ```powershell
   Set-ItemProperty HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem LongPathsEnabled 1
   ```

Then build from any terminal:

```powershell
python tools\ps4nt.py doctor              # names what is missing
python tools\ps4nt.py build-drivers all
```

Clone to a short path without spaces, such as `C:\src\PS4OpenNT`, or pass a short
`--work-dir`; some of the tools fail on paths over 260 characters. Excluding the
folder from Windows Defender makes the build faster. The results are in
`out\l-<revision>\ps4nt\package`.

The build replaces `PATH` for its own processes, so other compilers on the PC do
not affect it. The [Windows workflow](../.github/workflows/windows-build.yml)
builds all drivers when a pull request changes the build tools and keeps them for
7 days. Nobody has yet tested drivers built on Windows on a PS4.

## Build caches

A second build on the same machine reuses the SDK in `out/libernt-sdk/`, the
driver build folders, the patched LiberNT checkout with its Ninja tree and the
extracted WIM, all under `out/`. In a test on 4 cores the first system build
took about 1 h 50 min and a rebuild about 4 minutes. Changing a residual
source recompiles what depends on it. Deleting `out/`, changing the pinned
revision or building in another clone starts over.

## Images from pull requests

The [boot image workflow](../.github/workflows/boot-image.yml) runs
`build-system all --format img` for every pull request. Download the image from
the `LiberNT-ps4-img-<commit>` artifact of the run; it is kept for 7 days and
contains no firmware.
For a pull request, `<commit>` is GitHub's merge of the branch into its base.

A run reuses the toolchain, the LiberNT SDK and compiler results (ccache), but no
build trees. Pull requests read the caches saved on `main`, so the first build on
`main` has to finish before they become fast. Changing
`integration/libernt/LIBERNT_REVISION` or the scripts that prepare the SDK makes
the next build slow, and so does changing a header that most of LiberNT includes.
On a 4-core machine the SDK took 6 minutes and the first image build 66 minutes;
with a full ccache and no build tree the image build took under 4 minutes.
Failures and build times are shown as annotations on the run, and the full logs
of a failed run are in its `build-logs` artifact.

## Deploying drivers to an NTFS volume

`deploy-drivers` works offline: shut the console down and attach its disk to a
Linux PC. The target is a partition, a whole disk or a mount point. The script
saves every file it replaces, verifies what it wrote and puts the old files
back if a write fails.

```sh
sudo ./tools/ps4nt.py restore-drivers out/driver-backups/<backup> --target /dev/sdb2
```

- **One boot activates the drivers.** The loader and kernel read the new files
  directly. A second boot matters only when files are swapped on the running
  system, where the rename happens after its drivers have loaded.
- **No manifest approval or catalog is needed for drivers.** Replaced user-mode
  DLLs are missing from the catalog compiled into `ntoskrnl.exe`. They load
  normally, except in processes that accept only Microsoft-signed images.
- **A changed kernel, HAL or system DLL is different.** Those belong together,
  so use `deploy-system` or `tests/hardware/ps4-lan/deploy-system.py`.
- A device that had no driver before may need its INF installed once with
  `pnputil` or Device Manager. Updating an installed driver does not.

## Deploying a complete system

`deploy-system` erases the disk, writes the image, reads it back and grows the
NTFS partition to the end of the disk. It always refuses a disk that holds a
mounted system volume, swap, LVM, RAID or encrypted volume. It also refuses a
disk that is not on USB unless `--allow-internal` is given, and asks for
confirmation unless `--yes` is given. It checks that the disk is still the same
device after a long build. Run it with `--dry-run` first: it makes all these
checks and prints what would be erased, but writes nothing.

`--image` also accepts the ZIP of an image artifact downloaded from GitHub
Actions. The ZIP must hold exactly one `.img`. It is extracted to a temporary
folder next to the ZIP, which needs the space, and removed afterwards.

For qualification media, pin the disk with `--serial` and use the stable
`/dev/disk/by-id/` path. If the image comes with a `build-known_hosts` file,
copy it to `~/.ssh/ps4-libernt/` so that SSH accepts the new host key.

```sh
sudo ./tools/ps4nt.py deploy-system --image <image> \
  --disk /dev/disk/by-id/<exact-device> --serial <serial> --dry-run
```

### Deploying on Windows

Windows 10 1703 or later can write a ready IMG or its ZIP; building one needs
Linux. Find the number of the disk with `Get-Disk`, then use a terminal started
with **Run as administrator** (Python 3.9 or later):

```powershell
py tools\ps4nt.py deploy-system --image LiberNT-ps4.zip --disk 2 --dry-run
py tools\ps4nt.py deploy-system --image LiberNT-ps4.zip --disk 2
```

`--disk` also takes `\\.\PhysicalDrive2`, and `--serial` compares with the serial
number that `Get-Disk` shows. The checks match those on Linux, with these
differences:

- The disk of the running Windows, a disk with a page file, an offline disk and
  a disk with a volume that spans several disks are always refused.
- Close Explorer windows and programs that use the disk. The script locks all
  its volumes first and writes nothing if one is still in use.
- Only one LiberNT disk may be connected. All images have the same MBR disk
  signature, which the boot configuration refers to, and Windows changes the
  signature of one of two equal disks.
- Eject the disk in Windows before disconnecting it.
