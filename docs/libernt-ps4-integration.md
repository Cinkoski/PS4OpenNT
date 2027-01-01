# LiberNT SDK integration and build

## Pinned dependency

The integration uses LiberNT revision
`30a108fc2590f9ff8ee1ee7b3ba5e8e6d5388694`, stored in
`integration/libernt/LIBERNT_REVISION`.

LiberNT source is not modified for component builds. The SDK preparation step
clones or copies the pin into a disposable directory, verifies that it is
clean, configures Release outputs and exports headers, generated headers,
import libraries and host tools.

## SDK

SDK preparation runs LiberNT's `configure.sh`, which requires a RosBE
toolchain under `~/.local/opt/rosbe`. Install it with
`rosbe-unix-bootstrap.sh` from
[libernt-build-toolchain](https://github.com/LiberNT/libernt-build-toolchain).
Component builds use `clang` from `PATH` unless `LIBERNT_CLANG_ROOT` names
another LLVM root, for example `~/.local/opt/rosbe/llvm`. That root must also
provide `llvm-windres`, `llvm-dlltool` and `llvm-ar` in `bin/`.

```sh
./tools/prepare-libernt-sdk.py \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/libernt-<pinned-revision>" \
  --output "$PWD/out/libernt-sdk" \
  --arch amd64 \
  --arch i386
```

The resulting SDK roots are:

- `out/libernt-sdk/amd64`
- `out/libernt-sdk/i386`

The default SDK work directory is `out/libernt-<pinned-revision>/`. It is a
pin-owned build cache: the clean LiberNT checkout and configured Ninja trees
are reused until the pinned revision changes. SDK exports are skipped when the
existing manifest already matches the pin and the format of the SDK. Raise
`SDK_FORMAT` in `export-libernt-sdk.py`, `prepare-libernt-sdk.py` and `ps4nt.py`
when a change of these tools adds something that a component needs.

Each root is self-contained. Static archives are repacked as normal archives,
so a component link does not depend on object files left in a LiberNT build
tree.

## Standalone components

Configure a driver in its own directory:

```sh
cmake -S drivers/platform/ps4pci \
  -B out/components/ps4pci-amd64 \
  -G Ninja \
  -DLIBERNT_SDK_ROOT="$PWD/out/libernt-sdk/amd64"
cmake --build out/components/ps4pci-amd64
```

Build all drivers, or name the ones to build:

```sh
./tools/ps4nt.py build-drivers all
./tools/ps4nt.py build-drivers storahci ps4gpu
```

`ps4nt.py` prepares a missing SDK, builds both architectures as needed and
stages the package; see [build and deploy](build-and-deploy.md).

`package/components.json` is the source of truth for component source
directories, architectures, artifact names, INF files and package paths.
The package is staged under `out/libernt-<revision>/ps4nt/package/`; building
does not flash or deploy.
Component CMake/Ninja build directories are reused incrementally. CMake
reconfiguration is skipped while the SDK/WDK binding is unchanged, and package
restaging is skipped when every output hash and the component manifest still
match.

Build a Windows PnP driver payload separately; do not include the LiberNT
DXGKRNL/DXGMMS2 replacements:

```sh
./tools/build-ps4-components.py --arch amd64 --arch i386 \
  --component ps4gpu --component ps4d3d9 --component ps4d3d11 \
  --component ps4ogl --component ps4mft \
  --wdk-displib /path/to/Windows-Kits/Lib/<version>/km/x64/displib.lib
./tools/package-ps4-gpu-driver.py \
  --output "$PWD/out/ps4-gpu-driver"
```

The Windows package requires the Microsoft WDK `displib.lib`; the sibling
`BufferOverflowK.lib` and `ntoskrnl.lib` are linked from the same directory.
The WDK 28000 `displib` requires the revised WDDM 3.2 selector `0x11008`;
WDK-linked builds advertise that selector while retaining the same KMD table
layout, and LiberNT-private builds continue to advertise `0x11007`.
The post-link step marks the WDK CFG guard sections as readable so LiberNT
can map the complete image. The build records the displib SHA-256, and
packaging independently verifies the PE architecture, section access, imports,
forbidden runtime markers and artifact hashes with `objdump`.

`ps4gpu.inf` copies the AMD64 KMD and UMDs to `System32`, copies the PE32
UMDs to `SysWOW64`, and installs `ps4gpu.sys` in `System32\drivers`. The
payload is unsigned; for normal Windows 11 installation, supply the generated
`ps4gpu.cat` with `--catalog` after catalog generation and signing. The
`manifest.json` reports that no replacement OS graphics component is included.

Replacement system modules are source-owned here under `drivers/platform`,
`drivers/sdhci`, `drivers/ahci`, `drivers/usb-xhci`, `drivers/hdmi-audio` and
the WDDM folders in `drivers/gpu`. Their origin is recorded in
`drivers/ORIGIN.tsv`.

## Installing one driver

`package-ps4-components.py` also writes one folder per driver under
`out/package/Drivers/<id>/` with the INF, its binaries and a `README.txt`
naming the command and the drivers to install first. PnP drivers use
`pnputil /add-driver <inf> /install`. The StorPort, USBPort, DXGMMS2 and
DXGKRNL libraries have no devices and use `DefaultInstall` through
`rundll32 setupapi.dll,InstallHinfSection`. Reboot after installing. Firmware
is not included. Installation on a console has not been tested.

## Residual shared-system patch

HAL and NTOS contracts remain in the residual patch because they cannot be
replaced by an ordinary driver. DWM and Win32k/GDI are consumed unchanged from
the pinned LiberNT source and are excluded from the patch. PS4 D3D user-mode
runtime selection is deliberately absent. Prepare that base separately:

```sh
./tools/build-libernt-ps4.sh \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/residual-base"
```

`ps4nt.py build-system` runs this step itself. The default work directory is
`out/libernt-<pinned-revision>/`. The prepared checkout is reused while the pin
and the residual patch and source inputs are unchanged. When they change, only
the files that differ are rewritten, so the next system build stays incremental.

The unmodified HAL calibrates the TSC from the southbridge HPET, which the boot
stub (`boot/uefi/hpet.c`) describes in an ACPI table after checking its rate
against the EMC timer. The HPET is confirmed on Baikal only, so the patch keeps
the EMC measurement for Aeolia and Belize. Deploy this HAL together with the
stub, or the stub first: without the table a Baikal console has no calibrated
TSC.

Where nothing answers on the CMOS RTC ports, the stub says so in the ACPI FADT
(`IAPC_BOOT_ARCH`, "CMOS RTC Not Present"), and the HAL needs no patch for it:
it then ticks on the local APIC timer and has no time to offer. `pci.sys` sets
the date to 2026-01-01 UTC when it loads (`drivers/platform/ps4pci/ps4clock.c`).
This also needs the new stub: under an older one the HAL may wait for clock
interrupts that never come.

`pci.sys` also copies kernel debug prints to the southbridge UART
(`drivers/platform/ps4pci/ps4uart.c`), on every southbridge and with no debugger
enabled. Deploy `pci.sys` and the HAL together: with an older HAL every line
appears twice, with an older `pci.sys` none does.

`pci.sys` powers the console off and resets it through its EMC
(`drivers/platform/ps4pci/ps4emc.c`); HAL and NTOS have no code for it. It acts
when its root bus gets the S5 request, which is after all PCI devices and after
the volumes are written:

- A device that never completes its S5 request would hold up the kernel forever,
  so the kernel patch (`ntos/po/sleep.c`) goes on to the next device level after
  10 seconds. A warm restart needs this: it cannot go through the EMC.
- A driver that does not return from its S5 request still holds up the kernel.
  30 seconds after the last-chance shutdown notification, or 90 seconds for a warm
  restart, `pci.sys` sends the EMC request anyway: a reset if a device request or
  a warm restart already named one, otherwise a power-off.
- A warm restart claims the reset beforehand (`sdk/include/ps4/ps4coldreset.h`)
  and calls `pci.sys` for the cold reset if it fails.
- After a crash `pci.sys` only leaves the reset request in the mailbox, because
  the dump is written later. The stub names the doorbell of the mailbox as the
  ACPI reset register, which the unmodified HAL writes when it restarts.

Deploy the stub, `pci.sys` and the kernel with its HAL together. With an older
`pci.sys` this HAL cannot power off or restart the console; an older kernel with
this `pci.sys` performs a cold reset instead of a warm restart; an older stub
only loses the restart after a crash.

`residual-source-map.tsv` adds only the small runtime/boot exceptions required
by that patch. `tools/filter-libernt-patch.py --check` prevents a hunk for an
extracted driver or ABI from returning.

No PS4 UMD source is injected into `d3d9`, `d3d11` or `d3dumdrt`.
`001-libernt-ps4.patch` contains no DWM, Win32k or GDI hunks. D3D loader
selection, shader metadata, command-list capability and runtime callback
tables belong to the OS runtime or the standard PS4 UMD DDI, not to a
PS4-specific patch.

The stack also carries `006-libernt-ntfs-cache-writeback.patch` and
`007-libernt-ntfs-index-rollback.patch`, shared NTFS reliability fixes described in the [file map](../integration/libernt/FILE-MAP.md).
`008-libernt-advapi32-timezone-years.patch` adds an `advapi32.dll` export that
IL2CPP games import. `009-libernt-d3d11-class-linkage.patch` adds class linkage
to `d3d11.dll`, see [below](#class-linkage-in-d3d11dll).

The full image built by `ps4nt.py build-system` also lists the packaged PS4
user-mode PE files in the kernel-owned Code Integrity catalog. This needs no
patch: `integration/libernt/cmake/ps4-ci-catalog.cmake` is passed as
`CMAKE_PROJECT_REACTOS_INCLUDE` and appends them to the catalog inputs. DWM,
Win32k, GDI and other UI patches are not part of the PS4 integration and are
deliberately not applied.

### Class linkage in d3d11.dll

`native_linkage.inl` reads the `IFCE` chunk of a shader and registers its types
and instances by name with the `ID3D11ClassLinkage`. `*SetShader` turns the
instances into function table IDs and `D3D11DDIARG_POINTERDATA` and calls
`pfn*SetShaderWithIfaces`, the only DDI function that this needs. The tables
themselves are in the tokens that the driver gets at creation.

- A shader needs one fitting instance for each interface slot. Without them it
  gets disabled, as documented: the runtime binds no shader, and `*GetShader`
  returns none.
- `GetClassInstance` fails with `E_INVALIDARG` for a name or index that no shader
  of the linkage has. Before the first shader it accepts any name, because
  instances may be older than their shader. `CreateClassInstance` accepts any type
  for the same reason; an unknown one disables the shader.
- If two shaders of a linkage have the same instance in different places, each
  shader gets the place it was compiled with. `GetDesc` reports the first one.
- `*GetShader`, command lists, `FinishCommandList`, `ExecuteCommandList` and
  `SwapDeviceContextState` keep the instances.
- A malformed `IFCE` chunk fails with `E_INVALIDARG`, and a driver without the DDI
  function with `E_NOTIMPL`.

Microsoft does not document the error codes, nor what `*GetShader` does with an
array that is too short; this runtime fills it. `ps4d3d11.linkage_runtime` tests
this code on the host up to the driver calls, but not the state copies.

## UEFI

The main stub and each payload compile from their own directories:

```sh
make -C boot/uefi stub
make -C boot/uefi/ps4/hdmi
make -C boot/uefi/ps4/bridge-test
make -C boot/uefi/ps4/disp-test
make -C boot/uefi/ps4/diag
make -C boot/uefi/ps4/uart-test
```

Image and WIM targets consume `PS4_PACKAGE` and binaries produced by
`LIBERNT_BUILD`; they are packaging targets, not component source builds.
RAM and USB image builders share `boot/uefi/bundle/stage-wim-overlay.sh`. It
caches extraction of LiberNT image 2 under `out/wim-cache/<WIM-SHA256>/` and
copies that base into each disposable staging tree before PS4 overlays.

## Host tests

Prepare a symlinked source view over a residual LiberNT checkout, then run the
host suite from PS4OpenNT test sources:

```sh
./tools/prepare-ps4-test-view.py \
  --base-tree out/residual-base/LiberNT \
  --output out/host-test-view
./tools/test-libernt-ps4-host.sh out/host-test-view
```

The view exists only for tests that use historical LiberNT-relative paths.
It does not mutate the base checkout and is not used by production component
builds.

## Verification

Before packaging, verify the architecture, exports/imports, service names and
INF of every artifact. Component builds must also work after the original
LiberNT checkout is unavailable; only the staged SDK is a valid dependency.
See `SDK-BOUNDARY.md` for the residual-hunk admission policy.
