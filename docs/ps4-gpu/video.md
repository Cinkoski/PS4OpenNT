# Video on PS4: decoding and encoding

## Baseline

- **Decoder** accepts a compressed stream and returns image surfaces. `dll/win32/dxva2/decoder.c` retrieves profiles, formats, and configurations from the adapter's UMD and delegates decoding to its DDI; merely exposing DXVA2 does not mean support on PS4. D3D11 Video is a separate entry point for this type of functionality. The Vulkan backend in `dll/directx/wine/wined3d/decoder.c` is not evidence that the native `dll/directx/ps4d3d11` driver works.
- **CPU path:** `dll/win32/msmpeg2vdec/main.c` registers a synchronous H.264 decoder MFT, and `dll/win32/msmpeg2vdec/ffmpeg.c` opens the software FFmpeg decoder when the required libraries are available. This is not an internal DXVA2 fallback or hardware acceleration. Software image processing in DXVA2 (for example, scaling) also does not decode the bitstream.
- **Encoder** accepts frames and returns a compressed stream. The tree has no
  hardware encoder: the VCE driver and its NV12→H.264 MFT were removed. The
  hardware outline for a new implementation is in [vce.md](vce.md).

On 18 December 2026 (before the encoder was removed), the final PS4 Slim 9923
image registered decoder and encoder MFT classes in AMD64/WoW64; `ps4videocaps` saw one decoder MFT, but
still reported `codecs=0 formats=0`, no DXVA2 profiles, and no
`D3D11_VIDEO_SUPPORT`. `VideoFirmwareLegalConsent`, `UvdHardwareQualified`, and
`VceHardwareQualified` were not set, so the current result confirms only
registration and fail-closed capability, not hardware UVD/VCE.

## Gate 0: evidence for a specific board

Maintain separate decoder and encoder evidence records for each revision: CUH
model, board and SoC revision, device and tested IP-variant identifiers,
documentation source, and startup firmware version. A PCI identifier and
confirmed GFX/SDMA operation do not identify the video engine. Desktop CIK
paths are not evidence for PS4; the documentation, Linux driver, or EDK II
must concern the same silicon or have documented compatibility with the
specific IP.

**Static evidence for CUH-22xx:** the local Linux fork for PS4 (`sources/linux`,
`88f8f4308079`) maps `1002:9923` to Liverpool in
`drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c`. The historical
`logs/uart/teraterm.log` from the tested console contains this PCI ID and the
CPUID signature `00710fc0`, which also satisfies the revision condition in
`amdgpu_vce_is_native`. For Liverpool selected this way, `cik_set_ip_blocks`
chooses UVD 5.0 and the dedicated `vce_liverpool` backend (marked as VCE 1.0),
not desktop VCE 2.0. For Gladius (`1002:9924`), the code chooses a separate
`vce_gladius` and the Gladius support variant in UVD 5.0. Do not apply these
mappings to older revisions without checking the conditions.

`amdgpu_uvd.c` and `amdgpu_vce.c` specify `liverpool_refresh_uvd.bin` and
`liverpool_vce.bin`, respectively, for Liverpool Refresh, and separate files
`gladius_uvd.bin` and `gladius_vce.bin` for Gladius. The names are present in
the local `extra_firmware/amdgpu`. The two local Liverpool files have an AMD
1.0 header, data beginning at byte 256, and matching CRC32 values for the data:

| File | Header IP | Microcode version | Data size | CRC32 |
|---|---|---|---:|---|
| `liverpool_refresh_uvd.bin` | 5.0 | `0x01005c2b` | 313912 B | `a465ba07` |
| `liverpool_vce.bin` | 1.0 | `0x01f00301` | 51800 B | `99fe98cb` |

In this fork, `cik_query_video_codecs` reports Linux H.264 support up to
2048×1152 (Level 4.1) for decoding and up to 1920×1088 (Level 4.2) for native
Liverpool encoding. These are values declared by this driver, not test results
or a complete profile matrix. CRC32 confirms file consistency, not
authenticity or the right to use and distribute them. The local
`extra_firmware/README.license` does not assign terms to these two files. They
were not included in the build, nor was loading them in LiberNT attempted.

| Area | Missing evidence |
|---|---|
| UVD decoder | **INFO_NEEDED:** confirmation that the IP is available after LiberNT startup; power and clock domains; a verified command, interrupt, and reset map; compatible firmware with documented rights to use it and signature and loading conditions. |
| VCE encoder | **INFO_NEEDED:** separate confirmation of availability after startup, the power and clock contract, registers, queues and reset, and the right to use the firmware and the loading procedure. Evidence for UVD does not close any of these points. |
| H.264 and surfaces | H.264 is a candidate, not a declaration of support. **INFO_NEEDED** separately for both engines: profiles and levels, resolutions, depths/formats, reference count, alignments and surface layout, bitstream constraints, and, for the encoder, rate-control modes. |

