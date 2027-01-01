---
name: ps4-gpu-qualification
description: Plan and validate PS4 GPU, WDDM, D3D, OpenGL, residency, presentation, or UVD work. Use for graphics API changes, FL capability gates, DMA or VidMm qualification, console evidence, or separating host tests from physical PS4 acceptance.
---

# PS4 GPU Qualification

## When to use

Use this skill for changes involving:

- PS4 GPU KMD, dxgkrnl/dxgmms2, P43D, GFX/sDMA, WDDM, or GPUVA;
- D3D9, D3D10/10.1/D3D11, DXGI, DWM, or OpenGL/WGL;
- shader lowering and compiler regressions;
- private VRAM residency, eviction, transfer, or animation behavior;
- UVD/DXVA2/D3D11 Video/MFT decode work;
- presentation, TDR, quiescence, warmboot, or VBlank evidence.

## Evidence discipline

Keep these evidence classes separate:

1. source implementation present;
2. host fixture or semantic test passed;
3. emulator or stub test passed;
4. a single process or binary path passed on hardware;
5. the same coherent SYS/UMD/runtime candidate passed on an exact PS4 model;
6. a Windows 11 or second-model comparison passed.

A build, shader encoding, create-device success, API enumeration, or log entry is not complete hardware qualification.

For every GPU change, freeze one coherent candidate and record:

- LiberNT revision;
- source commit or dirty-worktree state;
- PS4 model and board/device revision;
- miniport hash;
- dxgkrnl/dxgmms2 hashes if changed or paired;
- UMD/ICD/MFT/runtime hashes;
- AMD64 and i386/PE32 hashes separately;
- activation method and rollback state;
- exact test or probe used.

Do not mix an old SYS, a new UMD, or old private P43D layout unless the compatibility is explicitly part of the test.

## Route by subsystem

| Area | Primary references | Qualification boundary |
|---|---|---|
| D3D9/DirectDraw 7–9 | `docs/ps4-gpu/dx7-9.md` | Native UMD vs. WineD3D fallback; AMD64 vs. WoW64; test pixels and reset/Ex behavior separately |
| D3D10/10.1/11/DXGI | `docs/ps4-gpu/dx10-11.md` | Public FL and private P43D capabilities are separate; FL 11 remains gated |
| OpenGL/WGL | `docs/ps4-gpu/opengl.md` | GL 1.1 is not GL 2.x/3.x; WGL, presentation, geometry/SO, and hardware context gates remain separate |
| Residency | `docs/plans/gpu-memory-residency.md` | Require byte-exact restoration, bounded latency, and safe fence/quiescence behavior |
| Presentation and DWM | `docs/plans/graphics-apis.md` | Separate draw, Present1, residency, DWM composition, and GPU-process restart |
| UVD/DXVA/video | `docs/plans/video-decode.md`, `docs/ps4-gpu/video.md` | Decode only after actual engine execution and byte/bitstream evidence; firmware remains external |
| Overall GPU status | `drivers/gpu/PLAN.md`, `drivers/gpu/STATUS.md` | Keep known open defects and model scope explicit |

## D3D11 feature gates

Do not raise the advertised FL 11.0 level because the UMD compiled or a private P43D path exists. Before `PS4D3D11_ADVERTISE_FEATURE_LEVEL_11` can change:

- GS, SO, DrawAuto, and P43D capability probes must pass;
- HS/DS, tessellation factors, patch constants, and arbitrary CS/system linkage must be qualified;
- MSAA storage, resolve, quality, and required format combinations must pass;
- graphics UAV, MRT, predication, query, statistics, and timestamp/disjoint behavior must pass;
- AMD64 and WoW64 must be tested as separate paths;
- the matched candidate must pass console and reference comparisons;
- host, console, and Windows 11 comparisons must not be confused.

Public reporting currently remains limited until the complete gates pass. `CreateDevice` success or a DDI number alone does not raise an FL claim.

## OpenGL gates

Keep WGL and OpenGL profile reporting separate:

