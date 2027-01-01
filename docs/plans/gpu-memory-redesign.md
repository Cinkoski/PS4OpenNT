# GPU memory redesign plan

## Goal

- Use ordinary system pages for GPU work, without a fixed pool and without copying RAM to RAM.
- Stop one process from reading or writing the GPU memory of another.

This plan details step 5 of the GPU driver foundations plan. It does not cover command ordering, submission, flips, or the user-mode drivers. The [residency plan](gpu-memory-residency.md) stays valid for the current segments.

## Current state

Checked in the code on the branch of PR 147.

| Fact | Where | Consequence |
| --- | --- | --- |
| Segment 1 is one contiguous 192 or 208 MiB RAM slab, described as `PopulatedFromSystemMemory`. There is no aperture segment. | `SoftGpuAllocateFrameBuffer`, `SOFTGPU_FILL_SEGMENT_DESC` in `ps4softgpu/softgpu.c` | VidMm treats RAM as VRAM. Eviction copies slab RAM to pageable RAM, and use copies it back. |
| The slab is mapped into the GART, which is 256 MiB in total. | `ps4gpu/ps4_wddm_dma.c`, `PS4_GMC7_GART_SIZE_BYTES` | The pool cannot grow past about 208 MiB without a larger GART table. |
| Every WDDM command buffer runs in VMID 0. | `Ps4Gfx7SubmitIb` callers in `ps4_wddm_dma.c` | A shader can reach the whole GART and all VRAM. Record validation cannot prevent it. |
| GPUVA is advertised. `CreateAllocation2` maps every allocation, and tables use local VRAM, but no PS4 user-mode driver submits virtual commands. | `SOFTGPU_GPUMMU_END_TO_END` in `softgpu.c`, `ps4dxgkrnl/gpuva.c` | Work and VRAM with no user. |
| `Evict` and `MakeResident` do not rewrite page table entries. Mapping does not pin. | `DxgkGpuVaEvict`, `DxgkGpuVaMakeResident` | Harmless today: a virtual submission checks its entries and is refused. Wrong as soon as hardware walks the tables. |
| The zero-fill of a new allocation runs inside the adapter-wide transaction. | `DxgkpVidMmZeroFillPlacement`, called under `DxgkpCreateAllocationCaptured` | A large creation stops every other process. |

### Hardware facts

From the Linux 6.12 CIK drivers (`gmc_v7_0.c`, `gfx_v7_0.c`, `cik.c`). They describe the CIK family, not Liverpool, so the PS4 readings below take priority.

- There are 16 VMIDs. VMID 0 uses a one-level table (`PAGE_TABLE_DEPTH=0`), VMIDs 1 to 15 a two-level table. Addresses have 40 bits.
- `amdgpu` uses a 1 GiB GART on every CIK part. A table entry is 8 bytes, so 1 GiB needs 2 MiB of contiguous VRAM. The current table is 512 KiB.
- A GART entry can point to any system page. Contiguous RAM is not needed.
- `amdgpu` writes `VM_INVALIDATE_REQUEST` and does not wait for an answer. This driver waits, because it frees pages afterwards.
- `gfx_v7_0_ring_soft_recovery` kills waves of one VMID through `SQ_CMD.VM_ID`. This driver always passes VMID 0.
- `amdgpu` resets a stuck VMID through `CP_VMID_RESET` and the KIQ. This driver has no KIQ, so a full CP/GFX reset is the only way.
- PS4 Slim masks VMIDs 1 to 13 in `VM_CONTEXTS_DISABLE` (`0x00003ffe`). `WddmGpuVaProbe=16` copied through VMID 1 after clearing its bit. A translated GFX fetch fault left the fence incomplete (mode 13).

## Decisions

1. **Two separate changes.** The aperture segment removes the pool and the copies. A VMID per process gives isolation. The aperture segment works in VMID 0 and does not need the second change.
2. **RAM becomes an aperture segment, not a larger slab.** VidMm then keeps the content in system pages and changes only GART entries.
3. **Stop advertising GPUVA until a process has its own VMID.** Keep the page table code: stage 5 needs it. Do not repair residency for a feature without a user.
4. **Isolation uses kernel-built page tables under the current physical DDI.** The user-mode drivers do not change. The miniport patches addresses as now, but to addresses in the VMID of the process.

## Stages

| Stage | Content | Gate to start |
| --- | --- | --- |
| 0 | Done on this branch: late TLB answers, idle-first eviction, honest budget, probe mode 23 | none |
| 1 | Console probes, see below | none |
| 2 | Build without advertised GPUVA | stage 1a |
| 3 | `WddmGartMiB`, then `WddmApertureMiB` | stage 1a, and the owner's agreement to the order |
| 4 | Translated GFX command buffers in one nonzero VMID, behind a probe | stage 1b and 1c passed |
| 5 | `WddmProcessVmids`: one VMID per process | stages 3 and 4 passed on console |