Without this evidence, do not guess constants, register sequences, or firmware
provenance. In this increment we do not load firmware, program the engines, or
report new capabilities.

## Gate 1: safe startup and memory

1. After documenting the contract, describe separate state machines for each
   IP. The sequence of power, clocks, reset, loading, and the `ready` signal
   must follow evidence for the board. An error must roll back initialization
   without disrupting GFX, SDMA, or scanout, rather than return success.
2. The KMD handles the queue/ring. The client supplies handles and parameters,
   not ready-made register commands or physical addresses. Isolate contexts
   and validate the owner, access, range, and alignment of the pinned
   allocation, arithmetic overflows, bitstream and table boundaries, and
   surface references for every read and write. The host model must also cover
   queue wraparound/overflow and partially submitted work.
3. Separate work acceptance from completion. The video queue fence confirms the
   engine result; after it, perform the documented coherency operations with
   respect to the GFX/SDMA/CPU consumer. A timeout, error, or reset must end
   operations with an error, not synthetic success. Old interrupts must not
   count as completion of a new job. Do not release or pass memory to another
   context before DMA has been confirmed stopped.
4. Define NV12 surface handoff: separate metadata for the visible area and
   allocation height/alignment, pitch and offsets of the Y and interleaved CbCr
   planes, linear/tiling layout, and color format (range and matrix). First
   compare a copy after synchronization, then test zero-copy sharing with
   D3D9/DXVA2 and D3D11 Video. Do not treat an arbitrary texture or rectangle
   size as a description of GPU memory.

## Gate 2D: decoder

- Only after Gates 0–1, start the narrowest proven decoder configuration. One
  evidence base must determine DXVA2/D3D11 Video enumeration and session
  creation; an unavailable engine or configuration must remain unavailable in
  the API as well. If unsupported, do not present CPU decoding as hardware
  decoding.
- Offline: prepare explicit bitstream vectors (for example, H.264 Annex B and
  container material if that transport is supported), expected frames from an
  independent CPU decoder, and visible Y/CbCr bytes. Cover an intra frame,
  reference frames and reordering, size boundaries, incomplete/corrupt input,
  and reinitialization. Material ready for later container comparison is at
  `modules/rostests/winetests/mfplat/test-h264.mp4`; it is not evidence of a
  UVD configuration.
- In a later, separately authorized validation on the exact revision, require
  actual engine work and a fence, frame agreement with the reference, stable
  error/reset behavior, and surface reuse without disrupting the desktop.
  Compare API behavior with Windows 11 independently of hardware evidence.
  Only then enable the confirmed decoder profiles for that revision.

## Gate 2E: encoder (independent)

The tree has no encoder now. These rules apply to a new one, see [vce.md](vce.md).

- After its own Gates 0–1, verify NV12 input and a possible hardware MFT,
  including type and memory negotiation, queue-full signaling, timestamps,
  drain/flush, restart, and error reporting. Register the hardware MFT only for
  the confirmed adapter and configuration, never based on decoder operation.
- Offline: synthetic NV12 frames with asymmetric CbCr and motion, control of
  output headers and structure, frame ordering/timing, and decodability with an
  independent CPU decoder. For lossy encoding, compare geometry, visible
  frames, and quality according to agreed tolerances, not bitstream byte
  identity.
- In later validation on the exact revision, require evidence of execution by
  the engine, stream playability, stable reset, and correct GPU sharing during
  parallel rendering. Make a separate enablement decision, with the option to
  disable only the encoder.

Completed increments 1-19 and their hardware measurements are in [the increment history](history/video-increments.md).

## PS4 Slim decoder startup plan

1. **Linux baseline (decoding verified; encountered state `INFO_NEEDED`).** GPU
   and bridge identification, startup parameters, firmware version, and a
   working UVD ring were collected. The firmware checksum was verified and three
   boot phases of diagnostic kernel `88f8f4308079` with a local change were
   captured. The loader revision is unknown. Comparison of the two boots found
   two CGC/SUVD state differences without differences in gate configuration.
   Linux state after ring startup is recorded above. This matters more than
   reproducing VCLK/DCLK settings, which the reference driver does not write.
   The line `UVD initialized successfully` alone does not confirm image
   decoding.
