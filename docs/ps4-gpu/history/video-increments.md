# Video increments on PS4

Completed increments moved from [video.md](../video.md). Each entry describes the state at the time it was written.

## Increment 1: NV12 host regression

No production changes. `submodules/host-tests/dxva2/CMakeLists.txt` extracts the
real `dxva2_copy_nv12_rows` helper from `dll/win32/dxva2/decoder.c`, and
`submodules/host-tests/dxva2/copy_nv12_test.c.in` checks visible Y and CbCr
bytes at different pitches and additional Y-allocation rows, untouched padding,
and the absence of writes for rejected geometry. The `dxva2.copy_nv12` test is
registered by `submodules/host-tests/CMakeLists.txt`. This controls one stage of
linear copying, not bitstreams, DDI, tiling, synchronization, Windows 11, or
PS4.

```sh
export CCACHE_DISABLE=1
cmake -S submodules/host-tests -B output-Clang-amd64-release/host-tests -G Ninja \
    -DBUILD_TESTING=ON -DCMAKE_C_COMPILER=/usr/bin/cc
cmake --build output-Clang-amd64-release/host-tests --target dxva2_copy_nv12_test
ctest --test-dir output-Clang-amd64-release/host-tests -R '^dxva2\.copy_nv12$' --output-on-failure
```

Result on the Linux x86-64 host: CTest 1/1, six cases (one valid, five rejected
without writes). Manually replacing the start of CbCr from allocation height
to visible height, only in the compiled test variant, caused the expected byte
25 mismatch. GCC 11 and Clang 14 with ASan/UBSan and `-no-pie` passed all six
cases; the first Clang run with PIE ended with `SIGSEGV` without a sanitizer
report. PS4 and the guest system were not run, and images were not modified.

## Increment 2: DXVA2 processing result