- GL 1.1 qualification does not imply 2.0–3.3 contexts;
- geometry shaders, transform feedback, and their queries must execute before raising the 3.2/3.3 gate;
- WGL swap pacing, sharing, draw/read DCs, and real physical frame timing need independent evidence;
- app-local ICD or WineD3D paths are not a system-ICD qualification;
- AMD64 and PE32/WoW64 modules must be checked separately.

## Residency and presentation

For residency or presentation changes:

1. Freeze miniport, dxgkrnl/dxgmms2, UMD, runtime, and process pair.
2. Run GART/MDL, DMA retirement, GPUVA, and byte-preserving copy tests.
3. Reproduce Chrome/Steam/ DWM timing with exact process and runtime versions.
4. Separate render, Present1, residency pin, transfer, and composition latency.
5. Inspect GPU faults, TDRs, invalidations, pending fences, and ring ownership.
6. Test cancellation, reset, TDR, and recovery in host fixtures before console qualification.
7. Require no lost data, no unbounded stall, and no GPU process exit for the agreed sustained test.

Never use a 2D or DWM pixel pass as proof of 3D feature conformance.

## Video and firmware

For UVD or DXVA/MFT work (the tree has no VCE encoder, see `docs/ps4-gpu/vce.md`):

1. Identify the exact Liverpool/Gladius and board/IP revision.
2. Verify that the firmware is legally cleared and supplied externally.
3. Keep firmware loading, H.264 packet construction, NV12 layout, and stop/recovery paths independently testable.
4. Require a real engine fence and stable stop before publishing a profile.
5. Compare decoded pixels or encoded output with an independent reference.
6. Test persistent stop and GART invalidation; do not release pinned buffers after an unconfirmed stop.
7. Enable DXVA2/D3D11 Video/MFT profiles only for the exact hardware and runtime gate.
8. Keep D3D12 Video, DXVA2, D3D11 Video, and MFT independent capability decisions.

## Host validation routing

For a focused host run:

```sh
./tools/prepare-ps4-test-view.py \
  --base-tree out/residual-base/LiberNT \
  --output out/host-test-view

./tools/test-libernt-ps4-host.sh out/host-test-view
```

Run shader/ISA tests after any DXBC, GLSL, packet, register, or command-generation change. Run GART/MDL/SDMA/VidMm tests after memory or residency changes. Use CTest regexes for a known narrow gate, but report the aggregate suite and skips separately.

## Results from the test PC

The owner can run a chosen pull request on a console with the
[test agent](../../../docs/testing/gpu-automation.md). Push the branch, wait for the image build,
and give the owner the pull request number. The result is the commit status `PS4 GPU tests` and a
comment with the outcome of each scenario. A pass covers only the listed cases on that one console.
Write console steps (registry values, restarts, cases, log lines) as a
[scenario file](../../../docs/testing/gpu-automation.md#scenarios) in the same pull request.

## Hardware qualification record

A qualification result should state:

- exact model and board revision;
- candidate hashes and source revision;
- architecture and runtime pair;
- host/console test commands;
- pass/fail counts and pixel/fence/log evidence;
- tested paths and explicit untested combinations;
- rollback state;
- whether the result is accepted, partial, failed, or reproduced but unqualified.

Do not extend one model or one binary result to Pro, older revisions, WARP, compute, MSAA, full FL 11, full D3D conformance, or firmware decode.

## Reference documents

- [Offline GPU implementation plan](../../../docs/ps4-gpu/README.md)
- [Graphics API plan](../../../docs/plans/graphics-apis.md)
- [GPU memory residency plan](../../../docs/plans/gpu-memory-residency.md)
- [Video decode plan](../../../docs/plans/video-decode.md)
- [D3D7–D3D9](../../../docs/ps4-gpu/dx7-9.md)
- [D3D10/11](../../../docs/ps4-gpu/dx10-11.md)
- [OpenGL/WGL](../../../docs/ps4-gpu/opengl.md)
- [Video decode](../../../docs/ps4-gpu/video.md)
- [GPU status](../../../drivers/gpu/STATUS.md)
