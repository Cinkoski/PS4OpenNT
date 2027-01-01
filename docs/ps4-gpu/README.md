# LiberNT on PS4: Offline GPU Implementation Plan

The scope is DirectDraw/D3D7, D3D8, D3D9/9Ex, Direct3D 10/10.1/11, OpenGL through 3.3,
and hardware video decoding within the documented capabilities of each
PS4 model. There is no hardware video encoder; see [vce.md](vce.md).
Physical results must be distinguished from the source plan: the current
PS4 Slim 9923 record dated 2026-12-18 is in
[`docs/validation.md`](../validation.md). It does not cover PS4 Pro 9924 or the retired
video/VRAM branches.

| Track | Modules | Order within the track |
|---|---|---|
| [DX7–9](dx7-9.md) | DirectDraw, D3D8, D3D9, `d3dwine` | Mode and surface lifetime → textures, FVF, and fixed function → SM1–3 shaders, queries, and reset → 9Ex, presentation, and application compatibility. |
| [DX10–11](dx10-11.md); [tessellation design](tessellation.md) | `ps4d3d11`, DXBC→GCN, DXGI, P43D | 1× correctness and formats → shaders and compute → MRT, queries, and predication → MSAA, GS/SO, tessellation → feature-level reporting. |
| [OpenGL 1–3](opengl.md) | `ps4ogl`, WGL, GLSL→GCN | Contexts and pixel formats → 1.x fixed function → 2.x GLSL and resources → 3.x profiles, FBO, VAO, UBO, and synchronization → versions/extensions from the matrix. |
| [Video](video.md) | DXVA2, D3D11 Video, Media Foundation, UVD candidate; [VCE hardware outline](vce.md) | Evidence for the ASIC and firmware → queue and surface model → decoder and frame readback → independent encoder, bitstream, and MFT. |

## Integration Priorities

1. **P0 — shared contracts.** Preserve the working desktop path and existing UMD/KMD version compatibility. Add tests for P43D packet boundaries, allocation ranges and permissions, fence ordering, and failures with partially submitted GFX/SDMA work. Do not resume queues or release DMA memory without confirmed stoppage; reset, preemption, deferred interrupts, and restart belong to the same gate. The host can verify the state model and generated commands, not physical engine stoppage. A new video backend must not bypass these requirements.
2. **P1 — small UMD and test fixes.** Start with independent regressions that have observable results: pixels, post-error state, error code, completion order, or exact machine code. `ps4d3d9` and `ps4d3d11` are standard WDDM UMDs selected by the operating system's registered UMD table; they must not require a modified D3D or COM runtime. LiberNT-specific bug fixes remain separate runtime changes. Tests with DWM remain the gate for resources, state, and presentation.
3. **P2 — shared features from resource to readback.** Complete single-sample correctness, formats, and resource lifetime before expanding pipeline states. Split MRT, MSAA, queries, predication, GS/SO, and tessellation into compatible increments: API semantics → validated ABI → emission → observable result. Integrate shared KMD/ABI changes individually, with concurrency review and without combining implementations from several tracks in one increment.
4. **P3 — evidence-dependent video.** Local source research and test construction may proceed in parallel. Starting a hardware decoder or encoder requires separate evidence for the register map, lawful firmware and its loading, profiles, synchronization, and buffer isolation for the specific model. The decoder must first produce a comparable output surface; the encoder has a separate gate for quality and bitstream correctness. Do not expose empty devices, artificial successes, or a software path as acceleration.

## Gate for Each Increment

- **Evidence and regression:** identify the API requirement or hardware-contract source. The target test must fail before the fix, pass after it, and cover at least one significant boundary or error path. If the hardware contract is unavailable, mark `INFO_NEEDED` and do not write commands based on a similar card.
- **Build:** use the existing AMD64 build and build serially from the checkout used by CMake with `CCACHE_DISABLE=1`. Build `ps4gpu`, `ps4d3d9`, `ps4d3d11`, `ps4ogl`, and `ps4mft` from this repository's standalone component directories. The LiberNT SDK supplies headers, import libraries, and build libraries; no UMD may import a private runtime DLL or execute a LiberNT-only host check. DXGKRNL, D3D runtime, and DWM are operating-system dependencies and are rebuilt only for separately reviewed generic OS fixes.
- **Portability:** the resulting PS4 KMD/UMD PE images use only standard WDDM/D3D/D3DKMT entry points and do not import the replacement `dxgkrnl.sys` or `dxgmms2.sys`. The LiberNT base may carry its own replacements, but a portable GPU-driver package must not install them as part of the PS4 driver.
- **Offline result:** run the available host test, compare the commands with an independent source, and retain the result. Decoder/encoder inputs and allocation, error, and threshold tests must not require a physical GPU. Comparison against a software backend tests the expected API result, not evidence that the PS4 performed it. Describe the result as **verified offline**, **built only**, or **unverified**.
- **Feature reporting:** do not raise `FeatureLevel`, the GL version, extensions, video profiles, or acceleration status based on compilation, a single-scene smoke test, or the presence of an entry in the DDI table. Full hardware compatibility, firmware correctness, and performance are outside the scope of offline validation.

## Initial Increments

| Track | Change | Offline evidence |
|---|---|---|
| DX7–9 | `TIMESTAMPDISJOINT` does not overwrite the application buffer when D3D9 returns `S_FALSE`. | Host regression FAIL → PASS. AMD64 build `ddraw d3d8 d3d9 d3dwine` completed. The Windows Wine D3D9 test was not run. |
| DX10–11 | DXBC `resinfo` applies the resource operand swizzle before writing the selected components; for example, it returns the mip count in both channels for `o0.xz` and `t0.wywx`. | Regression FAIL → PASS, 21/21 DXBC host trials, including under ASan/UBSan. Standalone AMD64 `ps4d3d11` and `ps4gpu` builds completed. |
| OpenGL | The GLSL parser reads zero-prefixed unsigned literals in base 8 and rejects invalid digits. | Regressions FAIL → PASS, 18/18 GLSL host trials; `ps4ogl` built for AMD64. |
| Video | Native UVD/PS4KMT/DXVA2/D3D11 Video and decoder MFT H.264 paths, with firmware, consent, qualification, and recovery gates. The VCE encoder was removed ([outline](vce.md)). | The video queue and firmware hash are covered by host regressions; `ps4mft` has AMD64 and i386 builds. No console qualification for 9923/9924. |

## Subsequent Increments