[`VideoProcessBlt`](https://learn.microsoft.com/windows/win32/api/dxva2api/nf-dxva2api-idirectxvideoprocessor-videoprocessblt)
does not return success after a rejected fill of a non-empty destination or a
rejected copy of a non-empty sample. The first such D3D9 error stops the work
and releases the device reference; previously performed operations are not
rolled back. Existing clipping and empty-rectangle handling are preserved.
`modules/rostests/winetests/dxva2/video_process_blt_host.py` executes the real
function: 6/6 with GCC and Clang under ASan/UBSan; the AMD64 `dxva2` build
passed. Exact error mapping on Windows 11 remains to be checked. This change
does not start the video engine or change available profiles.

## Increment 3: H.264 vectors and captured-result checking

`submodules/host-tests/ps4video/h264_reference.py` requires `ffprobe` and
`ffmpeg` with the `libx264` encoder. It generates 12 synthetic 320×180 NV12
frames with motion and asymmetric Cb/Cr, two H.264 Annex B streams, and NV12
patterns from an independent FFmpeg software decoder (not from the intact
encoder input). `intra` contains only I, and `reordered` contains I/P/B. The
visible 180-pixel height requires cropping in H.264. The vectors support
trials; they do not declare PS4 profile support.

```sh
tool=submodules/host-tests/ps4video/h264_reference.py
python3 "$tool" generate /tmp/ps4-video-vectors
python3 "$tool" check-decode /tmp/ps4-video-vectors reordered /path/to/uvd-output.nv12
python3 "$tool" check-decode /tmp/ps4-video-vectors reordered /path/to/uvd-linear.nv12 \
    --linear-layout 512 98304 147456 --decode-order
python3 "$tool" check-encode /tmp/ps4-video-vectors /path/to/vce-output.h264 --min-psnr-db 30
ctest --test-dir output-Clang-amd64-release/host-tests -R '^ps4video\.h264_reference$' --output-on-failure
```

`generate` also writes `intra.json` and `reordered.json`. Each entry supplies
the offset and number of original bytes for one picture in the `.h264` file,
the size after alignment to 128 bytes, the picture type, and the frame index
in the NV12 reference (zero-based). Entries are in decoding order; for example,
`I P B B` at the start of the `reordered` vector corresponds to displayed
frames `0, 3, 1, 2`. Extracted Annex B data must be padded with zeroes to
`padded_bytes`; the manifest does not modify the stream.

By default, `check-decode` accepts the packed visible Y and CbCr area in
display order. For a dump written after each picture in decoding order, use
`--decode-order`. The `--linear-layout PITCH CHROMA_OFFSET FRAME_BYTES` option
accepts complete padded NV12 targets. All three values are in bytes and must
come from the captured target layout. The example uses a local 320×192 layout
with a 320×180 visible area at the top left. The tool checks the entire file
size, skips padding, and identifies the first differing frame, plane, and
position. Supply `input.nv12` to the encoder; `check-encode` checks whether the
Annex B stream decodes to 12 frames with the correct geometry and 4:2:0
sampling, and compares each frame with the input. The PSNR threshold is
explicit and applies to every plane of every frame; 30 dB is a software
self-check threshold, not an agreed VCE threshold. The raw files do not contain
timestamps; the tool does not check fences, reset, or execution on PS4.

## Increment 4: Liverpool Refresh UVD startup-memory image

On running LiberNT, `gpu-log` confirmed reading `1002:9923` from PCI
configuration space, and the system registry reported CPU Family 22, Model 28,
Stepping 0, matching CPUID `0x00710fc0` from UART. This confirms selection of
the Liverpool Refresh reference path, not the availability or power state of
the UVD block.

`drivers/gpu/ps4gpu/ps4_uvd.c` constructs the VCPU image in CPU memory. For
this revision it validates the file size, AMD 1.0 header, IP 5.0, microcode
version `0x01005c2b`, data range, and CRC32 from the header. After successful
validation, it copies only the payload starting at byte 256 to the beginning of
the VCPU buffer and zeroes the remainder. Image rejection or an undersized
buffer leaves the destination unchanged. CRC32 detects corruption; it does not
confirm firmware authenticity or authorize its execution.

Layout source: Linux fork for PS4 (`88f8f4308079`), `uvd_v5_0_liverpool_start`
in `uvd_v5_0.c`, and `amdgpu_uvd_sw_init` / `amdgpu_uvd_resume` in
`amdgpu_uvd.c`. The first function defines three VCPU windows, with offsets in
8-byte units: `0 / 0xfa00 / 0x17a00`, and sizes in bytes
`0x7d000 / 0x40000 / 0x120800`. The last window ends before `0x1dd800`. The full
reference allocation size `0x2b3000` is retained (aligned microcode with 8 B
of slack, heap, stack, and room for 40 sessions), not merely the window range.
The session count in the allocation layout is not a declaration of LiberNT
concurrency.

```sh
CCACHE_DISABLE=1 cmake --build output-Clang-amd64-release/host-tests \
    --target ps4video_uvd_image_test
ctest --test-dir output-Clang-amd64-release/host-tests -R '^ps4video\.uvd_image$' --output-on-failure
```

The test builds the same code as the miniport but uses synthetic firmware and
does not require vendor binaries. The optional
`ps4video_uvd_image_test /path/to/liverpool_refresh_uvd.bin` argument validates
the local file only in process memory. `Ps4UvdPrepareLiverpoolVcpu` itself does
not allocate DMA, set clocks or reset, or declare a DXVA2/D3D11 Video profile.
**INFO_NEEDED:** before the first UVD startup, confirm firmware provenance and
rights to use it, and the power, mapping, and DMA-stop contract on this console.

## Increment 5: passive UVD state read after boot

The miniport writes the line `UVD boot snapshot (passive)` to
`Windows\ps4gpu.log` immediately after mapping BAR5. The read is restricted to a
confirmed `1002:9923` from PCI configuration and CPU `0x00710fc0`; fallback
identifiers used by the display path are insufficient. There are no writes to
MMIO, access to registers of the UVD block itself, or indirect-register reads.

Source: `oss_2_0_d.h` and `oss_2_0_sh_mask.h` from the local Linux fork
(`88f8f4308079`); `uvd_v5_0_is_idle` uses the same `SRBM_STATUS`. The log
contains raw `SRBM_STATUS` and `SRBM_SOFT_RESET` plus the `busy`,
`request_pending`, and `reset_asserted` bits. These are two reads, not an atomic
sample. `busy=0` does not prove availability, power, or DMA stop; a missing line
or a `0xffffffff` read does not mean idle.

After booting the console with this build, read the result over SSH:

```sh
ssh -F ~/.ssh/ps4-libernt/build-config -o HostName=IP_PS4 ps4-libernt gpu-log |
    grep -F 'UVD boot snapshot'
```

The `ps4gpu.sys` AMD64 Release build and `ps4video.uvd_image` host test passed.
The host test substitutes BAR5: it distinguishes busy from a pending request
and checks that MMIO access is absent on another revision or with an undersized
BAR5. The console result follows.

**INFO_NEEDED:** the same `liverpool_refresh_uvd.bin` file appears in two
change revisions (`2afcb8c2299b`, `2046ddf912c5`) without information about its
source or license.
[Upstream `linux-firmware` (`WHENCE`)](https://gitlab.com/kernel-firmware/linux-firmware/-/blob/main/WHENCE)
lists, among other things, Bonaire firmware, but not this file; the license of
a different AMD file does not resolve the terms for Liverpool Refresh. The
Liverpool reference stop path in `uvd_v5_0_liverpool_stop` blocks queue fetch
and UMC arbitration, verifies that UMC is clean before reset and LMI is clean
after reset, then disables the VCPU clock. Do not release buffers after these
stages time out; a passive SRBM read does not replace this protocol.

## Increment 6: first ring and session trial packets

`ps4_uvd.c` assembles three operations in CPU memory: an `UVD_CONTEXT_ID` echo,
opening a temporary session, and closing it. The echo checks queue fetch
without encoding or decoding. The session trial assembles separate resources: a
4 KiB message page, a 16-DWORD intermediate buffer, and a queue packet with a
native Liverpool fence. It does not send the fence by itself without the
session message. All three operations are internal, with no application-visible
escape. The `1920×1088` parameters in the open message match the reference
sample and are not a declaration of supported resolution.

Format source: Linux fork for PS4 (`88f8f4308079`), `uvd_5_0_d.h`,
`uvd_v5_0_liverpool_ring_funcs`, `uvd_v5_0_ring_test_ring`,
`uvd_v5_0_ring_emit_ib`, `uvd_v5_0_ring_emit_fence`, and
`amdgpu_uvd_get_create_msg` / `amdgpu_uvd_get_destroy_msg`. The 4 KiB ring size
matches the reference driver's default setting (512 DWORDs per job, two jobs).
The packet is 64 DWORDs with NOP-pair padding. Reservation leaves one DWORD
free to distinguish full from empty and does not change the ring or `wptr` on
error. The host test checks exact command words, `wptr` wrapping to zero, and
rejection of overlapping and unaligned MC ranges or ranges outside 40 bits.

Before use on the GPU, the caller must pin and verify ownership of all
resources (an address-range check alone does not prove this), lock the ring for
the duration of reservation, and publish the new `wptr` only after memory
synchronization. The echo must have a value different from the output register.
In the session test, store a separate initial fence value and wait for a change
caused by the engine, not merely movement of `rptr`. After a timeout, do not
release resources without a confirmed DMA stop. Echo and session without a
bitstream do not prove H.264 decoding.

The AMD64 Release build and host regression passed. The ring-construction code
is not yet connected to MMIO and does not start a trial on PS4.

## Increment 7: stopping UVD DMA before releasing buffers

`Ps4UvdQuiesceLiverpool` operates only on a confirmed Liverpool Refresh, at
`PASSIVE_LEVEL`, and with a direct BAR5 mapping. The caller must have exclusive
control of the UVD instance, block new `wptr` publications, and retain power,
MMIO, and all DMA mappings throughout the stop. The state must belong to the
same instance and startup cycle.

The sequence blocks interrupts and ring fetch, stalls UMC arbitration, and
waits for the raw UMC completion signals (`0x240`). The local reset (`0x20ff`)
is an attempt to stop even after the first stage times out, but does not turn an
error into success. Only after post-reset LMI cleanliness (`0x3f`) does it
disable the VCPU clock and clear status. Every wait has a limit of 10 000 reads
at 10 µs intervals. The sequence and bit meanings come from
`uvd_v5_0_liverpool_stop` and `uvd_5_0_{d,sh_mask}.h` in the Linux fork
(`88f8f4308079`); the miniport additionally reads the control bits back.

A timeout, a `0xffffffff` read, or an unconfirmed write leaves the state at
`Ps4UvdDmaStopUnproven`. Memory must not be released or transferred, mappings
must not be removed, and a subsequent post-reset read must not be treated as
proof that the queue has drained. A recovery path that retains these resources
even when the adapter closes is required before enabling UVD. `Ps4HwShutdown`
calls `Ps4Gmc7Shutdown`, which disables mappings and releases the GART table;
the platform then unmaps BAR5 and releases the context. A `StopDevice` error can
defer part of teardown, but `DxgkAdapterRemove` continues even after an error
from `DxgkDdiRemoveDevice` and releases resources tracked by DXGKRNL. A DDI
error by itself, or omission of a buffer release, does not prove that DMA has
stopped.

The `amdgpu_uvd_sw_init` reference allows VRAM or GTT for VCPU under UVD 5.0,
and `amdgpu_ring_init` uses GTT for the ring. On the LiberNT side, the candidates
are `Ps4Gmc7VramAlloc` and `Ps4Gmc7GttAlloc`. UVD must be supplied the
`GpuMcAddr`, not `CpuPhys`; access and coherency for the chosen allocations
require confirmation on PS4.

The AMD64 Release miniport builds the helper but does not call it.
`ps4video.uvd_image` models write ordering, both timeouts, unavailable MMIO,
and an ignored reset write. This is a host test, not proof that DMA has stopped
on the console. The active driver and firmware were not changed.

## Increment 8: preparing buffers from the Liverpool Refresh file

`Ps4UvdPrepareLiverpoolBootBuffers` uses the existing `Ps4FwLoad` and the
constant name `liverpool_refresh_uvd.bin` (in LiberNT, the file would be read
from `\SystemRoot\System32\drivers\amdgpu\`). It first checks the format and
CRC32; for a valid image it reserves 0x2b3000 B of VRAM for VCPU and 4 KiB of
GTT for the ring. It verifies both MC address ranges and CPU mappings, copies
the payload, zeroes the rest of the VCPU image, and fills the ring with NOP
pairs. It then performs a memory barrier and HDP flush. It does not program UVD
registers or publish `wptr`. Any preparation error rolls back the allocations
made so far without handing them to UVD.

The caller must pass identifiers from confirmed PCI and CPUID reads, clear the
buffer owner before first use, and serialize its operations with UVD start/stop
and the GMC lifecycle. `Ps4UvdReleaseLiverpoolBootBuffers` releases memory only
before DMA is armed or after a confirmed stop, while GMC and GART are still
running. This check does not replace recovery after a failed stop during
adapter teardown.

The local file under `sources/linux/extra_firmware/amdgpu/` has SHA-256
`4bd10a178743a3342ff5037d3bcfa9ef9ae1d3407225bbbf61f8da4c41dc56c2`. It is not
part of the build or distribution. The actual payload was checked through the
same preparation path as in the miniport, with a modeled file read and GMC
allocations:

```sh
output-Clang-amd64-release/host-tests/ps4video/ps4video_uvd_image_test \
    ../linux/extra_firmware/amdgpu/liverpool_refresh_uvd.bin
```

## Increment 9: buffer write and readback trial on the console

Boot remains passive by default. The trial is enabled only by an `REG_DWORD`
named `UvdStagingProbe` with value `1` in the adapter driver's software key
(`PLUGPLAY_REGKEY_DRIVER`, identified by the PCI instance's `Driver` value). A
missing flag or `0` does not cause firmware to be read. The trial requires
confirmed Liverpool Refresh identifiers and initialized GMC/GART. A
user-provided file must have the name specified in Increment 8; it is not part
of the installation image.

After the write and HDP flush, the miniport reads every microcode DWORD, the
entire zeroed VCPU tail, and all NOP pairs through the CPU. It releases both
buffers before ending the trial, including on a readback mismatch. It does not
set clocks, touch UVD registers, or pass addresses to the engine. An error does
not block the desktop from starting. After boot, the `gpu-log` output should
contain `UVD staging probe passed` or a specific error. Confirmation means the
mappings and copying work from the CPU's perspective, not UVD DMA access,
microcode startup, or decoding.

On 2026-12-04, with the user's approval, the `ps4gpu.sys` build with SHA-256
`a8c33451c715568bd934d7844fa33588a1532c04d50b4fe2265b36734e62960b` and the
local `liverpool_refresh_uvd.bin` described in Increment 8 were placed on the
SSD. SFTP readback confirmed both files matched. `UvdStagingProbe=1` was read
from the current `SYSTEM` set's
`Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0000` key; the value had
not been present previously. The console was not restarted. The result will be
available after a manual boot into LiberNT from the same SSD.

On the previous installation, a copy of the driver predating this deployment
was `C:\PS4-Tests\UvdBringup\ps4gpu-before-uvd-staging.sys`, identical to
`ps4gpu-passive.sys` below. That copy is absent from the clean image.

After booting the clean SSD image at approximately 21:59, the log showed a
miniport build from 20:27:27, active GMC/GART, and a 1920×1080 desktop. SFTP
readback of `ps4gpu.sys` matched the SHA-256 above, but the image contained
neither the UVD file nor the flag. The log contained only the passive SRBM
snapshot, so the buffer trial was not run.

On the clean installation, only `liverpool_refresh_uvd.bin` was uploaded again
and `UvdStagingProbe=1` was set. SFTP confirmed the firmware checksum and the
registry value in `ControlSet001`. The driver was not replaced and no restart
was performed. The next manual LiberNT boot is to run the trial. To disable it,
remove the flag or set it to `0`; the miniport does not need to be replaced.

## Increment 10: combined UVD trial at a single boot

With the same opt-in, the driver checks the firmware signature and CRC, reads
back the payload and zeroed VCPU tail in VRAM, and checks the ring NOPs in GTT
after GMC/GART initialization. It then reads the ring's PTE from the GART
table, compares the flags and address with the physical page of its CPU
mapping, and verifies that the PTE index agrees with the MC address. On that
same ring, the trial rejects a full ring without changing its contents or
pointer, writes and reads an echo packet at a software-pointer wrap, restores
the NOPs, and releases both buffers. This is a CPU memory read, not proof of
GPU translation, `wptr` publication, packet execution, firmware operation, or
decoding. The log distinguishes a skipped trial, a preparation error, a ring
error, and a full pass.

Only `ps4gpu.sys` from 23:06:38, SHA-256
`bd96849932325045bba67003d737628a6f2d790968117ead4061bd0e7096fc9b`, was
uploaded. SFTP readback after replacement confirmed the checksum, the firmware
remained unchanged, and `RegFlushKey` and `FlushFileBuffers` on volume `C:`
completed successfully. The restore copy is
`C:\PS4-Tests\UvdBringup\ps4gpu-before-uvd-ring.sys` (SHA-256
`a8c33451c715568bd934d7844fa33588a1532c04d50b4fe2265b36734e62960b`); a copy with
the same checksum is also in the session files. If the desktop is absent, the
copy can be restored on the SSD while it is disconnected from the console.

After a manual boot from that SSD, read `gpu-log` over SSH: require the new
build date, `UVD staging probe passed`, and confirmation that scanout starts
and the SDMA, GFX7, and 3D rendering tests pass. On the same boot, run `vsync`
and `gpustats` over SSH. The reference before replacement is `vsync pass=1`
(59,858 Hz) and `GPU_STATS_RESULT failures=0`; a separate GFX3D compute trial
was already failing with `0xc000003e`. No restart was performed during
deployment.

**Result on PS4 Slim, 23:12.** After the manual boot, the build from 23:06:38
worked. `UvdStagingProbe=1` persisted, and the SHA-256 values of the driver,
firmware, and restore copy matched. The log confirmed readback of the payload,
zeroed VCPU tail, and NOP ring; PTE agreement (MC `0xf40877000`, page 2167); full
ring rejection; an echo write with wraparound; and restoration of the NOPs. The
trial ended with
`UVD staging probe passed: CPU readback verified, buffers released, UVD not started`.
WDDM then used the released ring MC address for its own allocation. An
unstopped UVD could not safely retain access to such a ring.

On that same boot, SDMA, GFX7, 3D rendering, and GFX3D compute passed (1024
elements, 0 errors). Compute runs before the UVD trial; that result does not
explain the earlier error. 1920x1080 scanout worked with MSI and WDDM DMA, VSync
passed (59,862 Hz), and `gpustats` reported 0 errors. A fresh
`dxdiag /d3d9probe` trial passed, including reading the marker and separate RGB
components.

**INFO_NEEDED:** before an active trial, DMA ownership boundaries after forced
teardown and a confirmed clock path are still required. `cik_set_uvd_clocks` in
the Linux fork is an empty operation for Liverpool/Gladius: it points to the
SAMU GCK proxy and warns that the direct CIK `SMC_IND` path can disable the
console. Do not use it as a workaround.

## Increment 11: executing a test echo through UVD

`Ps4UvdRunLiverpoolRingEcho` is an internal trial for an already started,
exclusively owned UVD; it does not start the engine or enable clocks. Before
publishing, it verifies an active VCPU, unblocked LMI, an empty aligned ring,
and a PTE read. In addition, the hardware configuration must point to the same
GTT page in VMID 0, without polling `wptr` from memory or DMA writeback of
`rptr`. The ring size is exponent 12 in bytes; hardware `rptr` and `wptr`
provide raw DWORD indices aligned to a 64-DWORD packet. Source:
`uvd_v5_0_liverpool_start`, the Liverpool ring functions, `amdgpu_ring_init`,
and `uvd_5_0_sh_mask.h` (`88f8f4308079`).

The CPU only reads the previous `UVD_CONTEXT_ID`, selects a different token, and
publishes the new `wptr` after a barrier and HDP flush. Success requires both
`rptr` advancing to the end of the packet and the context changing to the
selected token. An unconfirmed write, loss of MMIO, or the 10 ms wait limit
leaves `Ps4UvdDmaDrainRequired`: this state blocks further publication and
buffer release, but permits an initial controlled-stop attempt. Only a
confirmed stop permits releasing the buffers. The host model checks wraparound,
token collision, absence of each of the two signals independently, an
unconfirmed write, and loss of MMIO.

The helper is not yet called in the driver's lifecycle; the console still uses
the build with the passive trial. Reference Linux also chooses the Liverpool
path for `1002:9923`, but it does not program VCLK/DCLK there. This does not
confirm the clock state after the LiberNT handoff. `cik_asic_reset` returns
success without performing a complete reset on an APU (`AMD_IS_APU`, including
`1002:9923`), so it provides no emergency exit in the event that a UVD stop
fails.

## Increment 12: UVD register read and writeback blocking

A separate, disabled-by-default `UvdRegisterProbe=1` (`REG_DWORD` in the same
driver key as `UvdStagingProbe`) is used to collect state before GMC
initialization. It does not require a firmware file. After confirming PCI
`1002:9923`, CPUID `0x00710fc0`, and BAR5 size, the miniport checks that SRBM
reports neither UVD busy, a pending request, nor reset. Only then does it read
`UVD_STATUS`, `UVD_VCPU_CNTL`, the local reset, gates and CGC/SUVD state, LMI
state and control, and ring control. The first `0xffffffff` read aborts the
trial without publishing a partial snapshot.

In `gpu-log`, look for `UVD register snapshot (read only)` or
`UVD register snapshot unavailable`. The snapshot performs no MMIO writes,
requests no clocks through SAMU/SMC, and does not start VCPU. Raw CGC bits help
determine the encountered state, but the read does not confirm VCLK/DCLK
frequency or DMA stop. Do not use `mmhalt` for this: that stub option changes
hardware state. Registers and fields come from `uvd_5_0_d.h` and
`uvd_5_0_sh_mask.h` (fork `88f8f4308079`).

The echo trial now rejects `RB_RPTR_WR_EN`, even if `RB_NO_UPDATE` is also set.
The diagnostic profile allows only reading `rptr` from MMIO; it has no separate
DMA target for writeback. A test with `RB_CNTL=0x1100010c` previously published
`wptr`; after the change, it rejects this configuration before writing to the
ring.

The new build was not uploaded to PS4. Exposing the active trial still requires
clock measurement and confirmation of the DMA boundary in the event of a
failed stop or adapter removal as well.

## Increment 13: H.264 message and linear NV12 target

`Ps4UvdGetLiverpoolH264Layout` accepts coded dimensions from SPS, before
cropping. It calculates the bitstream size after zero-padding to 128 bytes, the
DPB with room for 16 references and the current picture, and the layout of a
linear NV12 target. For visible 320×180 reference samples coded as 320×192,
the stride of both planes is 512 bytes, CbCr begins at byte 98304, and the
entire target occupies 147456 bytes. Target alignments (256 bytes for stride,
32 rows for Y) are assumptions for this trial, not a declaration of UVD
capability.

`Ps4UvdBuildLiverpoolH264Decode` assembles a legacy AVC message for progressive
Baseline/Main 8-bit 4:2:0, a feedback area, and intermediate-ring packets on the
CPU. It adds the addresses of the DPB, bitstream, NV12 target, and feedback to
the message address, plus the decode-start command and the native Liverpool
fence. Before writing the result, it checks capacity, alignment, the 40-bit
limit, and non-overlap of the used MC ranges. It does not map buffers, analyze
the bitstream, or publish `wptr`. The caller must first create a session with
matching geometry and DPB, fill the Annex B bitstream with zero padding, and
retain ownership of all buffers until DMA completion is confirmed. This
increment still used the trial create/destroy session at a fixed size;
Increment 14 replaces it.

Format sources: [`radeon_uvd.h` and `radeon_uvd.c` in public Mesa revision
`a998e49`](https://github.com/notaz/mesa/tree/a998e492594df333834131dbe705b4023ef7e929/src/gallium/drivers/radeon)
and the legacy H.264 validator `amdgpu_uvd_cs_msg_decode` and registers from
`uvd_5_0_d.h` in Linux fork `88f8f4308079`. The host model compares the complete
Main message with a byte pattern, checks reconstruction of Baseline, and
rejection of invalid metadata or ranges without changing the result. This is a
format check, not firmware acceptance.

SSH confirmed that the build from 2026-12-05 07:30:59 is running on PS4 and the
buffer trial still passes. The `UvdRegisterProbe skipped: opt-in absent` log and
the system-registry read confirm that the flag is absent. Setting
`UvdRegisterProbe=1` for the current driver is sufficient to read the clocks
before the next manual boot. The build with the H.264 message was not uploaded,
and UVD was not started.

## First UVD register read on PS4

On 2026-12-05, `UvdRegisterProbe=1` was set over SSH. After a restart and manual
LiberNT boot from the SSD, the flag remained set and the 07:30:59 build read the
local UVD registers before GMC initialization:

```text
SRBM_STATUS=20020040 SRBM_SOFT_RESET=00000000
STATUS=00000000 VCPU_CNTL=0ff20000 SOFT_RESET=0008200c
CGC_GATE=0033f78e CGC_STATUS=dfffffff SUVD_CGC_GATE=00003fff SUVD_CGC_STATUS=00003fff
LMI_CTRL2=003e0130 LMI_STATUS=00003f7f RB_CNTL=0100080c
```

The absence of a global SRBM reset does not mean that UVD is ready: the local
VCPU, LMI, and UMC LMI reset bits were set, as was
`VCPU_VCLK_RESET_STATUS`. `VCPU_CNTL.CLK_EN` was zero.
`LMI_CTRL2.STALL_ARB_UMC` was set, and `LMI_STATUS` contained the raw-clean bits
`0x240` and clean bits `0x3f`, with no pending write to MC. This is the
encountered state, not confirmation that DMA can be stopped after startup.
`RB_CNTL` had `RB_NO_UPDATE=1` but `RB_NO_FETCH=0`.

The UVD buffer trial and the boot-time SDMA and GFX7 trials passed without a
driver or firmware change. UVD was not started. The source and frequency of
VCLK/DCLK and safe DMA stop after an active trial are still unconfirmed.

## Increment 14: H.264 session consistent with the image and DPB

`Ps4UvdBuildLiverpoolH264Session` replaces the 1920×1088 trial. The legacy AVC
`create` message uses the caller's handle, coded dimensions before cropping,
and DPB size from the common calculator. `decode` uses the same session
description and rejects a picture with changed dimensions. `destroy` preserves
the session handle but does not send geometry or DPB to the firmware. The field
layout for `create`/`destroy` comes from `ruvd_msg` in Mesa `a998e49`; IB and
fence addressing remain in the native Liverpool format.

All three commands validate capacity, alignment, 40-bit addressing, and range
disjointness before writing the result. DPB is reserved for the entire session,
including `destroy`. This is a serialization contract, not lifetime
management: the caller must retain the same session description and keep the
buffers until DMA completion is confirmed. The host model checks complete
`create` and `destroy` pages, IB/fence packets, a 2357760-byte DPB for 320×192,
and rejection of changed dimensions and invalid ranges without modifying the
result.

`INFO_NEEDED`: `uvd_v5_0_liverpool_start` in the Linux fork confirms the local
VCPU gate and reset ordering, but does not program VCLK/DCLK through
`cik_set_uvd_clocks` on Liverpool. The snapshot from LiberNT does not resolve
whether an earlier boot stage set those clocks. A measurement from a working
reference path on `1002:9923` and a confirmed DMA boundary after failed stop are
required. The session code operates only on the CPU; no call at driver startup
was added and the console was not changed.

## Increment 15: first Annex B IDR picture in the UVD message

The `ps4video_uvd_image_test --idr` host model accepts one Annex B picture
containing SPS, PPS, and a single IDR slice. It reads the profile, level,
geometry and crop, flags, QP, and POC parameters from the headers. For the IDR
from the Baseline/Main vectors, both POC values are zero, the reference lists
are empty, and the default scaling matrices have coefficients of 16. Metadata
passes through the actual `Ps4UvdBuildLiverpoolH264Decode`, without manually
filling fields specific to the samples.

The test output on the host is a message page (4096 bytes), followed by the
Annex B slice itself with its prefix and zero-padding to 128 bytes. SPS/PPS and
SEI do not enter the bitstream for this trial; SPS/PPS prepare the message.
Expected fields were compared with `trace_headers` in FFmpeg 4.4.2 and the
legacy AVC layout from Mesa `a998e49`. CTest checks both actual IDRs (320×192
coded, 320×180 visible), message and slice bytes, and rejection of a missing
PPS, truncated header, additional slice, and non-IDR picture.

This is a limited offline-trial mode, not a validator for an entire stream or a
parser in the miniport. `--idr` mode still rejects input that is not a single
IDR.

## Increment 16: offline H.264 I/P/B sequence and DPB state

`ps4video_uvd_image_test --sequence FILE BYTES...` accepts the lengths of
successive access units (`bytes` from the JSON manifest, in decoding order). For
each, it writes a 4096-byte `decode` page followed by the original prefixed
Annex B slice, zero-padded to 128 bytes, to stdout. The padded slice length is
in field 22 of the page (zero-based index, 32-bit LE); it differs from the
access unit's `padded_bytes` when, for example, SPS/PPS precede the slice. The
result must be rejected if the program exits with an error, even if it has
already written a correct prefix of the sequence. All trial pictures use the
same handle and DPB range.

The reader accepts progressive, single-slice pictures with short-term
references. For P/B with POC type 0, it derives POC from the previous reference
picture, including LSB wraparound. It reads list counts, short-term
modifications, and explicit P weights. Before updating the DPB, it writes the
list starting from the newest reference to the message, as in FFmpeg 4.4.2's
`libavcodec/vaapi_h264.c`. It then applies a sliding window or MMCO 1.
Reference B pictures update the DPB; non-reference B pictures do not update the
DPB or the previous reference POC. The reader does not support, among other
things, long-term references, other MMCO operations, fields, multiple slices,
POC type 1, or explicit B weighting.

The trial compares all 12 `reordered` messages with FFmpeg 4.4.2
`trace_headers` and DPB state (`-debug mmco`), as well as all 12 `intra`
pictures and their slice bytes. A separate header trial checks POC wraparound,
skipping a non-reference B, and eviction of the oldest reference after DPB
fill. This confirms the input format, not firmware behavior or hardware
decoding. The console remained unchanged.

## Strawberry Linux reference on Baikal Slim

The [README of the `rmuxnet/linux` fork](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/README.md#showcase)
contains a Baikal Slim demonstration: mpv decodes on UVD while OBS encodes on
VCE in parallel. The demonstration capture shows UVD activity during mpv and
H.264 Constrained Baseline, Main, and High with `VAEntrypointVLD` (Mesa 26.0.8,
kernel `7.1.7-Strawberry-General-NoLTO+`). It does not associate this build
with a specific source revision or show failure recovery. The
`flawless-bootlog.txt` file (not included in this repository) is a different device or boot: the same GPU ID
`1002:9923`, but the **Belize B0** bridge `104d:90cc` and kernel 7.2.3, without
UVD startup. It is not the Baikal demonstration log.

**Startup path.** [The original change
`2afcb8c2299b`](https://gitlab.com/rmuxnet/linux/-/commit/2afcb8c2299b) enables
UVD 5.0 for this Liverpool revision. In 7.3.4 (`88f8f4308079`), the predicate
shared with VCE accepts `1002:9923` and CPUID `0x00710fc0`. The
`liverpool_refresh_uvd.bin` firmware from this revision has the same SHA-256 as
the external LiberNT trial file.
[`uvd_v5_0_liverpool_start`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/drivers/gpu/drm/amd/amdgpu/uvd_v5_0.c#L321)
opens the local CGC/SUVD gates, sets `VCPU_CNTL.CLK_EN`, programs the microcode
windows, three UDEC addressing registers from `GB_ADDR_CONFIG` (`0x12011003`
for Liverpool in this revision), and the GTT ring in VMID 0. After releasing
reset, it waits for `UVD_STATUS & 2`. The default ring is 4 KiB and packets are
aligned to 64 DWORDs. The ring test waits for `UVD_CONTEXT_ID` to change; a
separate IB test waits for the `create` and `destroy` fence.

**Clocks.** [`cik_set_uvd_clocks`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/drivers/gpu/drm/amd/amdgpu/cik.c#L1841)
returns success on Liverpool without setting VCLK/DCLK, so values passed by
the common UVD code are not measured frequencies. PS4 SAMU GCK code sets SCLK
and VID on Baikal, but the UVD startup path does not issue VCLK/DCLK commands
through it. Linux therefore provides a startup reference **without programming
dividers in the driver**, not proof that the LiberNT handoff leaves identical
conditions. Do not use the desktop `SMC_IND` path to set these clocks.

**Two differences material to DMA safety.** Linux starts the ring with
`RB_CNTL=0x1100010c` for the default size, setting both `RB_NO_UPDATE` and
`RB_RPTR_WR_EN`. The current LiberNT trial intentionally rejects `RB_RPTR_WR_EN`
because it has no separate DMA target for `rptr` writeback. Do not copy the
value directly or assume one bit dominates the other. A correct Liverpool stop
blocks fetch and UMC arbitration, confirms `LMI_STATUS & 0x240` before local
reset, and `& 0x3f` afterward. However, there is no guaranteed emergency exit:
on a Liverpool timeout, the function returns an error without setting
`native_stop_failed`;
[`amdgpu_ip_block_hw_fini`](https://gitlab.com/rmuxnet/linux/-/blob/88f8f4308079/drivers/gpu/drm/amd/amdgpu/amdgpu_device.c#L2837)
only logs the error, and teardown continues to disable GART and release
mappings. `cik_asic_reset` does not perform a complete APU reset. Disabling bus
mastering and waiting for PCIe Transactions Pending occur in `amdgpu_pci_remove`
after `unload_kms`; they do not prove internal UVD DMA isolation. The code does
not show separate UVD isolation through the host IOMMU: ordinary
`amd_iommu_detect` skips Baikal, and encountered-state behavior for IRQ
remapping does not confirm a separate DMA domain for UVD.

## Increment 17: passive UVD snapshots before and after GPU initialization

`UvdRegisterProbe=1` in the new miniport build provides two phases: `handoff`
after BAR5 mapping and before DCE/GMC initialization, and `post-hw-init` after
a successful return from `Ps4HwInit` and before the UVD buffer trial and WDDM
presentation startup. The trial still rejects an unconfirmed silicon identity,
active or resetting UVD according to SRBM, and a `0xffffffff` read. It writes no
registers.

In `gpu-log`, both phases contain `UVD register snapshot (read only)` with SRBM,
VCPU, CGC/SUVD, and LMI state, and `UVD ring snapshot (read only)` with
`RB_CNTL`, `IB_VMID`, `RB_VMID`, ring base, `RPTR`, and `WPTR`. The line
`UVD address snapshot (read only)` compares hardware `GB_ADDR_CONFIG` with the
three `UDEC_*ADDR_CONFIG` registers. Registers come from `uvd_5_0_d.h` and
`gfx_7_2_d.h`; the Strawberry Linux 7.3.4 Liverpool path sets all three UDEC
registers from the GFX configuration during UVD startup. The reads make it
possible to see what graphics initialization changes and what remains to be set
for UVD, but do not confirm ownership of the encountered ring or VCLK/DCLK
clocks.

On the running PS4, the 11:42:05 build still exposes only the old snapshot:
VCPU remains reset with `CLK_EN=0`; the GFX7 geometry log reports configuration
`0x12011003`, matching Linux. The new miniport was not deployed and UVD was not
started.

## Hardware measurement on Strawberry Linux (2026-12-07)

Over SSH on the same PS4, GPU `1002:9923`, Baikal (`104d:90d7` ACPI,
`104d:90db` PCIe glue), CPU family/model/stepping 22/28/0 (`0x00710fc0`), and
`7.3.4-Strawberry-General-FullLTO+` with `amdgpu.dc=0` were confirmed. The
startup log reports `UVD initialized successfully`. A DRM query confirms UVD
5.0, one available ring (`0x1`), and IB alignment of 256 bytes for the address
and 64 bytes for the length. The current LiberNT IB buffers are 64 bytes
(`create`/`destroy`) and 128 bytes (`decode`), respectively.

FFmpeg 9.1 and Mesa radeonsi 26.0.8 decoded 12 H.264 frames through VA-API at a
time (318×238, 30 fps, single slice): Constrained Baseline I/P and Main
I/P/B. Input: `testsrc2`, `libx264`, `yuv420p`, `-g 12`, `-bf 0` (Baseline) or
`-bf 2` (Main), and
`-x264-params b-adapt=0:scenecut=0:ref=3:slices=1`. `vaapi` surfaces and
`hwdownload,format=nv12` were forced; for every stream, the SHA-256 of the
complete NV12 output matched an independent FFmpeg run on the CPU:

| Profile | NV12 SHA-256 (VA-API and CPU) |
|---|---|
| Constrained Baseline | `489e9c378adc55503a0e56a3e3ecf718c041ee3f84c5283d97b1279b13448873` |
| Main | `41b1d18261e3bfe33f848ae4c94d1f250036a004cc0422c9b62e5193b3b51800` |

In a separate Main 640×360 trial, the FFmpeg process's `drm-engine-dec` counter
increased from 57,1 to 219,1 ms. This confirms UVD work on this console; it is
not a throughput measurement or a LiberNT test.

The test was repeated with the `intra` and `reordered` vectors (320×180, 12
frames each) from the LiberNT generator. A temporary generator copy used
`-fps_mode passthrough` instead of `-vsync 0`, removed in FFmpeg 9.1. In all six
VA-API runs, `cmp` confirmed identical NV12. SHA-256: `intra`
`7a619178436028abed2eaf00f16aa668cfe8f852f5ceda94672c9ebd07cea242`,
`reordered`
`99dac2a35aa66a75b3c7c39845f370367596b5704ece7be2742a1b6650a437ab`. FFmpeg
rejected incomplete Annex B during parsing and the next two sessions passed;
that is not a forced firmware failure.

**State after startup.** A 32-bit read from read-only-mapped BAR5 on the powered,
D0 device after the session ended:

```text
SRBM_STATUS=20000040 SRBM_SOFT_RESET=00000000
STATUS=00000002 VCPU_CNTL=1ff20200 SOFT_RESET=00000000
CGC_GATE=0033f78e CGC_STATUS=5fe02e00 SUVD_CGC_GATE=00003fff SUVD_CGC_STATUS=00000000
LMI_CTRL2=003e0030 LMI_STATUS=00003f7f
RB_CNTL=1100010c IB_VMID=00000000 RB_VMID=00000000
RB_BASE_HI=00000000 RB_BASE_LO=00257000 RPTR=000000c0 WPTR=000000c0
GB_ADDR_CONFIG=10000000
UDEC_ADDR_CONFIG=12011003 UDEC_DB_ADDR_CONFIG=12011003 UDEC_DBW_ADDR_CONFIG=12011003
```

Raw `GB_ADDR_CONFIG=0x10000000` differs from `0x12011003`, which Linux passes
to UDEC. The public CIK interface reads the driver configuration, not the MMIO
value. Do not use raw `GB_ADDR_CONFIG` equality as a UVD startup condition.
Matching ring pointers do not prove DMA isolation.

**Boot identification.** Kernel GNU Build ID:
`c937a8400354530e3823011185f7be8eb1aed8d3`; ACPI IVRS reports
`F0F / PS4KEXEC / 20161225`, which does not identify the loader revision. The
kernel contains `liverpool_refresh_uvd.bin` through `CONFIG_EXTRA_FIRMWARE`.
DRM returned `0x015c2b00` (version 1.92, family 43), the same designation that
Linux derives from the local `0x01005c2b` header. The `bzImage` on the USB boot
partition has the same GNU Build ID as the running kernel. In the unpacked image,
one firmware header of that version was found, the 314168-byte size and payload
CRC32 were verified, and the whole file SHA-256 is
`4bd10a178743a3342ff5037d3bcfa9ef9ae1d3407225bbbf61f8da4c41dc56c2`, exactly
the external LiberNT trial file. `CONFIG_DEBUG_FS` is disabled. A snapshot from
before UVD startup requires a separate run with measurement in the
initialization path. No reset or DMA stop was forced. There is no IOMMU binding
for the GPU in sysfs. PCIe reports `FLReset-`, and Linux exposes only
`reset_method=pm`; the presence of a reset through a PCI power-state change does
not prove internal UVD DMA isolation after MMIO loss.

### Diagnostic Linux boot

In the local Strawberry sources, `amdgpu.ps4_uvd_probe=1` enables a BAR5 read
only on native Liverpool `1002:9923`. The trial is disabled by default.
`early-init` is a read during amdgpu's early UVD-block initialization, not in
the loader itself. `pre-start` occurs before the first write in the Liverpool
startup path and `started` after the ring is released. The log also covers the
SHA-256 of the file returned by the firmware loader, the result of existing
ring and `create`/`destroy` IB tests, and LMI reads from the existing stop test
if the driver reaches it. The probe sends no additional GPU commands and does
not force a stop.

The ready diagnostic set is on Linux at
`/var/tmp/ps4-uvd-diagnostic.RUX1mU/`: `bzImage`
(`7.3.4-Strawberry-uvd-probe`, gzip, built-in MTS driver), `bootargs.txt`, and
`initramfs.cpio.gz`. It does not replace the working set on FAT32. The
diagnostic kernel contains no Liverpool firmware. The test initramfs preserves
the existing `/init` and adds 10 Liverpool files retrieved from this console's
image to `lib/firmware/amdgpu/`. The set was prepared for a separate PS4 loader
boot; its hardware boot was not yet confirmed. After booting with
`amdgpu.dc=0 amdgpu.ps4_uvd_probe=1`, collect
`dmesg | grep -F 'PS4 UVD probe'` over SSH and repeat the VA-API test. Reads
during a normal stop do not replace proof of DMA isolation after a timeout or
MMIO loss.

### Diagnostic kernel boot result

After a restart, SSH confirmed `7.3.4-Strawberry-uvd-probe`,
`amdgpu.ps4_uvd_probe=1`, and Baikal `104d:90db`. The kernel confirmed that the
loaded firmware SHA-256 matched the LiberNT file.

| Register | `early-init` | `pre-start` | `started` |
|---|---|---|---|
| `SRBM_STATUS` | `20020040` | `20000040` | `20000040` |
| `STATUS` | `00000000` | `00000000` | `00000002` |
| `VCPU_CNTL` | `0ff20000` | `0ff20000` | `0ff20200` |
| `SOFT_RESET` | `0008200c` | `0008200c` | `00000000` |
| `CGC_STATUS` / `SUVD_CGC_STATUS` | `dfffffff` / `00003fff` | `5fe02e00` / `00000000` | `5fe02e00` / `00000000` |
| `LMI_CTRL2` / `LMI_STATUS` | `003e0130` / `00003f7f` | `003e0130` / `00003f7f` | `003e0030` / `00003f7f` |
| `RB_CNTL` / `IB_VMID` / `RB_VMID` | `0100080c` / `e` / `e` | `0100080c` / `e` / `e` | `1100010c` / `0` / `0` |
| `GB_ADDR_CONFIG` | `00000000` | `10000000` | `10000000` |
| All three `UDEC_*ADDR_CONFIG` | `02011002` | `02011002` | `12011003` |

`SRBM_SOFT_RESET` was zero, and `CGC_GATE` and `SUVD_CGC_GATE` were
`0033f78e` and `00003fff`, respectively, in all phases. The encountered ring
base `0x3001e0000` changed to `0x257000`; both pointers were zero in all three
snapshots. All fields measured earlier in LiberNT at `handoff` match Linux
`early-init`. CGC changes appeared before the local VCPU start; compare them
with the missing `post-hw-init` snapshot in LiberNT.

`UVD initialized successfully` means that the ring echo test passed. In this
build, the dedicated echo-result log was incorrectly in the Gladius branch; it
was moved to the correct path in the source. PS4 code restricts startup IB
tests to the first ring, so there is no separate result from an automatic UVD
`create`/`destroy` trial. However, all six VA-API sessions (72 frames) on the
diagnostic kernel again produced CPU-identical NV12. The boot log has separate
client `SAM` errors in VMID 15 and DP link training; these are not evidence of a
UVD error. No GPU stop or reset was performed.

### Comparison with the next LiberNT boot

The complete reference log `ps4-linux-uvd-boot.log` and
`libernt-uvd-passive/ps4gpu.sys` with a SHA-256 manifest were retained in the
session artifacts. The driver only reads UVD registers in this trial. Before
replacement, use test media, retain the current miniport, and check the
`UvdRegisterProbe=1` flag. Neither the active Linux media nor the internal Orbis
disk is to be used for this deployment.

After booting LiberNT, save `gpu-log` over SSH. Compare the two phases from one
boot with the PS4 reference:

```sh
python3 tests/host/ps4video/compare_uvd_boot.py \
  ps4-linux-uvd-boot.log libernt-gpu.log
```

The script rejects incomplete snapshots and duplicate fields instead of
combining data from different boots. It compares `handoff` with `early-init`
and `post-hw-init` with `pre-start`. `started` remains the reference point
after UVD starts in Linux. Differences, especially in raw `GB_ADDR_CONFIG` or
encountered ring addresses, are not by themselves admission criteria for
startup.

### Passive LiberNT boot result (2026-12-07)

`gpu-log` was collected over SSH from a miniport with build signature
`Dec 6 2026 00:48:50`. `handoff` matches Linux `early-init` in all 22 fields.
`post-hw-init` matches `pre-start` in 20 of 22:

| Register | LiberNT `post-hw-init` | Linux `pre-start` |
|---|---|---|
| `CGC_STATUS` | `dfffffff` | `5fe02e00` |
| `SUVD_CGC_STATUS` | `00003fff` | `00000000` |

The configurations of both gates (`CGC_GATE`, `SUVD_CGC_GATE`), SRBM,
VCPU/LMI reset, disabled `VCPU_CNTL.CLK_EN`, ring registers, and addressing
match before local UVD startup. Raw `GB_ADDR_CONFIG` changes from `0` to
`0x10000000` on both systems; all three UDEC registers still hold
`0x02011002`. The GFX7 geometry log `0x12011003` describes the driver
configuration, not this raw read. The two status-register differences do not
establish clock frequency or the cause of the change; do not write Linux values
to them.

CPU trials passed: firmware readback from VRAM, GART entry, ring wraparound, and
NOP restoration; the buffers were released without starting UVD. The WDDM
telemetry trial returned `failures=0`. Full data is in
`libernt-uvd-passive/gpu.log` and `comparison.txt` in the session artifacts. DMA
isolation after timeout, MMIO loss, or adapter removal was not proven; the
hardware-start trial remains blocked.

## Increment 18: addressing-register image before UVD startup

`UvdStagingProbe=1` prepares and logs a static register set based on buffer
ownership, but **does not write it to BAR5**. The three UDEC registers receive
the verified GFX7 geometry (`0x12011003`), not the raw `GB_ADDR_CONFIG` read
(`0x10000000`). The image contains MC addresses for VRAM and GTT, three VCPU
windows, VMID 0, and zeroed ring pointers. Before assembling it, the driver
checks the VCPU range and the ring's GART entry. Field names and locations come
from `uvd_5_0_{d,sh_mask}.h`, and the window layout and geometry from
`uvd_v5_0_liverpool_start` (`88f8f4308079`).

The value `RB_CNTL=0x0101010c` describes a ring with fetch blocked, no `wptr`
polling, and no `rptr` writeback. It is not a confirmed configuration for a
working ring. The set does not release reset, enable clocks or DMA, and is not
a complete startup sequence. The host test compares all entries and checks
rejection of raw geometry, armed buffers, and invalid mappings, with no MMIO
access.

### DMA-isolation candidate: PCI PM reset

An SSH read from running LiberNT returned valid checksums for the
`SIE / ORBIS` tables: DSDT (396 B), FADT (244 B), and XSDT (5 entries). The
provided DSDT has no `_PR3`, `_PS3`, `_RST`, or `_PRR` names; the FADT has no
`RESET_REG_SUP` flag. This does not exclude methods in other tables or EMC
control.

In Strawberry Linux, `drivers/pci/pci.c:pci_pm_reset` performs a
`D0 → D3hot → D0` transition, not a power cut in D3cold. Success means that the
PCI function returned to readiness, not a separate confirmation that UVD
stopped its internal DMA.

After booting `7.3.4-Strawberry-uvd-probe`, `0000:00:01.0` was confirmed as an
integrated root-complex function with no parent PCIe bridge, `NoSoftRst-`,
`FLReset-`, `reset_method=pm`, and no `iommu_group` or `firmware_node` for the
GPU. Decoded DSDT/SSDT tables expose no reset method or power resource for the
GPU; the sole SSDT concerns the CPU. IVRS covers `00:14.0–00:14.7`, not GPU
`00:01.0`.

After stopping SDDM, without detaching `amdgpu` and with an empty ring, one
reset was performed through `0000:00:01.0/reset`. The reset returned success,
the GPU returned to D0, and **all 12 read UVD registers retained their
pre-reset state**: including `VCPU_CONTROL=0x0ff20200`, `STATUS=0x2`, VCPU and
ring bases, and `RPTR=WPTR=0x80`. A subsequent VA-API decode of 12 Main I/P/B
frames, without reloading `amdgpu`, produced CPU-identical NV12 (SHA-256
`41b1d18261e3bfe33f848ae4c94d1f250036a004cc0422c9b62e5193b3b51800`). SDDM
was restored. Traces were saved in the session artifacts as
`baikal-strawberry-pm*.txt` and `baikal-strawberry-after-pm-decode.txt`.

This trial did not demonstrate a persistent reset or isolation of UVD through
`pm`. It did not measure DMA during D3hot or on failure with work in flight.
Do not accept `pm` as a barrier that permits releasing memory; active startup
in LiberNT still requires an independent mechanism.

### Alternative UVD access through BAR4

BAR4 of function `1002:9923` exposes 32-bit `MM_INDEX` and `MM_DATA` at offsets 0
and 4. The index is a register offset in bytes, not in DWORDs. On Baikal, SRBM,
VCPU, and ring reads through BAR4 matched BAR5. PCI I/O and bus mastering were
then left enabled, but memory decoding was disabled (`PCI_COMMAND 0x0407 → 0x0405`): BAR4 continued to return the same values.

On running Strawberry Linux, after stopping SDDM and with an empty ring, the
entire stop sequence was executed with BAR5 disabled. Both LMI reads, before and
after local reset, returned `0x00003f7f`. After restoring memory decoding, the
VCPU clock disable, ring-fetch block, and `STATUS=0` were confirmed. Driver
mappings and memory were not released during the measurement.

The first decode resume after this stop ran the local startup sequence in
amdgpu again, but resulted in a ring timeout (`signaled seq=15`,
`emitted seq=17`, automatic recovery disabled). All FFmpeg threads were stopped
without closing the DRM handle; the driver was not detached and its mappings
were not released. Before the second stop, the ring reported `RPTR=0x60`,
`WPTR=0xc0`, `STATUS=0x7`, and `SRBM_STATUS=0x20080040`. Through BAR4 at
`MSE=0`, `LMI_STATUS=0x00003ff9` was read before reset and `0x00003f7f` after;
both required drain conditions were satisfied. Ring-fetch block, VCPU clock
disable, and `STATUS=0` were confirmed again. This is a result after a real ring
timeout, not a physical LMI drain timeout or a measurement of late writes.
Traces are in `baikal-strawberry-bar4-{stop,pending}.txt`.

`Ps4UvdQuiesceLiverpoolViaIo` uses the same stop sequence as BAR5. It verifies
register selection before a write and restores the previous index under a lock
shared with other indirect GMC accesses. It does not hold the lock while
waiting on LMI. The caller must retain DMA mappings and exclude new UVD
submissions. There is still no proof of stop after an LMI timeout or when both
BARs are unavailable. A successful idle-ring stop does not confirm such a
case; the miniport does not start UVD or call this path during teardown.
`UvdRegisterProbe=1` permits verifying access through BAR4 in LiberNT: the
miniport associates I/O BAR4 with the matching PnP port resource and logs a
comparison of SRBM reads from BAR5. The trial does not change `PCI_COMMAND` or
write UVD registers.

The miniport with the BAR4 trial was copied to the LiberNT test system over
SFTP; readback of `System32\drivers\ps4gpu.sys` after replacement returned
SHA-256 `4234f0c48c47115ac2b012f4d733c41efc360d32242fa35980320181e727a3b4`.
The previous copy is `C:\PS4-Tests\ps4gpu-before-bar4.sys`. After manual boot,
`gpu-log` should report `UVD BAR4 snapshot` for `handoff` and `post-hw-init`.
Uploading the file alone does not confirm that the new miniport loaded or that
the port is available.

After a manual LiberNT boot, the build `Dec 7 2026 12:34:23` loaded. BAR4 was
recognized as port `0x6000`. After GPU initialization, both reads returned
`SRBM_STATUS=0x20000040` and `SRBM_SOFT_RESET=0`. At `handoff`, the two
unsynchronized `SRBM_STATUS` reads differed (`0x20020040` through BAR5 and
`0x20020a40` through BAR4), but the reset register did not. This confirms BAR4
access from LiberNT after initialization, not hardware stop in LiberNT. Buffer
preparation, D3D9, and GPU telemetry passed; UVD was not started. The complete
`libernt-bar4-current.log` was retained in the session.

### H.264 command-buffer preparation in GTT

`Ps4UvdStageLiverpoolH264Decode` assembles the image of one command in a GTT
mapping supplied by the caller. The shared allocation contains a message page,
2048 B of feedback information, aligned IB, a zeroed fence, and, starting at
offset 8192 B, Annex B slice data with zero padding to 128 B. MC addresses in
the packets are derived from the same allocation. DPB and the NV12 target remain
separate ranges. The host test checks exact addresses, padding, fence, and no
writes to the buffer after size or range-overlap errors.

The helper does not publish `wptr` or take responsibility for mappings. Before
submitting work, the caller must retain the buffers and make the writes visible
to UVD; after an error, DMA stop must be confirmed before releasing them.

### Transporting a single H.264 command

`Ps4UvdSubmitLiverpoolH264Decode` uses the same publication path as the echo
trial. It requires an active VCPU, an empty ring, VMID 0 for the ring and IB,
and confirmed GART entries for every page of the command buffer. It publishes
`wptr` after a barrier and HDP flush and considers work complete only after
reading the proper fence in GTT and `rptr` reaching the published pointer. An
error or timeout after publication leaves `Ps4UvdDmaDrainRequired`. Waiting for
the fence uses a one-second monotonic timeout, not a sleep counter that the
scheduler can round to a full tick.

The host model checks ring wraparound, the two independent completion
conditions, a mismatched fence despite `rptr` reaching the end, an invalid GART
entry, unconfirmed `wptr`, and loss of MMIO. `Ps4UvdSubmitLiverpoolH264Session`
uses the same fence for `create` and `destroy`. Decoding requires a session open
for the same ring owner, the same UVD generation, and DPB and target allocations
in the VRAM aperture. Reusing the owner-structure address after startup does not
restore an old firmware session. The ring owner permits one active session. It
rejects a second `create` and decoding with a copied descriptor; a successful
`destroy` result releases the slot only after transport confirmation. Transport
rejects overlapping complete ranges of these allocations and GTT before
publishing the pointer. The caller remains responsible for retaining allocation
ownership and mappings. An unconfirmed `create` or `destroy` blocks session
reuse. In the local build, transport confirmation alone is insufficient for
`decode`: for firmware version `0x01005c2b`, the expected header, submission
number, zero result, and one picture in the report are required. A missing
report, mismatched number, or error leaves `Ps4UvdDmaDrainRequired`. Pixel
correctness is checked separately by the NV12 trial.

### Diagnostic startup sequence

`Ps4UvdStartLiverpool` applies the register image with command fetch blocked. It
performs an HDP flush before releasing VCPU reset, and enables fetch only after
firmware readiness is confirmed. The same wait limit as for the fence applies
after reset is released. If an error occurs on the first write trial, the
owner remains in `Ps4UvdDmaDrainRequired`. The host model covers a busy engine,
a rejected reset write, missing firmware readiness, and a successful startup.

The one-shot `UvdEchoProbeOnce=1` trial in the driver key removes and persists
the opt-in on disk before touching UVD. After confirming BAR4, it performs
startup, echo, and stop through BAR4. If it cannot confirm that DMA has stopped,
it bugchecks before releasing buffers or returning to the adapter routine. The
trial must be run on a test image with crash dumps and automatic restart
disabled; after such a stop, fully power off the console before booting again.
This is not a DMA-recovery mechanism for application workloads.

A newer local build additionally refuses to run the trial if the stored
`CrashDumpEnabled` or `AutoReboot` values are not zero. This does not replace
booting a test image with those settings.

`UvdIdrProbeOnce=1` runs the same path and, only after a successful echo,
executes `create → decode → destroy` for a built-in 320×180 Baseline frame
(320×192 before cropping). It writes the first feedback DWORDs and checks every
one of the 86 400 visible NV12 bytes before releasing its own allocations. The
host confirms frame parameters from its SPS/PPS and compares the pixel pattern
with an independent FFmpeg decoder. The trial does not register a DXVA profile
or prove P/B-frame operation or production DMA recovery.

**PS4 Slim, 2026-12-07:** startup, echo, `create`, `decode`, and `destroy`
completed successfully in LiberNT. The IDR frame matched the pattern in all
86 400 visible NV12 bytes. The first feedback words were
`00000800 00000001 00000000 00000001`. Stop through BAR4 was confirmed and GPU
telemetry reported zero errors after the trial.

`UvdIpbbProbeOnce=1` checks four Main frames in one session (`I, P, B, B` in
decoding order, POC `0, 6, 2, 4`). Before every frame it overwrites the target
with a diagnostic pattern so that rereading the previous frame cannot pass the
test. The host test confirms DPB parameters and all four frames against FFmpeg.
**PS4 Slim, 2026-12-07:** the four pictures from one session matched the
reference in all 345 600 visible NV12 bytes. Firmware returned reports
`00000800 <number 1–4> 00000000 00000001`. `destroy`, stop through BAR4, and
continued GPU telemetry operation were confirmed. The test frames contain the
same visible picture; the trial does not replace validation of varying scenes
and DXVA decoding.

A newer local build writes `UvdProbeLastStage` as `REG_DWORD` in the driver key
and flushes registry data before trial stages: `1` startup, `2` echo, `3`
create, `0x10–0x13` successive pictures, `4` destroy, and `5` stop after
successful work. `0x100` means confirmed success, and `0x200` means a failure
with verified stop (or a failure before DMA activation). If stop is
unconfirmed, the driver does not attempt to write the final result. Reading
this field after boot does not require rearming the trial.

`UvdRestartProbeOnce=1` runs two IPBB tests in the same LiberNT run. The second
test requires success of the first, a confirmed stop through BAR4, and release
of its buffers. Stage codes in the second cycle additionally set bit `0x10000`.
The first cycle retains the checked red-blue pattern. In the second cycle, the
current code expects four distinct luminance levels: `44, 86, 58, 72` in
decoding order and `44, 58, 72, 86` in display order. The trial compares every
visible NV12 byte, and the host test reconstructs descriptors from Annex B and
compares frames with the FFmpeg decoder. The host model also runs two
start–echo–stop cycles through BAR4, retaining register state between cycles
and checking GART mapping release and assignment of a new startup epoch.

A confirmed `create` binds a session to the firmware handle, dimensions, and a
specific DPB allocation. If any of these fields changes, `decode` and `destroy`
reject the request without ring publication. The caller must still retain the
allocation and its mapping.

On PS4 Slim, both cycles of the version with two static patterns passed on
7 December 2026 (build `13:19:06`): eight byte-for-byte matching frames, two
confirmed BAR4 stops, final stage `0x100`, and zero `gpustats` errors. Build
`13:21:29` repeated this result, this time with four distinct frames in the
second cycle. In both builds, the ring and upload were in GTT.

`UvdVramProbeOnce=1` runs a variable-luminance trial with the ring, messages,
bitstream, fence, and firmware report in VRAM; VCPU, DPB, and the NV12 target
were already in VRAM. The driver checks the range and agreement of the CPU
physical offset with the GPU-address offset for all those allocations. The trial
does not disable shared GART, change its aperture registers, or prove DMA
isolation after a failed stop. It requires the same failure policy and
confirmed stop through BAR4.

On PS4 Slim, build `13:28:33` with the ring and upload in VRAM confirmed echo,
session open, all four distinct frames (`345600` visible NV12 bytes), session
close, and BAR4 stop. The final stage was `0x100`; `gpustats` reported no
errors.

Newer code can copy the visible rectangle to a packed NV12 kernel-memory buffer
as part of that same decode job. It verifies dimensions and capacity before
publishing the command; waits for the fence and correct firmware report before
reading VRAM; and skips row padding and the bottom margin. This was checked on
the host; build `13:28:33` compared pixels directly in VRAM.

Before preparing the upload, the KMD requires exactly one H.264-frame NAL in
Annex B format. Among other cases, it rejects a missing prefix, SPS/PPS instead
of a slice, and an additional prefix in the same buffer. This is a format
check, not full H.264 syntax validation or isolation of firmware from an
untrusted bitstream.

The DPB, NV12 target, and upload buffers belong to one session-allocation set in
the KMD. An allocation error rolls back a partially prepared set, and a job
cannot replace its descriptors with copies or foreign buffers. After work
begins, the set may be released only after a confirmed stop, before releasing
the initial UVD buffers. The mechanism is used by the boot trial, not public
API.

Bitstream preparation accepts successive Annex B VCL units with three- or
four-byte prefixes. It checks that the first slice starts at macroblock 0,
subsequent slices have increasing indices within the picture, and the NAL type
and reference status agree. These are structural and initial-header-field
checks: the frame number must match the descriptor, and PPS and IDR identifiers
must agree across slices. For POC type 0, the miniport compares the low counter
bits and, if present, the lower-field POC delta with the descriptor. For type
1, it verifies consistency of encoded deltas across slices. This is not full
H.264 validation. On the host, an IDR frame generated by FFmpeg/libx264 with
four slices passes through the miniport upload path; the test compares all VCL
bytes and zero padding. A separate PS4 trial, described below, also confirmed
decoding of a four-slice Baseline IDR frame.

After LMI drain is confirmed and VCPU is stopped, newer code also checks
`UVD_BUSY` and `UVD_RQ_PENDING` in SRBM. If a request does not disappear or a
read is unavailable, the stop remains unconfirmed and the buffers are not
returned to the allocator. This condition was checked in the model; it does not
replace DMA isolation after failed LMI drain.

Before local reset and after idleness is confirmed through SRBM, the miniport
also checks bits for pending UVD reads and writes in
`MC_HUB_MISC_IDLE_STATUS` (`0x0847`, mask `0x0c00`, source:
`gmc_7_0_{d,sh_mask}.h`). Traffic from other GMC clients does not block the
stop. A timeout or unavailable read leaves `Ps4UvdDmaStopUnproven`. This was
checked in the BAR4 and BAR5 models, not on PS4. The read does not isolate new
DMA requests and does not replace an emergency isolation mechanism.

The build with this condition was copied to `System32\drivers\ps4gpu.sys` and
compared after SFTP readback (SHA-256
`2d45e62bb169e92268841c83e478e86080ba026fceb6ebc7af6f72270831bd95`).
`UvdVramProbeOnce=1` remained armed for the next LiberNT boot. Expected entry:
`MC hub drain verified before and after local reset`. If the console stops, it
must be fully powered off before rebooting. Working-driver copy:
`C:\PS4-Tests\ps4gpu-uvd-vram-confirmed.sys`.

After booting, PS4 Slim loaded build `Dec 7 2026 13:54:39`. All four IPBB
pictures matched the reference (86 400 NV12 bytes each), and the GMC check and
BAR4 stop passed. `UvdProbeLastStage=0x100` and the one-shot flag was consumed.
`CrashDumpEnabled=7` and `AutoReboot=1` were restored. This is evidence of normal
drain; no GMC timeout was forced.

A newer local build tries BAR5 if the control registers cannot be read through
BAR4 before the first stop write. It does not switch transport after stop has
begun: a timeout cannot be accepted as a successful drain after rereading. The
model covers switching before the write and no retry after timeout. This change
is not in the build prepared on the console above. When the BAR4 resource is
missing, the routine can use a valid BAR5 mapping from the outset. An invalid
fallback BAR5 mapping does not block a stop through working BAR4. No case
permits retrying the stop after an unconfirmed drain.

`ps4kmt` translates DXVA H.264 parameters and short slice descriptors into a
UVD picture descriptor and a contiguous Annex B range. A client with an SPS/PPS
sequence header in Annex B or `avcC` format (Baseline/Main) can select the active
SPS through `Ps4UvdSelectH264Sps`: the PPS identifier from the first slice
points to the PPS, and that SPS identifier points to the SPS. The converter
reads profile and level from the selected SPS, rejects a picture with different
PPS values across slices, and compares coded dimensions, reference count,
frame-number length, POC parameters, and the
`direct_8x8_inference_flag` with the SPS. It does not accept a truncated SPS,
interlace, or an SPS that permits gaps in frame numbering.
`Ps4UvdTranslateDxvaH264WithSequenceHeader` combines both steps, selecting the
SPS from the first descriptor of the same picture.
`Ps4UvdTranslateDxvaH264Buffers` accepts four mapped DXVA short-format buffers.
It checks their sizes and handles unaligned descriptors. If no separate header
was supplied, it reads SPS/PPS from the Annex B prefix before the first slice
and returns only the VCL range to the miniport. The prefix may contain AUD and
SEI; these are skipped and do not reach firmware.
`Ps4UvdTranslateDxvaH264Frame` retains an explicit or embedded header in the
session's memory after a successful translation. Subsequent VCL frames can use
it without retransmission; a rejected header does not overwrite the previous
one. The UMD must provide the memory and clear the length when the session is
lost. `Ps4UvdPrepareDxvaH264Execute` processes `D3DDDIARG_DECODEEXECUTE` from
already mapped resources: it rejects out-of-range data, incompatible types,
duplicates, and encryption. The UMD does not yet call this adapter. A host test
passes real DDI descriptors with a Main IDR frame through the adapter to the
miniport ring model and checks NV12 readback and a copy to a separate surface
through `Ps4UvdCopyDxvaNv12`. It checks both Y/CbCr stride sets, padding, and
rejection of a truncated surface without writes. The model supplies test
pixels; it does not replace decoding by UVD or UMD integration.

The private request `PS4GPU_ESCAPE_OP_UVD_H264_FRAME` carries a picture
description and two distinct BO handles instead of process pointers or GPU
addresses. The BOs are for CPU transfer: VCL from byte 0 and tightly packed
NV12 at output. ABI size is checked in both builds.
`Ps4KmtUvdDecodeH264ToMemory` writes VCL through the BO, sends the request, and
reads NV12 only after successful decoding. The miniport checks both handles
under lock: they must belong to the same process and device, point to mapped GTT
BOs, and have sufficient capacity. After validation it returns
`STATUS_NOT_SUPPORTED`, without accessing BO contents or starting UVD. Private
session reservation binds the handle to the process and device, establishes
coded dimensions and the VCL limit. A released handle is not reissued during
that adapter boot, and closing the device removes its reservations. Reservation
does not create a firmware session. Before activation, UVD must be connected
and BO references retained for the entire operation. `PS4KMT_UVD_DECODER`
groups reservation and the two BOs on the client side. It closes the
reservation before the BOs and preserves the remaining handles if releasing one
resource fails. `Ps4UvdExecuteDxvaH264` combines already mapped DDI buffers with
this client and copies NV12 to the surface only after success. After a
transport error, the surface and retained SPS/PPS are unchanged. A new header is
saved only after successful decoding and NV12 copy. On timeout or device loss,
`EndFrame` returns an error and subsequent frames require a new session. A PS4
trap trial with a forced timeout confirmed that the NV12 surface remained
untouched and no next frame was accepted. `SoftGpuUmExecutePs4H264` uses D3D9
resource mappings and checks the format, size, and layout of both target
planes. It also unmaps a partially collected set after an error. The bridge now
handles `CreateDecodeDevice`, target selection, `BeginFrame`, `DecodeExecute`,
`EndFrame`, and close. Function enumeration and registration require UVD
capability. The initial profile is unencrypted H.264 short and 320×180 NV12.
`SoftGpuUmOpenPs4VideoTransport` binds private requests to the adapter and
device specified by the runtime through `pfnEscapeCb`. Opening requires the
reported `PS4GPU_CAP_UVD_H264` capability; the miniport still does not report
it. A KMT trial on PS4 confirmed rejection of opening through the borrowed
transport without replacing the UMD. A separate trial with the local
`softgpuum-uvd-test.dll` checked enumeration and the session cycle with a stub
`pfnEscapeCb` in both capability states. It does not start UVD from an
application. The converter rejects interlace, long-term references, disallowed
matrices, and fragmented slices. Each short descriptor must describe exactly
one Annex B VCL NAL. The input layout comes from `dxva.h`, and the reference
flag must match the NAL headers; duplicate DPB-surface indices are rejected.
Packing of PPS and UVD-reference fields was verified with legacy `get_h264_msg`
in Mesa 24.3.4 and the existing hardware vector. The converter is not yet called
by the UMD and does not expose a profile to applications.

NV12 readback accepts separate Y and CbCr strides and an explicit CbCr offset.
On PS4, build `16:20:15` confirmed 86 400 matching bytes per Main I/P/B/B frame
and on the four-slice IDR at strides 352/368, with padding and the gap
unchanged. Both cycles were stopped through BAR4; a later VSync passed. The
next build, `b629dc31…`, attempts to assemble the same picture with a corrupt
Annex B prefix before the correct frames. It expects
`STATUS_INVALID_PARAMETER`, unchanged DMA state, and unchanged completion
numbers. It then decodes the valid pictures in the same session. On PS4, build
`16:31:28` confirmed rejection in both cycles, NV12 agreement for all five valid
frames, stop through BAR4, and VSync after the trial. Standard failure settings
were restored. Version `d7098f3d…` adds a tightly packed NV12 path using the
open firmware session and equal stride for both planes. The startup trial uses
it for the four-slice IDR, compares all visible bytes, and checks that the end
of the buffer was not overwritten. PS4 (`16:37:13`) confirmed the result and
stop for both cycles. The KMT trial on that boot confirmed rejection of a
foreign device and released handle; locking did not change NV12. The new local
transport path retains references to both BOs and supplies a private VCL copy
to UVD when the platform passes a live session. The platform still does not
permit that from a user request. Build `b1f1be8f…` uses the same handling in an
opt-in startup: it creates a reservation and two test GTT BOs, copies the VCL
vector, decodes the four-slice IDR, and reads the entire NV12 BO, including the
guard area after the result. On PS4 (`16:41:45`), transport passed: 86 400
matching bytes, untouched guard area, and both BOs released. Both cycles were
stopped through BAR4. Subsequent KMT and VSync passed; applications still cannot
start UVD. Standard failure settings were restored. Row padding and the gap
between planes are preserved; overlapping planes and an undersized buffer are
rejected before work publication. The owner of the trial buffers is now part
of the adapter context, and the normal context-release path calls the same stop
routine before GMC teardown. When creating the buffer set, the miniport checks
capacity, mappings, and range disjointness before assigning the set to the
owner. DPB is zeroed before every `create`, including buffer-set reuse.
Emergency system stop remains confined to armed diagnostics, not an application
recovery path.

A separate GMC VMID is not yet a UVD isolation boundary. The UVD 5.0 path in
`amdgpu` uses VMID 0 to fetch the ring and IB and for the H.264 clients set in
`LMI_VMID_INTERNAL*`. In addition, the current `Ps4Gmc7VmDestroy` restores the
shared GART-table address and returns the VMID for reuse. This procedure must
not be applied to a context whose unstopped UVD might still be using it. Merely
reading a nonzero VMID number would not confirm that all UVD reads and writes
are isolated.

Commands published by the trial use fence and feedback identifiers allocated by
the session owner in the miniport. The counter does not wrap; exhaustion blocks
further submission until UVD is stopped and a new buffer set is created.
Direct submission functions with a supplied identifier are available only in
the test model. The PS4 trial checks all 86 400 visible bytes of every frame as
well as no writes in row padding (pitch 352) and between planes.

On PS4 Slim, build `Dec 7 2026 14:20:35` (SHA-256
`b454fad2d2697ae9b594912ba27867cdad2de4729463564bb697f3cc535ba73f`) confirmed
agreement of all four frames and preservation of NV12 padding. Feedback had
identifiers 1–4 in order. Stop through BAR4 confirmed GMC drain before and after
reset. `UvdProbeLastStage=0x100`, the one-shot flag was consumed, and `gpustats`
after the trial reported zero errors. `CrashDumpEnabled=7` and `AutoReboot=1`
were restored. A copy of the preceding build remains at
`C:\PS4-Tests\ps4gpu-uvd-gmc-confirmed.sys`.

The next build adds a second `UvdVramProbeOnce` cycle: after the IPBB session
stops, it starts a separate session with a synthetic Baseline IDR frame made
from four slices. FFmpeg decoded exactly that vector: 57 600 Y bytes with value
126 and 28 800 UV bytes with value 128. The build with SHA-256
`31411a5e73db5d61b7dfc52ec98e27f4018297e80ece25ce001f9b379f6307b8` loaded on
PS4 Slim (`Dec 7 2026 14:28:10`). Both cycles completed correctly: five frames
matched the reference byte for byte, padding was intact, and there were two
confirmed BAR4 stops with GMC drain. `UvdProbeLastStage=0x100`, the flag was
consumed, and `gpustats` reported zero errors. `CrashDumpEnabled=7` and
`AutoReboot=1` were restored. Copy of the preceding build:
`C:\PS4-Tests\ps4gpu-uvd-pitched.sys`.

`UvdTimeoutProbeOnce` blocks command fetch, publishes one echo command in VRAM,
and requires a timeout with unchanged RPTR and pending work at WPTR. Before
buffers are released, normal UVD stop must complete. In a second cycle, without
restarting the system, the driver starts UVD again and compares a four-slice
Baseline IDR frame. The trial does not force LMI/GMC stall or MMIO loss. Build
`7af77e58c9c2911879c10848698ee96205745410c538583cb64e18a2aac6a115`
(`Dec 7 2026 14:36:52`) on PS4 Slim confirmed the timeout (`RPTR=0`, `WPTR=64`,
`STATUS_IO_TIMEOUT`), followed by stop and GMC drain through BAR4. After UVD
alone restarted, IDR matched the reference in all 86 400 NV12 bytes with
padding intact. The second stop also confirmed GMC drain.
`UvdProbeLastStage=0x100`, flag consumed, and `gpustats` reported zero errors.
`CrashDumpEnabled=7` and `AutoReboot=1` were restored. Restore copy:
`C:\PS4-Tests\ps4gpu-uvd-four-slice.sys`.

`UvdBar5ProbeOnce` repeats that trial, but after the first ring's confirmed
timeout it skips BAR4 during the stop. GMC drain through BAR5 in the first cycle
and a matching four-slice IDR plus BAR4 stop in the second are expected. The
trial does not disable PCI ports or force failure of both transports or DMA
stall in GMC. A driver with SHA-256
`a1faa4f6ab6d173039e8848ade4aa3982dd099646ca8e0f1798d21eb26b442ca` was installed
and compared over SFTP. On PS4 Slim, build `Dec 7 2026 14:49:26` confirmed the
ring timeout (`RPTR=0`, `WPTR=64`) and GMC drain through BAR5 before and after
local reset. The second cycle reproduced all 86 400 visible NV12 bytes of the
IDR frame without changing padding and ended with a BAR4 stop.
`UvdProbeLastStage=0x100`, flag consumed, `gpustats`: zero errors.
`CrashDumpEnabled=7` and `AutoReboot=1` were restored. Previous-driver copy:
`C:\PS4-Tests\ps4gpu-uvd-before-bar5.sys`.
