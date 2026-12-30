# Direct3D 11 tessellation on GFX7

Design for general hull and domain shaders in `ps4d3d11` and `ps4gpu`, and the
order of the pull requests. Console evidence belongs in
[`docs/validation.md`](../validation.md).

## Rules

A shader that the compiler cannot translate completely must fail with a message.
No step may guess. The branch `d3d11-fl11-wip` has `tess_generic_read_hs` and
`tess_generic_read_ds`, which skip the instructions they do not know and take the
factors from the start of the immediate constant buffer. Do not port them.

P43D v12 and `Ps4GcnCompileTessTri`, which drew one fixed FXC triangle patch, are
gone. Do not use record version 12 again.

## Hardware contract

Sources: Mesa 24.3.0 (`src/amd` and `src/gallium/drivers/radeonsi`), which
supports GFX7 with separate LS, HS and ES/VS stages, and the register fields in its
`gfx7.json`. The last column says where. Liverpool and Gladius are not Mesa chips:
where Mesa treats GFX7 chips differently, this design uses the Bonaire value, and
the console has to confirm it.

| Item | Contract | Source |
|---|---|---|
| Pipeline | VS = LS, HS = HS, DS = VS, or ES when a GS follows, plus the copy VS | `ac_nir_lower_tess_io_to_mem.c` |
| LS VGPRs | v0 VertexID, v1 RelAutoIndex, v2 InstanceID / StepRate0, v3 InstanceID; no system SGPRs | `si_get_vs_vgpr_comp_cnt`, `declare_vs_input_vgprs` |
| HS VGPRs | v0 patch primitive ID; v1[7:0] patch in the group, v1[12:8] output control point | `ac_nir_to_llvm.c`, `si_nir_lower_abi.c` |
| HS SGPRs after the user SGPRs | off-chip byte offset, then tess factor byte offset | `si_shader.c`, `MESA_SHADER_TESS_CTRL` |
| DS VGPRs | v0 U, v1 V, v2 patch in the group, v3 patch primitive ID (`VGPR_COMP_CNT` 2 or 3) | `declare_tes_input_vgprs`, `si_shader_es` |
| DS SGPRs after the user SGPRs | as VS: the stream-output SGPRs, or one unused SGPR without stream output, then the off-chip offset. As ES: off-chip offset, one unused, ES2GS offset | `si_shader.c`, `MESA_SHADER_TESS_EVAL` and `declare_streamout_params` |
| `OC_LDS_EN` | set in RSRC2 of HS and of the DS stage (VS or ES) | `si_shader_hs`, `si_shader_es` |
| `RSRC2_LS.LDS_SIZE` [15:7], not [23:15] as in `COMPUTE_PGM_RSRC2` | LDS of the whole group in 512-byte units, for LS and HS | `get_lds_granularity`, `si_update_tess_io_layout_state` |
| `RSRC2_LS` write | twice, with another LS register between (GFX7 except Hawaii) | `gfx6_emit_tess_io_layout_state` |
| `VGT_LS_HS_CONFIG` | `NUM_PATCHES` [7:0], input points [13:8], output points [19:14] | `gfx7.json` |
| `IA_MULTI_VGT_PARAM` | `PRIMGROUP_SIZE` = patches per group - 1, `WD_SWITCH_ON_EOP` with up to two shader engines; `SWITCH_ON_EOI` and `PARTIAL_ES_WAVE_ON` when HS, DS or GS use the primitive ID; `PARTIAL_VS_WAVE_ON` on Bonaire with a GS, or with `SWITCH_ON_EOI` and instancing | `si_get_init_multi_vgt_param` |
| Off-chip ring | 32 KB per group (`8K_DWORDS`), 127 blocks per shader engine, so 254 | `ac_get_hs_info` |
| Factor ring | 48 KB per shader engine | `ac_get_hs_info` |

Factor ring layout of one group on GFX7: DWORD 0 is the control word
`0x80000000`, written once by patch 0. Then patch `p` starts at
`4 + p * factors * 4`:

| Domain | DWORDs | Order (DXBC system values) |
|---|---|---|
| Isoline | 2 | detail (21), density (22) |
| Tri | 4 | U, V, W edges (17–19), inside (20) |
| Quad | 6 | U0, V0, U1, V1 edges (11–14), inside U, V (15, 16) |

