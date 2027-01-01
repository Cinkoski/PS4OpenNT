# GPU driver foundations plan

## Goal

Fix the structural limits of the PS4 WDDM driver before more feature-level work. Current state is in [the GPU guide](../ps4-gpu/README.md); PR 147 is the baseline and has not run on PS4 hardware.

Evidence: everything below comes from reading the source. Nothing in this plan was built, tested, or measured. Sizes marked "estimate" are estimates.

## Rules

- Every change that can corrupt an image or hang a ring has a `REG_DWORD` in `HKLM\SYSTEM\CurrentControlSet\Services\ps4gpu\Parameters`, default 0, read at start, with one boot line in `C:\Windows\ps4gpu.log`.
- With the switch at 0, the emitted packets are identical to today. A host test proves this.
- A default changes only after a console run on a frozen candidate, in its own PR.
- No new `PS4_WDDM_3D_CMD` layout version or flag bit until step 3 is finished.

## Order

| Step | Depends on | Next gate |
| --- | --- | --- |
| 0 Measure | PR 147 | Console run |
| 1 GPU-side ordering | PR 147 | Host tests, then console |
| 2 Batching | 1 for best results | Console run of PR 147 code |
| 3 Command record | PRs 150 and 151 merged | Host tests, then console |
| 4 Flip present | Console run of `ScanoutFlip=1` | Console run |
| 5 Memory | Moved out of this plan | |
| 6 Compiler | Data from 0 after 1 to 4 | Decision only |

Steps 0 and 1 can be written now. Step 4a does not depend on step 3.

FL11 overlap:

- PR 150 (MSAA targets by default) changes one line in `platform_ps4gpu.c`, plus documentation and test gates. It can merge at any time.
- PR 151 (class instance data) changes `dxbc_gcn.c` and `ps4d3d11.c`. It overlaps steps 3 and 6, not 0 to 2. Merge it before step 3 starts.

## Step 0: measure

PR 147 provides the per-program `ps4umd:` line, the kernel times (escape op 34), and the GPU clock line.

### Console procedure

1. Record the LiberNT revision, PS4OpenNT commit, console model, and hashes of `ps4gpu.sys`, `dxgkrnl.sys`, `dxgmms2.sys`, and the AMD64 and i386 UMDs.
2. Enable the counters, then restart the program (for DWM, restart the console):

   ```bat
   reg add HKLM\SYSTEM\CurrentControlSet\Services\ps4gpu\Parameters /v UmdStatsPresents /t REG_DWORD /d 300 /f
   ```

3. In `C:\Windows\ps4gpu.log`, record `PS4GPU: Phase 2/3 ready: ... SCLK=`.
4. Run `ps4ctl gpu state` before and after each scene. Record `PS4_WDDM_COUNTS` and `PS4_WDDM_FENCES`.
5. Measure an idle desktop, a window dragged for 30 s, one D3D9 program, and one D3D11 program, each for at least five report lines. Read `C:\Windows\Temp\ps4umd-<d3d9|d3d11|opengl>-<pid>.log`.
6. Repeat with one switch changed at a time. Restart between runs.

7. DWM smoothness: drag a window and scroll a long page for 30 s each with all switches at 0, then with `ScanoutFlip=1`, then with `WddmCachedRam=1`, then with both. Repeat the first and the last run with `PresentSourceWait=1` while a game runs in a window, and look for unfinished frames. Note stutter and tearing besides the counters, and keep the `ScanoutFlip` lines of `ps4gpu.log`.

### Reading the line

| Question | Value |
| --- | --- |
| Frame rate | `presents * 1000 / ms` |
| Draws per frame | `draws / presents` |
| GPU-limited | `gpu_us` close to `ms * 1000` |
| CPU- or wait-limited | `gpu_us + gpu_unsure_us` far below `ms * 1000` |
| Waiting on buffer locks | `lock_us` |
| Waiting in dxgkrnl | `submit_us - kmd_render_us - kmd_emit_us` |
| Average queue ahead | `kmd_queued / kmd_submits` |
| Attempts the KMD delayed, by cause | `kmd_stalls` and `(engine= slots= ring= stream= other=)` |
| Engine changes per frame | `engine_changes / frame_copies` |
| CPU wait per presented frame | `frame_copy_us / frame_copies` |
| Fences per frame | `(gfx_fences + sdma_fences) / frame_copies` |

Kernel fields cover the whole system; `draws` covers one process.

### Counters by cause (done, not run on a console)

