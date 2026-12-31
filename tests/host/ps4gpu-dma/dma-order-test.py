#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise the PS4 WDDM retirement and pump using controlled completions
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
fixture = Path(__file__).with_name("dma-order-test.c").read_text()

functions = {
    "drivers/directx/ps4softgpu/softgpu_2d_core.h": ("SoftGpu2dResolveSlabRange",),
    "drivers/directx/ps4softgpu/dma.c": (
        "SoftGpuGetAllocationMemory", "SoftGpuResolvePagingMemory",
        "SoftGpuExecutePage", "SoftGpuExecuteFillLinear",
    ),
    "ps4_wddm_dma.c": (
        "Ps4WddmTimesBegin", "Ps4WddmTimesUpdateLocked", "Ps4WddmTimesStartLocked",
        "Ps4WddmTimesEmittedLocked", "Ps4WddmDmaCountPresentCopy",
        "Ps4WddmTicksToUs", "Ps4WddmDmaQueryTimes", "Ps4WddmDmaQueryCounts",
        "Ps4WddmTransitionSlotLocked",
        "Ps4WddmDmaTranslateSlabAddr", "Ps4WddmTranslateResourceAddr",
        "Ps4WddmReleaseVirtualDmaCopyLocked",
        "Ps4WddmSlotIsPs43dPtr", "Ps4WddmHeadEngineLocked", "Ps4WddmSlotHwDone",
        "Ps4WddmGetPipelineStateLocked",
        "Ps4WddmReclaimCompletedHeadLocked",
        "Ps4WddmDrainEngines", "Ps4WddmWaitForVidMmTransfer", "Ps4WddmDmaCloseAdmission",
        "Ps4WddmDmaQuiesceForWarmRestart", "Ps4WddmRaiseClock", "Ps4WddmDmaShutdown",
        "Ps4WddmDmaResumeAfterPower",
        "Ps4WddmDmaQueryState",
        "Ps4WddmEngineWaitOutstanding", "Ps4WddmDmaResetNode", "Ps4WddmDmaResetFromTimeout",
        "Ps4WddmDmaRestartFromTimeout",
        "Ps4WddmFailOnGartQuarantineLocked",
        "Ps4WddmDmaRetireVidMmTransfer", "Ps4WddmDmaVidMmTime100ns",
        "Ps4WddmDmaSubmitVidMmCopy", "Ps4WddmDmaUploadVidMmMdl",
        "Ps4WddmDmaTransferThroughStagingLocked", "Ps4WddmDmaTransferPlacement",
        "Ps4WddmDmaCheckVidMmPage", "Ps4WddmDmaQualifyVidMmTransfer",
        "Ps4WddmDmaRunVidMmQualification", "Ps4WddmDmaEnableVidMmTransfer",
        "Ps4WddmDmaCheckDirectWcPattern", "Ps4WddmDmaRunDirectWcCopy", "Ps4WddmDmaWitnessDirectWcMismatch",
        "Ps4WddmDmaProbeDirectWc", "Ps4WddmDmaReleaseVidMmTransfer",
        "Ps4WddmDmaProcessDpc",
        "Ps4WddmNotifyPreemptionSynchronized", "Ps4WddmNotifyPreemption",
        "Ps4WddmDmaPreemptCommand", "Ps4WddmDmaResetEngine", "Ps4WddmDmaEngineResponsive",
        "Ps4WddmTranslateCsCounters", "Ps4Wddm3dCmdTargetEngine", "Ps4WddmTranslateSo", "Ps4WddmTranslateScratch",
        "Ps4WddmTranslateTess",
        "Ps4WddmDsvSpanBytes", "Ps4WddmTranslatePredicate", "Ps4WddmTranslateSeparateSrvs",
    ),
    "ps4_gfx3d.h": (
        "Ps4Gfx3dMsaaSrvFormatQualified", "Ps4Gfx3dMsaaArrayEnabled", "Ps4WddmIsMsaaSrv", "Ps4Gfx3dResetVsDrawTable",
        "Ps4Gfx3dHasSoTarget",
    ),
    "ps4_gfx3d.c": (
        "Ps4Gfx3dAcquireSlotLocked", "Ps4WddmFillImgFormat", "Ps4WddmMapImgFormat", "Ps4Gfx3dVolumeBlitSpans",
        "Ps4Gfx3dFormatBytesPerPixel", "Ps4Gfx3dFormatIsBlockCompressed",
        "Ps4Gfx3dBuildBufDesc", "Ps4WddmMapBufferSrvFormat",
        "Ps4WddmNativeMipsLayout", "Ps4Gfx3dNativeMipsSrvSpan", "Ps4WddmBuildNativeMipsDesc",
        "Ps4WddmBuildSrvDesc", "Ps4Gfx3dSetMsaaSrv", "Ps4Gfx3dBcTiledSrvSpan",
        "Ps4Gfx3dStencilSrvSpan", "Ps4WddmBuildVsSrvTable", "Ps4WddmBuildPsUavDesc",
        "Ps4WddmVolumeSrvLayout", "Ps4Gfx3dVolumeSrvSpan", "Ps4WddmMapCbFormat",
        "Ps4WddmNarrowIntegerExport",
        "Ps4WddmValidRasterExtent", "Ps4WddmValidBltExtent", "Ps4WddmSurfaceTiles", "Ps4Gfx3dMrtColorSpan",
        "Ps4WddmMrtExportFormats", "Ps4IbInit", "Ps4IbWrite", "Ps4IbSetContextRegSeq",
        "Ps4IbWriteConfirmedDword", "Ps4IbBeginConditional", "Ps4IbEndConditional",
        "Ps4IbConditionalDword", "Ps4Gfx3dBuildConditionalProbeIb", "Ps4ValidPredicateAddress",
        "Ps4IbOcclusionProbeTail", "Ps4Gfx3dSubmitOcclusionProbeDrawsLocked",
        "Ps4FloatToBits", "Ps4WddmEmitDepthBias", "Ps4WddmMapTopology",
        "Ps4IbSetContextReg", "Ps4WddmEmitIndexCut", "Ps4WddmDrawDbShaderControl",
        "Ps4WddmEmitPixelInterpolation", "Ps4WddmValidInterpolation",
        "Ps4WddmMapCompareFunc", "Ps4WddmMapStencilOp", "Ps4WddmValidStencilFace",
        "Ps4WddmStencilOps", "Ps4WddmBuildStencilState",
        "Ps4WddmMapTexClamp", "Ps4WddmBuildSamplerDesc",
        "Ps4IbSetShRegSeq", "Ps4IbSetShReg", "Ps4IbSetUconfigReg", "Ps4WddmSamplerNeedsBorderTable", "Ps4WddmBuildBorderSamplerDesc",
        "Ps4WddmSetBorderTable", "Ps4WddmEmitTimestamp", "Ps4Gfx3dTimestampHzRange", "Ps4Gfx3dSelectTimestampHz",
        "Ps4IbEventWrite", "Ps4IbSurfaceSync", "Ps4IbBeginPredicate", "Ps4WddmEmitPipelineSnapshot",
        "Ps4WddmEmitSoStats",
        "Ps4WddmEmitZpassSnapshot", "Ps4IbSetColorBlend", "Ps4WddmDisableRtv0",
        "Ps4WddmValidPipelineStatsAddress", "Ps4WddmEmitComputeSetup", "Ps4WddmComputeRsrc2",
        "Ps4WddmEmitDispatch", "Ps4Gfx3dBuildMsaaReadIb", "Ps4Gfx3dBuildResolveIb",
        "Ps4Gfx3dBuildMsaaDepthSrv", "Ps4Gfx3dBuildSrvBindingDesc", "Ps4Gfx3dBuildBoundSrvDesc",
        "Ps4Gfx3dPlaceMsaaColor", "Ps4WddmEmitMsaaColor", "Ps4WddmEmitMsaaProbeTarget", "Ps4WddmEmitMsaaMrt", "Ps4WddmEmitDsv",
        "Ps4WddmPositionExports", "Ps4WddmEmitGsOutputState",
        "Ps4WddmEmitColorLayers", "Ps4WddmEmitLayeredViews", "Ps4WddmEmitViewportArray",
        "Ps4Gfx3dMsaaCopyDepth", "Ps4Gfx3dMsaaTransferAddresses", "Ps4Gfx3dBuildStorageDesc", "Ps4Gfx3dBuildWddmResolveIb",
        "Ps4WddmEmitOcclusionReduction",
        "Ps4Gfx3dNativeMip2dSrvSpan", "Ps4WddmSetNativeMip2d", "Ps4Gfx3dProbeSeparateVsSrvs",
        "Ps4WddmVertexStage", "Ps4WddmDomainStage",
        "Ps4WddmEmitVertexStage", "Ps4WddmEmitGeometryDraw",
        "Ps4WddmPsTableCbOffset", "Ps4WddmPsTableSamplerOffset", "Ps4WddmPsTableSrvOffset",
        "Ps4WddmPsTableDimOffset", "Ps4WddmVsTableCbOffset", "Ps4WddmBuildMappedTable", "Ps4Gfx3dEmitPointGsDraw", "Ps4Gfx3dEmitGsSoDraw",
        "Ps4WddmBuildSrvDims", "Ps4WddmExtSrvOffsets", "Ps4Gfx3dExtSrvSpan",
        "Ps4Gfx3dResetExtSrvTables", "Ps4Gfx3dWriteExtSrv",
    ),
    # These follow the descriptor builders that they call.
    "drivers/directx/ps4gpu/ps4_wddm_dma.c": ("Ps4WddmRangesOverlap", "Ps4WddmTranslateMsaaTarget", "Ps4WddmTranslateMrt",
                                             "Ps4WddmTranslateMsaaSrv", "Ps4WddmBuildExtSrvTables",
                                             "Ps4WddmSurfaceSpanBytes", "Ps4WddmSrvSpanBytes", "Ps4WddmTranslateUavs"),
    "platform_ps4gpu.c": (
        "SoftGpuPlatformDpcRoutine", "Ps4BindingPatchIndex", "Ps4VbPatchIndex", "Ps4MrtPatchTarget", "Ps4IsCsCounterPatchSlot",
        "Ps4SeparateSrvPatchTarget", "Ps4IsValid3dPatchSlot", "Ps4Zero3dCmdAddresses", "Ps4TessPatchSpan",
    ),
    "dll/directx/ps4d3d11/ps4d3d11.c": ("Ps4AccumulatePipelineStats", "Ps4PackResourceMinLod"),
}
body = []
state_core = (args.root / "drivers/directx/ps4gpu/ps4_wddm_state_core.h").read_text()
for symbol in ("Ps4WddmSlotTransitionAllowed", "Ps4WddmSetSlotState"):
    declaration = re.search(
        rf"^static __inline BOOLEAN\n{symbol}\(.*?^\}}$",
        state_core, re.MULTILINE | re.DOTALL)
    if not declaration:
        raise RuntimeError(f"Could not extract {symbol} from WDDM state core")
    body.append(declaration.group())
