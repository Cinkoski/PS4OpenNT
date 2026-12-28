---
name: ps4-libernt-build
description: Build, package, or audit PS4OpenNT components against a staged LiberNT SDK or residual LiberNT base. Use for SDK preparation, standalone component builds, residual patches, GPU WDK packages, package manifests, or integration-boundary audits.
---

# PS4 LiberNT Build

## When to use

Use this skill for source preparation and build work involving LiberNT:

- preparing an SDK from the pinned LiberNT revision;
- configuring or building standalone PS4 components;
- packaging an AMD64 or i386 component matrix;
- building the PS4 GPU KMD/UMD package;
- preparing or validating the residual LiberNT base and patch stack;
- checking that components remain outside a LiberNT source tree.

## Preflight

1. Confirm that the repository root is the current PS4OpenNT worktree.
2. Read `integration/libernt/LIBERNT_REVISION` and the pinned revision records.
3. Read `integration/libernt/SDK-BOUNDARY.md`, `package/components.json`, and `docs/libernt-ps4-integration.md` before changing integration behavior.
4. Identify whether the requested operation is:
   - an SDK and standalone component build;
   - a residual LiberNT base build;
   - a PS4 GPU WDK build; or
   - an integration audit.
5. Record the LiberNT source location. It must be a clean checkout at the pinned revision for SDK preparation.
6. Do not copy normal components or UMD sources into a LiberNT checkout.

## SDK and standalone components

Prepare the SDK when `out/libernt-sdk/<arch>/manifest.json` is missing or stale:

```sh
./tools/prepare-libernt-sdk.py \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/libernt-sdk-work" \
  --output "$PWD/out/libernt-sdk" \
  --arch amd64 \
  --arch i386
```

Build all drivers, or name the ones to build (a missing SDK is prepared automatically):

```sh
./tools/ps4nt.py build-drivers all
./tools/ps4nt.py build-drivers ps4gpu ps4d3d11 --fresh
```

Build a complete system with `./tools/ps4nt.py build-system all --format img`. See [build and deploy](../../../docs/build-and-deploy.md).

The build script reads `package/components.json` for source directories, architectures, artifacts, INF files, and install paths. The staged package belongs under `out/libernt-<revision>/ps4nt/package/`; packaging does not flash or deploy it.

## PS4 GPU WDK build

For the Windows PnP GPU payload, build KMD and UMD components with matching AMD64/i386 selections and an explicit WDK `displib.lib`:

```sh
./tools/build-ps4-components.py --arch amd64 --arch i386 \
  --component ps4gpu --component ps4d3d9 --component ps4d3d11 \
  --component ps4ogl --component ps4mft \
  --wdk-displib /path/to/Windows-Kits/Lib/<version>/km/x64/displib.lib

./tools/package-ps4-gpu-driver.py \
  --output "$PWD/out/ps4-gpu-driver"
```

Do not include `dxgkrnl.sys` or `dxgmms2.sys` in the WDK-linked PS4 GPU payload. Keep the LiberNT-private build separate. Preserve the WDK runtime selector and PE guard rules described in the integration documentation.

## Residual LiberNT base

Prepare the residual base, not ordinary standalone components, only for HAL/NTOS or a shared contract that cannot be replaced by a standalone module:

```sh
./tools/build-libernt-ps4.sh \
  --libernt-source /path/to/LiberNT \
  --work-dir "$PWD/out/residual-base"
```

For a complete system image, use `./tools/ps4nt.py build-system`.

Before applying or retaining a residual hunk:

1. Reproduce the failure against the unmodified pinned LiberNT source.
2. Attempt a local driver, public DDI, or package solution first.
3. Require an independent regression test or an explicit reason that no standalone replacement is valid.
4. Update `integration/libernt/patch-audit.tsv` when the patch ownership or retention rationale changes.
5. Keep DWM, Win32k/GDI, UI code, and normal PS4-owned components out of `001-libernt-ps4.patch`.
6. Treat `001-libernt-ps4.patch` and the NTFS patches listed in `integration/libernt/FILE-MAP.md` as the only supported residual patches unless the repository has an explicitly approved new exception. The Code Integrity catalog entries come from `integration/libernt/cmake/ps4-ci-catalog.cmake`, not from a patch.

## Verification

Run the smallest complete checks that cover the change:

```sh
python3 tools/filter-libernt-patch.py --check
python3 tools/audit-libernt-patch.py --check
python3 tools/audit-standalone-boundary.py
```

For a component or package change, also verify:

- the source/build entrypoint exists;
- every requested architecture is selected explicitly;
- PE architecture and required exports/imports are valid;
- INF and install paths match `package/components.json`;
- package hashes match `out/components/manifest.json`;
- a rebuilt component works with only the staged SDK, not the original LiberNT checkout;
- host tests cover changed GFX, shader, residency, USB, or storage behavior.

Record build output paths, SHA-256 values, architecture, LiberNT revision, WDK selector/displib when applicable, and skipped or unavailable validation.

Do not claim console, feature-level, firmware, or deployment qualification from a build alone.

## Reference documents

- [LiberNT integration and build](../../../docs/libernt-ps4-integration.md)
- [LiberNT SDK boundary](../../../integration/libernt/SDK-BOUNDARY.md)
- [LiberNT file map](../../../integration/libernt/FILE-MAP.md)
- [Known integration issues](../../../docs/libernt-known-issues.md)
- [Export validation](../../../docs/testing/validation-log.md)