2. **DMA boundary (partially confirmed, `INFO_NEEDED`).** BAR4 works in LiberNT
   and, on Strawberry Linux, permitted stopping after a ring timeout with BAR5
   disabled. This does not prove stopping after an LMI timeout or with BAR4
   unavailable. In LiberNT, `Ps4HwShutdown` releases GART through
   `Ps4Gmc7Shutdown`. An error returned by the miniport delays part of cleanup
   during `StopDevice`, but the final `DxgkAdapterRemove` still returns
   resources after an error from `DxgkDdiRemoveDevice`. It is necessary to
   confirm what, on `1002:9923`, physically terminates DMA or isolates all its
   mappings before they can be reused. Also test MMIO loss, timeout before
   reset, and final adapter removal. Pinning private UVD buffers alone does not
   protect GART and resources owned by other layers; the Strawberry Linux error
   path provides no such guarantee either. `gmc_v7_0_mc_stop` in Linux waits for
   idle and uses global `MC_SHARED_BLACKOUT_CNTL`; it is not an isolation
   limited to UVD or proof that requests drain when GMC is hung. These registers
   were not changed on the console. `UvdRegisterProbe` now reads
   `MC_HUB_RDREQ_UVD` (`0x0861`) and `MC_HUB_WDP_UVD` (`0x0878`) separately.
   This allows the `VM_BYPASS` bits to be determined before a separate-VMID
   trial. Reading those bits does not confirm that all DMA paths use
   translation. On PS4 Slim, build `Dec 7 2026 14:57:48` read
   `RDREQ_UVD=0x0000a1f1` and `WDP_UVD=0x00002191` both at hardware takeover
   and after GMC initialization. In both registers, `ENABLE=1` and
   `VM_BYPASS=0`; UVD was not started. The current GPUVA space is 2 GiB, while
   the staging-trial ring MC address is `0x0000000f40888000`. A trial that
   compares command fetch from two owned pages at one address cannot use that
   address as GPUVA without extending the range. Do not substitute a low address
   without a physical page of its own at that location: if translation were
   skipped, the ring could fetch foreign data. An empty page-table context 1–15
   is not a DMA-isolation test: `Ps4Gmc7ProgramHardware` directs translation
   and permission faults to a shared substitute page. `Ps4Gmc7FlushTlb` rejects
   an all-ones read, but still does not return an error to the caller and does
   not distinguish an old acknowledgement from a response to a new request.
   The `ps4_samu_vm.c` reference clears the previous acknowledgement before
   sending a request. A read fix alone does not provide the invalidation
   guarantee required for DMA isolation. A separate boot-time
   `UvdTlbProbe=1` on unused VMID 1 checks two invalidation cycles. Before each
   request it clears only this VMID's bit and reads zero; the first cycle leaves
   the bit set as a sample of a stale acknowledgement for the second. An MMIO
   read failure, a bit that cannot be cleared, or no response within the limit
   aborts the trial. The result is written to `ps4gpu.log` with no changes to
   page tables and no engine directed to VMID 1. Default TLB handling remains
   unchanged. On PS4 Slim, build `Dec 7 2026 15:21:49` reported
   `UVD TLB probe status=0x00000000`; UVD was not started. The result does not
   confirm UVD fetch translation or DMA isolation. `UvdAliasProbe=1` prepares
   two owned VRAM pages and a table mapping the first page's high MC address to
   the second in VMID 1. It checks both tokens and PDE/PTE entries through the
   CPU, reads range and directory registers, and restores the configuration
   after TLB invalidation. It does not provide this VMID to any engine. If
   restoration cannot be confirmed, the context and allocations remain
   reserved until adapter shutdown. Version `34bbab0f…` confirmed
   `GPUVA=0xf00181000`, `PDE=30720`, `PTE=385`, and restoration of VMID 1 on the
   console; this does not confirm reads by the GPU.
   `UvdAliasEchoProbeOnce=1` in version `c0822f17…` exposes one packet at the
   same address for VMID 0 and then VMID 1. Different tokens on both pages and
   in both ring positions distinguish translation from direct fetch or a stale
   result. UVD must stop successfully before the mapping is restored. In build
   `15:46:49`, VMID 0 returned `0x7e5591`. For VMID 1, the pointers reached
   `RPTR=WPTR=128`, but the old token remained instead of `0x7e5594`
   (`STATUS_IO_TIMEOUT`). Stop through BAR4 confirmed GMC drain. Neither
   translation nor its bypass was confirmed. Version `9fffe0b4…` performs a
   separate start–echo–stop cycle for VMID 0 and 1, from ring position zero.
   Before publication it sets `UVD_CONTEXT_ID=0xCAFEDEAD`; it expects
   `0x7e5591` and `0x7e5593`, respectively. GMC
   `VM_CONTEXT1_PROTECTION_FAULT` registers (address and status, according to
   `gmc_7_1_d.h`) are read without clearing before and after both cycles. An
   unchanged snapshot does not exclude a fault. Build `15:54:52` confirmed the
   VMID 0 token. For VMID 1, `0xCAFEDEAD` remained with `RPTR=WPTR=64`. The
   snapshot changed from `0/0` to `0x00f00181/0x0203a001`: a VMID 1 read on a
   ring page, client `0x3a`, `PROTECTIONS=0x01`. Both cycles were stopped
   through BAR4 with confirmed GMC drain. The cause of the fault is not yet
   established. Version `2d1dee11…` isolates the range-boundary hypothesis: it
   moves the VMID 1 range end from the ring PFN to the end of the same PDE
   without adding valid PTEs. The log also reads `MCCLIENT`. On PS4, the end
   value `0x00f001ff` did not change the result: GMC reported
   `0x00f00181/0x0203a001/0x55564400` (the `UVD` client read). Version
   `00923949…` checks the full 64 GiB range, matching the minimum VM size in
   `gmc_v7_0_sw_init`. It preserves local PT geometry, clears the full
   directory, and still maps one PTE. On PS4, the range to `0x00ffffff` did not
   change the VMID 1 fault. Version `a4f3c36c…` preserves the mapping and checks
   VMID 15 in a separate register bank (cf. `ps4_samu_vm.c`). The TLB trial
   still uses VMID 1. On PS4, VMID 15 left `0xCAFEDEAD` at `RPTR=WPTR=64`; both
   GMC snapshots were zero. VMID 0 returned the token, and both cycles were
   stopped through BAR4. `AutoReboot=1` and `CrashDumpEnabled=7` were restored.
   The absence of a GMC entry does not confirm translation or DMA isolation.