take_copy = re.search(
    r"^static __inline PVOID\nPs4WddmTakeVirtualDmaCopy\(.*?^\}$",
    state_core, re.MULTILINE | re.DOTALL)
if not take_copy:
    raise RuntimeError("Could not extract virtual DMA copy ownership helper")
body.append(take_copy.group())
uapi = (args.root / "sdk/include/ps4/ps4gpu_uapi.h").read_text()
escape_header = re.search(
    r"^typedef struct _PS4GPU_ESCAPE_HEADER\n\{.*?^\} PS4GPU_ESCAPE_HEADER, \*PPS4GPU_ESCAPE_HEADER;$",
    uapi, re.MULTILINE | re.DOTALL)
if not escape_header:
    raise RuntimeError("Could not extract PS4GPU_ESCAPE_HEADER")
body.append(escape_header.group())
body.extend(re.findall(
    r"^#define PS4GPU_WDDM_STATE_(?:INITIALIZED|ENABLED|RESETTING|RESTART_READY|FAULT_REPORTED|SW_HANDOFF|QUARANTINED|WARM_DMA_SEALED|VIDMM_QUALIFIED|VIDMM_CANCELLED|VIDMM_MAP_UNCERTAIN|VERSION) .*$",
    uapi, re.MULTILINE))