Every new switch is a `REG_DWORD` under `HKLM\SYSTEM\CurrentControlSet\Services\ps4gpu\Parameters`, default 0. It writes one boot line and has a host test that proves identical behaviour when it is 0. One pull request per switch.

### Stage 2: stop advertising GPUVA

No new code is needed for the test. The CMake option `PS4GPU_ENABLE_PUBLIC_GPUVA=OFF` already makes `SOFTGPU_GPUMMU_END_TO_END` zero, and `dxgkrnl` then leaves `GpuMmuCapsValid` false. Build once with `OFF` and compare it with the normal build. Make `OFF` the default only after that run. Check three effects first, because each one changes a path that runs on every frame:

- `DxgkpPagingMonitoredFenceSignalSupported` becomes true, so paging buffers carry `SIGNAL_MONITORED_FENCE`. `ps4softgpu/dma.c` handles the operation, but it has not run this way on PS4.
- `DxgkpVidMmGpuSnoopsCachedBacking` becomes false. With `WddmCachedRam=1`, every submission would clean the CPU cache. Read the coherence flag from the segment instead.
- `DxgkCreateCddContext` creates a physical context. The desktop depends on it.

Pass: desktop, one D3D9, one D3D11, and one OpenGL program for 10 minutes each, no TDR, and no visible difference from the normal build.

### Stage 3: aperture segment

**3a. `WddmGartMiB`** (0 = 256, or 512, 1024). Turn `PS4_GMC7_GART_PAGE_COUNT` into a field of `PS4_GMC7_STATE`. Its users are in `ps4_gmc7.c` and `ps4_uvd.c`. Fall back to 256 if the VRAM allocation for the table fails. Log `ps4gpu: WddmGartMiB=<n>: GART is <n> MiB`. No other behaviour changes.

**3b. `WddmApertureMiB`** (0 = off). Requires a GART larger than the slab and the window together.

1. Reserve one GART window at start and point every entry to the dummy page.
2. Add a segment with `Aperture=1` and `CacheCoherent=1`. Its base is the GART address of the window. Set `ApertureSegmentCommitLimit` to its size. Append it after the existing segments, so that the IDs of segment 1 and local VRAM stay the same.
3. Implement `DXGK_OPERATION_MAP_APERTURE_SEGMENT` and `UNMAP_APERTURE_SEGMENT` in the miniport. Today they are missing. `Ps4Gmc7GartMapExternalMdl` already writes entries for scattered pages. Reuse its write, HDP flush, and invalidation steps for a fixed window range. An unmap points the entries to the dummy page and returns only after a confirmed invalidation.
4. Let `Ps4WddmDmaTranslateSlabAddr` accept the window as a range whose GPU address equals its segment address. Code that turns an offset into a CPU pointer (`ps4softgpu/dma.c`, `vidpn.c`, `ps4_wddm_dma.c`) must refuse this segment: the pages are not contiguous.
5. Prefer the new segment for ordinary linear and tiled allocations. Keep primaries, redirection surfaces read by the CPU, and DMA buffers in the slab. The display controller has not been tested with scattered pages.
6. Keep `PagingBufferSegmentId` away from the window, and check `DxgkCreateCddContext`: both paths choose differently as soon as any segment is an aperture.
7. When the desktop runs without other slab users, reduce the slab in a separate change.

Host tests: entry encoding from a scattered MDL, exact range on unmap, a failed invalidation keeps the pages pinned, and segment descriptors unchanged when the switch is 0.

Pass on PS4: `D3DFEAT_PS4_VRAM_PRESSURE=ram` reports complete data, more than 208 MiB of system-memory allocations are resident at once, no VM fault, and frame time within 5% of the slab in the scenes of the foundations plan. Snooped reads can be slower than the unsnooped slab, so measure them; `WddmUnsnoopedRam` shows the size of the effect.

### Stage 4: one translated VMID

Submit the normal WDDM command buffers in VMID 1 with a kernel-built table that maps the same memory as VMID 0. This tests every packet and shader address under translation, without isolation. Kill waves with the VMID of the hung submission: give `SQ_CMD` that ID in `Ps4Gfx7RecoverFromTimeout`. Add a probe with an endless shader in VMID 1 before this stage. Modes 22 and 23 stall only the command processor, not a wave.

### Stage 5: one VMID per process