- Escape op 35 (`PS4GPU_ESCAPE_OP_QUERY_WDDM_COUNTS`) splits `kmd_stalls` by cause and adds IBs, GFX and SDMA fences, engine changes, engine waits, and present copies with their CPU wait. Op 34 checks its exact size and is unchanged.
- An older kernel driver refuses op 35, and the line then ends with `kmd_stalls`. An older UMD never sends it.
- The fields are described in `docs/ps4-gpu/README.md`. No switch: counters do not change submissions.

## Step 1: ordering on the GPU

PR 147 already grows rename rings on `DISCARD`, stages `UpdateSubresource` (`UmdStagedUpdates`, default 1), stops flushing on read-after-write, and can move small linear copies to the GFX ring (`GfxBufferCopies=1`, default 0).

It does not change cross-engine ordering. A GFX/SDMA0 switch still waits for a CPU drain: `Ps4WddmTryEmitHwDma` returns `STATUS_DEVICE_BUSY`, and `Ps4WddmDmaProcessDpc` does not continue a partial slot until its chunk completes. Staged updates add such switches inside a batch, so this is now more important.

### 1a. `GfxEngineWait` (recommended first PR)

Primitive: memory waits on the existing fence writeback slots, not `MEM_SEMAPHORE`. Production paths already use both sides:

- GFX: `WAIT_REG_MEM` (>=, PFP) as in `Ps4Gfx7SubmitIbWithWait`.
- SDMA: `POLL_REG_MEM` (>=) as in `Ps4SdmaBatchPollMemGe`.

Design:

- Pure planner: last fence, completed fence, and writeback address give one of *none*, *GPU wait*, or *CPU drain*. It never blocks, because it runs under `Wddm->Lock`. Near a 32-bit fence wrap it returns *CPU drain*, which is today's behavior.
- The first submission after a switch waits on the other engine's last WDDM fence. Remember that fence to avoid repeating the wait.
- A wait only names a fence already committed to a ring, so no cycle can form.
- Each switch covers all earlier work of the other engine, so the last (engine, fence) of a slot still proves the whole slot complete.
- GFX: optional wait and `SURFACE_SYNC` ahead of the IBs in `Ps4Gfx7SubmitIbsNonBlocking`; reserve the extra ring space first.
- SDMA: the poll is the first packet of all three emitters (3D copy run, legacy 2D stream, linear). A batch abort rolls it back.
- The DPC and submit fast path may continue a partial slot. Keep the DPC step limit. SoftGPU slots still require a full drain.

Preemption and reset:

- A GFX reset publishes a recovery fence, which also releases SDMA polls. TDR drains SDMA before clearing slots, so this is memory-safe there.
- `Ps4WddmDmaPreemptCommand` can reset GFX and resubmit. Released copies would then run before the aborted draws. With an engine wait outstanding, preemption must drain normally, and on timeout fail so that TDR follows. It must never reset GFX and report the work as resumable.
- An SDMA0 hang remains unrecoverable, as today.
- Other SDMA0 users (present copy, 2D) can queue behind a poll.

Commits:

1. Planner and optional ring wait, no caller change.
2. Preemption rule.
3. Emission and pump behind `GfxEngineWait`.
4. Documentation of the switch.

Files: `ps4_wddm_dma.c/.h`, `ps4_gfx7.c/.h`, `platform_ps4gpu.c`, `docs/ps4-gpu/README.md`. Tests: `gfx-batch-test`, `dma-order-test`, and `scheduler-preemption-test.py` in `tests/host/ps4gpu-dma/`. Size (estimate): 250 to 300 driver lines and 300 test lines.

Host tests: packet order for GFX-SDMA-GFX, off-path identity, wrap fallback, full ring rollback, partial slots, preemption with a wait outstanding, reset. Hardware only: cache coherency across engines, SDMA poll duration, TDR.

Console comparison: all off, `GfxBufferCopies=1`, `GfxEngineWait=1`, both. Expect lower `kmd_stalls`, `gpu_starts`, and `submit_us`. Any wrong texture, new `tdrs=`, or `faults=` fails the run.

### 1b. Stream output and `DrawAuto`

Replace the CPU wait on earlier GFX work (`NeedsPreviousGfx`) with a wait on the GFX ring's own fence, under the same switch. Separate PR after 1a.

### 1c. Remaining UMD waits