query_state = re.search(
    r"^typedef struct _PS4GPU_ESCAPE_QUERY_WDDM_STATE\n\{.*?^\} PS4GPU_ESCAPE_QUERY_WDDM_STATE, \*PPS4GPU_ESCAPE_QUERY_WDDM_STATE;$",
    uapi, re.MULTILINE | re.DOTALL)
if not query_state:
    raise RuntimeError("Could not extract PS4GPU_ESCAPE_QUERY_WDDM_STATE")
body.append(query_state.group())
for name in ("PS4GPU_ESCAPE_QUERY_WDDM_TIMES", "PS4GPU_ESCAPE_QUERY_WDDM_COUNTS"):
    body.append(re.search(rf"^typedef struct _{name}\n\{{.*?^\}} {name}, \*P{name};$",
                          uapi, re.MULTILINE | re.DOTALL).group())
ps4_wddm = (args.root / "drivers/directx/ps4gpu/ps4_wddm_dma.h").read_text()
dma_implementation = (args.root / "drivers/directx/ps4gpu/ps4_wddm_dma.c").read_text()
times = re.search(r"^typedef enum _PS4_WDDM_STALL\n\{.*?^\} PS4_WDDM_STALL;\n.*?^typedef struct _PS4_WDDM_TIMES\n\{.*?^\} PS4_WDDM_TIMES, \*PPS4_WDDM_TIMES;$",
                  ps4_wddm, re.MULTILINE | re.DOTALL).group()
fixture = fixture.replace("/* WDDM times */", times, 1)
# Every submission to a ring marks the GPU busy first.
submits = re.findall(r"^( +)Status = Ps4(?:Gfx7SubmitIbsNonBlocking|SdmaBatchCommit)\(", dma_implementation, re.MULTILINE)
assert len(submits) == 4 and len(re.findall(
    r"^ +Ps4WddmTimesStartLocked\(Wddm\);\n +Status = Ps4(?:Gfx7SubmitIbsNonBlocking|SdmaBatchCommit)\(",
    dma_implementation, re.MULTILINE)) == 4
assert "ASSERT(Ps4WddmSetSlotState" not in dma_implementation
assert "Ps4WddmTransitionSlotLocked" in dma_implementation
body.append(re.search(r"^#define PS4_WDDM_VIDMM_DIRECT_UPLOAD_MAX_BYTES .*$",
                      ps4_wddm, re.MULTILINE).group())
local_segment = (args.root / "drivers/directx/ps4softgpu/softgpu.h").read_text()
body.append(re.search(r"^FORCEINLINE ULONG\nSoftGpuLocalMemorySegmentId\(.*?^\}$",
                      local_segment, re.MULTILINE | re.DOTALL).group())
