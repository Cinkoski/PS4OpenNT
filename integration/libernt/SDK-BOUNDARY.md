# LiberNT patch boundary

## Purpose

The PS4 integration keeps LiberNT as a system implementation, not as a place
to carry PS4 device policy. A change belongs in the LiberNT patch only when it
passes one of these tests:

1. It implements a system-owned contract: PnP, PCI enumeration, HAL time,
   shutdown ordering, process lifetime, allocation residency, or a public API.
2. It is a generic defect with a reproduction that is not specific to a PS4
   driver.
3. It is the smallest registration or capability bridge needed to load a
   PS4-owned component.

An existing NVIDIA or AMD driver proves that an ordinary driver can use the
base WDDM contract. It does not prove that every WDDM path is correct. A
retained WDDM change must therefore cover one of the exact lifetime, paging,
residency, or recovery paths exercised by PS4 and must have a host regression
test. Device policy belongs in PS4GPU even when it is used by the same path.

## Moved into PS4-owned sources

- SoftGPU platform engine: `drivers/gpu/ps4softgpu/`
- GPU KMD/UMD ABI: `drivers/gpu/include/ps4_wddm_3d.h`
- PS4 UVD runtime implementation: `drivers/gpu/ps4d3d11/ps4d3d11.c`
- ICC control ABI: `drivers/icc/include/ps4icc.h`
- PS4 diagnostics and LiberNT-integrated tests: `tests/libernt/`
- PS4 GPU design notes: `docs/ps4-gpu/`
- Software-volume contract: `integration/libernt/overlay/`

These areas are copied through `source-map.tsv` or `overlay/` instead of being
stored as additions to `001-libernt-ps4.patch`.

## Removed as unnecessary for PS4 integration

The integration no longer patches the following shared runtime areas:

- D3D8 and the disabled XPDDM/DirectDraw D3D9 implementation
- DXGI and the legacy DirectComposition HWND ABI
- WineD3D
- WineGStreamer
- the legacy SoftGPU/FFmpeg video path
- vkd3d shader compilation
- D3D UMD runtime status translation
- Win32k keyboard/window-snap behavior
- Bluetooth LE profile behavior

The full host suite still passes after removing those patches.

## Retained in LiberNT

### PS4 platform boundary

PCI synthetic topology, HAL timer/restart behavior, SD/USB/StorPort controller
behavior, and NTOS warmboot shutdown stay in LiberNT. A normal function driver
cannot own PnP enumeration, system clock selection, or the final handoff after
device teardown. All such changes must be capability-, hardware-ID-, or
platform-gated.

Examples of required gates:

- AMD Family 16h `1.6 GHz` fallback requires a confirmed Sony southbridge.
- StorPort accepts no interrupt only when the miniport sets the polled-adapter
  capability.
- SDIO fallback dispatch is used only after a failed CCCR read.
- Shared PCI command state is merged across the virtual PS4 functions.

### WDDM and VidMm

The remaining WDDM/VidMm changes own process teardown, allocation residency,
GPUVA mapping lifetime, paging result ownership, engine recovery, and safe reuse
of memory. PS4GPU owns ring pressure, SDMA/GART transfer policy, native
page-table content, root locking, and the PS4 3 MiB direct-upload limit.

The existing vendor drivers do not authorize moving kernel memory lifetime
into a miniport. A WDDM fix remains only while:

- a host test reproduces the lifetime or recovery failure;
- the PS4 miniport cannot safely implement it with the existing DDI; and
- the behavior is generic to the WDDM contract rather than named PS4 policy.

### User-mode bridge

D3D11 contains only an optional linkage bridge. The PS4 UVD implementation is
PS4-owned, and PS4KMT policies are not generic runtime defaults. Audio retains
a generic software-volume contract; the PS4 HDA controller and codec behavior
remain hardware gated.

The active Wine D3D9 runtime contains one PS4-specific dispatch bridge: it
queries the DX9 UMD slot and hands the adapter to `ps4d3d9.dll` before
WineD3D is initialized. A registered `ps4d3d9.dll` that cannot load or open
fails explicitly; it never falls through to an apparent software or WineD3D
hardware result.

## Reintroducing a shared patch

Before adding a hunk to `001-libernt-ps4.patch`:

1. Reproduce the failure on the pinned, unmodified LiberNT tree.
2. Confirm whether the failure can be solved through an existing DDI or
   capability.
3. Add the smallest driver-side fix first.
4. If a system fix is required, add a regression test independent of PS4 where
   the contract is system-owned.
5. Regenerate `patch-audit.tsv`.
6. Verify `--prepare-only`, host tests, and the affected driver build.

Do not use “the PS4 driver is different” as the sole rationale for changing
shared runtime or kernel behavior.