Only where step 0 shows `lock_us` or a flush reason: more than 32 staged copies per batch, block-compressed subrectangles, unaligned data, D3D9 locks, OpenGL fence waits. `Map(READ)` waits are inherent.

### 1d. `STATUS_DEVICE_BUSY` under memory pressure

Done, not run on a console. `DxgkRender` returned `STATUS_DEVICE_BUSY` at once when an allocation did not fit beside the memory that other submissions pin, and D3D11 then dropped the whole command buffer.

- It now drops its own pins, waits until a submission retires, and pins again (`DxgkpRenderWaitForResidency` in `ps4dxgkrnl/dma.c`, `DxgkWaitForTrackedDmaRetirement` in `adapter.c`). `vidmm.c` and residency policy do not change.
- It gives up after 1 s, or once the submissions that were outstanding at the first failure have retired, so a working set that never fits still fails.
- No switch: the wait is bounded and only on a path that failed before. `dxgkrnl.render_busy` covers it on the host.
- Still open: `STATUS_DEVICE_BUSY` from the allocation of the DMA buffer itself, and the UMD still drops the commands when the call fails in the end.

## Step 2: batching

PR 147 has `GfxDrawBatch` (default 0): `1` puts up to 16 plain draws behind one fence and interrupt; `2` also drops flushes between draws with identical targets and no hazard. `ps4gpu.gfx_batch` covers it on the host.

1. Qualify `1`, then `2`, on the console. Compare `kmd_emit_us`, `gpu_starts`, and fences per frame. Look for missing or stale pixels.
2. Replace the "identical targets" rule with tracked address ranges: a flush is needed only when a draw reads or rewrites an unflushed range.
3. Widen the plain set in this order, one PR each: MSAA, tessellation, geometry, queries. Leave stream output, UAVs, and predication last.
4. If `kmd_emit_us` still dominates, emit one IB per batch and skip unchanged state. The pool has 64 IB slots, so this also raises the queue depth.

Files: `ps4_wddm_dma.c`, `ps4_gfx3d.c`, `ps4_gfx7.c`. Modes keep their numbers; the range tracker is mode `3`. Tracker and packets are host-testable; the needed flushes are not.

## Step 3: variable-length command record

`PS4_WDDM_3D_CMD` is 4376 bytes for every operation. A 64 KiB buffer holds 14. Layout versions 3 to 24 and all free `Version` bits are used, and unions overlay unrelated features. Feature combinations are therefore refused in the UMD. PR 147 only made patch lookup faster. `ps4_wddm_3d_ext.h` is a tested precedent for typed sections.

### Format

- New magic, separate from `P43D`. Header: magic, ABI version, operation, size, section count, flags. All sizes are 8-byte aligned.
- Sections: type, index, count, size. Strictly ascending (type, index), no duplicates. Fixed-width types with size asserts, equal for AMD64 and i386.
- Sections cover raster, blend, and depth state; viewports; color and depth targets; MSAA; shader per stage; CB, SRV, sampler, and UAV per stage; vertex and index buffers; draw, dispatch, and indirect arguments; stream output; tessellation; queries; predicate; scratch; copy and clear.
- Records are self-contained. No state is inherited, so partial emission, rebuild, and preemption keep working.
- An unknown section, flag, or version rejects the submission. New features add a section type; they never overlay an existing one.
- Typical draw: 700 to 900 bytes (estimate).

### Validation and patching

- Keep today's order: copy to the kernel buffer, then validate the copy.
- One table per section type (entry size, count limit, address offset, read or write, span function) drives size checks, address zeroing, patch slot checks, and span checks. It replaces `Ps4Zero3dCmdAddresses`, `Ps4IsValid3dPatchSlot`, and `Ps4Compute3dPatchSpan`.
- An unpatched address is zero and means unbound. A required but unbound address rejects the record.

### Migration

1. Table-driven validation of the current record. No format change. Done, not run on a console: `ps4_wddm_3d_slots.h` has one row per address. `ps4gpu.record_table` compares it with the replaced functions for every layout, flag, and operation. Two leftovers are kept and marked `FIXME`: a misaligned stream output or `DrawAuto` patch is refused only at submission, and a `DrawAuto` record accepts patches for unused UAVs.
2. Internal decoded draw state; the IB builder consumes only that.
3. New decoder and validator, with malformed-input tests.
4. `UmdCommandRecord` switch (default 0) and the next free `PS4GPU_UMD_FEATURE_*` bit (17). A UMD without the bit uses the old record.
5. Producers one PR each: D3D11 graphics, D3D11 compute and copies, D3D9, OpenGL.
6. Console run, default change, then removal of the old record.