shaders = (args.root / "drivers/directx/ps4gpu/ps4_gcn_shaders.h").read_text()
resolve = re.search(r"^#define PS4_GCN_RESOLVE_COORDS .*?^#undef PS4_GCN_RESOLVE_COORDS$",
                    shaders, re.MULTILINE | re.DOTALL)
if not resolve:
    raise RuntimeError("Could not extract the embedded resolve shaders")
body.append(resolve.group())
header = (args.root / "drivers/directx/ps4gpu/ps4_gfx3d.h").read_text()
for name in ("PS4_GFX7_MSAA_DEPTH", "PS4_GFX7_MSAA_DRAW_PROBE"):
    layout = re.search(rf"^typedef struct _{name}$\n\{{.*?^\}} {name};$", header, re.MULTILINE | re.DOTALL)
    if not layout:
        raise RuntimeError(f"Could not extract {name} layout")
    body.append(layout.group())
qualification = re.search(r"^static __inline BOOLEAN\nPs4Gfx3dMsaaFormatQualified\(.*?^\}$",
                          header, re.MULTILINE | re.DOTALL)
if not qualification:
    raise RuntimeError("Could not extract MSAA qualification")
body.append(qualification.group())
for name, pattern in (
        ("ps4_gcn_shaders.h", r"^#define PS4_GCN_(?:SHADER_ALIGN_BYTES|CS_(?:RESOLVE[48]|SRGB_RESOLVE|MSAA_SAMPLE|FMASK_SAMPLE|MSAA_ARRAY|FMASK_ARRAY)_OFFSET|RSRC1_CS_RESOLVE|RSRC1_CS_OCCLUSION_PROBE|RSRC3_CU_EN_ALL) .*$"),
        ("ps4_wddm_dma.h", r"^#define PS4_WDDM_VIDMM_(?:SDMA_INSTANCE|LARGE_UPLOAD_BYTES) .*$"),
        ("ps4_gfx3d.h", r"^#define PS4_WDDM_3D_SLOT_(?:VS_TBL_OFF|PS_TBL_OFF|CS_TBL_OFF|PS_UAV_DIM_OFF|PS_UAV_COUNTER_OFF|PS_UAV_OFF|VOLUME_DATA_OFF|IB_OFF|VS_SRV_IB_OFF|MIN_BYTES) .*$")):
    body.extend(re.findall(pattern, (args.root / "drivers/directx/ps4gpu" / name).read_text(), re.MULTILINE))