Place the factors by system value, not by register: FXC puts density in `o0` and
detail in `o1`.

**Off-chip only.** The DS never reads LDS. Mesa works the same way: DS waves can
then run on any compute unit, and the `LDS_SIZE` workaround for Bonaire and Kabini
is not needed (`si_multiwave_lds_size_workaround`).

Open for the console: the instancing bits above on Liverpool,
and the winding. The miniport maps D3D CW to `OUTPUT_TRIANGLE_CW`. Mesa swaps
the two for OpenGL, where V points the other way. A culling test decides this; the first
run points to a correct mapping, because its winding case drew the same 16 pixels with
and without back-face culling.

### First console run

`GfxTessProbe` failed on a PS4 Slim on 2026-12-29, without a hang. Two defects explain
every pixel and error count of its seven cases:

- `LDS_SIZE` was at bit 15 of `RSRC2_LS`. The thread groups had no LDS, so every hull
  shader read control points that made it take itself for patch 0. The factor ring
  showed this: patch 16 had the factors of patch 0.
- The DS took its off-chip offset from `s16`, the unused stream-output slot, instead of
  `s17`. It read memory that no hull shader had written.

The tessellator, the factor ring, the positions and the primitive IDs were right.
The host tests had the same two wrong assumptions as the code. They now have the values
from the register headers and from Mesa. With the fix the probe reports `errors=0` for
every case, and the first 25 `tess` cases of `ps4d3d11test` pass, x64 and x86.

## Memory layout

LDS of one thread group, `P` patches:

```text
0                                 LS outputs: P * input points * vertex bytes
P * input points * vertex bytes   per patch: HS outputs that a fork or join phase reads
                                  (vocp)
```

- Patch constants need no LDS. One lane runs all fork and join phases of a patch, so
  they stay in VGPRs until the off-chip stores.
- An LS vertex has one 16-byte slot per register that the HS reads, in register
  order (`PS4_GCN_LS_LAYOUT`). Whole slots keep `vcp[i][r + n]` a plain address.
- There is no padding DWORD after a vertex. Mesa adds one against bank conflicts,
  but a full D3D11 patch needs exactly the 32 KB that a group can have:
  32 * 32 * 16 input bytes and (3968 + 128) * 4 output bytes.

Off-chip block of one thread group:

```text
control point c of patch p, slot s:  (p * output points + c) * point bytes + s * 16
patch constant slot s of patch p:    P * output points * point bytes + (p * patch slots + s) * 16
```

Slots exist only for registers that the DS reads.

One group can thus use up to 32 KB: `Ps4Gfx7PlanTessPatches` fills half of the LDS
with more than one patch, but gives a larger patch a group of its own.

Patches per group, as in `ac_compute_num_tess_patches`: the minimum of
`256 / max(input points, output points)`, 16 (two shader engines without
distributed tessellation), `32768 / off-chip bytes per patch` and
`16384 / LDS bytes per patch`, but at least 1. When the last wave would be mostly
empty, Mesa drops its patches; so does the planner. The number goes to the HS and DS in a
user SGPR, so that shaders do not depend on it.

## Compiler

- **LS.** The ordinary VS translation. Only the epilogue differs: it writes LDS
  instead of exporting.
- **HS.** One program. The control-point phase runs in every lane. If fork or join
  phases read `vocp`, an `s_barrier` follows, because a patch can span two waves.
  Then lane-mask the threads of control point 0 and run every fork and join phase
  there, then write the factors and patch constants. Each phase has its own
  `dcl_temps`, so the phases reuse the same VGPRs; the patch constants reuse those of
  the control-point outputs. A phase with `N` instances is translated `N` times with
  `vForkInstanceID` or `vJoinInstanceID` as a constant, which counts against
  `MAX_INLINED_INSTRUCTIONS`.
- **HS without a control-point phase.** FXC omits it when the shader only copies its
  input. The HS tokens then do not list the copied registers, so the DS inputs name
  them. The compiler needs the HS and DS pair for the LS and HS programs.