3. **Offline input and output (ready for trial streams).** The `intra` and
   `reordered` manifests provide 12 Annex B ranges each and a mapping from
   decoding order to position in the reference. Full NV12-dump comparison works
   in either order; the host also checks invalid ranges, padding, a changed Cr
   byte, and a truncated dump. UVD messages for full I and I/P/B sequences are
   produced from real headers; the DPB and POC state for `reordered` was
   independently confirmed.
4. **Active trial and decoding evidence.** Only after steps 1–2, check VCPU,
   ring echo, create/destroy fence, stop, and restart. Only after that trial,
   compare NV12 byte for byte with an independent decoder for I and I/P/B,
   together with an invalid-input trial. The fence confirms ring completion,
   not pixel correctness.
5. **Public API.** Expose only verified profiles in DXVA2 or D3D11 Video after
   recovery is confirmed and there are no regressions in presentation, GFX, or
   SDMA.

The current work order is: session, DXVA integration and validation, then a
return to DMA isolation before public acceleration is enabled. A firmware
session requires the first IDR picture; subsequent pictures are unlocked only
after a correct decode report. Frame data cannot exceed the work-area limit,
even if the page allocation is larger. Rejection before publication consumes
no fence or feedback numbers. `Ps4UvdStopAndReleaseLiverpool` separates normal
close from the emergency policy of the startup trial. It first confirms stop,
then releases the work area, ring, and VCPU. If state cannot be checked, it does
not release mappings. The model checks this ordering for GTT and VRAM. A barrier
before final GMC teardown is still needed if the hardware does not confirm
stopping. The test with held `OUTSTANDING_UVD_READ` checks that VCPU, ring, and
all three work buffers remain pinned after timeout. Later clearing of the bit
does not permit repeating the same procedure and treating the unconfirmed stop
as safe. The optional `UvdSrbmProbeOnce=1` trial uses the SRBM reset from
`uvd_v5_0_soft_reset` after a confirmed local stop. Through BAR4 it verifies
that the bit remains asserted and GMC state, restores the register, and tries
another UVD startup. This is a check of an emergency-reset candidate, not proof
of operation after DMA stall. On PS4, build `16:53:45` confirmed assertion and
removal of reset (`assert/idle=0`, `restore=0`), and the next cycle returned
86 400 matching NV12 bytes through a BO. The local version additionally checks
GMC idleness immediately before reset. Build `7abe3e56…` adds the one-shot
`UvdSrbmBlockedProbeOnce=1` trial: a known echo packet remains in the ring with
`NO_FETCH`, and an SRBM pulse is permitted only when GMC has no pending UVD
transactions. Reads of the pointers and token after the pulse check whether the
packet disappeared without execution. The trial does not change DMA state to
stopped; normal stop is still required before releasing buffers. On PS4, build
`17:04:28` confirmed pointers `0/64` → `0/0` without the echo token appearing.
Normal stop through BAR4, restart, byte-exact NV12 through a BO, and later VSync
passed. At the time of the pulse, GMC had no UVD transactions in flight. The
`UvdMcTrafficProbeOnce=1` trial reads `MC_HUB_MISC_IDLE_STATUS` through BAR5 just
after a frame is published, before the fence. The log reports the sample count
and bitwise sum of observed requests. This is a measurement during decoding,
without a register write, forced stall, or change to stop policy. On PS4, both
bits were observed in every one of four frames, not necessarily
simultaneously. Local `UvdSrbmTrafficProbeOnce=1` may interrupt a trusted frame
after a pending-write sample. It checks GMC with reset held and retains the
normal-stop requirement. A request can complete between the sample and reset
write, so this is not a sustained-hang test. On PS4, build `17:13:32` read
`0x0c00` at sample 242. The fence remained zero; GMC-idleness checking under
reset, restoration, and normal stop through BAR4 passed. A new cycle returned
86 400 matching bytes through a BO. The result concerns interrupting an active
frame, not safe memory release after a permanently hung GMC, MMIO loss, or
adapter removal. Build `a7c59f42…` distinguishes three GMC samples: before the
pulse, immediately after it is confirmed, and after reset is released. On PS4,
the result was `0x800/0/0` with an empty fence. Normal stop, subsequent
decoding, and VSync then passed. An unavailable read or the return of traffic
aborts the trial; even a successful measurement replaces neither normal stop
nor proves isolation on persistent failure. `uvd_v5_0_set_powergating_state`
in the Linux reference returns success for `AMD_PG_STATE_GATE` on native
Liverpool without isolating power. `cik_set_uvd_clocks` skips the SMC path on
Liverpool/Gladius; a code comment identifies the GCK proxy through SAMU and
warns against direct use of this SMC interface on Baikal. These paths provide
no basis for using power gating as a DMA barrier. `cik_asic_reset` ends without
a complete reset on an APU, and `cik_asic_supports_baco` checks only
Bonaire/Hawaii. Success of these paths does not confirm stopping Liverpool.