for filename, names in functions.items():
    path = filename if "/" in filename else f"drivers/directx/ps4gpu/{filename}"
    source = (args.root / path).read_text()
    if filename == "platform_ps4gpu.c":
        if "if (!Ps4WddmValidSoDrawShape(Cmd, FALSE))" not in source:
            raise RuntimeError("SO pre-patch validation is not address-independent")
        if "if (!Ps4WddmValidDrawAutoShape(Cmd, FALSE))" not in source:
            raise RuntimeError("DrawAuto pre-patch validation is not address-independent")
    if filename == "ps4_wddm_dma.c":
        if "if (!Ps4WddmValidSoDraw(Cmd))" not in source:
            raise RuntimeError("SO post-relocation validation was removed")
        if "!Ps4WddmValidDrawAuto(Cmd)" not in source:
            raise RuntimeError("DrawAuto post-relocation validation was removed")
    if filename == "ps4_wddm_dma.c":
        process_dpc = re.search(
            r"^VOID\nPs4WddmDmaProcessDpc\(.*?^\}", source,
            re.MULTILINE | re.DOTALL).group()
        assert "Phase2Progress" in process_dpc
        assert "NeedPumpDpc && !NeedRetryTimer" in process_dpc
        body.extend(re.findall(r"^#define PS4_WDDM_(?:RESET_FENCE_TIMEOUT_MS|VIDMM_PROBE_(?:BYTES|CANARY))\s+.*$",
                               source, re.MULTILINE))
    if filename == "ps4_gfx3d.c":
        if "if (StreamOutput)\n                HasSoTarget = Ps4Gfx3dHasSoTarget(Addrs);" not in source:
            raise RuntimeError("Rasterized SO target detection is still conditional")
        z24_cases = re.search(r"^static const struct\n\{[^}]*\} Ps4Z24ProbeCases\[\] = \{.*?^\};",
                              source, re.MULTILINE | re.DOTALL)
        if not z24_cases:
            raise RuntimeError("Could not extract the native Z24 probe cases")
        body.append(z24_cases.group())
        integer_cases = re.search(r"^static const struct\n\{[^}]*\} Ps4MsaaIntegerProbeCases\[\] = \{.*?^\};",
                                  source, re.MULTILINE | re.DOTALL)
        if not integer_cases:
            raise RuntimeError("Could not extract the MSAA integer probe cases")
        body.append(integer_cases.group())
        body.extend(re.findall(r"^#define CIK_(?:COLOR|NUMBER|SWAP|SQ_TEX|SQ_SEL|SQ_RSRC|IMG|BUF|DI_PT)_\w+ .*$", source, re.MULTILINE))
        body.extend(re.findall(r"^#define mmCOMPUTE_\w+ .*$", source, re.MULTILINE))
        for name in ("PS4_WDDM_CB_FMT", "PS4_WDDM_IMG_FMT"):
            layout = re.search(rf"^typedef struct _{name}\n\{{.*?^\}} {name};$",
                               source, re.MULTILINE | re.DOTALL)
            if not layout:
                raise RuntimeError(f"Could not extract {name} from {filename}")
            body.append(layout.group())
        for name in ("PS4_WDDM_RASTER_MAX_DIM", "PS4_GFX3D_TILE_LINEAR_ALIGNED",
                     "PS4_GFX3D_TILE_DEPTH_1D", "PS4_GFX3D_TILE_THIN_1D", "PS4_GFX3D_TILE_LINEAR_GENERAL",
                     "PM4_PACKET3", "PM4_SET_CONTEXT_REG", "PM4_SET_CONTEXT_REG_START",
                     "PM4_COND_EXEC", "PM4_WRITE_DATA", "PM4_PFP_SYNC_ME",
                     "PM4_SET_UCONFIG_REG", "PM4_SET_UCONFIG_REG_START",
                     "PM4_SET_SH_REG", "PM4_SET_SH_REG_START",
                     "PM4_EVENT_WRITE_EOP", "PM4_EVENT_BOTTOM_OF_PIPE_TS", "PM4_EVENT_INDEX_EOP",
                     "PM4_EVENT_WRITE", "PM4_EVENT_PIPELINESTAT_START", "PM4_EVENT_PIPELINESTAT_STOP",
                     "PM4_EVENT_ZPASS_DONE", "PM4_EVENT_INDEX_ZPASS",
                     "PM4_NUM_INSTANCES", "PM4_INDEX_TYPE", "PM4_DRAW_INDEX_AUTO", "CIK_DI_SRC_SEL_AUTO_INDEX",
                     "PM4_EVENT_SAMPLE_PIPELINESTAT", "PM4_EVENT_INDEX_GENERIC", "PM4_EVENT_INDEX_PIPELINESTAT",
                     "PM4_EVENT_INDEX_STREAMOUTSTATS",
                     "PM4_PACKET3_COMPUTE", "PM4_SET_BASE", "PM4_DISPATCH_DIRECT", "PM4_DISPATCH_INDIRECT",
                     "CIK_COMPUTE_DISPATCH_INITIATOR", "PM4_SURFACE_SYNC", "PM4_EVENT_CS_PARTIAL_FLUSH",
                     "PM4_EVENT_INDEX_PARTIAL_FLUSH", "PM4_TC_WB_ACTION_ENA", "PM4_TC_ACTION_ENA",
                     "PM4_TCL1_ACTION_ENA", "PM4_SH_KCACHE_ACTION_ENA", "PM4_SH_ICACHE_ACTION_ENA",
                     "PM4_EOP_CONFIRM_NO_INTERRUPT", "PM4_EOP_DATA_GPU_CLOCK",
                     "mmTA_BC_BASE_ADDR", "mmTA_CS_BC_BASE_ADDR",
                     "mmCB_COLOR0_PITCH", "mmCB_COLOR0_SLICE", "mmCB_COLOR0_VIEW", "mmCB_COLOR1_INFO",
                     "PS4_CB_COLOR_REG_STRIDE", "mmPA_CL_VS_OUT_CNTL", "mmSPI_SHADER_POS_FORMAT",
                     "CIK_SPI_SHADER_4COMP", "mmPA_SC_GENERIC_SCISSOR_TL", "mmPA_SC_VPORT_SCISSOR_0_TL",
                     "mmPA_SC_VPORT_ZMIN_0", "mmPA_CL_VPORT_XSCALE", "mmVGT_REUSE_OFF", "mmCB_COLOR0_CMASK", "mmCB_COLOR0_FMASK", "CIK_PA_SC_VPORT_SCISSOR_ENABLE",
                     "mmDB_COUNT_CONTROL", "CIK_DB_COUNT_OCCLUSION", "mmCB_TARGET_MASK", "mmCB_COLOR_CONTROL",
                     "mmCB_BLEND0_CONTROL", "mmCB_COLOR0_INFO", "CIK_CB_MODE_DISABLE", "CIK_CB_BLEND_ENABLE",
                     "mmDB_RENDER_CONTROL", "mmDB_DEPTH_INFO", "mmDB_HTILE_SURFACE", "mmDB_STENCIL_CONTROL",
                     "mmDB_SHADER_CONTROL", "mmDB_DEPTH_CONTROL", "mmSPI_SHADER_USER_DATA_ES_0",
                     "mmSPI_SHADER_PGM_RSRC3_GS", "mmSPI_SHADER_PGM_RSRC3_ES", "mmSPI_SHADER_PGM_LO_ES",
                     "mmPA_SU_LINE_CNTL", "CIK_LINE_WIDTH_ONE_PIXEL",
                     "CIK_Z_16", "CIK_Z_24", "CIK_Z_32_FLOAT",
                     "CIK_STENCIL_8", "CIK_DB_Z_INFO_ZRANGE_PRECISION",
                     "mmPA_SU_POLY_OFFSET_DB_FMT_CNTL", "CIK_PA_SU_POLY_OFFSET_DB_IS_FLOAT",
                     "mmVGT_MULTI_PRIM_IB_RESET_INDX", "mmVGT_MULTI_PRIM_IB_RESET_EN",
                     "mmSPI_PS_INPUT_ENA", "mmSPI_VS_OUT_CONFIG", "mmSPI_PS_IN_CONTROL",
                     "mmSPI_PS_INPUT_CNTL_0", "CIK_SPI_PS_PERSP_CENTER_ENA", "CIK_SPI_INTERP_FLAT_SHADE_ENA",
                     "CIK_DB_SHADER_Z_EXPORT_ENABLE", "CIK_DB_SHADER_EARLY_Z_THEN_LATE_Z",
                     "CIK_DB_SHADER_KILL_ENABLE", "CIK_DB_SHADER_EXEC_ON_HIER_FAIL",
                     "CIK_DB_SHADER_EXEC_ON_NOOP",
                     "CIK_DB_SHADER_DEPTH_BEFORE_SHADER"):
            definition = re.search(rf"^#define {name}(?:\(|\s).*$", source, re.MULTILINE)
            if not definition:
                raise RuntimeError(f"Could not extract {name} from {filename}")
            body.append(definition.group())
    for name in names:
        if name == "Ps4Gfx3dBuildMsaaReadIb":
            body.append('#include "ps4_gfx7_advanced_packets.h"\n#include "ps4_gfx7_tess_packets.h"')
        match = re.search(rf"^{name}\([^;{{]*\)\n\{{.*?^\}}$", source, re.MULTILINE | re.DOTALL)
        if not match:
            raise RuntimeError(f"Could not extract {name} from {filename}")
        declaration = source.rfind("\n", 0, match.start() - 1) + 1
        line = source.count("\n", 0, declaration) + 1
        body.append(f'#line {line} "{filename}"\n{source[declaration:match.end()]}')