- Each `SOFTGPU_PROCESS` owns a root. The miniport maps only the allocations that the process opened. The kernel ring, fences, and paging stay in VMID 0.
- PS4 Slim leaves VMIDs 1 to 13 for this. Assign them least recently used. Reuse needs a completed fence and a confirmed invalidation. If no VMID is free, wait for a fence.
- A residency change updates the tables in this order: rewrite the entries inside the residency transaction, flush HDP, invalidate and confirm, and only then release the old range. An unconfirmed invalidation keeps the range, as SDMA migration does now.
- Submission pins the allocations as now. Mapping does not need to pin.
- The 2 GiB range per VMID covers all memory in use now. Raise `PS4_GPUVM_MAX_PFN` if a program needs more.

## Zero-fill outside the transaction

Not done, because it touches the locks of every allocation. Design:

1. `DxgkpVidMmCreateAllocationTracked` maps the placement but does not clear it. It claims the residency transaction of the allocation before it publishes the handle.
2. It takes a `DxgkAcquireKmdCall` reference. A TDR waits for these references before it takes the adapter.
3. `DxgkpCreateAllocationCaptured` ends the adapter transaction, clears the memory, ends the residency transaction, and drops the reference.

Open points: `GpuVaMap` and the open of the creator's handle run in the same call and can wait for the residency lock. Another process must not see the old content between publication and the claim. Stage 2 removes the first point, so do this after it.

## Console probes

`tests/hardware/ps4-lan/scenarios/memory.json` describes 1a to 1c for the automatic tests, with `ps4memtest` after each restart. The steps below are for a run by hand.

Use a medium with offline rollback, and a build with `PS4GPU_ENABLE_VIDMM_VRAM`. Each probe value is a `REG_DWORD` in the `ps4gpu` driver key, not in `Parameters`. The driver deletes it before the probe. Read `C:\Windows\ps4gpu.log` after the boot, and `WddmGpuVaProbeLast` if the console did not return. Find the driver key first:

```bat
reg query HKLM\SYSTEM\CurrentControlSet\Enum\PCI /s /v Driver
```

Then set one mode and restart:

```bat
reg add "HKLM\SYSTEM\CurrentControlSet\Control\Class\<Driver value>" /v WddmGpuVaProbe /t REG_DWORD /d 22 /f
```

**1a. Baseline of this branch.** No probe value. Use the desktop, one D3D9, and one D3D11 program for 10 minutes each.

- Pass: no `GART invalidate unconfirmed` line, and no TDR that the parent build does not have.
- Record every `ps4gpu: TLB invalidate confirmed late: mask=... after ... us` line. One such line means the old build would have stopped all DMA at that point.

**1b. `WddmGpuVaProbe=22`: stalled command buffer.** Run `WddmGfxResetProbe=1` on an earlier boot, and continue only if it passed. Expected, in this order:

```text
ps4gpu: GFX7 hard-hang probe confirmed (vmid=1 ...
PS4GPU: WDDM GPUVA hard hang reached TDR vmid=1 ...
ps4gpu: GFX7 WDDM engine reset complete aborted-through=... recovery=...
PS4GPU: WDDM GPUVA hard hang recovered vmid=1 recovery-fence=... tdr=1
PS4GPU: WDDM GPUVA probe PASSED: native GFX hard hang, reset, restart and recovery submit
```

**1c. `WddmGpuVaProbe=23`: unmapped command buffer.** Only after 1b passed. Expected:

```text
PS4GPU: WDDM GPUVA hard hang reached TDR vmid=1 ...
ps4gpu: GFX7 WDDM engine reset complete aborted-through=... recovery=...
PS4GPU: WDDM GPUVA unmapped IB stalled GFX addr=0x4000 ... faults=<1 or more>
PS4GPU: WDDM GPUVA hard hang recovered vmid=1 recovery-fence=... tdr=1
PS4GPU: WDDM GPUVA probe PASSED: unmapped GFX IB fault, reset, restart and recovery submit
```

| Result | Meaning |
| --- | --- |
| 22 and 23 pass twice each, and the desktop works after each | Stage 4 can start. |
| 22 fails at `hard-hang-reset`, `startup DMA quarantined` in the log | The reset does not stop a translated wait. Stages 4 and 5 stay blocked. Stage 3 does not. |
| 23 fails at `fetch-fault-no-stall` | The command processor passes a fault without a reset. This is good for stage 4, but the probe must then accept it. |
| 23 fails at `fetch-fault-unreported` | The stall is recoverable, but the fault interrupt for that page is missing or the interrupt ring overflowed. Fix the interrupt handling first. |
| The console does not return | Roll back offline. Record the last UART line and `WddmGpuVaProbeLast`. |

Modes 13 and 18 stay refused until 22 and 23 pass. Then remove the refusal and run 18 to check that two processes cannot read each other's pages.

## Choice for the owner

The foundations plan puts the aperture segment after per-process VMIDs. This plan puts it before them, because it does not depend on them and removes the 208 MiB limit sooner. The cost is that isolation arrives later. If isolation has priority, run stage 4 before stage 3; the stages themselves do not change.
