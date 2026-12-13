# LiberNT integration and build

## Pinned dependency

The integration is based on LiberNT revision `1ade5009aa9b3f3d5735a828e712846a5befcaf9`. The exact revision is stored in `integration/libernt/LIBERNT_REVISION`.

`tools/build-libernt-ps4.sh` performs these operations in a new disposable directory:

1. Clone the selected LiberNT source and check out the pin.
2. Apply `integration/libernt/patches/001-libernt-ps4.patch`.
3. Copy the PS4-owned components according to `integration/libernt/source-map.tsv`.
4. Copy the small set of new integration files from `integration/libernt/overlay/`.
5. Configure an AMD64 Release build.
6. Build the PS4 targets, or the full `LiberNT.img`.

The script refuses an existing checkout directory. It never writes to the supplied source repository.
Pass `--prepare-only` to stop after applying the patch, source map, and overlay.

## Host requirements

Use Linux x86-64, Git, CMake, Ninja, Clang/RosBE, Flex, Bison, Python 3, `glslangValidator`, and the Python `mako`, `yaml`, and `packaging` modules. The full image also needs the tools and external source feeds required by LiberNT. A full image uses the LiberNT-packaged Mesa payload; this PS4 project builds the PS4-owned graphics modules from source.

## Build commands

```sh
# PS4 modules only
./tools/build-libernt-ps4.sh --driver-only \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/drivers"

# Prepare an integrated tree without building
./tools/build-libernt-ps4.sh --prepare-only \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/audit"

# Full AMD64 release image
./tools/build-libernt-ps4.sh \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/full"
```

The full output is below `<work-dir>/LiberNT/output-Clang-amd64-release/`. The command builds files only. It does not install, flash, deploy, or reboot.

## Component classes

| Class | Required | Notes |
| --- | --- | --- |
| Boot/HAL/PCI | Yes | Needed to reach and enumerate the PS4 hardware. |
| AHCI, USB/xHCI, SDHCI | Yes | Shared LiberNT drivers modified in-tree by the integration patch. |
| GPU, D3D11, OpenGL | Yes for accelerated graphics | PS4-owned engine and UMD sources plus minimal WDDM/VidMm lifetime contracts. |
| Baikal GbE, MT7668 Wi-Fi, Bluetooth | Device-specific | Can fail independently without blocking basic boot. Wi-Fi and GPU microcode are external inputs. |
| ICC/`ps4ctl` | Yes for monitoring and power tests | Keep fan and reset controls bounded by the driver safety checks. |
| HDAudio bridge | Optional until audio acceptance | Patches generic audio modules and the PS4 HDMI bridge path. |

## Integration map

The patch is intentionally the only modification source for retained existing
LiberNT files. New PS4-owned trees, private ABIs, UVD backends, diagnostics,
and driver-owned libraries are copied from their dedicated directories.
`source-map.tsv` records their destinations. Parent CMake registration,
unavoidable platform integration, and generic WDDM/VidMm contracts remain in
the patch.

`patch-audit.tsv` classifies every patched file by ownership and proposed
destination. Regenerate it with `tools/audit-libernt-patch.py` whenever the
integration patch changes, and run `tools/audit-libernt-patch.py --check` in
validation. A retained PS4-specific change in a shared LiberNT file must have
an explicit reason that the existing driver/system contract cannot implement
the behavior. See `integration/libernt/PATCH-BOUNDARY.md` for the retention and
reintroduction rules.

## Verification

After a build, verify that the output contains `pci.sys`, `usbxhci.sys`, `sdbus.sys`, `storport.sys`, `storahci.sys`, `ps4gbe.sys`, `mt7668.sys`, `btmtksdio.sys`, `ps4icc.sys`, `ps4gpu.sys`, `hdaudbus.sys`, `hdaudio.sys`, `ps4d3d11.dll`, `ps4ogl.dll`, and `ps4ctl.exe`. Check the generated image manifest and INF registration, not just the standalone binaries.

## Rollback model

Deployment tooling is deliberately separate from building. A real-media deployment must first record hashes and backups, stage a complete set, validate every file, and only then switch the active set. Kernel, driver and catalog/library files are one atomic set; never activate a partial combination. Hardware reboot and restore procedures are in `docs/testing/hardware.md`.

