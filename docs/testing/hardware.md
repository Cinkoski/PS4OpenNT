# PS4 hardware test and rollback procedure

To test the GPU drivers of a pull request without manual steps, set up the
[automatic GPU tests](gpu-automation.md).

Use SSH for textual PS4 tests. An image has no SSH server; add it with
[`add-ssh.py`](gpu-automation.md#setup-once), which also writes the SSH configuration.
For media prepared in another way, copy `tests/hardware/ps4-lan/ssh_config.example`, replace only the client key path and intended host key file, and keep `StrictHostKeyChecking yes`.

Start with:

```sh
ssh -F <config> -o HostName=<console-ipv4> ps4-libernt help
```

Use `net`, `boot-log`, `gpu-log`, `d3d9-log`, `vsync`, and `gpustats` as supported. `C:\PS4-Tests\LAN\full-access` enables shell and SFTP. Password login and port forwarding remain disabled.

## Before activation

1. Establish every source location: boot loader/stub, kernel, HAL, drivers, DLLs, INF/registry and trust catalog.
2. Record paths, hashes, registry state and an external rollback copy.
3. Build and validate one complete candidate set.
4. Stage it to a temporary directory and compare the staged hashes.
5. Switch all matching files together. Never activate a partial kernel/library/driver set.

## After activation

After a warmboot, collect fresh boot/UART and GPU logs, verify actually loaded file hashes, and run the agreed probe. A console image mismatch, missing trust catalog entry or wrong architecture is a failed activation even if SSH starts.

## Live driver update

For a driver-only release, use the combined live-update action:

```sh
python3 tests/hardware/ps4-lan/deploy-live-system.py update \
  --console <console-ipv4> \
  --recovery <recovery-directory> \
  --approve <manifest-sha256> \
  --bundle <approved-bundle> \
  --helper <ps4liveupdate-exe> \
  --reboot
```

The action stages, queues all changed files, temporarily binds the
service `ImagePath` values to the staged files, issues one warmboot, verifies
the disk hashes, and restores the original service paths after reconnect. It
does not require a second warmboot for normal driver/UMD updates.

A refused restart fails the action. It also writes a marker to a volatile
registry key before the warmboot and fails unless SSH comes back without it, so
an old boot that still answers is not taken for the new one.

The live action refuses any changed FAT boot file or SSD kernel/HAL image.
Those boot-critical changes still require the offline `deploy-system.py`
procedure and separate media approval.

It also refuses changed boot-critical drivers (`boot_critical` packages in
`package/components.json`). The loader reads these from the system folder before
the queued renames run and cannot follow a redirected `ImagePath`. Replace them
offline with [`tools/ps4nt.py deploy-drivers`](../build-and-deploy.md), which
needs one boot.

## Warmboot gate

`build-usbimg.sh` adds the stub's `warmboot` command-line option unless it is
already present. Without that option the EFI stub does not publish
`LiberNTWarmBoot`, and `ps4ctl warmboot status` reports error 203 after a valid
boot. A newly staged bootargs change is consumed only by the next boot.

`ps4ctl warmboot status` must report protocol 1. A GPU run is complete only after the miniport confirms DMA/fence quiescence. Record `boot-log` and UART offsets, then issue `ps4ctl warmboot restart` once. If KDGPU mode has no `C:\lastboot.log`, live staging records that fact from the UART/SSH evidence instead of treating it as a failed deployment. A timeout or SSH disconnect after the command is expected; do not retry it. A cold reboot requires separate approval.

After reconnecting, UART must show entry into the warmboot stub without a hardware reset, bridge reset, and unmute. A stale log, SSH, HDMI signal, or successful GPU query is not by itself evidence of all three. If the system does not return, stop; preserve the logs and restore only from offline media.

After the shutdown has started, a warmboot that cannot continue no longer halts: the kernel (`PS4 warm restart: falling back to a cold reset`) or the stub (`warmboot: <reason>; resetting the console`) resets the console through the EMC. The console then starts its own firmware and LiberNT must be loaded again by hand. Treat this as a failed warmboot and keep the UART log, which is the only record of the reason. The stub halts only if the EMC does not carry out the reset.

Shutdown waits at most 15 seconds for the GPU to drain and stops a running video decoder itself. `ps4ctl warmboot status` reports a restart that the GPU driver would refuse. The stub ends each boot with a `Timing (ms):` line; compare it between a cold and a warm entry when you measure the restart.

## Timer calibration

The stub must print `hpet: ACPI table published`, on a cold and on a warm entry,
and `lastboot.log` must show the HAL line `TSC frequency from the HPET:` with
the frequency of the stub's `TSC:` line. The HAL prints it before `pci.sys`
starts the UART log, so it is never on the UART. After `hpet: WARNING: no HPET
table published` a Baikal console runs LiberNT with wrong delays and clocks; do
not use that boot as evidence.
Report the `hpet:` lines of an Aeolia or Belize console: a published table there
allows the EMC timer code to leave the HAL patch.

## Clock without an RTC

The stub prints the four CMOS status registers and then
`ACPI: PS4: FADT marked: no CMOS RTC`, or `CMOS RTC answers, FADT left
unchanged`; record which, on a cold and on a warm entry. LiberNT must then boot at normal speed and show a date of 2026-01-01
or later; a date in 1601 means that `pci.sys` did not set it. A date set by hand
or from the network must stay until the next restart.

## UART log

The UART must show `PCI: debug prints go to the PS4 UART` without `KDGPUONLY=1`,
and only GPU and display lines with it. No line is expected between the last stub
line and `pci.sys`. A forced bug check must still print its messages and the
`PCI: PS4: BugCheck` line.

## Power-off and restart

Run these without `KDGPUONLY=1`, in this order, with the UART recorded. Be ready
to hold the power button: it is the only way out of a failure.

1. Boot: the stub prints `ACPI: PS4: reset register at`, then `pci.sys` prints
   `EMC mailbox registers at` and `the EMC answers, firmware`. Do not go on
   without the last line.
2. Shut down: `PCI: PS4: power-off through the EMC (ICC 4:1)`, then
   `the EMC acknowledged`, and the console is off within seconds.
3. Restart: the same with `reset`, and the console starts its own firmware.
4. Warm restart: `the reset is left to the warm restart`, then the stub.
5. Forced bug check with automatic restart enabled: the dump is complete, and the
   console then resets. Nobody has confirmed yet that the EMC takes the byte-wide
   doorbell write of the HAL, nor that it leaves the request alone until then.

Every `Sending the S5 set request to <device>` line needs a matching
`S5 request done by <device>`. `Shutdown: <n> device(s) of level <n> did not finish
S5` means that a device hung and the shutdown went on without it; `the devices did
not power down in 30 s` (90 s for a warm restart) that a driver did not even
return. Report either, with the devices that have no `done` line, even though the
console went off or restarted.

## Direct3D 9 tests

`ps4d3d9test` draws offscreen through the Direct3D 9 driver and compares every pixel.
Its cases change only a viewport, a transform or the vertex data between draws of one
submission, so a driver that lets queued draws share their constants or data fails.
Every image has the 64-bit build in `C:\Windows\System32` and the 32-bit one in
`C:\Windows\SysWOW64`; the `Boot image` workflow also uploads both as
`ps4d3d9test-<commit>`. Run both:

```bat
ps4d3d9test
C:\Windows\SysWOW64\ps4d3d9test.exe
```

They print one `PASS` or `FAIL` line per case and append to
`C:\PS4-Tests\ps4d3d9test-x64.log` and `ps4d3d9test-x86.log`. The first line must say
`ps4d3d9.dll loaded`; otherwise another Direct3D 9 implementation ran the cases.

## Direct3D 11 tests

`ps4d3d11test` checks the feature level 10 geometry shader, stream output and
shader resource paths of the display driver, and tessellation when it is switched on
([below](#tessellation-cases)). It draws offscreen, compares every
pixel or buffer DWORD with values computed on the CPU, and prints one `PASS`,
`FAIL` or `SKIP` line per case. Every image has the 64-bit build in
`C:\Windows\System32` and the 32-bit one in `C:\Windows\SysWOW64`. The `Boot image`
workflow also uploads both as `ps4d3d11test-<commit>`.

The driver probes these paths on the GPU at every start of a PS4 Slim and opens
each one whose probe passes. Run both builds; each prints first which paths the
driver opened:

```bat
ps4d3d11test
C:\Windows\SysWOW64\ps4d3d11test.exe
```

They append to `C:\PS4-Tests\ps4d3d11test-x64.log` and `ps4d3d11test-x86.log`.
Both logs, complete, are the test result.

- To close a path, set its value in the display driver key to `0` as a
  `REG_DWORD` and restart. The values are `GfxVsSoDxbcProbe`, `GfxSoSlotsProbe`,
  `GfxDrawAutoProbe`, `GfxPointGsProbe`, `GfxGeometryGsProbe`, `GfxGsSoProbe`,
  `GfxSoStatsProbe`, `GfxExperimentalSrvExt`, `GfxConditionalExecProbe` and
  `GfxPipelineStatsProbe`. Except for the last two, a probe that hangs the GPU can
  leave the driver not working on every boot until its value is `0`, so have a
  second boot medium ready.
- `GfxTessProbe` is different: it is off by default, because tessellation is not
  complete yet. Set it to `1` or use `-gates on`. The probe writes one
  `ps4gpu: tessellation case=` line per case to `ps4gpu.log` and more lines for a case
  that fails; that log is the result. `did not run` names the case that hung.
- `GfxTessGsProbe` is off by default too. It checks a geometry shader and stream output
  behind patches after `GfxTessProbe` has passed, with one
  `ps4gpu: tessellation GS case=` line per case.
- The MSAA probes are on by default on a PS4 Slim, where the `msaa` cases have passed.
  `GfxMsaaFmaskProbe` only checks more and stays off. Like the two probes above, `-gates off`
  keeps a `0` in the values that the driver writes itself.
- The driver holds the values of the tessellation, MSAA, `GfxTimestampProbe`,
  `GfxConditionalExecProbe` and `GfxPipelineStatsProbe` probes at `0` while the probe
  runs. After a hang the display driver does not start, but the next start skips that
  probe. The value is `1` again when the probe has returned with the GPU idle, also if it
  failed.
- `GfxConditionalExecProbe` (gate `predicate`) and `GfxPipelineStatsProbe` (`statistics`)
  are on by default on a PS4 Slim, where they have passed. `-gates off` keeps a `0` in
  them, because it can mean that the probe hung; `-gates on` or deleting the value tries
  the probe again.
- `GfxMsaaFormatsProbe` needs a passed `GfxMsaaRasterProbe`. It writes one
  `ps4gpu: MSAA format` line per format and sample count, with the `PS4_3D_FMT_*` number
  of `ps4_wddm_3d.h`; all four error counts must be 0. One bad format keeps all of
  them closed. `GfxMsaaOpaqueFormatsProbe` does the same for `B5G6R5` (44) and
  `B8G8R8X8` (2) alone.
- `GfxShaderScratch` is on by default on a PS4 Slim, where the scratch cases have passed.
  Set it to `0` to close the path; `-gates off` removes the value and so opens it again.
- `GfxExperimentalPsUavs` is on by default on a PS4 Slim, where the full suite has passed
  with pixel-shader UAVs of buffers and textures. Set it to `0` to close the path.
- `GfxExperimentalMsaaTargets` (gate `msaa-targets`) is on by default on a PS4 Slim, where the
  full suite has passed with it. It opens several render targets with samples, arrays with
  samples of every format, and layered draws to them. It has no probe of its own and needs
  the MSAA probes. Set it to `0` to close the path.
- `GfxTextureFormats` is on by default on a PS4 Slim. It opens textures of `R32G32B32`,
  `R8G8_B8G8` and `G8R8_G8B8`. Set it to `0` to close the path.
- `GfxDepthMips` is on by default on a PS4 Slim: a depth texture with mips and shader
  resource views gets the layout that the texture unit derives, so that one view can read
  several levels of the depth or the stencil. Set it to `0` to close the path.
- `GfxFeatureLevel11Test` is also off by default. With the value `1` the driver reports
  the unqualified feature level 11_0 to every process that has `PS4_D3D11_FL11=1` in
  its environment. `ps4d3d11test` sets the variable for itself. All other programs,
  DWM included, keep feature level 10_1. See
  [dx10-11.md](../ps4-gpu/dx10-11.md#test-opt-in-for-feature-level-11_0).
- `ps4d3d11test -gates on` sets all values to `1` for one boot and
  `-gates off` removes them, which restores the default. It also sets the MSAA probes
  (gates `msaa`, `msaa-depth`, `msaa-formats` and `msaa-opaque`), `GfxExperimentalMsaaTargets` and
  `GfxTimestampProbe`, which only writes the measured clock to `ps4gpu.log`. It leaves out
  `GfxMsaaArrayRtvProbe`, which once stalled the GPU, `GfxMsaaSliceSrvEnable`,
  `GfxSeparateVsSrvProbe` and `GfxResourceMinLodTest`.
- `SKIP` with a closed path means that its probe did not run or did not pass. The
  probes need a PS4 Slim.
- After a hang, the last `RUN` line of the log names the case. Continue without it:
  `ps4d3d11test -skip NAME`.
- `ps4d3d11test gs_layers` runs one case, `gs`, `so`, `srv`, `formats`, `limits`, `msaa`,
  `queries`, `sync`, `tess`, `cs`, `fl11`, `omuav` or `linkage` one
  group, `-list` shows all. `-warp` runs on the software rasterizer of Windows, where all cases
  should pass; that has not been tried.
- The exit code is 0 without failures, 1 with failures, 2 if the tests could not
  start and 3 after a hang.

### Combined stream output cases

These `so` and `gs` cases combine paths that already pass. They run at feature level 10
with the default settings and need no opt-in:

```bat
ps4d3d11test so gs query_so_draws
```

| Cases | Checks |
|---|---|
| `so_gs_mrt`, `so_gs_layers`, `so_gs_clip_distance` | stream output and rasterization with two targets, array slices, or clip distances |
| `so_vs_raster_primitive_id`, `so_vs_raster_small_buffer` | same without a geometry shader: `SV_PrimitiveID` in the pixel shader; a buffer too small for one vertex |
| `so_gs_depth_only`, `so_gs_no_depth_test` | stream output without a pixel shader, with and without depth writes |
| `so_vs_reads_view` | a streaming vertex shader that reads a buffer view |
| `so_draw_auto_gs` | `DrawAuto` into a geometry shader |
| `gs_own_views` | different views in the same slot of the vertex and pixel shader |
| `gs_viewports_high_slot` | a viewport array with a vertex buffer in slot 11 |

If only the `buffer` line fails, the streaming half of the draw is wrong; if only the
`target` line fails, the raster half. Also compare `so_vs_raster`,
`so_gs_raster`, `gs_mrt` and `gs_viewports` with an older log.

DXVK on lavapipe draws nothing for rasterized stream output, so there `so_gs_mrt`,
`so_gs_layers`, `so_gs_clip_distance`, `so_gs_depth_only` and `so_vs_raster_*` fail with a
correct buffer. Their images are correct there without the stream-output declaration. It
passes the others.

### Format cases

The `formats` cases use a feature level 10 device and test each use that `CheckFormatSupport`
reports, for all formats that have it. Most of them need no gate:

```bat
ps4d3d11test formats
```

The processor encodes and decodes the texels itself. A failure names the first wrong format,
texel and channel, so the formats behind it were not tested in that run.

| Cases | Checks |
|---|---|
| `formats_report` | the uses that feature levels 10_0 and 10_1 require are reported |
| `formats_load`, `formats_load_cast`, `formats_bc` | `Load` from typed and typeless textures; BC1 to BC5 blocks with both orders of the ends |
| `formats_sample`, `formats_gather` | the linear filter; `Gather` of red |
| `formats_render`, `formats_render_cast`, `formats_blend` | the bits that a draw leaves in the target; the sum of two draws, where -0 may become +0 |
| `formats_vertex`, `formats_index`, `formats_buffer` | vertex attributes, indices, typed buffers |
| `formats_generate_mips`, `formats_copy`, `formats_copy_bc` | two generated levels; uploads and copied rectangles |
| `formats_depth` | the depth and stencil planes through shader views |
| `formats_rgb32`, `formats_pairs` | the textures behind the gate `texture-formats` |
| `formats_uav_texture`, `formats_uav_buffer` | stores into typed UAVs; they need the steps of the `cs` cases |

- `formats_rgb32` and `formats_pairs` use the gate `texture-formats`. If one hangs, set
  `GfxTextureFormats` to `0` and restart.
- `B5G6R5_UNORM` in `formats_render` shows red and blue in the wrong order with a miniport
  from before the format tables.
- `formats_depth` fails in the stencil of `D24_UNORM_S8_UINT` with an older `ps4d3d11.dll`.

DXVK on lavapipe passes all but four: lavapipe cannot blend SNORM (`formats_report`), DXVK
does not set the alpha of `B8G8R8X8_UNORM` in vertices and buffers (`formats_vertex`,
`formats_buffer`), and it exchanges red and blue of `R8G8_B8G8_UNORM` (`formats_pairs`).

### Mip and slice cases

The `mips` cases use a feature level 10 device. They check the layouts of depth, shared,
block compressed and 12-byte textures. Most of them need no gate:

```bat
ps4d3d11test mips
```

| Cases | Gate | Checks |
|---|---|---|
| `mips_depth_array`, `mips_depth_cube` | | every slice and face of `D16`, `D32`, `D24S8` and `D32S8` through one view |
| `mips_depth_level_views` | | clears and draws to each depth level, read through a view of that level |
| `mips_depth_all_levels` | `depth-mips` | the same through one view of all levels |
| `mips_depth_copy`, `mips_depth_upload` | | copies, readback, initial data and staging uploads of both planes |
| `mips_dynamic_bc` | | a dynamic BC3 or BC4 texture that is mapped before each draw |
| `mips_shared` | | a second device opens a texture with mips and slices, reads it and changes one level |
| `mips_rgb32` | `texture-formats` | `R32G32B32` levels and slices: `Load`, copies, readback |
| `mips_resource_min_lod` | `min-lod` | `SetResourceMinLOD` with 2D, array, cube, volume and BC4 views |

- `depth-mips` and `texture-formats` are open by default. `-gates on` does not open `min-lod`, because
  `GfxResourceMinLodTest` changes the shaders of every process, DWM included. To run that case,
  set the value to `1` in the display driver key and restart; delete it afterwards.
- A message names the format, the level, the slice and the texel. A right level with the
  depth of another slice means a wrong slice size, and wrong texels in a right level a wrong
  pitch.
- An older `ps4gpu.sys` with a new `ps4d3d11.dll` fails `mips_depth_array` with stencil
  formats. Install both files of one build.

DXVK on lavapipe passes all but two: it cannot create shared handles there
(`mips_shared`), and it ignores `SetResourceMinLOD` (`mips_resource_min_lod`).

### Shader limit cases

The `limits` cases run shaders at the limits of feature level 10_0 on a feature level 10
device. All but the first two need `-gates on`:

```bat
ps4d3d11test limits
```

- `limits_temps` and `limits_nested_blocks` use only the registers of the GPU. A failure
  there is one of the shader compiler. `limits_constant_table` and `limits_gs_inputs` need no
  more with the `d3dcompiler_47.dll` of Microsoft, but the one of Wine copies the table and
  the inputs into arrays, which need the gate `scratch`.
- `limits_scratch_*` need the gate `scratch`: their shaders keep registers and arrays in a
  scratch buffer. A PS4 Slim has passed them, but the path has no probe at the start.
- All shaders that need no scratch buffer send the same commands with the gate open or
  closed. If a `limits_scratch_*` case hangs, set `GfxShaderScratch` to `0` as a
  `REG_DWORD` in the display driver key and restart. Such shaders are then rejected.
- If only `limits_scratch_ps_waves` fails, waves that run at the same time share a part of
  the buffer. If only `limits_scratch_mixed` fails, a draw changed the buffer while an
  earlier one used it. A failure of one stage alone points to the register in which the
  GPU passes the offset of the wave to that stage.
- `Out of memory` (`0x8007000e`) from `limits_scratch_large_array` means that its 64 MB
  did not fit.
- `cs_scratch` and `tess_scratch` do the same for the stages of feature level 11_0. They
  need the steps of the `cs` and `tess` cases. `tess_scratch` takes about 32 seconds, nearly
  all of them to compile the shaders on the CPU. `tess_scratch_vs`, `_hs` and `_ds` repeat
  its draws for one stage each.
- `tess_hs_wide`, `tess_hs_array` and `tess_hs_wide_scratch` tell the reasons for a hang of
  `tess_scratch_hs` apart. Each has 64 draws of one hull shader: with all 256 registers and
  no scratch buffer, with 64 registers and the scratch buffer, and with both. If
  `tess_hs_wide` hangs, the scratch buffer is not the cause.
- `tess_hs_wide` hung a PS4 Slim in 3 of 3 runs on 2026-12-30, and `tess_hs_array` passed 10
  of 10. The hull shader waited for a compute unit on an idle GPU. The driver now keeps the
  vertex shader in front of a hull shader with more than 64 registers off CU0 and CU1, where
  the golden registers reserve resources. No console has tested this. `tess_hs_128`, `_192`,
  `_224`, `_240` and `_252` are the same draws with that many registers, to find the limit
  if it still hangs.
- Several hangs within a minute end in a blue screen. Run one of these cases for each
  command, in ascending order of the registers. **Stop at the first failure**, do not repeat
  it, and save the kernel log: a later case would only hang again.
- For a hang, the kernel log has lines with `GFX7 hang` from before the reset. The last one
  counts the valid waves. With waves, the lines above it have the program counter and the
  instruction at which they stand. Without waves, the GPU could not start the next one, and
  `SPI` names the stages that wait: bit 0 is LS (the vertex shader before a hull shader),
  1 HS, 4 VS, 5 and 6 PS. `HS1` has the hull shader registers in bits 5:0 (blocks of four,
  minus one), `LS3` the allowed compute units in bits 15:0, and `RESERVE` and `EN` the
  reservations of CU0 and CU1.
- After a device removal, the message has the time that the case waited for the GPU. Two
  seconds or more mean a hang, and next to nothing means that a driver refused the
  commands or had no memory. Save the kernel log before the next restart; it has the reason.

DXVK on lavapipe passes all of them but `limits_scratch_large_array`, for which it takes
too long.

### Multisample cases

The `msaa` cases use a feature level 10 device, so Direct3D 10_1 applications depend on
them too. Their gates are open by default on a PS4 Slim:

```bat
ps4d3d11test msaa
```

Each case clears an image, draws into every second sample, copies the image, loads every
sample of both images and, where Direct3D defines it, resolves. One run covers all formats
of the case. The message lists each wrong one as `NAME:step(pixels, first color)` with the
step `load`, `copy` or `resolve`. In the color `aabbggrr`, `rr` has one bit for each wrong
channel and `bb` is the sample. For depth, bit 0 is the depth and bit 1 the stencil.

| Cases | Gates | Formats |
|---|---|---|
| `msaa_4x_color`, `msaa_8x_color` | `msaa` | the formats of the older probes; 128 bits only with 4 samples |
| `msaa_4x_more_formats`, `msaa_8x_more_formats` | `msaa`, `msaa-formats` | SNORM, the other integers, `A8_UNORM`, `B8G8R8A8_UNORM_SRGB` |
| `msaa_4x_opaque_formats`, `msaa_8x_opaque_formats` | `msaa`, `msaa-formats`, `msaa-opaque` | `B5G6R5_UNORM`, `B8G8R8X8_UNORM`, `B8G8R8X8_UNORM_SRGB` |
| `msaa_4x_typeless`, `msaa_8x_typeless` | `msaa`, `msaa-formats` | sRGB and UNORM views of typeless RGBA8 and BGRA8 |
| `msaa_4x_depth_planes`, `msaa_8x_depth_planes` | `msaa`, `msaa-depth` | depth and stencil of the four typeless depth formats |
| `msaa_*_mrt` | `msaa`, `msaa-depth`, `msaa-targets` | several targets at once, up to eight |
| `msaa_*_color_array`, `msaa_*_depth_array` | same | slices of color and depth arrays |
| `msaa_*_layers` | same | layers that a geometry shader selects |

The last three rows need `-gates on` and a restart. They run in this order, the riskiest
last, and check through sample loads. `gs_layers_stencil` covers the same layer path without
samples; run it first when only `msaa_*_layers` fails.

`unsupported` behind a name means that the driver reports no such sample count, because a
probe did not pass. These probes in the display driver key open the formats:

| Formats with 4 and 8 samples | Probes, all on by default on a PS4 Slim |
|---|---|
| RGBA8 and BGRA8 UNORM, other UNORM and FLOAT | `GfxMsaaResolveProbe`, `GfxMsaaRasterProbe` |
| RGBA8 sRGB | same and `GfxMsaaSrgbResolveProbe` |
| RGBA8 UINT and SINT | same and `GfxMsaaIntegerClearProbe` |
| SNORM, other integers, A8, BGRA8 sRGB, typeless color | same and `GfxMsaaFormatsProbe` |
| `B5G6R5_UNORM`, `B8G8R8X8_UNORM` | same and `GfxMsaaOpaqueFormatsProbe`; for `B8G8R8X8_UNORM_SRGB` also `GfxMsaaFormatsProbe` |
| D16, D32, D32S8, D24S8 | same as for RGBA8 and `GfxMsaaDepthProbe` |
| shader views of depth | also `GfxMsaaDepthSrvProbe`, `GfxMsaaD16SrvProbe`, `GfxMsaaD32S8SrvsProbe` (also D24S8) |

Direct3D 10 devices still need `PS4_D3D11_MSAA=1` for every format, because no console has
run them. The center sample pattern also still needs it.

DXVK on lavapipe passes the 4x cases. It has no 8 samples, so the 8x cases fail there.

### Query and predication cases

The `queries` cases use a feature level 10 device, so Direct3D 10_1 applications depend on
them too. Most of them need no gate:

```bat
ps4d3d11test queries fl11_predicate*
```

| Cases | Gates | Checks |
|---|---|---|
| `query_event`, `query_timestamps`, `query_occlusion` | none | event, time, exact sample counts of overlapping, empty and 1500-draw queries |
| `query_statistics`, `query_statistics_gs` | `statistics`, the second also those of `gs` | all counters of the Direct3D 10 stages |
| `query_so_draws` | those of `so` and `draw-auto` | a rasterized stream-output draw and `DrawAuto` under active queries; exact sample count |
| `predicate_commands`, `predicate_deferred`, `predicate_rebound` | none | `SetPredication` with both results and both values, and with `NULL`, for each command: draws, clears, copies, updates, `GenerateMips`, `ResolveSubresource`; `Map` always runs |
| `predicate_hint` | none | same with `PREDICATEHINT`, which may run any command |
| `predicate_overflow` | those of `so` and `so-stats` | same with `SO_OVERFLOW_PREDICATE` |
| `fl11_predicate_compute` | `fl11`, `compute` | dispatches, UAV clears, `CopyStructureCount` |

These run as an ordinary application does. Three cases opt in to GPU paths that no console
has run yet, through the environment variables that
[dx10-11.md](../ps4-gpu/dx10-11.md#queries) describes. Run them last, because a wrong
record can hang the GPU:

```bat
ps4d3d11test predicate_commands_gpu fl11_predicate_compute_gpu query_so_draws_counted
```

If a `_gpu` case fails and the one without it passes, the predicate of that record is wrong.
A line `Draw: ran with result 1 value 1` names the command, the query result and
`PredicateValue`; equal values must skip it. The commands may become default-on after both
`_gpu` cases pass on a console.

`query_timestamps` prints the values and the frequency. The driver takes them from the CPU
unless `GfxTimestampProbe` and `GfxTimestampHz` are set.

DXVK on lavapipe ignores predicates and rejects the overflow predicate, so there the
`predicate_*` cases fail except `predicate_hint`. It also draws nothing for rasterized
stream output, so `query_so_draws*` fail as `so_vs_raster` does. It passes the others.

### Order of draws and copies

The `sync` cases change what a draw reads while the GPU is still busy with earlier draws. They
need no gate, and the image must be the same with every value of `GfxEngineWait`,
`GfxBufferCopies`, `GfxDrawBatch` and `UmdStagedUpdates`, so run them once per setting:

```bat
ps4d3d11test sync
```

| Cases | Checks | Look first at |
|---|---|---|
| `sync_copy_small_buffer` | a 64-byte copy before every draw | `GfxBufferCopies`, `GfxEngineWait` |
| `sync_copy_large_buffer` | the same with 512 KiB, which always stays on SDMA | `GfxEngineWait` |
| `sync_copy_texture_chain` | 250 draws that each read a copy of the last result | `GfxEngineWait`, `GfxBufferCopies` |
| `sync_ping_pong` | 200 passes in which two textures take turns as target and source | `GfxDrawBatch` |
| `sync_draw_run` | long runs of overlapping and blended draws, with target changes | `GfxDrawBatch=2` |
| `sync_update_buffer`, `sync_update_texture` | `UpdateSubresource` of parts and of the whole between draws | `UmdStagedUpdates` |
| `sync_discard_constants`, `sync_discard_vertices`, `sync_discard_texture` | 256 to 1024 discards of a resource in use | the rename rings of `ps4d3d11` |
| `sync_memory_pressure` | 288 MiB of targets in turn that the driver keeps out of VRAM, more than the 192 MiB RAM segment | the wait in `DxgkRender`, VidMm |

`sync_memory_pressure` prints the number of textures and passes. A value that is too low by one
pass means that a command buffer was lost. It stops after 20 seconds, and after two passes at
the earliest.

### Tessellation cases

The `tess` cases need `GfxTessProbe` and `GfxFeatureLevel11Test`, which are off by
default; without them every `tess` case prints `SKIP`. They use a feature level 11_0
device. The other groups keep their feature level 10 device, so one run covers all.

A probe that hangs the GPU keeps the display driver from starting in that boot. The next
start skips it, but have a second boot medium ready. Then, in a command prompt that runs as administrator:

1. Switch everything on for one boot, and restart:

   ```bat
   ps4d3d11test -gates on
   shutdown /r /t 0
   ```

2. After the logon, run both builds:

   ```bat
   ps4d3d11test
   C:\Windows\SysWOW64\ps4d3d11test.exe
   ```

   The list of open gates must contain `tess` and `fl11`, `tess-gs` for the cases
   `tess_gs_*` and `tess_so_*`, `ps-uav` for `tess_ps_uav`, and `srv-ext` for the cases
   `tess_stage_resources` and `tess_*_all_slots`. If `tess` is closed, the
   probe failed: the `ps4gpu: tessellation case=` lines of `ps4gpu.log` are the result.
3. After a hang, restart, repeat step 1 and continue with
   `ps4d3d11test -skip NAME tess`.
4. Keep `C:\PS4-Tests\ps4d3d11test-x64.log`, `ps4d3d11test-x86.log` and `ps4gpu.log`.
5. Restart. The logon in step 2 already removed the values, so this boot has the
   defaults again. `ps4d3d11test -gates off` removes them if there was no logon.

The cases for constant buffers, views and samplers of the hull and domain shader are
`tess_*_resources`, `tess_*_all_slots` and `tess_displacement`. When one fails, the
column of the first wrong pixel names the binding: see `Fetch` in the source of the case.
`tess_*_volume_mips` load from the mips of two `Texture3D`; red names the volume and the mip,
and green the texel. Black pixels in every fifth column belong to a mip that does not exist.

The cases for indexed, instanced and indirect draws are `tess_indexed_*`,
`tess_instanced*`, `tess_indirect*` and `tess_mixed_draws`. In a wrong pixel, red is the
primitive number plus 1, green the vertex number, and blue and alpha are instance data with
step rates 1 and 2. A patch in the wrong cell points to the base vertex, the first index or
`SV_InstanceID`.

The cases `tess_mrt`, `tess_gs_mrt`, `tess_msaa` and `tess_predicate` check the output
merger behind the patches. `tess_msaa` skips itself when the driver reports no 4x format.
`tess_predicate` needs the gate `predicate`, which `GfxConditionalExecProbe` and
`GfxPipelineStatsProbe` open together.
`tess_ps_uav` needs the gate `ps-uav`, which is open unless `GfxExperimentalPsUavs` is `0`.

`tess_draw_auto` and `tess_draw_auto_offset` need the gates `so`, `so-slots` and
`draw-auto`. When they fail, first look at `so_draw_auto`, which uses no patches.

The cases `tess_gs_*` and `tess_so_*` put a geometry shader or stream output behind the
patches. They also need the gate `tess-gs`, which `GfxTessGsProbe` opens. If it is closed
while `tess` is open, look at the `ps4gpu: tessellation GS case=` lines. When a case
fails, these tell which part is wrong:

- Start with `tess_gs_quad`, `tess_so_points` and `tess_so_gs`; the others build on them.
- `feedface` in a message means that nothing was written there. A wrong `grid` or `tag`
  means that the domain shader read the wrong off-chip data.
- Wrong green in an image is a wrong `SV_PrimitiveID` in the geometry shader.

The checks accept any order of the points or triangles within one patch, which Direct3D
does not define. DXVK on lavapipe fails the cases that write triangles from the domain
shader or draw while they write, as it fails `so_vs_triangle_list` and `so_gs_raster`.

If only the `tess_winding_*` cases fail, the driver has CW and CCW swapped.

### Compute cases

The `cs` cases use a feature level 11_0 device, so they need `-gates on` and a restart like
the `tess` cases, and the gate `compute`. The driver opens that gate itself when its compute
self-test passes at the start; `-gates on` has no value for it.

- Start with `cs_dispatch`: all other cases but the `cs_uav_*` ones write their results
  the same way, into a structured buffer.
- `feedface` in a message means that nothing was written there.
- `cs_uav_*` has one case for each kind of UAV. The views start behind the first element,
  and some threads write behind the end, which must have no effect.
- `cs_atomics_*` runs each function with and without the old value. The message names the
  function and the type.

DXVK on lavapipe passes all of them but `cs_uav_texture3d_slices`, where it ignores the
first slice of the view.

### Class linkage cases

The `linkage` cases use a feature level 11_0 device, so they need `-gates on` and a restart
like the `tess` cases.
Their shaders are compiled ahead of time from `linkage.hlsl`, because Wine's `d3dcompiler_47.dll`
has no interfaces. Start with `linkage_functions`, whose classes have no data.

They need the `d3d11.dll` of an image that was built with `009-libernt-d3d11-class-linkage.patch`;
new drivers on an older image are not enough, so [deploy the complete system](../build-and-deploy.md).
If all of them print `SKIP` because the runtime has no class linkage, the image is older than the patch.

- `linkage_members` fails only for the instances with a first vector above 0 if the runtime
  passes the offset of an instance in bytes and not in vectors.
- `linkage_images` and `linkage_mixed` need the textures `t0` to `t3` and the samplers `s0` and `s1`:
  a linear filter adds 10 to each byte.
- `linkage_indexed` and `linkage_branches` draw with one shader object and 8 instances, then with
  8 others. Pixels 0 to 9 belong to the first set.

### Output-merger UAV cases

The `omuav` cases use a feature level 11_0 device, so they need `-gates on` and a restart
like the `tess` cases, and the gate `ps-uav`, which is open unless `GfxExperimentalPsUavs` is
`0`. That value has no probe, so nothing has tested the path before the first case.

- Start with `om_uav_slots_1`: one target and the simplest stores. Then `om_uav_slots_0`, where
  only the stores show that the shader ran.
- `pixels` in a message counts runs of the pixel shader per rectangle. Too few in
  `om_uav_depth_late` or `om_uav_color_mask` means that the hardware skipped pixels without a
  visible result; too many in `om_uav_depth_early` means that the depth test came too late.
- A failure of `om_uav_draw_to_draw`, `om_uav_indirect` or `om_uav_turns` alone means that a
  flush between two commands is missing.
- `om_uav_texture*`, `om_uav_format_*` and `om_uav_dimensions` cover textures, the other typed
  formats and `GetDimensions`. They come last; start with `om_uav_texture`. A message about one
  of the formats names it, and its counterpart in `formats_uav_*` does the same with a compute
  shader, so a failure of only one of the two is not about the format itself.
- `om_uav_counters`, `om_uav_append` and `om_uav_append_draw` cover counters. If only
  `om_uav_append_draw` fails, look at the copy of the count into the arguments of the draw.
- `om_uav_helpers` draws small rectangles with derivatives and `Sample`. Too many `pixels`, or
  a count above 1 in `runs`, means that helper pixels stored something; a wrong blue channel
  means that the derivatives after a discard are wrong, and a wrong alpha channel the mip.
- `om_uav_texture_unbound` and `om_uav_compute_unbound` run last, because a wrong descriptor of
  an empty slot can hang the GPU.
- `om_uav_gs*`, `om_uav_msaa*`, `om_uav_predicate_gpu` and `om_uav_resources` also need the gates
  of those paths. `tess_ps_uav` covers patches.

DXVK on lavapipe passes all of them but `om_uav_predicate*`, because it ignores predicates,
`om_uav_gs_so`, because it draws nothing for rasterized stream output, and
`om_uav_texture_slices`, where it ignores the first slice of the view.

### Feature level 11_0 cases

The `fl11` cases check what feature level 11_0 requires outside of its new shader stages.
They need the same steps as the `tess` cases. Some of them test paths that the driver does
not have yet, so they fail until these exist:

| Cases | Expected result today |
|---|---|
| `fl11_mips_2d_rgba8`, `fl11_mips_lod` | `PASS`: the only layout that the driver samples with mips |
| Other `fl11_mips_*`, `fl11_rendered_mips_*`, `fl11_generate_mips_sampled`, `fl11_texture_16k_mips` | `FAIL`: the shader reads the first mip instead of the others. `Load` from a `Texture3D` is right |
| `fl11_mip_views_*`, `fl11_mip_chain`, other `fl11_generate_mips_*` | `PASS`: views of one mip, and GPU writes to mips |
| `fl11_msaa_4x_formats`, `fl11_msaa_8x_formats` | `PASS` with the gates `msaa`, `msaa-depth`, `msaa-formats` and `msaa-opaque`; otherwise the message lists the formats without that sample count |
| `fl11_texture_16k_*`, `fl11_texture_2048_slices`, `fl11_buffer_160mb`, `fl11_input_32_*`, `fl11_deferred_*` | `PASS` |
| `fl11_msaa_*_resolve`, `fl11_msaa_*_depth`, `fl11_statistics`, `fl11_predicate` | `PASS` with the gates `msaa`, `msaa-depth`, `statistics` and `predicate`; the last two cases have passed on a PS4 Slim |
| `fl11_predicate_compute*` | see [Query and predication cases](#query-and-predication-cases) |

In the mip cases every block has its own color. The message of a failure therefore names the
mip and the slice that the GPU read instead. `Out of memory` (`0x8007000e`) from
`fl11_texture_16k_square` or `fl11_buffer_160mb` means that 128 or 160 MB did not fit.

DXVK on lavapipe passes all of them but the 8x MSAA cases, which that device lacks, and
`fl11_predicate*`, because DXVK ignores predicates.

## Desktop load test

`ps4gpuloadtest` does ordinary desktop work and checks what it shows. Each scene runs for 30 seconds.
The image has it in `C:\Windows\System32` and, as 32-bit, in `C:\Windows\SysWOW64`; the
`Boot image` workflow uploads both as `ps4gpuloadtest-<commit>`. Without names every scene runs:

```bat
ps4gpuloadtest
ps4gpuloadtest -seconds 120 window_drag d3d11_present
```

| Scene | Does | Checks |
|---|---|---|
| `idle` | nothing for 5 seconds, then a new picture, again and again | the new picture takes at most a second |
| `window_drag` | moves a window over another one | rate |
| `scroll` | scrolls text with `ScrollWindowEx` | rate |
| `d3d9_present` | 65 draws per frame, `Present` with VSync, `DISCARD` swap chain | rate, back buffer |
| `d3d11_present` | the same with the flip model | rate, back buffer |

Every scene prints a `PASS` or `FAIL` line with the frames per second and the longest frame, and one
for `<scene>_screen`: once per second the program reads the screen with GDI and compares
all pixels with the expected ones. The screen has a second to become right, so that line finds
wrong, missing or old content that stays, not a single bad frame. It is `SKIP` if GDI cannot read
the composited screen; a line before the first scene then gives the reason. A scene fails below 10 frames
per second. Compare the rate and the longest frame with an older log to find smaller losses.

The program runs in the session of the console. The test SSH server already is in that session.
Started from a service, in session 0, it starts itself there for the signed-in user, passes
on the output and the exit code. That needs `LocalSystem` and a signed-in user. If the first
process is stopped, the scenes end with their next line of output, about ten seconds later.

It appends to `C:\PS4-Tests\ps4gpuloadtest-x64.log` or `ps4gpuloadtest-x86.log`. The exit code is 0
without failures, 1 with failures, 2 if it could not start and 3 after a hang or a lost device.

No program on the console can see tearing, single dropped or repeated frames on HDMI, the mouse
pointer, or a wrong HDMI signal: what GDI reads is the memory, not the output. That needs a look at
the display or a capture device. The drag moves the window itself and does not use the mouse.

## Media deployment

`ps4nt.py deploy-system` erases a whole disk. Always begin with `--dry-run` and explicit target identity:

```sh
sudo ./tools/ps4nt.py deploy-system --image /path/to/LiberNT-usb.img \
  --disk /dev/disk/by-id/<exact-device> \
  --serial <expected-serial> \
  --dry-run
```

The expected size defaults to the 1 TB qualification SSD; pass `--bytes <size>`
for another disk.

Run the same command with `sudo` and without `--dry-run` to deploy. The installer
unmounts the target partitions, clears stale partition metadata at both ends of
the disk, writes and reads back the whole image, waits for UDisks to republish
the new partitions, expands NTFS, and restores the `UTNL` MBR signature. If an
earlier run completed the write but failed during resize, rerun the command: it
detects the verified write and resumes finalization without rewriting the disk.

The non-dry-run form is the destructive action and must be treated as
deployment, not validation. The image directory must be outside the target
SSD, and must contain both `SHA256SUMS.txt` and `build-known_hosts`.