- **HS user SGPRs.** `s[0:1]` descriptor table with the PS layout, `s[2:5]` CB0,
  `s[6:9]` off-chip ring, `s[10:13]` factor ring, `s14` patches per group; then the
  hardware's `s16` off-chip and `s17` factor offset. SRV0 and SAMP0 come from the
  table, because the rings use their inline slots. Both rings are raw descriptors
  without stride. `Ps4GcnPlanTessLayout` gives the layout that all stages share.
- **DS.** The ordinary VS translation with other inputs: `vicp`, `vpc`, `vDomain` and
  `vPrim`. The epilogue is the existing VS, stream-output or ES one. W of a tri
  domain is `1 - U - V`.
- **DS user SGPRs.** As for a VS, with two differences: `s[6:9]` is the off-chip ring
  and `s10` the patches per group. The descriptor table is that of a VS. The hardware
  adds an unused `s16` and then `s17`, the off-chip offset. With stream output, whose four
  buffer offsets are always enabled, it adds `s16` to `s21` first, so the off-chip
  offset is `s22`. An ES has it in `s16`, and the ES-GS offset in `s18`. `VGPR_COMP_CNT` is 3 only when the DS reads `vPrim`
  or a PS needs the primitive ID; `v3` is then the patch primitive ID, which is what
  D3D11 gives to the PS.
- HS and DS thus use the same constant buffers, textures and samplers as the other
  stages, without a second mechanism. HS has the PS table and DS the VS table.

The interfaces are `Ps4GcnPlanTessLayout`, `Ps4GcnCompileDxbcLs`,
`Ps4GcnCompileDxbcHs` and `Ps4GcnCompileDxbcDs`. `PS4_GCN_TESS_LAYOUT` also has the
LDS and off-chip bytes per patch and the factor DWORDs, which step 5 needs to choose
the patches per group.

Known limits of the compiler, each rejected with a message: subroutines, `discard`,
UAVs in the HS, `vicp` or `vocp` indices that are themselves indexed, and shaders that
need more than 256 VGPRs. The DS loads every component on its own and waits for it. That
is correct but slow; combine the loads when the console shows that it matters.

Register types: 1 `v` (the input control points in the control-point phase, as
`v[point][register]`; the other phases call them `vicp`), 22 `vOutputControlPointID`,
23 `vForkInstanceID`, 24 `vJoinInstanceID`, 25 `vicp`, 26 `vocp`, 27 `vpc`, 28 `vDomain`.

## Miniport

- `Ps4Gfx7EmitTessellationPipeline` takes the LS stage of the draw and a
  `PS4_GFX7_TESS_DRAW`: the HS and DS stages, the rings, the control points, the D3D11
  tokens and the bytes per patch. It plans the thread groups, adds `LDS_SIZE`, and writes
  the rings, all tessellation registers and the user SGPRs of the HS and DS.
- The ring allocation has 254 off-chip blocks of 32 KB and then 96 KB of factors
  (`PS4_GFX7_TESS_RING_BYTES`). The base needs 256-byte alignment.
- The rings are programmed at every draw, behind `VS_PARTIAL_FLUSH` and `VGT_FLUSH`. That
  is correct and slow; Mesa does it once per context.
- `RSRC3_LS.CU_EN` leaves out CU0 and CU1 when the HS has more than 64 VGPRs
  (`Ps4Gfx7TessLsCuEnable`). An HS wave runs on the CU of its LS wave, and the golden
  registers reserve resources there from all stages but the LS (CU0) or the LS and ES (CU1).
  An HS of 256 VGPRs hung a PS4 Slim although each draw was one thread group on an idle GPU.
  The reservation is the likely reason, not a proven one, and no console has run this rule.
- With `VGPR_COMP_CNT` 3, the DS needs GS scenario A and `VGT_PRIMITIVEID_EN`
  (`si_shader_vs`). The miniport takes this from the DS and not from the record.

A tessellated draw is a P43D record of version 18, `PS4_WDDM_3D_CMD_VERSION_TESS`:

- `Vs` is the application vertex shader compiled as LS, with `RSRC2` without `LDS_SIZE`.
  Its `ParamCount` and `VsDistanceMasks` describe the outputs of the DS.