**Full DXVA2 qualification condition.** A mechanism confirmed on Liverpool is
required that blocks new UVD reads and writes and resolves pending requests
before memory is reused. It must also work after a persistent GMC error or loss
of normal register access, and final adapter removal must honor that result.
Without confirmation, do not report `PS4GPU_CAP_UVD_H264` outside an explicit
experimental mode. Further successful SRBM interruption of a valid frame does
not decide this case.

The current INF and migration of the missing value set
`UvdEnableExperimental=1` system-wide. An explicit `0` entry remains intact. On
PS4 Slim the function proceeds through BAR4 confirmation and the no-dump/no-auto-
restart policy; absence of the setting leaves capability disabled. The code
reserves up to 16 sessions bound to process and device, whereas only a single
session has so far been qualified in hardware and memory terms. Operations on
the shared UVD and stopping are serialized. UVD is stopped on close, on an
error after publication, or on TDR. Unconfirmed stop means halting the system
before mappings are released, not recovering DMA. At the first boot of
`76d22b3e…` (`17:55:08`), the KMT application and two separate public DXVA2
sessions each returned 86 400 matching NV12 bytes. KMT used the four-slice IDR;
DXVA2 used a Main IDR frame with SPS/PPS in Annex B. Close through BAR4 and
VSync passed. This is not validation of an arbitrary player or hardware proof
of isolation for persistent GMC stall. After cleanup, `UvdEnableExperimental`
remained the sole UVD switch. Auxiliary startup probes and their flag were
removed, without replacing the driver or DLL. The public DXVA2 probe and VSync
passed again. Rollback copies and probes remain on the SSD.

### DXVA2 for players

`softgpuum.dll` accepts standard `ConfigBitstreamRaw=2` buffers: picture
parameters, matrices, short slice descriptors, and VCL, including without NAL
SPS/PPS. In that case, `DXVA_PicParams_H264` fields (including
`MinLumaBipredSize8x8Flag`) and the limits in H.264 Annex A constrain the
firmware configuration. If the client supplies SPS/PPS, their agreement still
must be checked. The older miniport permits negotiation of NV12 320×180 or
320×192 for a 320×192 coded picture. The new miniport reports
`PS4GPU_INFO_UVD_H264_HD` and accepts even dimensions up to 1920×1088 after
rounding to macroblocks. This applies to both public AMD64 APIs. At 1920×1088,
the private firmware DPB occupies about 76,5 MiB of VRAM and the NV12 target
about 3,2 MiB; application textures and staging buffers are separate costs. The
VCL limit remains 1 MiB per picture. The requirements
`UvdEnableExperimental=1`, `AutoReboot=0`, and `CrashDumpEnabled=0`, and the DMA-
stop policy, are unchanged. The limit of 16 is an internal reservation limit,
not a declaration that 16 applications are concurrently qualified.