tess_source = (args.root / "drivers/directx/ps4gpu/ps4_gfx3d.c").read_text()
tess = re.search(r"^NTSTATUS\nPs4Gfx3dBuildTessTriProbeIb\(.*?(?=^static NTSTATUS\nPs4Gfx3dCaptureTimestamp)",
                 tess_source, re.MULTILINE | re.DOTALL)
probe_shaders = re.findall(r"^#define PS4_GCN_(?:RSRC3_CU_EN_ALL|RSRC1_(?:VS|PS)_OCCLUSION_PROBE|(?:VS|PS)_OCCLUSION_PROBE_OFFSET)[ \t]+[^\n]+$"
                           r"|^static const ULONG Ps4Gcn(?:Vs|Ps)OcclusionProbe\[\] =\n\{.*?^\};",
                           shaders, re.MULTILINE | re.DOTALL)
if not tess or len(probe_shaders) != 7:
    raise RuntimeError("Could not extract the tessellation probe orchestration or raster shaders")
fixture = fixture.replace("/* Tessellation raster fixtures */", "\n".join(probe_shaders), 1)
fixture = fixture.replace("/* Tessellation fence implementation */", tess.group(), 1)

marker = "/* DMA implementation */"
if fixture.count(marker) != 1:
    raise RuntimeError("Missing or repeated DMA implementation marker in test fixture")
with tempfile.TemporaryDirectory() as temp:
    generated = Path(temp) / "dma-order.c"
    executable = generated.with_suffix("")
    generated.write_text(fixture.replace(marker, "\n\n".join(body)
                         + '\n#line 1 "dma-order-test.c (cases)"', 1))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I", str(args.root / "sdk/include"),
                    "-I", str(args.root / "drivers/directx/ps4gpu"),
                    str(generated), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)

dma_source = (args.root / "drivers/directx/ps4gpu/ps4_wddm_dma.c").read_text()
submit = re.search(r"^NTSTATUS\nPs4WddmDmaSubmitCommand\(.*?^\}$",
                   dma_source, re.MULTILINE | re.DOTALL)
gart_gate = re.search(r"^static BOOLEAN\nPs4WddmFailOnGartQuarantineLocked\(.*?^\}$",
                      dma_source, re.MULTILINE | re.DOTALL)
dma_view = re.search(r"^static const UCHAR \*\nPs4WddmGetDmaView\(.*?^\}$", dma_source, re.MULTILINE | re.DOTALL)
map_buffer = re.search(r"^static BOOLEAN\nPs4WddmMapDmaBuffer\(.*?^\}\n\nstatic VOID\nPs4WddmUnmapDmaBuffer\(.*?^\}$",
                       dma_source, re.MULTILINE | re.DOTALL)
