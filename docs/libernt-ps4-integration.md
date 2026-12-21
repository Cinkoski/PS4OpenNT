# LiberNT SDK integration and build

## Pinned dependency

The integration uses LiberNT revision
`379c37702c10fe4c26567f719a137feb33aadda4`, stored in
`integration/libernt/LIBERNT_REVISION`.

LiberNT source is not modified for component builds. The SDK preparation step
clones or copies the pin into a disposable directory, verifies that it is
clean, configures Release outputs and exports headers, generated headers,
import libraries and host tools.

## SDK

```sh
./tools/prepare-libernt-sdk.py \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/libernt-sdk-work" \
  --output "$PWD/out/libernt-sdk" \
  --arch amd64 \
  --arch i386
```

The resulting SDK roots are:

- `out/libernt-sdk/amd64`
- `out/libernt-sdk/i386`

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

Build the complete registered matrix:

```sh
./tools/build-ps4-components.py --arch amd64
./tools/build-ps4-components.py --arch i386
./tools/package-ps4-components.py
```

`package/components.json` is the source of truth for component source
directories, architectures, artifact names, INF files and package paths.
The output is staged under `out/package/` and does not flash or deploy.

Replacement system modules are source-owned here under `drivers/platform`,
`drivers/sdhci`, `drivers/ahci`, `drivers/usb-xhci`, `drivers/hdmi-audio` and
the WDDM folders in `drivers/gpu`. Their origin is recorded in
`drivers/ORIGIN.tsv`.

## Residual shared-system patch

HAL, NTOS, DWM, Win32k and selected user-mode runtime contracts remain in the
residual patch because they cannot be replaced by an ordinary driver. Prepare
that base separately:

```sh
./tools/build-libernt-ps4.sh --prepare-only \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/residual-base"
```

`residual-source-map.tsv` adds only the small runtime/boot exceptions required
by that patch. `tools/filter-libernt-patch.py --check` prevents a hunk for an
extracted driver or ABI from returning.

The supported residual stack also includes
`005-libernt-ps4-ci-catalog.patch`. It is limited to adding packaged PS4
user-mode PE files to the kernel-owned Code Integrity catalog when building
the full image. Composition, DWM, GDI brush and UI tuning patches are not
required for the PS4 boot contract and are deliberately not applied.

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