| Track | Change | Offline evidence |
|---|---|---|
| WDDM | `ps4gpu.dma_order` implements real DPC and slot-retirement logic with controlled completions. It covers FIFO wraparound, failed notification, mixed GFX/SDMA batches, handoff to SoftGPU, and partially completed work failures. | GCC, Clang, and CTest: PASS. Two controlled changes in a source copy—premature GFX completion and partial-slot completion—were rejected. No changes to DMA logic. |
| WDDM VSync | The full adapter starts the presentation timer even without DOD; after 25 ms without VBlank, the DPC synthesizes a pulse only for a nonempty queue. The associated KMT, worker, MMIO, and context-ordering stages are visible in the stuck-IOCTL report. | The threshold, overflow, and startup-gate regression passes with GCC and Clang. On PS4, `0x00230504` did not occur for 125 s, all 3 presentations completed, and warmboot reached protocol 1. |
| DirectDraw | `GetClipList` reports a buffer that is too small instead of returning success without data. The success path still performs one GDI read call. | Host regression FAIL → PASS (size query, short buffer, correct copy, and GDI error). `ddraw` AMD64 built; no comparison with Windows 11. |
| D3D8 | `CopyRects` does not report success when WineD3D rejects the copy. It stops the list at the first error without rolling back blits already submitted. | Host regression FAIL → PASS, 5/5 with GCC and Clang. `d3d8` AMD64 built, and Win32 test syntax checked without running it. |
| DX7–9 | `GetRenderTargetData` rejects mismatched dimensions, formats, pools, a source without render-target usage, and an MSAA source before submitting the blit. | Host test FAIL → PASS, 9/9 cases, including a valid copy. `d3d9` AMD64 built; Win32 test syntax checked but not run. |
| DX10–11 | A failed `Map(WRITE_DISCARD)` does not replace the active allocation; a batch-submission failure aborts both mapping and `UpdateSubresource` before the buffer lock. Added the SM5 [`uaddc`](https://learn.microsoft.com/windows/win32/direct3dhlsl/uaddc--sm5---asm-) and [`usubb`](https://learn.microsoft.com/windows/win32/direct3dhlsl/usubb--sm5---asm-) opcodes. | `ps4d3d11.resource_map` and three new arithmetic tests: FAIL → PASS. The DXBC→GCN regression passed under ASan/UBSan; the new instructions match LLVM MC byte-for-byte. `ps4d3d11` AMD64 built. |
| DX10–11 queries | `EVENT` does not signal completion after rejected batch submission or when submitted work has no fence. The native D3D11 runtime does not remove `DONOTFLUSH` during repeated polling. | `ps4d3d11.event_query` and `query_get_data_host.py` FAIL → PASS; `ps4d3d11` and `d3d11` AMD64 builds. Fence availability checked with a WDDM stub, not on PS4. |
| OpenGL | The GLSL preprocessor recognizes `defined` as a separate token and handles `&`, `^`, and `\|` in conditions. UBO alignment and size, mapping, flush, buffer copies, and VAO name lifetime are checked. Indexed UBO reads preserve 64-bit width and do not write a result for an invalid index. | Regressions FAIL → PASS, 20/20 GLSL trials under ASan/UBSan, plus the `ps4ogl.bind_ubo_range`, `ps4ogl.map_buffer_range`, and `ps4ogl.vertex_array` host tests. `ps4ogl` AMD64 built. |
| WGL | `wglSwapIntervalEXT` accepts `0` or clamps positive values to `1`; it returns errors for invalid arguments and a missing context. The ICD does not advertise the unimplemented `WGL_EXT_swap_control_tear`. | `ps4ogl.swap_interval` FAIL → PASS; `ps4ogl` AMD64 built. The test does not measure VBlank or frame pacing. |
| Video | DXVA2 `VideoProcessBlt` propagates D3D9 errors for nonempty work and stops further copies. The decoder, encoder, and reported profiles were unchanged. | Host regression FAIL → PASS, 6/6 with GCC and Clang under ASan/UBSan. `dxva2` AMD64 built. |
| Video H.264 | Annex B vectors with I and I/P/B frames, NV12 patterns, and separate UVD and VCE result validators. | `ps4video.h264_reference` uses host FFmpeg. It starts no engine and enables no profiles. |

P0 has partial evidence on 9923: the final candidate passed 10 consecutive
GL/GDI runs, two warmboots, KMD/GFX/SDMA startup, 3× VBlank, and a RAM compare
without a TDR, quarantine, or unconfirmed fence. This does not qualify stoppage
of active UVD work, reset while another engine is busy, or recovery from
truly hung GFX; these tests remain explicitly open.

A supplemental offline audit completed several concrete paths, still without hardware qualification: GFX, SDMA, and UVD publication is atomically rejected after GART admission is locked down; the DPC has a bounded work budget; `PresentBo`, `PresentDisplayOnly`, and `SetPrimary` retain the scanout fence before a CPU write or teardown. The software cursor and mode validation operate under `ScanoutMutex`, while the hardware cursor remains outside it. SDMA subrectangle fills are submitted as a batch, GPUVA reuses a single mapped page while reading subsequent commands, and 32-bit shared-surface dimensions do not wrap the pitch. The HDMI VIC must correspond to the actual mode. The associated regressions pass on the host; this does not measure actual PS4 latency or justify increasing D3D/OpenGL caps.

UMD registration on the current pin natively selects `ps4d3d9.dll` and `ps4d3d11.dll`, including for WoW64; the upgrade-hive value is enforced to that set at startup. `UvdEnableExperimental=1` remains opt-in only. Firmware consent and UVD qualification default to zero. D3D9/DXVA2, D3D11 Video, and MFT do not raise capabilities without a completed probe, safe recovery, and qualification of the relevant model.

In the GFX and 2D escape paths, a nonzero fence remains assigned to the BO even after a wait failure or partially submitted work. 2D staging is not reused or released until its final SDMA fence completes. An error after work publication or during unconfirmed staging use does not fall directly through to a CPU fallback in the same call. The software cursor and its mode switching serialize writes with CPU operations protected by `ScanoutMutex`; hardware cursor movement does not wait for that lock. `PresentDisplayOnly` checks the pitch and computes the source size for the mode after acquiring the same lock. The final SDMA fence that writes scanout is retained even after a partial error and is removed only after confirmed completion, before the next CPU path uses scanout or the platform begins teardown. The emergency `SystemDisplayEnable`/`SystemDisplayWrite` paths still require a separate contract because they cannot wait for a mutex at elevated IRQL.

BO release and shutdown retain the backing description after a failed GTT release; shutdown rejects BOs with active references. BO creation reserves an entry before allocation, and the backing description for a failed GTT allocation is retained in the GMC state under quarantine. Once shutdown begins, no new frames or UVD reservations are accepted. After a GART quarantine is observed, WDDM resumes are also rejected. GART locks down admission before changing a PTE and waits only for short, already accepted ring publications; GFX, SDMA, and UVD must obtain an atomic token before ringing the doorbell. After a failure, tokens are rejected, and WDDM submit/DPC reports a DMA fault. The control does not replace evidence that work already physically executing on UVD/GFX/SDMA has stopped.

## Performance Counters

Two sources show where the time of a slow program goes. Both work on a normal image.

**GPU clock.** `C:\Windows\ps4gpu.log` has one line per start that needs no setting:

```text
PS4GPU: Phase 2/3 ready: PCI 1002:9923, ... SCLK=800 MHz (unlocked=1), ...
```

`unlocked=0` means that the driver could not raise the clock; the error line before it
gives the reason, and `SCLK` is the clock that the GPU kept. `SCLK` follows from the
divider and the fuses; it is not a measurement. A PS4 Pro (9924) always reports
`SCLK=0 MHz (unlocked=0)`, because the driver leaves its clock alone.

**User-mode drivers.** `ps4d3d11.dll` (Direct3D 10 and 11), `ps4d3d9.dll` and
`ps4ogl.dll` (OpenGL, and therefore Direct3D 9 and older programs, which reach it
through WineD3D) count per process. The counters are off by default. Set the number of presents per line, then
start the program again; DWM needs a new logon or a restart:

```cmd
reg add HKLM\SYSTEM\CurrentControlSet\Services\ps4gpu\Parameters /v UmdStatsPresents /t REG_DWORD /d 300 /f
```

`0` or deleting the value switches them off. Drivers read the value when a program
creates a device. Every line goes to the debug output and to
`C:\Windows\Temp\ps4umd-<d3d9|d3d11|opengl>-<pid>.log`:

```text
ps4umd: d3d11 dwm.exe pid=812 ms=5004 presents=300 draws=9120 flushes=960 (full=610 map=40 update=10 present=300 api=0 query=0 cpu=0 dxgi=0 destroy=0 other=0) locks=95 lock_us=210400 draw_us=130000 submit_us=96000 present_us=150000 slots=0 hazards=0 gpu_us=3900000 gpu_unsure_us=210000 gpu_starts=2400 kmd_render_us=20000 kmd_emit_us=60000 kmd_submits=1010 kmd_queued=1300 kmd_stalls=700 (engine=640 slots=10 ring=0 stream=0 other=50) gfx_ibs=9000 gfx_fences=8900 sdma_fences=340 engine_changes=600 engine_waits=0 frame_copies=300 frame_copy_us=540000
```

| Field | Meaning, since the line before |
|---|---|
| `ms`, `presents` | elapsed time and presents; `presents * 1000 / ms` is the frame rate |
| `draws` | draw calls of the program |
| `flushes` | submissions to the kernel |
| `full` | the command buffer or a list had no room; a 64 KiB buffer holds 14 plain draws, and the 256 KiB one of Direct3D 10 and 11 holds 59, or 14 if the queued draws use more than 64 MiB of resources |
| `map`, `update` | `Map` or `Lock`, and `UpdateSubresource`, of a resource that queued commands use; updates that the GPU copies later (`UmdStagedUpdates`) do not count |
| `present`, `other` | presents, and the rest of `flushes` |
| `api`, `query` | Direct3D 10 and 11: `Flush` of the program or the runtime, and reads of a query of queued commands |
| `cpu` | Direct3D 10 and 11: a copy or `DrawAuto` that the CPU does |
| `dxgi`, `destroy` | Direct3D 10 and 11: DXGI blt, buffer rotation, mode set and shared resolve; destroyed objects that queued commands use |
| `locks`, `lock_us` | allocation locks that may wait for the GPU, and the microseconds in them |
| `draw_us` | Direct3D 10 and 11: the CPU time inside draw calls, including the submissions that they cause (`full`); up to 1 microsecond per draw is lost to rounding |
| `submit_us`, `present_us` | Direct3D 10 and 11: the microseconds in the submission and present calls of the kernel |
| `slots` | Direct3D 10 and 11: allocations added because the GPU still used every copy of a buffer or dynamic texture that the program discarded; it falls to zero when the copies are enough or a limit is reached |
| `hazards` | Direct3D 10 and 11: reports of the runtime that a draw will read what queued commands write; the GPU handles this without a submission |

`ps4ogl.dll` uses the same line: `draws` counts draws of GLSL programs (one per
instance), `flushes` their kernel escapes, `locks` and `lock_us` fence waits, and
all reasons except `other` stay zero. There, `draw_us` is the CPU time inside program
draws, `submit_us` the part of it in draw escapes, and `present_us` the time in
`SwapBuffers`. A large `draw_us - submit_us` means that the CPU spends its time
preparing vertices and state. Direct3D 9 leaves these three at zero.

The line of Direct3D 10 and 11 ends with counters of `ps4gpu.sys`. They cover the WDDM
queue (GFX ring and SDMA engine 0) of all processes, DWM included. They start when the
first program asks for them. The two drivers may have different versions: with an older
`ps4gpu.sys`, the fields that it does not count are missing (those from `(engine=` on, or all
of them), and an older `ps4d3d11.dll` writes the fields that it knows.

| Field | Meaning, since the line before |
|---|---|
| `gpu_us` | work was certainly outstanding on the GPU |
| `gpu_unsure_us` | intervals in which the last outstanding work completed; the driver does not know when. The busy time is between `gpu_us` and `gpu_us + gpu_unsure_us` |
| `gpu_starts` | command buffers and copies that found the GPU idle |
| `kmd_render_us` | CPU time for checking and patching draw records, inside `submit_us` |
| `kmd_emit_us` | CPU time for building GPU commands and writing the rings; part of it runs in interrupts, outside `submit_us` |
| `kmd_submits`, `kmd_queued` | submissions to the queue, and the sum of the submissions that waited in front of each; `kmd_queued / kmd_submits` is the average queue length |
| `kmd_stalls` | attempts that left work for later, for one of the causes behind it. One wait can take several attempts |
| `engine` | the next record needs the other engine, and work of this one had to complete first |
| `slots`, `ring` | the GPU still used the next command buffer slot; a ring had no room |
| `stream` | an appending stream output or `DrawAuto` waited for the draws before it |
| `other` | a run of more than 64 copies, or records that need no GPU work. The rest is submitted at the next attempt |
| `gfx_ibs`, `gfx_fences` | command buffers, and submissions to the GFX ring with one fence each; they are equal without `GfxDrawBatch` |
| `sdma_fences` | batches of copies and empty submissions on SDMA |
| `engine_changes` | submissions to another engine than the submission before |
| `engine_waits` | submissions that wait on the GPU for the other engine (`GfxEngineWait`) |
| `frame_copies`, `frame_copy_us` | frames that SDMA copied for the display, and the time that the CPU waited for them. It includes the draws and copies in front of the frame copy |

Busy means submitted and not completed. It includes cache flushes and waiting behind
other work of the same ring, so it is not the load of the shader cores. It excludes
draws of `ps4ogl.dll`, VidMm copies on SDMA engine 1 and video decoding. The fences and
changes exclude the frame copies too.

`gpu_us` near `ms * 1000` means that the GPU limits the frame rate. If
`gpu_us + gpu_unsure_us` is far below it, the CPU does. `submit_us - kmd_render_us -
kmd_emit_us` is about the time in `dxgkrnl.sys`, including its waits for queue room.

A `lock_us` near `ms * 1000` means that the program waits for the GPU in locks. A
`submit_us` near it means that submission waits, as when too much work is queued. A
program that ends or stops presenting loses the counts since its last line.

**Measure on a console.** To compare builds or values:

1. Record the LiberNT revision, the PS4OpenNT commit, the console model, and the hashes of
   `ps4gpu.sys`, `dxgkrnl.sys`, `dxgmms2.sys` and the AMD64 and i386 user-mode drivers.
2. Set `UmdStatsPresents` to `300` and restart the program, or the console for DWM.
3. Record the `SCLK=` line of `C:\Windows\ps4gpu.log`.
4. Run `ps4ctl gpu state` before and after each scene, and record `PS4_WDDM_COUNTS` and
   `PS4_WDDM_FENCES`.
5. Measure an idle desktop, a window dragged for 30 seconds, one Direct3D 9 program and one
   Direct3D 11 program, with at least five lines each. The kernel fields cover the whole system,
   so read them from one Direct3D 10 or 11 process, such as DWM.
6. Repeat with one value changed at a time, and restart in between.

Divide the counts by the frames of the whole system (`frame_copies`), not by `presents` of one
process: `gfx_fences / frame_copies` is the cost of small submissions, `engine_changes /
frame_copies` and `engine` that of copies between draws, and `frame_copy_us / frame_copies` the
wait of each frame.

**Updates without a wait.** Direct3D 10 and 11 do not wait when a program calls
`UpdateSubresource` for part of a buffer, or for a texture, that the GPU still uses. The driver
writes the data to upload memory, at most 16 MiB per device, and queues a GPU copy behind the
commands that use the old content. The CPU still waits for more than 32 copies in a batch, data
that is not made of whole DWORDs, parts of block-compressed textures, depth textures, shared
resources, and when the upload memory is in use. To compare, set `UmdStagedUpdates` (`REG_DWORD`,
in the same registry key) to `0` and restart the program. `Map` with `WRITE_DISCARD` of a
dynamic texture with one subresource of up to 8 MiB gets other memory, as it does for buffers.
Buffer copies run on SDMA, so `GfxBufferCopies` can make many small updates cheaper.

The debug files of `PS4_D3D11_DXBC_DUMP_DIR` need the variable when the program creates the
device; draws do not look it up again.

**Experiments.** These values are in the same registry key, are off by default, and exist
to compare frame rates. None has been qualified on hardware. Use `1`, except where the
table names other values.

| Value (`REG_DWORD`) | Effect | Applies after |
|---|---|---|
| `WddmCachedRam` | the CPU maps the RAM segment, which holds the surfaces of GDI and DWM and staging textures, cached instead of write-combined, and the GPU always probes the CPU caches for it; `WddmUnsnoopedRam` then has no effect. `ps4gpu.log` has a line that starts with `WddmCachedRam=1` | a restart |
| `WddmUnsnoopedRam` | the GPU accesses the write-combined RAM segment without probing the CPU caches; `ps4gpu.log` then has a line `WddmUnsnoopedRam=1: RAM segment is unsnooped` | a restart |
| `UmdDepthInVram` | Direct3D 10 and 11: depth textures without MSAA that the CPU does not map and other programs do not share prefer the local VRAM segment, as color textures always do; without room they stay in RAM | a restart of the program |
| `GfxDrawBatch` | `1`: up to 16 consecutive plain draws and clears of a submission share one fence and one interrupt, with every cache flush between them; `2`: in addition, consecutive draws to the same targets run without a flush between them if neither reads a target. `ps4gpu.log` then has a line that starts with `GfxDrawBatch=` | a restart |
| `GfxBufferCopies` | byte copies of up to 256 KiB (`CopyResource` and `CopySubresourceRegion` between buffers, and small tiled textures) run as CP DMA on the GFX ring instead of on SDMA; `ps4gpu.log` then has a line that starts with `GfxBufferCopies=` and names the engine | a restart |
| `GfxEngineWait` | draws on the GFX ring and copies on SDMA wait for each other on the GPU, so the driver submits the next work without waiting until the other engine is idle; `ps4gpu.log` then has a line `GfxEngineWait=1: GFX and SDMA wait for each other on the GPU` | a restart |
| `GfxHiZ` | Direct3D 10 and 11 on Liverpool: the depth unit keeps the depth range of every 8x8 tile (HTILE) and rejects hidden tiles without reading their depth. `ps4gpu.log` then has a line that starts with `GfxHiZ=1` | a restart |
| `ScanoutFlip` | each new frame is copied to a hidden buffer in VRAM, and the display controller shows it from the next vertical blank on, instead of a copy to the picture on the screen. `ps4gpu.log` then has a line that starts with `ScanoutFlip=1` and, after the first frame, `ScanoutFlip: the first flip reached the screen` | a restart |
| `PresentSourceWait` | the copy of a frame to the display waits for the last draw that uses the frame, and not for the draws of all programs; `ps4gpu.log` then has a line `PresentSourceWait=1: frames wait for their own draws` | a restart |

`WddmCachedRam` is for a slow desktop: the CPU reads write-combined memory many times slower
than cached memory, and scrolling, blending and text read the surface. Writes can become
slower, because the CPU first loads each cache line, and so can the GPU, whose probes then
find data. Stale rectangles or stripes mean that something reads the memory without a probe:
delete the value and restart. A program that reads back with `Map` gains from it too.

`ScanoutFlip` is for tearing: without it, the copy of a frame races the beam. It does not save
the copy. The surfaces that dxgkrnl presents lie in the RAM segment, and the display controller
reads VRAM only, so the driver flips between three buffers of its own and cannot show a surface
of a program or of DWM directly. The rules:

- A frame appears at the vertical blank after its copy, up to one refresh later than without the
  value. The driver does not wait for it: a newer frame replaces one that still waits, so the
  frame rate does not change. Pacing and the present queue of dxgkrnl, with a depth of one, do
  not change either.
- The three buffers share the 32 MiB scanout window, so 1920x1080 works and 2560x1440 or 3840x2160
  keeps the copies, and the log line says `copied to the screen`.
- The buffers are never freed while the device runs, so no freed surface can be on the screen.
- Partial updates, a hidden source, a mode change, the stop of the device, a warm restart and the
  stop screen first go back to the fixed scanout, which is the first of the three buffers.
- If the display controller does not report the buffer in use, or the first flip does not reach
  the screen within 50 ms, the log has a line `ScanoutFlip is off until the next start` with the
  reason, and frames are copied as before.

`PresentSourceWait` is for a desktop that stutters while another program keeps the GPU busy.
Expect a lower `frame_copy_us / frame_copies`. The rules:

- The driver remembers the last GFX submission that uses each of the 8 surfaces presented last. A
  surface that is not among them waits for all draws, as without the value.
- A draw of ps4ogl into a buffer object counts as a use of every surface.
- The copy still runs behind all earlier copies of SDMA0. With `GfxEngineWait`, one of those can
  wait for the draws of another program.
- An unfinished frame on the screen means that the driver missed a use: delete the value and restart.

Corrupted images or a hang with `WddmUnsnoopedRam` mean that something depends on the probes:
delete the value and restart, from safe mode if necessary. `UmdDepthInVram` can make a
program slower if its depth textures push color textures out of VRAM, or if it reads depth
back with the CPU.

For `GfxDrawBatch`, compare `1` first and `2` afterwards. Draws with a geometry shader,
tessellation, stream output, UAVs, MSAA, queries or predication, compute work and copies
keep a submission of their own. If only `2` corrupts images, the rules in
`Ps4Gfx3dGetDrawTargets` miss a hazard. `gpu_us` is less exact with either value, because
the driver sees fewer completions.

`GfxBufferCopies` is for programs that copy between draws: the driver starts work on one
engine only when the other is idle, so each such copy otherwise drains the GFX ring twice,
unless `GfxEngineWait` is on.
It has an effect only if the predicated linear copy probe passed at startup. Copies that
overlap, are not aligned to 4 bytes or are longer stay on SDMA, like copies of linear textures.
Stale or missing vertices, indices or constants point at this value.

`GfxEngineWait` is for the same programs, and covers every copy, also large and linear ones.
Compare both values off, each alone, and both on. Expect `engine` of `kmd_stalls` near zero, and
lower `gpu_starts` and `submit_us`; `GfxEngineWait` moves those stalls to `engine_waits`, and
`GfxBufferCopies` lowers `engine_changes`. The rules:

- The first submission after a change of the engine waits until the fence of the other engine
  in memory has the last value that work got. Later ones on the same ring need no wait.
- Shortly before the low 32 bits of a fence wrap, the driver waits on the CPU as without the value.
- Work for the software renderer still waits until both engines are idle.
- While such a wait is open, preemption does not reset the GFX engine, because that would release
  copies before the draws in front of them run again. It waits for both engines, and a hang goes
  to TDR. Do not combine the value with the preemption probe, which holds the GFX ring on purpose.
- Frame copies and other users of SDMA0 also queue behind a copy that waits for draws.

Stale or missing textures and buffers, or new `tdrs=` or `faults=` in `ps4ctl gpu state`, point at
this value: delete it and restart.

`GfxHiZ` helps programs that draw much geometry behind other geometry; it does not make a draw
cheaper whose pixels are visible. It covers `DEFAULT` textures of up to 4096x4096 texels with
depth or depth and stencil, one mip, one slice and no MSAA, that are not shared. Each grows by at
most 1 MiB. The other rules:

- The planes stay expanded, the state that AMD's PAL calls `DepthStencilDecomprWithHiZ`. Shader
  views, copies and the CPU read the same texels as without HTILE, so nothing is decompressed.
- There is no compression and no fast clear. Both leave planes that nothing but the depth unit can
  read, and need an expansion before every other use, which the driver does not have.
- The use starts with `ClearDepthStencilView` of the whole depth, without predication. That clear
  first fills the HTILE with full ranges.
- `UpdateSubresource`, a copy to the depth, or a failed submission makes the ranges wrong. The
  driver then ignores HTILE for the texture until the next such clear.

Tested only by host tests of the records and register values. Geometry that is missing in blocks of
8x8 pixels, or that flickers, points at this value.

## Limiting UART Diagnostics

On an image that supports this option, add `KDGPUONLY=1` to the `loadoptions` of the LiberNT BCD entry actually in use, retaining the other options. There is no need to enable the debugger or configure a COM port. After booting, confirm `KDGPUONLY=1` in the current `SystemStartOptions`; removing the option or setting `KDGPUONLY=0` restores normal logging on the next boot. The option is read by `pci.sys`; the kernel and the HAL do not know it.

In this mode, only prints of the `DPFLTR_IHVVIDEO_ID` component reach the UART. `lastboot.log` and an attached debugger always get all of them. Registry masks, for example `WIN2000`, can stop `DbgPrintEx` calls at the source, but they do not filter entries passed directly to KD before being written. The `dwmprof capture` report preserves DXGKRNL producer, packet, and pinning-error records through the `IHVVIDEO` category in the new `dxgkrnl.sys`. For a complete report, set the `IHVVIDEO` mask to `0x9` (ERROR and INFO levels) in `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Debug Print Filter`.

On PS4, `pci.sys` copies KD prints to UART (`drivers/platform/ps4pci/ps4uart.c`) and applies the filter until the system crashes: from then on every print goes out. The copy starts when `pci.sys` loads; earlier prints are only in `lastboot.log`. The messages of `pci.sys` about the EMC, power-off and reset are ordinary prints, so the filter hides them until a crash. The option does not change logging by the earlier bootloader or the separate `ps4gpu.log`.

`PS4GPU_RESERVE_WDDM_VRAM=ON` (default `ON`) removes the maximal free tail that reaches the end of the CPU-visible VRAM aperture from the GMC7 allocator. The aperture is resolved at runtime: on Liverpool/Gladius, `MC_VM_FB_OFFSET` and `MC_VM_FB_LOCATION` take precedence over the legacy PCI BAR0 aperture when both registers are valid. The reservation is derived after hardware bring-up, so boot scanout, permanent engine allocations, and the WDDM bounce pool remain in the prefix. There is no compile-time VRAM capacity. The miniport records separate CPU and GPU MC addresses, but this option alone does not map or expose the range to VidMm. If the reservation cannot be separated safely from system RAM or the MC framebuffer aperture, it remains disabled while DCE8 retains the display path.

Before reserving, the miniport checks the physical RAM range list returned by `MmGetPhysicalMemoryRanges`; an unavailable or unreliable list, a GART collision, or an MC/CPU size mismatch at the candidate range blocks the reservation. Page-table ownership metadata is allocated from the resulting reservation size rather than a fixed-capacity array.

`PS4GPU_ENABLE_VIDMM_VRAM=ON` (default `ON`) maps this range as write-combined and exposes it to VidMm as a separate local segment, provided the hardware WDDM and GFX3D queues have started. Nonshared linear D3D11 `DEFAULT` buffers and color textures without application-declared CPU access prefer this segment at creation and when placed again after eviction, with RAM/GART as a fallback. Scanout and the 2D path continue to use segment 1. VidMm zeroes new locations before exposing them and, by default, copies linear contents through a CPU mapping; GFX and SDMA use a separate MC base. The default build also enables the implemented WDDM GPUVA submission and preemption/reset paths; destructive qualification probes remain registry opt-ins and are not enabled by this change.

`ps4ctl gpu gart [samples]` reads GART occupancy and the largest contiguous free range in 4 KiB pages, without mapping pages or submitting GPU work. `peak_used_pages`, `peak_end_page` (exclusive end), and `failed_fits` are counters since controller startup; `largest_free_pages` applies at the time of the read. This is not a measurement of free ranges *within* the VidMm pool. `PS4GPU_WDDM_RAM_MIB` defaults to `192`; the `208` variant is intended to compare capacity under the same workload without changing eviction policy. The value denotes the preferred physical-allocation size, not a guaranteed allocation. Before comparing, confirm the actual segment size and the available GART level.

A linear `FILL` can be performed by SDMA in both RAM/GART and local VRAM; zeroing an allocation before publication does not depend on the SDMA queue. Console qualification must use a matching set of `ps4gpu.sys`, `dxgkrnl.sys`, and `ps4d3d11.dll` on a recoverable test medium. Host tests do not confirm residency or hardware coherence. Production builds publish the dynamically resolved VRAM segment; pressure, recovery, and DWM regressions remain covered by the console qualification profiles rather than startup probes.

In an SSH session, set `D3DFEAT_PS4_VRAM=1` and run `d3dfeat.exe`. The probe uses the dedicated-memory capacity reported by the adapter by default; set `D3DFEAT_PS4_VRAM_MIB` only when an exact independent capacity check is required. The test requires process segment usage to increase by at least 2 MiB after two buffers are created. It also checks zeroing of a new buffer and a complete pattern readback after D3D11 copies. `D3DFEAT_VRAM_EVICT` then forces eviction of a separate 3 MiB buffer and its restoration to the VRAM segment through D3DKMT. The size exceeds the single-packet copy limit of CIK SDMA. The residency counter must decrease and increase by 3 MiB, and every pattern byte without repeated pages must match. The test forces neither reset nor eviction of other processes.

The separate `D3DFEAT_PS4_VRAM_PRESSURE=1` mode restores a 1 MiB buffer after VRAM has been filled to the point where another 1 MiB buffer no longer fits. After the filling buffers are released, the probe checks both segment counters and compares the full contents of the restored buffer. `placement=ram_fallback` means restoration to the RAM segment, not automatic eviction from VRAM; `placement=local_reclaim` means space reclaimed in VRAM. The probe does not fill the RAM segment.

When placing a linear, physically addressed buffer again, VidMm attempts to reclaim space in its explicitly preferred, directly mapped VRAM before moving to RAM. It does not evict pinned or actively mapped buffers. `D3DFEAT_PS4_VRAM_PRESSURE=reclaim` requires `placement=local_reclaim`, matching data, and no RAM increase. The `ram` mode retains explicit residency references to the local filling buffers. It requires `placement=ram_fallback`, a 1 MiB RAM usage increase, no evicted allocation, and matching contents for all buffers. Mode `1` accepts both paths but does not force a move to RAM.

`D3DFEAT_PS4_VRAM_PRESSURE=prepare` is used only to prepare an isolated test when the runtime-resolved local segment is exactly 32 MiB and DWM occupancy limits its own filling buffers. It pins them like `ram`, but retains the target's normal priority. `placement=local_no_own_victim` means local restoration of the target without a RAM increase or eviction of its own buffers; the final `result=pass` also requires all data to match. The mode may evict a background allocation; only a matched VidMm trace together with ownership measurement can confirm whether it was DWM. Preparation does not count as `reclaim` or `ram`.

Space reclamation in the physical RAM and VRAM segments reserves a specific aligned range in `dxgmms2` before `dxgkrnl` begins eviction. Other allocations may occupy free space outside that range, but cannot take any part of it. VidMm pins every colliding allocation and preserves its data before releasing the first location. A missing range or allocation race allows another location to be considered. A failure to save victim data cancels the reservation and ends the operation without eviction, even if the save returned `STATUS_NO_MEMORY` or `STATUS_DEVICE_BUSY`. An independent reservation of a range used by SDMA may then remain active. The reservation does not count toward residency until the allocation is committed. Install the new `dxgkrnl.sys` and `dxgmms2.sys` together for the test.

The `victims_verified` result gives the number of buffers identified as nonresident after automatic eviction whose entire contents matched their assigned pattern after readback.

On a recoverable test medium, `VidMmSdmaTransfer=1` (a `REG_DWORD` in the `ps4gpu` driver key) enables qualification of experimental migration of linear allocations between backing store and the VRAM segment. It requires `PS4GPU_ENABLE_VIDMM_VRAM` and matching versions of `ps4gpu.sys`, `dxgkrnl.sys`, and `dxgmms2.sys`. The driver removes and commits the flag before starting: after a successful probe, SDMA remains active until adapter shutdown, and the next boot without rearming returns to the CPU path. VidMm uses only SDMA1 and a private RAM buffer mapped through GART; ordinary WDDM submissions continue to use SDMA0. Missing SDMA1 or mismatched data at a completed fence leaves the CPU path in place. Before exposing the VidMm interface, the driver compares the entire first and last page in both directions, with separate patterns and corresponding offsets in the RAM buffer. An unconfirmed fence blocks publication of the local segment for that adapter startup.

If the wait limit is exceeded during migration, the staging buffer and the segment range (source or destination) remain reserved even if the allocation was released. After recording the reservation, `dxgkrnl` schedules TDR according to adapter policy without waiting for the next WDDM submission. Outside reset, only actual completion of the SDMA1 fence permits the buffer to be reused and the range released. A failed transfer is not retried in the same call, and a late readback is not published. Without the flag, the existing CPU path remains active. The option does not enable WDDM GPUVA.

Qualify migration without `WddmGpuVaProbe`. If the GPUVA probe was armed and starts, SDMA is not qualified in the same boot, and its flag remains unused. After the `VidMm SDMA1 full-page upload/download PASSED (first and last page)` entry appears in `gpu-log`, run the eviction test and `D3DFEAT_PS4_VRAM_PRESSURE=reclaim`. Require separate `completed first VidMm SDMA download` and `completed first VidMm SDMA upload` entries with `engine=1`, emitted only by actual migrations rather than by the startup probe; a matching pattern without these entries may come from the CPU path. The entries report `reset=0` before the first TDR and reappear after a successful reset, with a number matching `ResetFromTimeout #N`. A reset with zero pending submissions does not replace a recovery test for a hung queue.

After comparing the data, the miniport requires `post-qualification drain result=0x00000000` before exposing SDMA migration. This is the same GFX/MEC and SDMA check used during reset, without stopping engines or changing fences. If the drain is unconfirmed, the migration interface remains unavailable and staging remains reserved until adapter shutdown. This is not a reason to force TDR.

`WddmGfxDrainProbe=1` checks GFX/MEC drain without changing state. On a medium with an independent rollback path, mode `2` additionally stops a **healthy** MEC queue after a successful drain and before application submissions. A positive result requires `result=0x00000000 compute=1`, followed by `MEC stop=0x00000000 published=0`. A missing second record does not count as passing the probe. Do not force a hang or TDR; the probe does not confirm interruption of active work. If stoppage is not confirmed, the miniport retains the buffers and closes hardware submissions.

`WddmGfxResetProbe=1` is a separate probe on a medium with verified offline rollback. During this boot, the miniport does not expose experimental UVD, but still checks that UVD does not own active DMA. Before enabling interrupts, it also checks SDMA, GFX, MEC, and the GART root. After confirmed MEC stoppage, it reads both GFX reset edges and the memory-controller state (`verified stop`). It then rearms the same RB0 with the next fence (`rearmed RB0`); MEC remains disabled. A positive result requires both records, `WddmGfxResetProbe result=0x00000000`, successful startup rendering, and observation of the image. Do not combine it with other probe flags. Missing confirmation closes submissions and retains the buffers. The probe does not cancel active DMA, is not used during TDR, and has not yet been qualified on PS4.

If an earlier GART invalidation left an unconfirmed mapping, the probe refuses without sending a new invalidation request. A later VMID 0 response neither accounts for the retained pages nor lifts the quarantine.

`VidMmSdmaTransfer=2` is intended only for a probe with a `dxgkrnl.sys` that supports scheduling TDR and releasing the pending reservation after reset. It arms only after copy qualification and confirmed drain. The first successful 3 MiB download to staging returns a test timeout without publishing data; the miniport refuses to release the reservation until reset succeeds. Do not manually schedule a second TDR: verify whether the timeout itself triggered recovery. `dxgkrnl` confirms the actual fence and releases the range before recreating the allocation. In order, require `late-fence probe deferred completed download`, `ResetFromTimeout`, `retired quarantined VidMm fence`, and `RestartFromTimeout`, and look for `reset released retired transfer hold` in UART. If UART did not retain that line, a completed `RestartFromTimeout` confirms release only with a `dxgkrnl.sys` that actually supports this path loaded. Repeat ordinary migration on the new device. This checks reservation handling after a late readback, not recovery from a hung queue.

`VidMmSdmaTransfer=3` extends mode `1` with the RAM segment without injecting a timeout. The startup GART→GART probe compares separate patterns in both directions through two private staging pages; it does not write to the WDDM RAM pool or increase its size. After `VidMm SDMA1 GART-to-GART full-page upload/download PASSED`, run one `D3DFEAT_PS4_RAM=1` between `dwmprof start` and `dwmprof stop <session>`. Save the probe's stdout, the `boot-log` or UART excerpt covering only that capture (including `DXGK_PRODUCER_COUNTS`), and `gpu-log` from a fresh boot. In the parent repository, `python3 tools/ps4-lan-tests/check-vidmm-sdma-ram.py probe.log kernel.log gpu.log` requires the entire pattern to match and one successful 3 MiB copy in each direction for the probe PID. It separately confirms both directions on SDMA1 in segment 1 and rejects a result after reset. The size in the `completed first VidMm SDMA` entry may refer to an earlier allocation from another process; the counters for its PID determine the size of the relevant probe. Only this test checks a copy through the actual segment mapping. Allocations larger than staging remain on the CPU path. The ordinary VRAM probe should separately produce both entries with `segment=2`. Compare Chrome and Steam with mode `1` under the same workload; passing the copy alone does not confirm improved smoothness.

Mode `3` records `VIDMM_RAM_TIMING` separately for successful RAM reads and writes, after the first operation and then every 128 operations. These are sums since startup of the current adapter, excluding startup probes, failed copies, and CPU fallback. The time unit is 100 ns: `lock_100ns` measures the wait for staging, `copy_100ns` the CPU copy between staging and the caller's buffer, and `fence_100ns` the wait for SDMA1 writeback (including wake-up delay). The remainder of `total_100ns` includes, among other things, the GMC lock, flush, and submission composition. `wc_stream_bytes` counts reads from the WC buffer while writing to staging when `dxgkrnl` exposes the copy for the compatible interface in version `3`. With an older version, one of the modules rejects the interface and VidMm retains the CPU path. Compare increments with matching operation and byte counts. The sum may exceed the probe duration because it includes concurrent waits from different threads.

Before VRAM publication, the first SDMA1 timeout permits one repetition of the complete qualification only after confirmed recovery of the isolated fence and drain of GFX and both SDMAs. Unconfirmed recovery or a second timeout still blocks publication. This probe concerns private startup memory and does not replace the cancellation test for a real VidMm migration.

`dwmprof stop` can return `2` when no UMD domain exists. If `DWM_CAPTURE_DOMAIN id=2 status=00000000`, still collect the kernel data; without the full producer-counter set, the script will not count the probe.

On a real timeout, TDR may stop and recreate SDMA1 only for an isolated private VidMm copy. GFX and SDMA0 must be idle, all earlier SDMA1 fences completed, and no newer submission present. `SDMA1 recovered VidMm ... cancelled=1` means the driver confirmed stoppage without completing the copy; `completed` must remain below the identifier of the canceled copy. The expected order is stoppage confirmation, GART confirmation, recreation of an empty queue, `retired quarantined VidMm ... cancelled=1`, and `RestartFromTimeout`. Missing confirmation retains the reservation and blocks adapter restart.

`VidMmSdmaTransfer=4` performs a one-time cancellation probe on a recoverable SSD. After successful VRAM qualification and drain, the first real 3 MiB eviction (`D3DFEAT_PS4_VRAM=1`) fills private staging with a marker, stops empty SDMA1 before publishing WPTR, and waits for a real fence. Before invoking the probe, the paths of both services can be set to the reference set for the next boot while leaving the loaded pair and candidate miniport in place. Expect the eviction timeout and automatic TDR; do not schedule a second reset. Require `halted=1 published=1`, the previous fence read at timeout, `cancelled=1 staging_untouched=1`, one release of the segment 2 reservation, and a successful `RestartFromTimeout`. The next probe must compare the full pattern with newer fences in both directions. On PS4 Slim, the probe canceled fence 5 with fence 4 completed, staging remained untouched, and subsequent migrations completed fences 6 and 7. This probes pending work before command fetch, not interruption of a copy already executing or reset with other active submissions. Mode `2` still covers the separate case of a download that has already completed.

`VidMmSdmaTransfer=5` retains hardware VRAM migration in both directions, but uses SDMA1 for RAM eviction only. RAM restoration uses the previous CPU copy without copying to staging. Startup qualification still compares both directions on private pages, and `VidMm RAM policy download=SDMA1 upload=CPU` confirms the rule for actual migrations. For the 3 MiB probe, use the same validator as for mode `3`, with `--download-only`: it requires a separate `cpu_write_system_segment` for the probe PID and no hardware write in the RAM segment. This is a comparison mode, not the default setting.

`VidMmSdmaTransfer=6` tests recovery after a partially executed 3 MiB download. On empty SDMA1, it publishes only the copy of the first page to private staging and its hardware fence. The remainder and the final fence never enter the queue. On a recoverable SSD, use the same VRAM probe and rollback procedure as in mode `4`. Require a completed `prefix_fence` in the timeout log and cancellation of the final number, `prefix_copied=1 suffix_untouched=1`, a single release of the reservation after reset, and the full pattern in the next probe with newer fences in both directions. Partial data does not reach backing store. PS4 Slim confirmed all these stages (first-page fence 5, canceled number 6, repeated copies 7/8). This is a controlled interruption after the first page, not evidence that a single DMA packet can be interrupted during a write.

`VidMmSdmaTransfer=7` compares a startup CPU copy with a direct SDMA1 read of the same 3 MiB of WC pages from a private MDL into the same RAM buffer. It checks every word and overwrites the destination between trials so that the CPU result cannot count as DMA. After a real fence, it requires the source to be detached and drained. If the fence or GART invalidation is unconfirmed, it retains the pages and blocks hardware submissions for that boot. Expect `VIDMM_DIRECT_WC bytes=3145728`, a nonzero fence, and `VidMm direct WC startup probe result=0x00000000`. Compare `cpu_100ns` with the sum of `map_100ns`, `dma_100ns`, and `unmap_100ns`, not with the fence time alone. This is a one-time probe on private buffers, without application-allocation migration or smoothness measurement.

`StartScanout` consumes `VidMmSdmaTransfer` even when quarantine or another probe prevents the SDMA probe from starting. The `one-shot opt-in consumed` entry alone does not mean that the copy was performed.

GMC7 can prepare a contiguous GART window for a subrange of noncontiguous RAM pages described by an MDL, including when the transfer starts in the middle of a page. The MDL path requires fresh TLB invalidation confirmation before exposing the address or releasing slots. If mapping cannot be confirmed after entries have been written, the address is not exposed, and the slots and RAM pages remain reserved until GMC shutdown. VMID 0 requests are serialized during TDR as well. An unconfirmed request from the older GART path blocks both new MDL windows and new VidMm SDMA copies until GMC is reinitialized. VidMm returns to the CPU path, but it can still check the fence of a previously submitted copy and release the protected range only after it completes. Later invalidation confirmation does not remove the block.

GTT allocation or release and external mapping require VMID 0 invalidation confirmation. An unconfirmed operation retains RAM pages and GART slots in quarantine; on an external-mapping error, the owner must also retain its backing. If the caller loses the handle to such an allocation, its memory remains reserved until the end of system operation; later confirmation alone does not lift quarantine.
A detected GART quarantine blocks warmboot preparation and adapter shutdown through WDDM.

The basic SDMA test uses two private pages until adapter shutdown. The fill and copy are published together with one fence. After a timeout, a retry neither overwrites nor releases the pages until that fence is confirmed. The test does not submit GART operations after an unconfirmed invalidation.

The exception is initialization on PS4 Slim (`1002:9923`), before the adapter exposes the queue to clients. If the first SDMA0 test does not finish in time, the miniport confirms SDMA0 stoppage through reset, drain of both engines, and fresh VMID 0 invalidation. Only then does it reinitialize the queues and submit a new test. It does not carry forward the previous fence. If any confirmation is missing or the second test fails, the driver does not start the hardware WDDM queue. This is not queue resumption after TDR during operation.

The private GMC7 GPUVM uses two-level tables with 64-bit entries. Before changing leaves, it checks all physical addresses and prepares missing tables so that an address error or out-of-memory condition cannot overwrite part of an existing mapping. Changing a mapping and releasing memory require completion of GFX, compute, and SDMA work for the relevant VMID. An unconfirmed root change or TLB invalidation blocks VMID reuse and release of the associated tables and memory while the adapter is operating. The default KMD build exposes the WDDM GPUVA page-table and virtual-submission paths; the separate user-mode D3D11 GPUVA capability remains independently controlled.

The WDDM table-writing module encodes GMC7 entries in local VRAM. It reports a directory size of 8 KiB (1024 8-byte entries). In accordance with the [`DXGK_GPUMMUCAPS`](https://learn.microsoft.com/windows-hardware/drivers/ddi/d3dkmddi/ns-d3dkmddi-_dxgk_gpummucaps) contract, it uses segmented `GPU_PHYSICAL` addresses for ordinary processes and accepts `CPU_VIRTUAL` only from the paging process during its initialization or restoration.

The root address and entries pointing to leaf tables are in the MC window (`MC_VM_FB_LOCATION`); final entries for VRAM pages use the physical base from `MC_VM_FB_OFFSET` without the `SYSTEM` bit. This corresponds to the distinction in the Linux CIK driver: `amdgpu_gmc_pd_addr` and `amdgpu_gmc_get_pde_for_bo` obtain table BO addresses, while `gmc_v7_0` sets the base of VRAM pages used to map resources. The direct DMA path and GART VMID 0 retain their existing MC addresses.

On a test medium, `WddmGpuVaProbe=1` (a `REG_DWORD` in the `ps4gpu` driver key) arms a one-time probe before VRAM is exposed to VidMm. The driver removes the value and requires `ZwFlushKey` to succeed before starting the probe. Missing confirmation causes the probe to be skipped; the next controlled run requires rearming. The probe checks a full page in each consecutive run:

1. `run=0`: an SDMA copy through the indirect command buffer (IB) on VMID 0, with MC addresses for the same pages as in the first GPUVA copy. If the control check does not pass, the probe does not assign the root to a nonzero VMID.
2. `run=1`: a copy of the same pages through tables written by the WDDM path and assigned to a free nonzero VMID.
3. `run=2`: after the first copy completes, only the source-page entry is changed, TLB invalidation is confirmed, and the same GPUVA is copied again with a new pattern. The root and VMID remain pinned until the probe ends; unconfirmed invalidation (`stage=remap-invalidate`) blocks resubmission.

`WddmGpuVaProbe=2` performs the same probe on a separate boot, but in runs `run=1` and `run=2` changes only the command-buffer page from VRAM to a coherent RAM page (`ib_domain=system`). The root, directory, source, destination, and command-buffer GPUVA address remain the same. `run=0` still checks the copy through MC with the buffer in VRAM. Compare `run=1` for both values on the same build: a passing RAM probe when command fetch from VRAM fails points to the VRAM leaf path; if both runs report a fault at the IB address, the probe does not isolate a shared-translation issue. An unconfirmed fence, root assignment, or detachment retains the RAM page until GMC shutdown.

`WddmGpuVaProbe=3` on PS4 Slim (`1002:9923`) leaves the command buffer in VRAM. In translated runs it adds a root-base write, a request to invalidate the TLB for the VMID, and an ordered register read in the SDMA0 ring before fetching the IB (`ring_vm_flush=1`). The read orders the operations but is not a second invalidation confirmation; the driver still requires the existing CPU confirmation. Physical control `run=0` and the default boot remain without this prefix.

`WddmGpuVaProbe=4` runs the VRAM variant without the mode `3` prefix. Before assigning the VMID, SDMA copies the entire root and the first leaf table (12 KiB) through MC to a separate area. `MC table readback PASSED` means all bytes read by SDMA match the CPU view. This does not prove that the translation unit read those tables; subsequent runs with GPUVA still check that part.

`WddmGpuVaProbe=5` changes only the virtual addresses of translated runs: the IB, source, and destination start at `0x201000`, through PDE 1. The physical pages, VMID, and MC control remain the same as in mode `1`. This probes outside the lowest GPUVA range; it does not change table geometry or GMC configuration.

`WddmGpuVaProbe=6` repeats mode `1` with VMID 8 forced, using the second GMC base-register bank. MC control, tables, GPUVA addresses, and SDMA0 remain unchanged. If VMID 8 is unavailable, the probe ends before submitting a translated copy, without moving to another VMID. Compare the first translated run (`run=1`): the same fetch error on VMID 8 rules out the issue being limited to VMID 1, but does not by itself identify the cause.

`WddmGpuVaProbe=7` is a negative probe. After normal MC control and assignment of the tables to VMID 1, it gives SDMA the IB address `0x80001000`, outside the 2 GiB GPUVA aperture. Data addresses and tables remain as in mode `1`; the probe does not change GMC configuration, perform a remap, or expose VRAM even after the fence returns. Before every translated submission (including in the other modes), the probe reads `GMC7 probe` to confirm that the hardware sees the correct root, `start=0`, `end=0x7ffff`, and enabled two-level tables with 512 entries per leaf. A mismatch ends the probe at `stage=vm-config` without submitting a translated copy. Compare the status with mode `1` only after finding a fault at `0x80001000`. A matching status confirms a shared signature, not an identical cause.

`WddmGpuVaProbe=8` repeats that check with the IB at `0x4000` in the same leaf table as mode `1`, but through a confirmed zero PTE. The range, root, VMID, and data entries remain unchanged. Compare the status only after finding a fault at `0x4000`. As in mode `7`, there is no remap or VRAM publication.

`WddmGpuVaProbe=9` leaves the root, IB, and data in VRAM, but copies the leaf table to a dedicated RAM page. The PDE points to its physical address with `SYSTEM|SNOOPED` (the flags for a system table in Linux CIK); the GPUVA addresses and VMID 1 are the same as in mode `1` on a free adapter. After the first successful copy, the probe updates the leaf in RAM and invalidates the TLB before remapping. Missing confirmation of the fence, change, or root detachment retains the RAM page until GMC can be shut down safely. The variant does not change the PDE encoder for applications.

`WddmGpuVaProbe=10` checks the same GPUVAs and VMID 1, but sets the base directly to the VRAM leaf and limits the range to its 512 pages. It changes the shared context depth only before publishing the adapter, and only when VMIDs 1–15 are free and their bases point to the idle directory. After a confirmed fence and detachment, it restores the depth and range and confirms fresh invalidation of VMID 1. An unconfirmed fence, detachment, or restoration blocks hardware submissions for that boot. On PS4 Slim, both variants passed the physical control check but reported an error fetching IB `0x1000` (`0x02077001`); remapping did not start.

`WddmGpuVaProbe=11` on PS4 Slim repeats mode `1`, adding a `GARLIC_FLUSH_REQ` request after HDP synchronization and before root assignment or VMID invalidation after a mapping change. This operation comes from the Linux PS4 SAMU path (`ps4_samu_vm_invalidate`, CIK BIF 4.1 register), not an assumed fix for SDMA. `garlic_flush=1` confirms that an ordered request was issued, not that it was executed. On the same build, both modes passed MC control, after which SDMA0 reported the same fault at `0x1000` (`0x02077001`, VMID 1). Fence 3 returning did not confirm the copy; neither mode reached remapping.

`WddmGpuVaProbe=12` performs only a physical full-page control check through GFX7 (`engine=gfx`, PM4 `DMA_DATA` packet in the IB), without assigning the root to a nonzero VMID. Mode `13` uses GFX7 for MC control, a copy through WDDM tables, and a copy after remapping. Both modes require confirmation that GFX/MEC are drained before the first submission. On PS4 Slim, the physical control check passed in both modes, but in mode `13` fetching the IB at `0x1000` reported a CP/PFP fault (`0x02076001`, VMID 1) without completing the fence. The miniport retained the pages and root and blocked hardware submissions. Warmboot from this quarantine stopped in the stub before RAM was reused. Do not use it to roll back a probe with an unconfirmed GFX fence.

After a fence, the GFX probe also requires drained rings, release of `GUI_ACTIVE`, no pending reads, writes, or DMA according to `CP_STAT`, and drained GFX and CP transactions in `MC_HUB_MISC_IDLE_STATUS`. An active read from the display controller itself does not block drain. An unreadable memory state blocks remapping and root detachment. GFX and SDMA reject a writeback that precedes the last published fence or a read from a missing mapping, and SDMA does not accept a number canceled by a confirmed reset, even after the first new submission is published. These checks do not confirm that active GFX work can be interrupted.

After a GFX timeout, the probe checks drain again. An actual late fence and confirmed drain permit the root to be detached after TLB invalidation, but the probe still ends in timeout and does not proceed to remapping. If drain is not achieved, quarantine applies.

`gpu-log` reports addresses, GMC registers, PDE/PTE entries, and recorded GPUVM faults (address, status, client). The probe requires an active IH (`stage=fault-monitor`) and drains pending ring entries before reading both fault counters, even when the fence is visible before the interrupt is handled. A completed fence does not mean the copy was correct: the probe performs HDP synchronization before the CPU reads the destination page, then compares the data. `WDDM GPUVA MC control PASSED` on a `run=1` failure distinguishes a translation-path failure from a failure of MC control itself. The final result is `WDDM GPUVA probe PASSED` or `FAILED`, with the stage, run, and status. An unconfirmed operation retains the VMID and page reservation, and a failure in a started probe blocks publication of the local segment for that adapter startup. Without the flag, the probe does not start or change segment configuration. It does not enable GPUVA for WDDM processes or application virtual submissions.

`WddmGpuVaProbe=14` qualifies isolation of two two-level roots through SDMA0. The expected `vmid` values for `run=0..5` are `0,1,1,2,1,1`: physical control, translated copy, source remap, copy at the same GPUVAs through a second root, another copy through the first root, then a copy after detaching and reassigning VMID 1 to a third root. The roots have separate data pages but share the physical IB page. Each copy checks a full page; the probe additionally checks that the previously written destination of the second context has not changed. Require `PASSED: copy, remap, same-VA isolation, detach and VMID reuse`, with no fault and no `root kept`. Failure of the first translated copy ends the probe before remapping, and every failure blocks publication of the local segment. If a translated-copy fence is unconfirmed, the driver attempts to recover only the isolated SDMA0 submission. The roots can be detached only after recovery and drain are confirmed; otherwise they remain quarantined. `WDDM GPUVA SDMA0 retirement` concerns cleanup after failure, not translation qualification. Run the probe only with an offline rollback path. It does not enable GPUVA for applications.

`WddmGpuVaProbe=15` on PS4 Slim (`1002:9923`) compares SDMA0 copies under VMID 0 and 1 with an identical IB, addresses, and entries in the working GART table. The driver uses three private GTT pages, checks queue idleness and free nonzero contexts, and temporarily sets a flat table with the VMID 0 base and range for VMID 1. Qualification requires `WDDM GART GPUVA copy PASSED` for both VMIDs with the same IB address and no fault, plus `restore=0x00000000` after VMID 1 is restored and TLB invalidation is confirmed. If the second copy fails after the first passes, the problem does not require WDDM tables or a two-level root. If alias rollback or the fence is unconfirmed, the pages remain pinned and startup quarantine blocks warmboot. This is a diagnostic check, not application GPUVA qualification. Run it only with an offline rollback path.

`WddmGpuVaProbe=16` performs the same check only when `VM_CONTEXTS_DISABLE` actually masks VMID 1. Before the second IB, it clears only that bit; after the probe, it restores the entire original value and verifies the readback. On PS4 Slim, `0x00003ffe` was read: after clearing the bit, both VMIDs copied a full page and restoration passed. The probe does not expose GPUVA to applications; native tables, remapping, and isolation still require qualification.

`WddmGpuVaProbe=17` repeats mode `14` on PS4 Slim only when the hardware masks both required VMIDs. After the physical copy and confirmed GFX/SDMA drain, it unmasks VMIDs 1 and 2 without changing the other bits. Every translated submission requires a confirmed mask. In addition to the mode `14` criteria, require an `isolation probe contexts-disable` entry with `restore=1` and a matching readback of the original value. Restoration requires both roots to be safely detached; without that or on a readback error, the driver enters startup quarantine. The rollback rules and lack of application GPUVA remain the same.

`WddmGpuVaProbe=18` repeats mode `17` on GFX instead of SDMA0. All six submissions must have `engine=gfx`; on timeout, the SDMA0 queue must not be recovered. A late fence without drain prevents the roots from being detached or the mask from being restored. The mode passed the host model but was not run on PS4. Do not run it without an offline rollback path and a plan for handling hung GFX; warmboot is not a rollback path for such a hang.

If the next boot overwrites `gpu-log`, read `WddmGpuVaProbeLast` in the same driver key. It consists of eight consecutive little-endian 32-bit values: mode, run number, stage, NT status, low and high halves of the fault address, GPUVM status, and client. Stages: `1` — preparation (including assignment or remapping), `2` — before submitting the copy, `3` — before detachment (including before VMID reuse in isolation probes), `4` — final result, `5` — before physical table readback. `0x103` means the probe is in progress. The stage record before the copy must be committed by `ZwFlushKey`; merely reaching stage `2` or `5` does not prove that DMA started. When the probe is not armed, the previous result is not overwritten.

Waiting on a paging fence uses the counter of the node that received the command, not the highest number completed across the entire adapter. Exceeding the time limit is still not evidence that the operation was canceled or stopped.

**DMA stoppage and recovery.** TDR and `StopDevice` retain buffers and mappings if completion of GFX, compute, and SDMA queue work cannot be confirmed. A failed TDR blocks resumption, and failed stoppage returns an error and permits cleanup to be retried. Completion of DMA operations and recovery from a hard hang still need to be confirmed on PS4. Emergency `wave-kill` is not hardware preemption.

`WddmGpuVaProbe=22` is a one-time, isolated hard-hang probe for native GFX on VMID 1. After a VMID 0 control transfer, it replaces the translated IB with a wait for a gate that is not released before reset. After a confirmed timeout, it starts the normal `ResetFromTimeout` path, requires a successful CP/GMC reset, ring rearming, and a second, correct submission on the same VMID before publishing VRAM. The flag is consumed before the probe; if reset fails, DMA remains quarantined, and the root and VMID are not released on the basis of the timeout alone. If SSH does not return, the probe ends without another warmboot and requires offline rollback. During reset, GART control retains and invalidates only verified active roots reserved for WDDM; a quarantined, internal, or register-mismatched root still blocks resumption.

`WddmGpuVaProbe=23` repeats mode `22` with the stall that mode `13` met on PS4: the GFX queue fetches its command buffer on VMID 1 through the unmapped page `0x4000`. Require `unmapped IB stalled GFX addr=0x4000` with at least one fault, then `hard hang recovered` and `PASSED: unmapped GFX IB fault, reset, restart and recovery submit`. `FAILED stage=fetch-fault-no-stall` means the queue passed the fault without a reset, and `stage=fetch-fault-unreported` means that it stalled without a fault interrupt for that page, or that the interrupt ring overflowed. Both results block publication of the local segment for that boot. The rollback rules of mode `22` apply. The mode passed the host model but was not run on PS4; run mode `22` first.

An empty ring and a completed SDMA fence are not sufficient to release memory. The check also requires idle reads and writes in the memory controller for every active queue and no pending requests or occupancy in either instance in SRBM.

If the GPUVA probe or startup migration qualification does not confirm a fence, or the probe does not confirm root detachment, the miniport records `startup DMA quarantined` and the reason. It does not publish the local segment and blocks hardware WDDM submissions, SDMA/2D frame copies, and private commands. Unconfirmed root assignment also retains its VMID and pages until hardware shutdown. The shutdown procedure resets only the specified SDMA queue and checks reset edges, ring and IB disablement, microcontroller stoppage, and absence of pending memory accesses. It does not synthesize the missing fence. `StopDevice` and TDR check queue state again; without confirmation, they still do not return memory. A data-comparison error alone, with a completed fence and confirmed detachment, does not trigger DMA quarantine.

`WddmSdmaStopProbe=1` performs the same shutdown procedure once during startup, without a GPUVA probe or SDMA migration. During this probe, the local segment and hardware submissions remain disabled until the next boot. Arm only this flag; the expected entry is `SDMA0 startup queue stopped via reset; no fence advanced`. Passing the probe on a healthy queue neither replaces qualification of stoppage after a GPUVM fault nor enables WDDM GPUVA.

On a running adapter, after queue drain is confirmed, TDR requires a fresh response to VMID 0 invalidation before pending WDDM submissions are removed or restart is allowed. If no response arrives, it retains their state and returns a reset error. This safeguard does not physically recreate a queue after fence loss.

Closing the gate in TDR or `StopDevice` also blocks new VidMm migrations through SDMA. Before the driver checks ring drain, it synchronizes with any copy that received permission before the gate closed. If that copy's fence does not return, the check cannot consider the queue drained or allow migration resources to be released.

Checking drain of an active SDMA0 or SDMA1 queue requires the hardware RPTR and WPTR to match the pointer published by the driver, even if the last fence has already returned. A mismatch or unreadable WPTR also blocks an isolated reset of the other queue.

After a successful miniport reset, `dxgkrnl` checks the pending migration reservation before recovering allocations. It releases the reservation only after a `Retire` confirmation from the miniport, without retrying the transfer. Missing confirmation still blocks recovery.

`WddmGfxDrainProbe=1` performs a one-time GFX/MEC check after the startup 3D probe and before WDDM submissions. It sends no DMA, forces no TDR, resets no queue, and does not change the decision to expose VRAM. Reading the MEC queue uses the SRBM selector and restores its previous value. `WddmGfxDrainProbe result=0x00000000` confirms state only at the time of measurement; `0x80000011` means the queue is still busy, and `0xc00000a3` means the read or state is unreliable. In the latter case, the `GFX7 drain unavailable` entry identifies the reason.

On PS4 Slim (`1002:9923`), the SRBM selector can also return zero after MEC selection. The queue-base read must then demonstrate a transition from the previous bank to the programmed MEC ring and back to the previous bank. A matching RPTR alone is insufficient: matching pointers, completed fences, and no GFX activity are still required. A probe result with `compute=1` covers the MEC queue.

On PS4 Slim, two system-forced adapter resets were confirmed after this fix: both `ResetFromTimeout`/`RestartFromTimeout` pairs returned correctly, the old device was reset, and the new one resumed work. Both calls found zero pending submissions. After resumption, space was reclaimed at the full 16 MiB VRAM, with verification of the evicted-buffer data and no RAM usage. This does not qualify recovery from a hang during DMA.

On PS4 Slim (`1002:9923`), SDMA0 stoppage was confirmed on a healthy queue and after fence loss in both GPUVA variants, with the IB in RAM and in VRAM. Both variants ended with the same fetch error at `0x1000` in VMID 1 (`0x02077001`, `SDM0`). Boot returned to SSH with hardware submissions blocked. This result qualifies stoppage after a startup-probe failure, not recreation of the hardware queues of a running adapter through TDR.

**HDMI connection state.** If the first HPD read on the retained UEFI link succeeds, the miniport exposes state polling through WDDM. A read error does not mean the monitor is disconnected. Image-mode programming and EDID reading were not changed.

Except for probes explicitly marked as performed on PS4, results concern Linux host tests and AMD64 builds. Windows 11 and a virtual machine were not qualified. D3D levels, GL versions, and availability of hardware video profiles were not raised.