Native D3D11 Video uses a KMT session assigned to the application device and
the same short-buffer H.264 translator as DXVA2. It provides `H264_VLD_NOFGT`
with NV12 output to a slice of a Texture2D array; the full subresource can be
copied to staging and mapped with both planes. It does not support shader-view
NV12, video processor, encryption, or additional codecs.

On PS4 Slim, FFmpeg 7.1.1 used `dxva2_vld` for a Main 320×180 clip with I/P/B
and a 320×192 Baseline clip. SHA-256 sums of the NV12 streams (eight frames
each) matched CPU decoding; 720p did not receive DXVA2 configuration. The prior
probe with headers in the bitstream also passed. Example that forces frame
retrieval from DXVA2 without silently using CPU:

```cmd
ffmpeg -xerror -hwaccel dxva2 -hwaccel_output_format dxva2_vld -i 320x180.mp4 -vf hwdownload,format=nv12 -f null NUL
```

Only `System32\softgpuum.dll` (`854b44cf…`) was replaced on the SSD. The rollback
copy, FFmpeg, and clips are in `C:\PS4-Tests\Dxva2Apps`.

**HD and D3D11 Video candidate.** `C:\PS4-Tests\VideoApps` contains
`ps4gpu.sys` (`7c6754d0…`, with a VidMm VRAM segment), `d3d11.dll`
(`06ad845b…`), `ps4d3d11.dll` (`32c1ae68…`), and `softgpuum.dll` (`e6dd3b70…`).
D3D11 Video and DXVA2 with DLLs beside FFmpeg on the active, older SYS produced
eight frames per API with CPU-matching sums for both 320 clips; both APIs
rejected 720p. When copying a single slice through SDMA, reading a 20-surface HD
array returned `DXGI_ERROR_WAS_STILL_DRAWING`; two-surface arrays passed.
Unpredicted NV12 copies now use synchronized CPU mappings without moving the
entire pool to GPU residency. Trials for 1280×720 and 1920×1088 confirmed both
plane contents in 20-surface arrays. These are not HD-decoding trials.

**Qualification on PS4 Slim.** After manual boot, `QueryStart` confirmed
miniport `Dec  8 2026 14:50:01` with UVD access and a 16 MiB VidMm VRAM segment.
FFmpeg with DLLs beside the program obtained CPU-matching NV12 sums
(`-vf format=nv12`, without `-hwaccel`) for both HD clips and both 320 clips
through each API. Both APIs rejected 1936×1088, which the CPU decoded. The log
confirmed eight UVD stops with DMA-drain checks. The NV12 trials, VSync, and
`gpustats` passed. SHA-256:
`fddb23f6654949d41ec23c3226408404f008ce382534c28811906db055bef1f9` for
`Dxva2Apps\1280x720.mp4` and
`821f72fe6a051859968de7a17a02557a26d04704b5789f5e159948e6b6098ea1` for
`VideoApps\1920x1080.mp4`.

**AMD64 deployment.** `ps4d3d11.dll` and `softgpuum.dll` were replaced in
`System32`, and the in-use `d3d11.dll` was replaced during a manual LiberNT boot
from SSD. After boot, `fc /b` confirmed all three files. From
`C:\PS4-Tests\VideoSystem`, without DLLs beside FFmpeg, both APIs produced eight
NV12 frames with matching sums for 720p, 1080p, and both 320 clips. The NV12
array-copy test passed, and the log confirmed UVD stop after all eight runs.
Rollback copies are in `VideoApps\before`; the in-use `d3d11.dll` must be
restored offline. WoW64 files and UVD access and stop conditions were not
changed. Example qualification commands:

```cmd
ffmpeg -xerror -hwaccel d3d11va -hwaccel_output_format d3d11 -i 1920x1080.mp4 -vf hwdownload,format=nv12 -c:v rawvideo -f hash -hash sha256 -
ffmpeg -xerror -hwaccel dxva2 -hwaccel_output_format dxva2_vld -i 1920x1080.mp4 -vf hwdownload,format=nv12 -c:v rawvideo -f hash -hash sha256 -
```

### DMA-isolation trials