- `Tess` has the HS and DS bindings, the ring address, `Ps4WddmTessConfig` (domain,
  partitioning, output topology, control points), the bytes per patch of
  `PS4_GCN_TESS_LAYOUT`, and `PS4_3D_TESS_USES_PRIMITIVE_ID`.
- `Topology` is `PS4_3D_TOPO_PATCHLIST`. The vertex or index count of a direct draw
  holds whole patches.
- The user-mode driver owns the ring. All draws of a device can share one, because
  every draw waits for the ones before it. Its content is scratch.
- Versions 19 and 20 add a geometry shader and stream output, see
  [below](#geometry-shader-and-stream-output), and the later ones the
  [output merger and `DrawAuto`](#output-merger-and-drawauto). Separate VS SRVs of version 7 cannot be combined with
  patches; the driver uses an SRV section instead. The record bit
  `PRIMITIVE_ID` is not allowed either: the DS decides.
- `DEPTH_BIAS` needs triangle output, as for the other draws.

### Indexed, instanced and indirect draws

The record needs nothing new: a tessellated draw uses the same index, instance and
argument fields as the other draws, and the miniport the same draw packets.

- **Offsets.** The first vertex or base vertex is in `s10` and the first instance in
  `s11`, now of the LS. `VGT_INDX_OFFSET` is 0, so `v0` is the plain index, which is
  `SV_VertexID`; `v3` is `SV_InstanceID`. For an indirect draw the command processor
  writes both SGPRs. The packet then names the registers from
  `SPI_SHADER_USER_DATA_LS_0`, as `si_emit_draw_packets` does.
- **Thread groups.** The hardware splits a draw at `PRIMGROUP_SIZE`, which is the number
  of patches per group. The driver does not split large draws.
- **Primitive ID with instancing.** `SV_PrimitiveID` restarts in every instance. When a
  shader reads it, `SWITCH_ON_EOI` is set, and with more than one instance also
  `PARTIAL_VS_WAVE_ON`, which Mesa sets for Bonaire. An indirect draw counts as instanced.
- **Incomplete patches.** The user-mode driver removes the incomplete last patch of a
  direct draw. For an indirect draw the hardware does this at the end of each instance.
- **Strip cut.** The index reset stays off for patches, so index 0xFFFF is a vertex. The
  functional specification (8.12) formally applies the cut to lists too, but calls
  that nothing an application would use.
- **Zero instances.** GFX7 treats an instance count of 0 in an argument buffer as 1, and
  Mesa knows no workaround. This holds for all indirect draws of this driver.

### Geometry shader and stream output

| Version | Content | DS runs as |
|---|---|---|
| 19, `PS4_WDDM_3D_CMD_VERSION_TESS_GS` | `PointGs`, then `TessGs.Tess` | ES |
| 20, `PS4_WDDM_3D_CMD_VERSION_TESS_SO` | `GsSo`, then `TessGs.Tess` | ES with `GeometryPresent`, else VS |

- `PointGs` and `GsSo` are where the versions without patches have them, so the
  code that validates, patches and emits them is the same. `Ps4WddmTess` finds the patch
  part, and `Ps4WddmStageTopology` gives the primitives that the geometry shader takes.
- `VGT_SHADER_STAGES_EN` is `0x1AD` with a geometry shader and `0x145` without. The DS
  goes to the ES registers, with `OC_LDS_EN` in `RSRC2_ES`.
- `IA_MULTI_VGT_PARAM` always has `PARTIAL_VS_WAVE_ON` and `PARTIAL_ES_WAVE_ON` with a
  geometry shader. `PS4_3D_TESS_USES_PRIMITIVE_ID` is also set when only the geometry shader
  reads `SV_PrimitiveID`. That is the number of the patch.
- `VGT_GS_MODE`, the ES-GS and GS-VS rings, `VGT_TF_PARAM` and the stream-output
  registers are those of the paths that they come from. `VGT_PRIMITIVEID_EN` is 0 with a
  geometry shader.
- The descriptor of the ES-GS ring and the stream-output descriptors are in the table that
  the DS reads: its own one if it has a map, else that of the VS.

The KMD accepts these records only after `GfxTessGsProbe` has passed, and then reports
`PS4GPU_UMD_FEATURE_TESS_GS`. Stream output also needs the probes of the paths without
patches.

### Output merger and DrawAuto

| Version | Content | Place of the patches |
|---|---|---|
| 21, `PS4_WDDM_3D_CMD_VERSION_TESS_MRT` | `Mrt` | `TessTail.Tess` |
| 22, `PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT` | `GsMrt`: geometry shader and targets | `HighTess` |
| 23, `PS4_WDDM_3D_CMD_VERSION_TESS_PS_UAVS` | `CsUavs`: pixel-shader UAVs 1 to 7 | `TessTail.Tess` |
| 24, `PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO` | `DrawAuto` | `TessTail.Tess` |

The part without patches is where the version without patches has it, and it is validated,
patched and emitted by the same code. No register depends on both parts; the host tests
compare every register with the draw without patches.

Version 22 has no room for vertex buffers 4 to 31 and viewports 1 to 15, because the
patches take that place. The user-mode driver leaves out buffers that the vertex shader
does not read; a draw that needs one of the two ends with `E_NOTIMPL`.

Version 23 has all limits of version 10: direct draws, one color target and buffers
only, no depth buffer, MSAA, query, predicate, geometry shader or SRV section, and it
needs `GfxExperimentalPsUavs`.

Version 24 has a vertex count of 0. The draw packet is the one of version 16: the hardware
divides the bytes that the stream output has written by the stride and, as for an indirect
draw, leaves out an incomplete last patch. `DrawAuto` with a geometry shader, several
targets, UAVs or an occlusion query stays unsupported, as without patches.

MSAA, occlusion queries and predicates use record bits, not a layout, so tessellated draws
have always taken them.

### HS and DS resources

The record has no binding arrays for HS and DS. As for a GS, `Hs.Bindings` and
`Ds.Bindings` say which slot of the VS and PS arrays holds each table entry, and
`PS4_3D_TESS_HS_TABLE` and `PS4_3D_TESS_DS_TABLE` say that the stage has a map. The miniport
then builds a table of its own for the stage in the draw slot:

| Offset | Content |
|---|---|
| 0x7300 | DS table, 0x800 bytes, VS layout |
| 0x7B00 | HS table, PS layout |
| 0x8100 | Mip descriptors of the volumes in SRVs 0 to 7 of the HS |
| 0x8D00 | SRVs 16 to 127 of the DS |
| 0xA200 | SRVs 16 to 127 of the HS |
| 0xB700 | PM4 of the draw, or the mip descriptors for the DS with the PM4 at 0xC300 |

The table address goes to `s[0:1]` and the descriptor of `b0` to `s[2:5]`, which the
compiled HS and DS have expected since steps 2 to 4. No user SGPR is new. A draw
without tables or SRV sections keeps the former slot layout.

`Load` from a `Texture3D` mip needs a descriptor per mip, as without patches. The flag
`PS4_3D_TESS_VOLUME_MIPS` of v18 and v21 asks the miniport for these descriptors, for the
shared slots 0 to 7 (VS and PS) and for each table (HS and DS). The other layouts reject the
flag, because a GS table, UAVs and `DrawAuto` exclude volume mips without patches too.

SRV slots 16 to 127, and SRVs that find no free slot in the shared array, use SRV
sections of the stages `PS4_3D_EXT_STAGE_HS` and `PS4_3D_EXT_STAGE_DS`, behind
`GfxExperimentalSrvExt`. A VS whose SRVs conflict with those of the PS gets its own table
in the same way.

The KMD accepts such a record only after `GfxTessProbe` has passed, and then reports
`PS4GPU_UMD_FEATURE_TESS`. The probe draws with the same records and the same builder.

`GfxTessProbe=1` runs `Ps4Gfx3dProbeTessellation` at adapter start on a PS4 Slim. It is off
by default. The compiler output of `test_tess_probe.hlsl` draws seven images, and the
probe compares every DWORD of each, with the guards around it:

| Case | What it adds |
|---|---|
| quad fill | Three thread groups, LDS, off-chip ring, triangles |
| quad points | Six different factors per patch, one culled patch; each domain point is a pixel |
| tri points | `fractional_odd`, W edge, inside triangle |
| isoline points | `fractional_even`, detail and density |
| 3 to 12 points | Control-point phase, `s_barrier` across three waves, primitive IDs |
| 32 to 32 points | 28 KB of LDS, one patch per group, every control point and register |
| winding | The first case with back-face culling. Logged only: no pixels means that CW and CCW are swapped |

All cases run even when one has a wrong image. A failed case logs the first wrong
DWORD, its patch, the factors that the patch should have, and the start of the first
four groups in the factor ring and of the first four off-chip blocks that were written.
A hang fails adapter start. The value is `0` while the probe runs, so the next start skips it.

After a failed case, one more draw runs the quad fill case with a DS that stores its input
registers in the off-chip ring (`ps4_gfx7_tess_dump_probe.s`). The log then shows:

| Line | Correct values | If not |
|---|---|---|
| `off-chip block=` | case 0: one block starts with `00000000 3f800000 40000000 0ffc419e 3f800000 40800000 40e00000 0ffc419e`: vertices 0 and 1. `0ffc419e` is the fill | The HS did not get the LS outputs from LDS, or did not write the ring |
| `DS patch=` | `s17` is a multiple of 0x8000 below 0x7f0000 whose block is in the list; `v2` is the patch in the group, `v3` the patch, `s10` is 10 hexadecimal | The input registers of the DS are different on this chip |

### Probe of a GS and stream output behind patches

`GfxTessGsProbe=1` runs `Ps4Gfx3dProbeTessGeometry` after `GfxTessProbe` and the geometry
probe have passed. It is off by default. The records use the patches and the images of
`GfxTessProbe`, so only the programs behind the hull shader are new:

| Case | What it adds |
|---|---|
| GS quad fill | DS as ES, the ES-GS and GS-VS rings, a GS that passes triangles through |
| GS primitive ID | The GS reads `SV_PrimitiveID`: `SWITCH_ON_EOI`, 3 to 12 control points |
| DS stream output | DS as VS with the off-chip offset in `s22`; buffers 0 and 3, start offsets, cursors, rasterization |
| GS stream output | The same data from the copy shader of the first case |

The last two run only when stream output works without patches; without that, their draws
stay closed too. A failed case logs the first wrong pixel, the first wrong DWORDs of the
buffers, both cursors, the factor and off-chip rings, and the first write in the ES-GS and
GS-VS rings. The first ring without a write names the stage that did not run.

The probe waits for its fence for a limited time, and a hang fails adapter start as for the
other probes. To keep that from happening at every start, the driver sets
`GfxTessGsProbe` to 0 and flushes the registry before the first draw, and sets it back to 1
when the probe returned with an idle GPU. After a hang or a crash, the next start
therefore skips the probe, and only the paths of this probe stay closed.

## User-mode driver

`Ps4EmitDraw` takes the tessellation path when a hull shader is bound. It needs
`PS4GPU_UMD_FEATURE_TESS`.

- `Ps4PrepareTessDraw` checks the draw. A shader pair or a topology that D3D11 forbids
  sets `E_INVALIDARG`; a valid draw that v18 cannot carry sets `E_NOTIMPL`. In a direct
  draw, an incomplete last patch is dropped, and a draw without a whole patch does nothing.
- `Ps4ResolveTessPipeline` compiles the LS, HS and DS. Each shader keeps its variants
  under the stage it runs as and a hash of the layout that it is linked with, so a
  vertex shader can serve tessellated and other draws in turn.
- The HS and DS are compiled at the first draw, because the layout needs both.
- The device allocates the ring at its first tessellated draw and keeps it.
- A pixel shader that reads `SV_PrimitiveID` gets the patch ID from a DS compiled with
  `PS4_GCN_COMPILE_VS_PRIMITIVE_ID`.
- With `PS4GPU_UMD_FEATURE_TESS_GS`, `Ps4ResolveTessPipeline` compiles the DS as ES of the
  bound geometry shader, or with the stream output of a shader object without code. Such a
  draw keeps the limits that stream output has without patches: no MRT, MSAA,
  occlusion or pipeline-statistics query, or predicate. Statistics and overflow queries
  work. A draw with a geometry shader and no stream output takes predicates and queries.
- `Ps4PlanTessBindings` gives the bindings of the HS, the DS and then the GS a slot of the VS
  and PS arrays: the one that already holds the same object, or a free one. SRVs without
  a slot go to a section.
- Not supported yet, with `E_NOTIMPL`: a draw whose stages use more than 28 different constant
  buffers or 32 samplers together, one that needs SRV sections while `GfxExperimentalSrvExt`
  is closed, and `Load` from a `Texture3D` mip other than 0 with a geometry shader, stream
  output, UAVs, `DrawAuto` or MSAA.

`ps4d3d11.tess_draw` runs this code on the host with the shaders of the boot probe and
checks the records with the validation of the miniport. For resources,
`gfx3d-probe-test.py` runs the compiled HS and DS of `test_tess_resources.hlsl` in the GCN
VM on the user SGPRs and the slot memory that the miniport wrote. The compiler, the
table builder and the PM4 code thus have to agree, not only each with its own test. For
step 9 the same test reads the draw packets, writes the indirect arguments to the
registers that the packets name, and runs the LS on them. For step 10,
`ps4d3d11.tessellation` runs LS, HS and the DS as ES or with stream output, and checks
every DWORD of the ES-GS ring and of the buffers; the GS itself has its own tests.
`gfx3d-probe-test` compares every register of such a draw with those of the same draw
without patches or without the geometry shader.

## Pull requests

Each one is reviewable alone. Nothing before 6 changes what an application can draw,
so 1 to 4 need only a regression run on the console.

| # | Content | Host tests | On the PS4 |
|---|---|---|---|
| 1 | Compiler: LS programs, HS input layout | Execute an LS wave and check every LDS DWORD; LLVM encodings; rejection | Regression only |
| 2 | Compiler: HS control-point phase, with and without tokens; off-chip outputs | Execute LS and HS over several patches, 1, 3 and 32 points, relative `vicp` | Regression only |
| 3 | Compiler: fork and join phases, instance counts, `vocp`, patch constants, factors of the three domains | FXC isoline, tri and quad shaders; arithmetic factors; factor ring compared with a CPU model | Regression only |
| 4 | Compiler: DS as VS, linked to the PS | Execute LS, HS and DS in sequence and compare positions and attributes with a CPU model | Regression only |
| 5 | Miniport: patches per group, LDS and ring sizes, general PM4 state; a boot probe with several patches and domains | Limits of the planner, PM4 words, probe code equal to compiler output | The probe line in the boot log; the system still starts |
| 6 | P43D record for general tessellation draws in the miniport, behind the probe result | Record validation, address patching, truncated and conflicting records | Regression only |
| 7 | UMD: direct draws with 1 to 32 control points and any input layout; removal of the v12 path and the token readers | Draw-to-record tests, unsupported state sets an error | New `tess` group of `ps4d3d11test`: domains, partitioning, winding, wireframe, many patches |
| 8 | Constant buffers, shader resources and samplers of HS and DS | Table contents per stage, slots above 16 | Displacement map in the DS, camera-dependent factors in the HS |
| 9 | Indexed, instanced and indirect draws | Index and instance offsets, `IA_MULTI_VGT_PARAM` per case | The same cases, also `SV_PrimitiveID` with instancing |
| 10 | DS as ES: tessellation with a GS and with stream output | Execute all stages; ring sizes | Cases with GS, stream output and both |
| 11 | Report the hardware capability and compare with WARP | Policy masks | Unmodified SDK samples (SimpleBezier11, SubD11, DetailTessellation11, PNTriangles11), images compared with WARP |

Split 3, 7 or 9 again when the diff is larger than about 500 lines without tests.
Until 11, the driver does not report tessellation, and feature level 11_0 stays closed
for applications. The `tess` group reaches it through the
[test opt-in](dx10-11.md#test-opt-in-for-feature-level-11_0); its steps are in
[hardware.md](../testing/hardware.md#tessellation-cases). One of its cases also issues an
invalid draw, which the driver must drop. The cases for steps 7 and 8 have passed on a
console, and so have those for step 9. The `tess_gs_*` and `tess_so_*` cases for step 10
have not run there yet.
