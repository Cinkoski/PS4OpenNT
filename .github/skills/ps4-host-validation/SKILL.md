---
name: ps4-host-validation
description: Select and run the narrowest host or emulator validation for PS4OpenNT changes. Use for shader, ISA, GPU, GART, SDMA, VidMm, USB, StorAHCI, DXVA, LAN deployment, boot stub, or regression-test work.
---

# PS4 Host Validation

## When to use

Use this skill after source changes that need offline or emulator verification:

- DXBC or GLSL-to-GCN compiler and shader lowering;
- GFX7 packet, register, command, or ISA changes;
- WDDM, GPUVA, GART, SDMA, or VidMm changes;
- DXVA, UVD, MFT, or NV12 processing;
- USB, StorAHCI, storage, or boot stub behavior;
- host LAN and deployment tooling.

## Preflight

1. Identify the owning subsystem and the exact changed files.
2. Read the narrowest relevant plan or status document and the test instructions.
3. Prepare the residual LiberNT test view only when the suite requires historical LiberNT-relative paths.
4. Use the narrowest first selector; escalate only when a lower-level result cannot cover the change.
5. Distinguish host pass, emulator pass, simulated console state, and physical console evidence.

## LiberNT host suite

For tests that use the symlinked source view:

```sh
./tools/prepare-ps4-test-view.py \
  --base-tree out/residual-base/LiberNT \
  --output out/host-test-view

./tools/test-libernt-ps4-host.sh out/host-test-view
```

The script builds host tests and runs the registered PS4/DXGKRNL/DXVA/StorAHCI/USB selection. It calls `check-libernt-latest.py`, so first fix any latest-test or view mismatch it reports.

Use the narrowest regex first only when a test runner supports direct filtering. The suite regex from `test-libernt-ps4-host.sh` is the aggregate baseline, not a guarantee that every subsystem passed.

## Change-based routing

| Change | Minimum offline validation |
|---|---|
| DXBC lowering or GFX packets/registers/commands | Relevant `ps4d3d11.*`, DXBC/GCN, packet, register, and LLVM MC tests |
| GLSL lowering or linked shaders | Relevant `ps4ogl.*`, GLSL/GCN semantic tests, and ASan/UBSan if the harness supports it |
| Shader, compiler, ISA, or instruction encoding | Host semantic or encoding tests; use independent reference values where available |
| WDDM, GPUVA, GART, SDMA, VidMm, or residency | GPU DMA, GART/MDL, VidMm, DMA retirement, memory-copy, and residency tests |
| DXVA2 or H.264 transport | NV12 copy, processing-result, H.264 vector, firmware-fixture, and PS4 video tests |
| USB or StorAHCI | StorAHCI transfer, USB controller, hub, storage, and timer/locking regressions |
| Boot stub or UEFI | Clean boot-test copy and the unit suite; run UBSan-only if ASan teardown fails |
| LAN/deployment tools | Python unittest selection with temporary/mock devices |

## Shader and ISA checks

Run shader and ISA checks after DXBC-to-GCN lowering, GLSL lowering, packet layout, register assignment, or command-generation changes. Prefer the existing `test-dxbc-gcn`, `test-glsl-gcn`, semantic, and CTest targets instead of inventing a substitute.

Example GPU host setup:

```sh
export CCACHE_DISABLE=1
cmake -S submodules/host-tests -B output-Clang-amd64-release/host-tests -G Ninja \
  -DBUILD_TESTING=ON -DCMAKE_C_COMPILER=/usr/bin/cc
cmake --build output-Clang-amd64-release/host-tests
ctest --test-dir output-Clang-amd64-release/host-tests --output-on-failure
```

Use CTest filtering only to narrow a known test, then report the full selected suite result separately.

## Boot emulator and stub checks

Prepare a clean test copy rather than running directly from generated source:

```sh
mkdir -p out/boot-tests
cp -a boot/uefi/. out/boot-tests/
cp -a tests/emulator out/boot-tests/test

ISO=/path/to/libernt-boot-input \
  make -C out/boot-tests unit -j"$(nproc)"
```

For ASan teardown failures:

```sh
UNIT_SANITIZERS=-fsanitize=undefined \
ISO=/path/to/libernt-boot-input \
  make -C out/boot-tests unit -j1
```

Run the QEMU suite only when the required QEMU/KVM tools are available. An emulator pass does not qualify a real PS4 display, bridge, audio, or warmboot path.

## LAN and deployment tool checks

Use temporary directories and mocked devices:

```sh
(cd tools/deploy && python3 -m unittest -v \
  test-deploy-system.py \
  test-deploy-live-system.py)
cd tests/hardware/ps4-lan
python3 -m unittest -v \
  vidmm-animation-probe-test.py \
  vidmm-run-test.py \
  check-vidmm-sdma-ram-test.py
```

A deployment test must not write a real disk. The live-update helper refuses FAT boot or SSD kernel/HAL changes; those remain offline cases.

## GPU package verification

When a GPU package manifest is part of the change:

```sh
./tools/ps4gpu-package-manifest.py write \
  --model 9923 \
  --components-manifest out/components/manifest.json \
  --package-root out/package \
  --firmware-root <external-firmware-directory> \
  --firmware <external-firmware-directory>/<file> \
  --require-firmware \
  --output out/package/gpu-manifest.json

./tools/ps4gpu-package-manifest.py verify \
  --manifest out/package/gpu-manifest.json \
  --package-root out/package
```

Manifest verification proves artifact size and hash agreement only. It does not prove console behavior.

## Evidence

Report:

- exact command and test selector;
- pass/fail/skip counts;
- expected skips and why they are expected;
- sanitizer used;
- LiberNT revision and source state;
- component and package hashes;
- any unavailable or unperformed gate.

Do not represent host or emulator success as hardware qualification.

## Reference documents

- [Host tests](../../../docs/testing/host.md)
- [Emulator and stub tests](../../../docs/testing/emulator.md)
- [LiberNT SDK integration and build](../../../docs/libernt-ps4-integration.md)
- [Export validation](../../../docs/testing/validation-log.md)
- [GPU implementation plan](../../../docs/ps4-gpu/README.md)