Build `c7404569…` with `UvdSrbmTrafficProbeOnce=1` compares the first 64 bytes
of the NV12 target and the first 64 bytes of DPB after an HDP flush, both before
SRBM release and after waiting at least 1 ms. Expected:
`UVD SRBM DMA observation` with `stable=1`, no UVD bits in `hub`, and a zero
`fence`; later, normal stop and matching NV12 after restart. Absence of an
observed pending write is inconclusive. The model injects a late write into each
of the two buffers, renewed GMC traffic, and an unreadable register: no case
confirms isolation or releases buffers. Lack of change in 128 bytes during this
window is only an observation, not proof that there were no writes outside the
sample or read isolation. On PS4 (`17:28:08`), sample 296 produced `0x800/0/0`.
After the window, `hub=0x100` had no UVD bits, `fence=0`, and `stable=1`. Normal
stop through BAR4, another cycle with 86 400 matching NV12 bytes, and VSync
passed. Failure settings were restored.

`UvdDmaSuiteOnce=1` (`5b0f72fe…`) combines three cycles in one boot. First, reset
during trusted decoding, BAR4 stop, and checking CRC sums of the entire target,
DPB, and upload allocations: the state with reset held is compared with three
observations after successive waits of 1, 10, and 100 ms. Three `changed=0`
entries, a zero fence, and no UVD bits in `hub` are expected. The second cycle
checks BAR5 stop after blocking the ring and deliberately skipping BAR4. The
third requires agreement of all 86 400 NV12 bytes through a BO. An error ends
the suite; final `0x100` applies to the complete trial. The model separately
covers MMIO loss, a persistently stuck write, and a change to the last byte of
each buffer. Checksums and hardware samples do not prove read isolation or
isolation from persistent stall. They do not change memory-release rules. On
PS4 (`17:36:33`), all three cycles passed. Sample 299 produced `0x0c00/0/0`.
Each window returned `changed=0` for allocations of 147 456/2 359 296/12 288
bytes and a zero fence. BAR4 and BAR5 stops, 86 400 matching NV12 bytes, and
VSync were confirmed. Failure settings were restored. Skipping BAR4 was a
simulation, not an actual loss of register access.

`UvdPciMmioProbeOnce=1` tests hardware disabling of PCI memory-space decoding
(`PCI_COMMON_CONFIG.Command`, `PCI_ENABLE_MEMORY_SPACE`) without changing I/O
or bus mastering. It runs only with one `NO_FETCH` packet and before
presentation startup. A positive result requires BAR5 reading `0xffffffff`,
working BAR4, a confirmed stop, exact restoration of the Command word before
memory is released, and then matching NV12. If BAR5 still responds, MMIO loss
was not forced; do not count the trial as passed. This is not loss of both
transports or a GMC failure. The model tests such errors as paths on which
memory must not be released after an unconfirmed stop. On PS4 (`17:44:22`),
after setting `Command=0x0405`, BAR5 returned `0xffffffff` while BAR4 read
`SRBM=0x20000040`. Stop through BAR4 and Command-word restoration passed. The
next UVD startup returned 86 400 matching NV12 bytes; VSync worked and
`UvdProbeLastStage=0x100`. Failure settings were restored. This proves recovery
after physical BAR5 loss with working BAR4 and a blocked ring, not isolation
during hung GMC.

## Tests without restarting PS4

On the same boot, without replacing the driver or starting UVD, the trials were
repeated over SSH:

| Trial | Result |
|---|---|
| VSync and telemetry | VSync 3/3 at 59,862 Hz. WDDM and `--gpustats --ps4-hw` without errors; hardware activity mask `0x7`. |
| D3D9, D3D11, and WDDM | Two D3D9 trials returned the expected colors. D3D11 FL 11_0 correctly read 64 pixels from its own target. Both phases of the WDDM overlapping-window test passed. |
| DXVA2 NV12 surface | D3D9 HAL created a 64×64 target with a 64-byte stride. Write and read through `LockRect` confirmed 4096 Y bytes and 2048 CbCr bytes with no differences. The CPU wrote the pattern, not the decoder. |
| Decode interfaces | DXVA2 `GetDecoderDeviceGuids` returned `E_NOTIMPL`; D3D11 `QueryInterface(ID3D11VideoDevice)` returned `E_NOINTERFACE`. Reporting NV12 format does not imply decoder availability. |
| DWM/OpenGL composition | On 18 December 2026, `dwmcore.dll` candidate `fe984a79…` passed 39/39 damage, 13/13 blur, and 3/3 blur-cache phases with the cache active. GL primary passed 36/36, and GL/GDI 54/54 in ten consecutive test runs after synchronizing with `glFinish()` before GDI readback. The `ps4-lan-tests.exe` window was minimized before the trials. |