dma_header = (args.root / "drivers/directx/ps4gpu/ps4_wddm_dma.h").read_text()
view_type = re.search(r"^#define PS4_WDDM_DMA_VIEW_MAGIC.*?^\} PS4_WDDM_DMA_VIEW, \*PPS4_WDDM_DMA_VIEW;$",
                      dma_header, re.MULTILINE | re.DOTALL)
if not dma_view or not map_buffer or not view_type:
    raise RuntimeError("Could not extract the DMA buffer mapping")
if not submit or not gart_gate or "    PendingCount =" not in submit.group():
    raise RuntimeError("Could not extract WDDM submit admission")
# Exercise the unmodified admission prefix; the rest of the submit path is a stub.
submit_prefix = submit.group().split("    PendingCount =", 1)[0]
submit_fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef bool BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS, KIRQL;
typedef unsigned char UCHAR;
typedef void *PVOID;
typedef size_t SIZE_T;
typedef uintptr_t ULONG_PTR;
typedef BOOLEAN *PBOOLEAN;
typedef union { int64_t QuadPart; } PHYSICAL_ADDRESS;
#define VOID void
#define MmCached 1
#define NT_SUCCESS(status) ((status) >= 0)
#define _In_
#define _In_opt_
#define _Out_
#define _Inout_
#define TRUE true
#define FALSE false
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define SOFTGPU_NODE_3D 0
#define SOFTGPU_CONTEXT_MAGIC 123
#define PS4_WDDM_PUMP_MS 1
typedef enum { Ps4WddmEngineNone } PS4_WDDM_ENGINE;
typedef struct { BOOLEAN GartMdlInvalidationFailed; } GMC;
typedef struct { ULONG CurrentFence; } SOFTGPU_ENGINE, *PSOFTGPU_ENGINE;
typedef struct { int unused; } SOFTGPU_PROCESS, *PSOFTGPU_PROCESS;
typedef struct { ULONG Magic; PSOFTGPU_PROCESS Process; } SOFTGPU_CONTEXT, *PSOFTGPU_CONTEXT;
typedef struct { int unused; } SLOT, *PPS4_WDDM_PENDING_SLOT;
typedef struct {
    BOOLEAN Enabled, Resetting, TimerArmed;
    ULONG FaultedFence;
    NTSTATUS FaultStatus;
    GMC *Gmc;
    int Lock;
    PVOID SlabCpuVa;
    ULONGLONG SlabPhysBase;
    SIZE_T SlabSize;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;
typedef struct { SOFTGPU_ENGINE Engines[1]; } SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct {
    ULONG NodeOrdinal, EngineOrdinal, SubmissionFenceId;
    struct { BOOLEAN NullRendering; } Flags;
    PHYSICAL_ADDRESS DmaBufferPhysicalAddress;
    ULONG DmaBufferSubmissionStartOffset, DmaBufferSubmissionEndOffset, DmaBufferPrivateDataSize;
    ULONGLONG DmaBufferVirtualAddress;
    void *pDmaBufferPrivateData, *hContext;
} DXGKARG_SUBMITCOMMAND;
static void KeAcquireSpinLock(int *lock, KIRQL *irql) { assert(!*lock); *lock = 1; *irql = 0; }
static void KeReleaseSpinLock(int *lock, KIRQL irql) { (void)irql; assert(*lock); *lock = 0; }
static void Ps4WddmFailLocked(PPS4_WDDM_DMA_STATE w, ULONG fence, NTSTATUS status)
{ assert(w->Lock && !w->FaultedFence); w->FaultedFence = fence; w->FaultStatus = status; }
static void Ps4WddmArmTimerLocked(PPS4_WDDM_DMA_STATE w, ULONG delay)
{ assert(w->Lock && delay == PS4_WDDM_PUMP_MS); w->TimerArmed = TRUE; }
static PSOFTGPU_PROCESS SubmitOwner;
static UCHAR Memory[256];
static int64_t MappedPhys;
static SIZE_T MappedBytes;
static PVOID MmMapIoSpace(PHYSICAL_ADDRESS phys, SIZE_T bytes, int cache)
{ assert(!MappedBytes && cache == MmCached); MappedPhys = phys.QuadPart; MappedBytes = bytes; return Memory + phys.QuadPart - 0x1000; }
static void MmUnmapIoSpace(PVOID va, SIZE_T bytes)
{ assert(va == Memory + MappedPhys - 0x1000 && bytes == MappedBytes); MappedBytes = 0; }
static NTSTATUS SoftGpu2dResolveSlabRange(ULONGLONG base, SIZE_T size, ULONGLONG address, ULONGLONG length, SIZE_T *offset)
{ (void)base; (void)size; (void)address; (void)length; (void)offset; assert(0); return -1; }
""" + view_type.group() + "\n" + dma_view.group() + "\n" + map_buffer.group() + "\n" + gart_gate.group() + "\n" + submit_prefix + r"""
    SubmitOwner = Process;
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    return STATUS_NOT_SUPPORTED;
}
int main(void)
{
    GMC gmc = {0};
    PS4_WDDM_DMA_STATE w = {.Enabled=TRUE, .Gmc=&gmc};
    SOFTGPU_DEVICE device = {0};
    SOFTGPU_PROCESS process = {0};
    SOFTGPU_CONTEXT context = {.Magic=SOFTGPU_CONTEXT_MAGIC, .Process=&process};
    DXGKARG_SUBMITCOMMAND command = {.SubmissionFenceId=40, .Flags.NullRendering=TRUE, .hContext=&context};
    assert(Ps4WddmDmaSubmitCommand(&w, &device, &command) == STATUS_NOT_SUPPORTED);
    assert(!w.FaultedFence && !w.TimerArmed && !w.Lock && SubmitOwner == &process);
    gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4WddmDmaSubmitCommand(&w, &device, &command) == STATUS_SUCCESS);
    assert(w.FaultedFence == 40 && w.FaultStatus == STATUS_DEVICE_NOT_READY);
    assert(w.TimerArmed && !w.Lock && device.Engines[0].CurrentFence == 40);
    command.SubmissionFenceId = 41;
    assert(Ps4WddmDmaSubmitCommand(&w, &device, &command) == STATUS_SUCCESS);
    assert(w.FaultedFence == 40 && device.Engines[0].CurrentFence == 41 && !w.Lock);

    /* Only the private data of the render path names a mapping, and only for its own buffer. */
    PS4_WDDM_DMA_VIEW view = {.Magic=PS4_WDDM_DMA_VIEW_MAGIC, .Bytes=128, .Phys={0x1000}, .Va=Memory};
    const UCHAR *base;
    BOOLEAN mapped;
    command.Flags.NullRendering = FALSE;
    command.DmaBufferPhysicalAddress.QuadPart = 0x1000;
    command.DmaBufferSubmissionEndOffset = 128;
    assert(!Ps4WddmGetDmaView(&command));
    command.pDmaBufferPrivateData = &view;
    command.DmaBufferPrivateDataSize = sizeof(view) - 1;
    assert(!Ps4WddmGetDmaView(&command));
    command.DmaBufferPrivateDataSize = sizeof(view);
    assert(Ps4WddmGetDmaView(&command) == Memory);
    command.DmaBufferVirtualAddress = 0x100000;
    assert(!Ps4WddmGetDmaView(&command));
    command.DmaBufferVirtualAddress = 0;
    command.DmaBufferSubmissionEndOffset = 129;
    assert(!Ps4WddmGetDmaView(&command));
    command.DmaBufferSubmissionEndOffset = 128;
    view.Phys.QuadPart++;
    assert(!Ps4WddmGetDmaView(&command));
    view.Phys.QuadPart--;
    view.Magic = 0;
    assert(!Ps4WddmGetDmaView(&command));

    /* A known mapping costs nothing; otherwise only the range is mapped. */
    assert(Ps4WddmMapDmaBuffer(&w, view.Phys, Memory, 64, 128, &base, &mapped));
    assert(base == Memory && !mapped && !MappedBytes);
    Ps4WddmUnmapDmaBuffer(base, 64, 128, mapped);
    assert(Ps4WddmMapDmaBuffer(&w, view.Phys, NULL, 64, 128, &base, &mapped));
    assert(base == Memory && mapped && MappedPhys == 0x1040 && MappedBytes == 64);
    Ps4WddmUnmapDmaBuffer(base, 64, 128, mapped);
    assert(!MappedBytes && !Ps4WddmMapDmaBuffer(&w, view.Phys, Memory, 64, 64, &base, &mapped));
    return 0;
}
"""
with tempfile.TemporaryDirectory() as temp:
    source = Path(temp) / "submit-admission.c"
    executable = source.with_suffix("")
    source.write_text(submit_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                    str(source), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)

    llvm_mc, llvm_objcopy = shutil.which("llvm-mc"), shutil.which("llvm-objcopy")
    if llvm_mc and llvm_objcopy:
        obj, binary = Path(temp) / "vs-so.o", Path(temp) / "vs-so.bin"
        assembly = Path(__file__).with_name("vs-so-probe.s")
        subprocess.run([llvm_mc, "-triple=amdgcn--", "-mcpu=bonaire", "-filetype=obj",
                        str(assembly), "-o", str(obj)], check=True)
        subprocess.run([llvm_objcopy, "-O", "binary", "--only-section=.text", str(obj), str(binary)], check=True)
        shader = re.search(r"static const ULONG Ps4GcnVsSoProbe\[\] =\n\{(.*?)\n\};", shaders, re.DOTALL)
        if not shader:
            raise RuntimeError("Could not extract the embedded VS stream-output probe")
        words = [int(word, 16) for word in re.findall(r"0x([0-9a-fA-F]{8})UL", shader[1])]
        if struct.pack(f"<{len(words)}I", *words) != binary.read_bytes():
            raise RuntimeError("Embedded VS stream-output probe differs from assembled Bonaire ISA")
        print(f"PASS: VS stream-output probe matches {len(words)} assembled Bonaire DWORDs")
    else:
        print("SKIP: llvm-mc or llvm-objcopy unavailable for VS stream-output ISA verification")
