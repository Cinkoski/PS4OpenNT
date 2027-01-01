# LiberNT SDK boundary

## Purpose

LiberNT is the public SDK and base operating system for PS4OpenNT. PS4-owned
drivers, user-mode modules, UEFI stubs and replacement system drivers are
built from this repository and are never copied into a LiberNT source tree.

The residual patch is an exception for code that must execute inside a shared
LiberNT subsystem or kernel boundary. It may not carry PS4-owned drivers,
device policy, package registration, tests or ABI headers that a local module
can compile directly.

## Standalone component rule

A normal component must:

1. configure with `cmake -S <component>` or `make -C <component>`;
2. consume only a staged LiberNT SDK from `out/libernt-sdk/<arch>`;
3. produce output in the caller's build directory;
4. list its binary, INF and install path in `package/components.json`;
5. avoid `REACTOS_SOURCE_DIR`, in-tree source injection and LiberNT-private
   source paths.

`tests/hardware/ps4wined3d11test` compiles Wine's `d3d11.c`. It follows the same
rule: the export copies this file to `tests/d3d11` of the SDK.

PS4 GPU components additionally have a runtime boundary:

1. user-mode drivers use their own `DllMain` and standard UMD exports
   (`OpenAdapter`, `OpenAdapter10`, `OpenAdapter10_2`);
2. they do not load `d3dumdrt.dll`, require host-product checks, or export
   runtime-selection callbacks consumed by a patched D3D frontend;
3. the miniport uses the public WDDM DDI and communicates with its own UMD
   through standard runtime callbacks or a KMD-private escape;
4. `dxgkrnl.sys`, `dxgmms2.sys`, D3D runtimes and DWM are operating-system
   components, not part of the PS4 GPU driver contract.

Optional LiberNT build and scheduling extensions are queried through
`DxgkDdiQueryInterface` and must degrade to `STATUS_NOT_SUPPORTED` without
changing the standard submission, paging or presentation path.

The shared CMake implementation is in `cmake/Ps4OpenNT.cmake`. LiberNT SDK
export is performed by `tools/prepare-libernt-sdk.py`; this step requires a
clean checkout at `LIBERNT_REVISION`.

## Extracted binary modules

`integration/libernt/extracted-modules.tsv` records all replaced LiberNT
modules. Their complete dependency-closed source now lives in PS4OpenNT:

- PCI and SD bus;
- StorPort and StorAHCI;
- USBPort, xHCI, USB hub and USB storage;
- HDA bus and HDA codec;
- DXGMMS2 and DXGKRNL.

`drivers/ORIGIN.tsv` records the source module, LiberNT revision and the
license scope inherited from each file.

## Residual patch rule

A hunk may remain in `001-libernt-ps4.patch` only when:

1. the contract belongs to HAL, NTOS or another non-UI shared runtime;
2. a public SDK DDI cannot express the behavior;
3. the full output binary cannot be replaced by a standalone module;
4. an independent regression test demonstrates the system-owned failure;
5. the hunk is capability- or hardware-gated;
6. the owning hunk has an explicit removal trigger.

DWM and Win32k/GDI are explicitly outside this exception and must be consumed
unchanged from the pinned LiberNT source.

Reintroducing a shared hunk requires:

1. reproduction against the unmodified pin;
2. attempted solution in a local driver, DDI or package;
3. standalone component proof or an explanation why no replacement is valid;
4. updated `patch-audit.tsv`;
5. residual preparation, host tests and the affected base target build.

`residual-source-map.tsv` is limited to source needed by residual core/runtime
contracts and contains no normal component tree. The old `source-map.tsv` and
`overlay/` mechanism are intentionally removed.

## Validation

`tools/build-ps4-components.py` is the supported component matrix. It builds
AMD64 drivers and AMD64/i386 user modules without patching LiberNT. Host tests
run through a symlinked source view prepared by
`tools/prepare-ps4-test-view.py`; production components are never copied into
that view's LiberNT checkout.

`tools/build-libernt-ps4.sh --prepare-only` validates only the residual base.
Full component packaging is a separate step and is produced from
`package/components.json`.