Host tests build the same draw through both records and require identical IBs for AMD64 and i386 layouts. Files: `sdk/include/ps4/`, `platform_ps4gpu.c`, `ps4_wddm_dma.c`, `ps4_gfx3d.c`, and the three UMDs. Console metrics: `flushes (full=)`, `kmd_render_us`, `submit_us`.

OpenGL today bypasses WDDM with private buffer objects (256 slots for the whole adapter) and escapes. Its producer step therefore also moves it to WDDM allocations and submission; design that together with the record.

The record does not lift every refusal: some come from the shader compiler's descriptor slots. List those before resuming FL11.

## Step 4: flip-based present

PR 147 has `ScanoutFlip=1` (default 0): three buffers in the 32 MiB scanout window, one copy, then a flip at vertical blank. The copy remains, and only 1080p fits. Expected lines: `ps4gpu: ScanoutFlip=1: frames are flipped at the vertical blank` and `PS4GPU: ScanoutFlip: the first flip reached the screen`.

- **4a.** Remove the CPU wait of up to 200 ms in `SoftGpuPlatformSetPrimary`. Program the flip from the SDMA fence interrupt or next vertical blank. Same switch, value `2`.
- **4b.** Create primaries and full-screen swap chain buffers in the local VRAM segment with DCE pitch and address alignment. Pin a buffer while it is shown or queued. Accept segment 2 in `SoftGpuDdiSetVidPnSourceAddress` and flip to it. On any failed check, copy as today. Switch `ScanoutDirect`, default 0.
- **4c.** Report MMIO flip capabilities and a longer flip queue after 4b passes.

### DWM smoothness

A DWM present waits for a vertical blank, passes two threads of normal priority, and copies the whole screen. The copy also waits for the newest GPU work of any process. In order:

1. The copy to the screen stops waiting for the work of other processes. Done behind `PresentSourceWait` (default 0), not run on a console. The driver tracks the last GFX fence of the 8 most recent sources by address (`ps4_scanout_track.h`) and waits for all work if it does not know the source. A missed use would show an unfinished frame, hence the switch. SDMA0 still runs the copy behind the copies of all programs.
2. Run `ScanoutFlip=1` on the console. If it passes, make it the default in its own PR (1080p only).
3. With a working flip, present at once instead of waiting for the next vertical blank. May save up to one frame of latency. Same as 4a.
4. Raise the priority of the vertical blank and copy threads, so that a loaded CPU does not delay them. Done, not run on a console: the vertical blank, flip, and scanout copy workers use the critical work queue at the lowest realtime priority (`dxgkrnl.present_worker_priority`). No switch: they block while they wait for the GPU.
5. Later, copy only the changed parts of the screen (dirty rectangles), and in the end do not copy at all (4b).

Items 1 and 4 need no console result first. A change with a risk of tearing or a hang gets a switch. Exclusive fullscreen already bypasses DWM composition, and without vsync it also skips the vertical blank queue.

Bugcheck, mode change, stop, and TDR always return to the fixed scanout buffer. Files: `ps4softgpu/softgpu.c`, `ps4softgpu/vidpn.c`, `ps4_dce8.c`, `platform_ps4gpu.c`, `ps4_flip_core.h`. Alignment, pin lifetime, and fallback are host-testable (`scanout-flip-test.py`). Tearing, underflow, and latching need the console. Metrics: `present_us`, frame rate, SDMA fences per frame.

## Step 5: memory (moved)

Memory management, VMIDs, GPUVA, and residency are no longer part of this plan. The separate work on GPU memory management owns them, together with the [memory residency plan](gpu-memory-residency.md). The `STATUS_DEVICE_BUSY` failure of `DxgkRender` stays here as step 1d.

## Step 6: shader compiler

No IR work now. Reconsider only if, after steps 1 to 4, a scene still has `gpu_us` close to `ms * 1000` at the expected GPU clock, and the time scales with resolution. First compare instruction counts and wait states of its hottest shaders. Correctness fixes are not blocked.

## Acceptance

- Host tests and AMD64 and i386 builds pass in CI for each PR.
- With all switches at 0, packets match the baseline.
- Each default change cites a console run with the step 0 identity data, before and after counters, and no new `tdrs=` or `faults=`.
- Results from one console model are not claimed for another.
- FL11 resumes on the step 3 record, without new legacy layouts.