On the host, 16 of 17 selected GPU, UVD, DirectX, and DXGKRNL regressions
passed. The sole exception, `dxgkrnl.detached_desktop`, also does not build
with unchanged sources: the fixture does not account for the new
`DxgkpPresentSourceRects` arguments, transfer-rectangle types, and the
`IsDisplayOnlyDriver` field. The UVD model also passed under ASan/UBSan with
synthetic and real firmware files. Four separate H.264 reference cases passed
with FFmpeg 4.4.2 on the CPU.

The console log still ends the buffer trial with `UVD not started`. No hardware
echo or H.264 decoding was performed.

## Passive-trial result on PS4 Slim

On 2026-12-04, after user confirmation, the active `ps4gpu.sys` was replaced
with a passive AMD64 Release build from `19:54:23`. No firmware was sent. After
a normal restart, the console did not boot into LiberNT automatically; the user
started it from the same SSD. SSH readback showed:

```text
SRBM_STATUS=0x20020040 SRBM_SOFT_RESET=0x00000000 busy=0 request_pending=0 reset_asserted=0
```

In this sample, SRBM reported no busy state, pending request, or active UVD
reset. This does not confirm VCPU, clock, DMA, or decoding operation. The
miniport started a 1920×1080 desktop; the WDDM VSync trial reported `pass=1`
and 59,851 Hz, with one short and one long interval (before the change, 59,865
Hz with no such intervals).

Both verified versions are on the SSD at `C:\PS4-Tests\UvdBringup`:

- `ps4gpu-passive.sys`: `b17b67170c03423a89d8638ebfa0be2771d75e70969784ac32fccf7333f54361`
- `ps4gpu-original.sys`: `e77c973ef7b62f5e9257aa35ec5899ab0e4dc0c9a87a61f58543bae6f707c80c`

For rollback, use `ps4gpu-original.sys` as
`Windows\System32\drivers\ps4gpu.sys` on the LiberNT partition. Readback after
transfer confirmed that the original and installed copies matched their
host-side counterparts.

## D3D12 Video system boundary

The LiberNT D3D12 runtime has `ID3D12VideoDevice` interfaces and forwards
operations through the public D3D12 Video DDI tables. PS4 `ps4d3d11.dll` does
not yet have a documented or implemented D3D12 Video DDI for UVD.
`ps4videocaps` reports the interface and profile count, but zero or `E_NOTIMPL`
means that this path is explicitly absent; do not map the D3D11 result to
D3D12.

Full D3D12 Video support remains `INFO_NEEDED` until official WDK, WDK DDI, and
the compatibility of the existing UMD provide a contract for PS4. DXVA2, D3D11
Video, and the system H.264 MFT remain independent paths; an application
without D3D12 Video must use those or a CPU decoder.

## System H.264 integration

`ps4videocaps` is a passive capability tool. It reports private UVD miniport
state, DXVA2, `ID3D11VideoDevice`, `ID3D11VideoDevice1`, the H.264→NV12 MFT, and
the D3D12 Video profile count. Running the tool alone does not create a decoder
session, submit a frame, or start UVD.

Native D3D11 exposes `ID3D11VideoDevice1` only when the miniport has confirmed
UVD transport and the NV12 format. `ps4d3d11.dll` and `ps4kmt` are built for
System32 and SysWOW64. Native `ps4d3d9.dll` registers DXVA2 H.264 under the
same capability model, without depending on `softgpuum.dll`.

`ps4mft.dll` registers one H.264→NV12 decoder transform (no encoder, see
[vce.md](vce.md)). It operates through versioned PS4KMT transport; it does not
carry libavcodec or provide a silent CPU fallback. H.264 codecs do not pass through
High: the implementation supports only explicitly accepted Baseline/Main
configurations. Registration in `MFTEnumEx`, handshake, and compile tests do
not justify reporting quality or the legality of firmware use.

The miniport serializes one hardware submission in UVD, but maintains a
separate firmware session and DPB for each active application up to 16 reserved
sessions or memory exhaustion. Closing one application destroys its firmware
session without stopping the others. An unproven DMA stop continues to
quarantine and blocks release of mappings.

After UVD stop, an unconfirmed GART invalidation during ring or upload-buffer
release ends the release with an error and retains the buffer description and
the owner's remaining memory. This is not failure-recovery qualification. The
miniport does not issue a bugcheck solely because GART release is unconfirmed
after a successful UVD stop; it retains the backing, propagates the error, and
leaves the adapter quarantined.
