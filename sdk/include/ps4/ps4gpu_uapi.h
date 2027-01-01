/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared kernel/user-mode WDDM D3DKMTEscape UAPI contract for
 *              PS4 AMD Liverpool/Gladius (GFX7/CIK) hardware acceleration
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ps4/ps4_wddm_3d.h>
#include <ps4/ps4uvd_h264.h>

#define PS4GPU_ESCAPE_MAGIC          0x50533447UL /* "PS4G" */
#define PS4GPU_ESCAPE_ABI_VERSION    3UL

#define PS4GPU_UMD_PRIVATE_MAGIC     0x50554D44UL /* "PUMD" */
#define PS4GPU_UMD_PRIVATE_VERSION   1UL

#define PS4GPU_FL11_HARDWARE_RESOURCE_LIMITS       (1UL << 0)
#define PS4GPU_FL11_HARDWARE_SHADER_MODEL_5       (1UL << 1)
#define PS4GPU_FL11_HARDWARE_COMPUTE              (1UL << 2)
#define PS4GPU_FL11_HARDWARE_GEOMETRY_SHADER      (1UL << 3)
#define PS4GPU_FL11_HARDWARE_STREAM_OUTPUT        (1UL << 4)
#define PS4GPU_FL11_HARDWARE_TESSELLATION         (1UL << 5)
#define PS4GPU_FL11_HARDWARE_UAV                  (1UL << 6)
#define PS4GPU_FL11_HARDWARE_FORMATS              (1UL << 7)
#define PS4GPU_FL11_HARDWARE_MSAA                 (1UL << 8)
#define PS4GPU_FL11_HARDWARE_QUERIES              (1UL << 9)
#define PS4GPU_FL11_HARDWARE_PREDICATION          (1UL << 10)
#define PS4GPU_FL11_HARDWARE_REQUIRED_MASK         0x000007FFUL

/* The KMD accepts P43D records with SRV sections (ps4_wddm_3d_ext.h). */
#define PS4GPU_UMD_FEATURE_EXPERIMENTAL_SRV_EXT    (1UL << 0)
/* The DrawAuto probe passed: the KMD accepts P43D v16 records. */
#define PS4GPU_UMD_FEATURE_DRAW_AUTO               (1UL << 1)
#define PS4GPU_UMD_FEATURE_GS_SO                   (1UL << 2)
/* The KMD accepts PS4_3D_DRAW_SO_STATS in P43D v15 records. */
#define PS4GPU_UMD_FEATURE_SO_STATS                (1UL << 3)
/* The tessellation probe passed: the KMD accepts P43D v18 records. */
#define PS4GPU_UMD_FEATURE_TESS                    (1UL << 4)
/* GfxFeatureLevel11Test is set: processes that ask for it get feature level 11_0,
 * which is not qualified (fl11_policy.h). For tests only. */
#define PS4GPU_UMD_FEATURE_FL11_TEST               (1UL << 5)
/* The probe of a GS and of stream output behind the DS passed: the KMD accepts P43D v19
 * and v20 records. */
#define PS4GPU_UMD_FEATURE_TESS_GS                 (1UL << 6)
/* The KMD accepts the scratch section of P43D records and shaders that use it. */
#define PS4GPU_UMD_FEATURE_SHADER_SCRATCH          (1UL << 7)
/* The KMD accepts every Ps4WddmIsMsaaExtendedFormat with 4 samples, and all but the 128-bit
 * ones with 8. */
#define PS4GPU_UMD_FEATURE_MSAA_FORMATS            (1UL << 8)
/* The KMD accepts D24_UNORM_S8_UINT depth with samples. */
#define PS4GPU_UMD_FEATURE_MSAA_D24S8              (1UL << 9)
/* GfxTextureFormats is set: the KMD accepts image SRVs of the PS4_FMT_EXTRA formats. */
#define PS4GPU_UMD_FEATURE_TEXTURE_FORMATS         (1UL << 10)
/* The KMD accepts every Ps4WddmIsMsaaOpaqueFormat with 4 and 8 samples. */
#define PS4GPU_UMD_FEATURE_MSAA_OPAQUE_FORMATS     (1UL << 11)
/* The KMD reads DsvStencilOffset of P43D records, and accepts stencil SRVs of several slices. */
#define PS4GPU_UMD_FEATURE_DEPTH_PLANES            (1UL << 12)
/* GfxDepthMips is set: the KMD accepts PS4_3D_SRV_FLAG_NATIVE_MIPS views of depth and stencil planes. */
#define PS4GPU_UMD_FEATURE_DEPTH_MIPS              (1UL << 13)
/* GfxExperimentalPsUavs is set: the KMD accepts the pixel UAV section of P43D records. */
#define PS4GPU_UMD_FEATURE_PS_UAVS                 (1UL << 14)
/* GfxExperimentalMsaaTargets is set: the KMD accepts P43D records with several multisampled
 * color targets, and array SRVs of every multisampled format, depth and stencil included. */
#define PS4GPU_UMD_FEATURE_MSAA_TARGETS            (1UL << 15)
/* GfxHiZ is set: the KMD accepts PS4_3D_DRAW_HTILE in P43D records. */
#define PS4GPU_UMD_FEATURE_HTILE                   (1UL << 16)

typedef struct _PS4GPU_UMD_PRIVATE_INFO
{
    ULONG Magic;
    ULONG Version;
    ULONG Fl11HardwareRequired;
    ULONG Fl11HardwareQualified;
    ULONG Features;     /* PS4GPU_UMD_FEATURE_*; zero from an older KMD. */
    ULONG Reserved[3];
} PS4GPU_UMD_PRIVATE_INFO, *PPS4GPU_UMD_PRIVATE_INFO;

/* Phase 2 Escape opcodes (v1 compatible) */
#define PS4GPU_ESCAPE_OP_QUERY_INFO      1UL
#define PS4GPU_ESCAPE_OP_BO_CREATE       2UL
#define PS4GPU_ESCAPE_OP_BO_DESTROY      3UL
#define PS4GPU_ESCAPE_OP_BO_RW           4UL
#define PS4GPU_ESCAPE_OP_VM_CREATE       5UL
#define PS4GPU_ESCAPE_OP_VM_DESTROY      6UL
#define PS4GPU_ESCAPE_OP_VM_MAP          7UL
#define PS4GPU_ESCAPE_OP_CS_SUBMIT       8UL
#define PS4GPU_ESCAPE_OP_WAIT_FENCE      9UL
#define PS4GPU_ESCAPE_OP_RUN_SELFTEST    10UL

/* Phase 3 Escape opcodes (v2) */
#define PS4GPU_ESCAPE_OP_QUERY_STATS     11UL
#define PS4GPU_ESCAPE_OP_BLT_2D          12UL
#define PS4GPU_ESCAPE_OP_GFX3D_CLEAR     13UL
#define PS4GPU_ESCAPE_OP_GFX3D_DRAW      14UL
#define PS4GPU_ESCAPE_OP_GFX3D_COMPUTE   15UL
#define PS4GPU_ESCAPE_OP_GFX3D_TEST      16UL
#define PS4GPU_ESCAPE_OP_PRESENT_BO      17UL
#define PS4GPU_ESCAPE_OP_BO_RW_LARGE     18UL
#define PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO   19UL
#define PS4GPU_ESCAPE_OP_BO_MAP          20UL
#define PS4GPU_ESCAPE_OP_BO_UNMAP        21UL
#define PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX 22UL
#define PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX2 23UL
#define PS4GPU_ESCAPE_OP_GFX3D_PROG_DRAW  24UL
#define PS4GPU_ESCAPE_OP_QUERY_ACTIVITY  25UL
#define PS4GPU_ESCAPE_OP_GFX3D_PROG_MRT   26UL
#define PS4GPU_ESCAPE_OP_UVD_H264_FRAME   27UL
#define PS4GPU_ESCAPE_OP_UVD_H264_RESERVE 28UL
#define PS4GPU_ESCAPE_OP_UVD_H264_RELEASE 29UL
#define PS4GPU_ESCAPE_OP_QUERY_GART      30UL
#define PS4GPU_ESCAPE_OP_QUERY_WDDM_STATE 31UL
#define PS4GPU_ESCAPE_OP_ARM_PREEMPT_PROBE 32UL
#define PS4GPU_ESCAPE_OP_QUERY_VIDEO_CAPS 33UL
#define PS4GPU_ESCAPE_OP_QUERY_WDDM_TIMES 34UL
#define PS4GPU_ESCAPE_OP_QUERY_WDDM_COUNTS 35UL
/* Escape numbers 34-37 are reserved (removed VCE encoder, docs/ps4-gpu/vce.md). */

/* Capability flags reported in PS4GPU_ESCAPE_QUERY_INFO.Caps */
#define PS4GPU_CAP_DCE8_DISPLAY          (1UL << 0)
#define PS4GPU_CAP_HDMI_BRIDGE           (1UL << 1)
#define PS4GPU_CAP_HW_CURSOR             (1UL << 2)
#define PS4GPU_CAP_GMC7                  (1UL << 3)
#define PS4GPU_CAP_GART                  (1UL << 4)
#define PS4GPU_CAP_GPUVM                 (1UL << 5)
#define PS4GPU_CAP_SDMA0                 (1UL << 6)
#define PS4GPU_CAP_SDMA1                 (1UL << 7)
#define PS4GPU_CAP_GFX7_RING             (1UL << 8)
#define PS4GPU_CAP_COMPUTE_RING          (1UL << 9)
#define PS4GPU_CAP_CLK_UNLOCKED          (1UL << 10)
#define PS4GPU_CAP_SDMA_SELFTEST_OK      (1UL << 11)
#define PS4GPU_CAP_GFX_SELFTEST_OK       (1UL << 12)
/* Phase 3 capability bits */
#define PS4GPU_CAP_IH_INTERRUPTS         (1UL << 13)
#define PS4GPU_CAP_HW_2D_BLT             (1UL << 14)
#define PS4GPU_CAP_GFX3D_PIPELINE        (1UL << 15)
#define PS4GPU_CAP_GFX3D_TEST_OK         (1UL << 16)
#define PS4GPU_CAP_COMPUTE_TEST_OK       (1UL << 17)
#define PS4GPU_CAP_VSYNC_PRESENT         (1UL << 18)
#define PS4GPU_CAP_USER_BO_MAP           (1UL << 19)
#define PS4GPU_CAP_ASYNC_PRESENT         (1UL << 20)
#define PS4GPU_CAP_GPU_MVP               (1UL << 21)
#define PS4GPU_CAP_GFX3D_VIEWPORT_SCISSOR (1UL << 22)
#define PS4GPU_CAP_GFX3D_PROG_DRAW       (1UL << 23)
#define PS4GPU_CAP_GFX3D_OCCLUSION       (1UL << 24)
#define PS4GPU_CAP_GFX3D_PROVOKING_VERTEX (1UL << 25)
#define PS4GPU_CAP_GFX3D_MRT             (1UL << 26)
#define PS4GPU_CAP_GFX3D_NATIVE_MIP2D    (1UL << 27)
#define PS4GPU_CAP_GFX3D_CONSTANT_ALPHA  (1UL << 28)
#define PS4GPU_CAP_GFX3D_PIPELINE_STATS  (1UL << 29)
#define PS4GPU_CAP_GFX3D_RESOURCE_MINLOD (1UL << 30) /* Opt-in color Texture2D qualification. */
#define PS4GPU_CAP_UVD_H264               (1UL << 31)

/* QUERY_INFO response only: extended capabilities in Header.Reserved. */
#define PS4GPU_INFO_PREDICATED_DRAW_DISPATCH 1UL
#define PS4GPU_INFO_PREDICATED_CLEAR         2UL
#define PS4GPU_INFO_PREDICATED_COPY          4UL
#define PS4GPU_INFO_MSAA_RGBA8               8UL
#define PS4GPU_INFO_MSAA_RGBA8_COPY          16UL
#define PS4GPU_INFO_MSAA_RGBA8_LOAD          32UL
#define PS4GPU_INFO_MSAA_DEPTH              64UL
#define PS4GPU_INFO_MSAA_BGRA8              128UL
#define PS4GPU_INFO_MSAA_PER_SAMPLE         256UL
#define PS4GPU_INFO_MSAA_COVERAGE           512UL
#define PS4GPU_INFO_MSAA_DEPTH_COPY        1024UL
#define PS4GPU_INFO_MSAA_PACKED_COLOR      2048UL
#define PS4GPU_INFO_MSAA_COLOR64           4096UL
#define PS4GPU_INFO_MSAA_COLOR128          8192UL
#define PS4GPU_INFO_MSAA_COLOR_NARROW      16384UL
#define PS4GPU_INFO_MSAA_CENTER            32768UL
#define PS4GPU_INFO_MSAA_PREDICATED_RESOLVE 65536UL
#define PS4GPU_INFO_MSAA_DEPTH_SRV          (1UL << 17)
#define PS4GPU_INFO_MSAA_RGBA8_SRGB         (1UL << 18)
#define PS4GPU_INFO_PRIVATE_VS_SRVS         (1UL << 19) /* Qualified P43D v7 handshake, not D3D caps. */
#define PS4GPU_INFO_MSAA_RGBA8_INTEGER      (1UL << 20)
#define PS4GPU_INFO_MSAA_D16_SRV            (1UL << 21)
#define PS4GPU_INFO_PRIVATE_SO_SLOT0        (1UL << 22) /* Qualified P43D v8 handshake, not D3D caps. */
#define PS4GPU_INFO_PRIVATE_POINT_GS        (1UL << 23) /* Qualified P43D v11 point GS. */
/* Bits 25 and 28 announced pixel UAVs in P43D v10 records. */
#define PS4GPU_INFO_MSAA_D32S8_SRVS         (1UL << 26)
#define PS4GPU_INFO_EXPERIMENTAL_MSAA_ARRAY (1UL << 27) /* Private slice-SRV opt-in, not qualification. */
#define PS4GPU_INFO_UVD_H264_HD              (1UL << 29) /* Live reservations up to 1920x1088. */
#define PS4GPU_INFO_PRIVATE_SO_SLOTS         (1UL << 30) /* Qualified P43D v13 four-slot SO. */
#define PS4GPU_INFO_PRIVATE_GEOMETRY_GS     (1UL << 31) /* Qualified P43D v14 line/triangle GS. */

#define PS4GPU_VIDEO_CODEC_H264              (1UL << 0)
#define PS4GPU_VIDEO_FORMAT_NV12             (1UL << 0)
#define PS4GPU_VIDEO_STATE_ENABLED           (1UL << 0)
#define PS4GPU_VIDEO_STATE_EXPERIMENTAL      (1UL << 1)
#define PS4GPU_VIDEO_STATE_DMA_UNPROVEN      (1UL << 2)
#define PS4GPU_VIDEO_STATE_RECOVERY_REQUIRED  (1UL << 3)
#define PS4GPU_VIDEO_STATE_FIRMWARE_PINNED    (1UL << 4)
#define PS4GPU_VIDEO_STATE_LEGAL_CONSENT      (1UL << 5)
#define PS4GPU_VIDEO_STATE_HARDWARE_QUALIFIED (1UL << 6)
#define PS4GPU_VIDEO_STATE_HARDWARE_ACTIVE    (1UL << 7)

/* Private programmable-draw SRV flag. Not a regular WDDM command flag. */
#define PS4GPU_SRV_NATIVE_MIP2D          (1UL << 6)

/* Buffer object domains */
#define PS4GPU_BO_DOMAIN_VRAM            1UL
#define PS4GPU_BO_DOMAIN_GTT             2UL

/* Buffer object flags */
#define PS4GPU_BO_FLAG_CPU_ACCESS        (1UL << 0)
#define PS4GPU_BO_FLAG_WRITE_COMBINED    (1UL << 1)
#define PS4GPU_BO_FLAG_ZERO_INIT         (1UL << 2)

/* GPUVM mapping flags */
#define PS4GPU_VM_FLAG_READABLE          (1UL << 0)
#define PS4GPU_VM_FLAG_WRITEABLE         (1UL << 1)
#define PS4GPU_VM_FLAG_EXECUTABLE        (1UL << 2)
#define PS4GPU_VM_FLAG_UNMAP             (1UL << 31)

/* Hardware ring identifiers */
#define PS4GPU_RING_GFX                  0UL
#define PS4GPU_RING_SDMA0                1UL
#define PS4GPU_RING_COMPUTE              2UL

/* Phase 3 2D blit operations */
#define PS4GPU_BLT_OP_COPY_LINEAR        1UL
#define PS4GPU_BLT_OP_COPY_2D            2UL
#define PS4GPU_BLT_OP_FILL               3UL

/* Phase 3 GFX3D draw flags and limits */
#define PS4GPU_GFX3D_MAX_VERTICES        64UL
#define PS4GPU_GFX3D_MAX_BO_VERTICES     65536UL
#define PS4GPU_BO_RW_LARGE_MAX_BYTES     (256UL * 1024UL)
#define PS4GPU_DRAW_FLAG_CLEAR_FIRST     (1UL << 0)
#define PS4GPU_DRAW_FLAG_ALPHA_BLEND     (1UL << 1)
#define PS4GPU_DRAW_FLAG_TEXTURED        (1UL << 2)
#define PS4GPU_DRAW_FLAG_TRIANGLE_STRIP  (1UL << 3)
#define PS4GPU_DRAW_FLAG_WAIT_IDLE       (1UL << 4)
#define PS4GPU_DRAW_FLAG_USE_MVP         (1UL << 5)
#define PS4GPU_DRAW_FLAG_Y_UP            (1UL << 6)  /* NDC +Y maps to higher memory row (OpenGL FBO bottom-up) */
#define PS4GPU_DRAW_FLAG_VIEWPORT        (1UL << 7)  /* Use explicit ViewportX/Y/Width/Height (memory coords) */
#define PS4GPU_DRAW_FLAG_SCISSOR         (1UL << 8)  /* Use explicit ScissorX/Y/Width/Height (memory coords) */
#define PS4GPU_DRAW_FLAG_COLOR_MASK      (1UL << 9)  /* Apply ColorMask bitmask (bits 0..3 = R,G,B,A) */
#define PS4GPU_DRAW_FLAG_TEX_NEAREST     (1UL << 10) /* Point sampling instead of bilinear */
#define PS4GPU_DRAW_FLAG_TEX_REPEAT      (1UL << 11) /* Wrap/repeat texture addressing instead of clamp */
#define PS4GPU_DRAW_FLAG_CLEAR_ONLY      (1UL << 12) /* Emit only scissored/full clear pass (VertexCount may be 0) */

/* Phase 3 Present flags */
#define PS4GPU_PRESENT_FLAG_WAIT_VBLANK  (1UL << 0)
#define PS4GPU_PRESENT_FLAG_ASYNC        (1UL << 1)

typedef struct _PS4GPU_ESCAPE_HEADER
{
    ULONG Magic;
    ULONG Op;
    ULONG Size;
    ULONG AbiVersion;
    LONG  Status;       /* NTSTATUS returned by KMD */
    ULONG Reserved;
} PS4GPU_ESCAPE_HEADER, *PPS4GPU_ESCAPE_HEADER;

typedef struct _PS4GPU_ESCAPE_UVD_H264_FRAME
{
    PS4GPU_ESCAPE_HEADER Header;
    PS4_UVD_H264_FRAME_TRANSFER Frame;
} PS4GPU_ESCAPE_UVD_H264_FRAME;

/* A reservation is CPU-only and does not imply that hardware can decode. */
typedef struct _PS4GPU_ESCAPE_UVD_H264_SESSION
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG Session;
    ULONG CodedWidth, CodedHeight;
    ULONG MaxBitstreamBytes;
} PS4GPU_ESCAPE_UVD_H264_SESSION;

typedef struct _PS4GPU_ESCAPE_QUERY_INFO
{
    PS4GPU_ESCAPE_HEADER Header;
    USHORT PciVendorId;
    USHORT PciDeviceId;
    ULONG  Caps;
    ULONG  SclkMhz;
    ULONG  ExperimentalTimestampHz; /* Previously reserved, zero disables WDDM GPU timestamps. */
    ULONGLONG VramPhysBase;
    ULONGLONG VramMcBase;
    ULONGLONG VramTotalBytes;
    ULONGLONG VramFreeBytes;
    ULONGLONG GartMcBase;
    ULONGLONG GartSizeBytes;
    ULONG  ScreenWidth;
    ULONG  ScreenHeight;
    ULONG  ScreenPitch;
    ULONG  GbAddrConfig;
    ULONG  NumShaderEngines;
    ULONG  NumShPerSe;
    ULONG  MaxCuPerSh;
    ULONG  ActiveCuCount;
    ULONG  NumRbPipes;
    ULONG  EnabledRbMask;
    ULONG  TileModeArray[32];
    ULONG  MacroTileModeArray[16];
    LONG   HwInitStatus;
    LONG   SdmaTestStatus;
    LONG   GfxTestStatus;
    ULONG  GfxTestSentinel;
    ULONGLONG SdmaCompletedFence;
    ULONGLONG GfxCompletedFence;
    ULONGLONG ComputeCompletedFence;
} PS4GPU_ESCAPE_QUERY_INFO, *PPS4GPU_ESCAPE_QUERY_INFO;

typedef struct _PS4GPU_ESCAPE_QUERY_VIDEO_CAPS
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG CodecCaps;
    ULONG FormatCaps;
    ULONG MaxWidth;
    ULONG MaxHeight;
    ULONG MaxActiveSessions;
    ULONG ActiveSessions;
    ULONG StateFlags;
    ULONG DmaState;
    ULONG FirmwareVersion;
    ULONG DpbBytes1080p;
    ULONG MaxBitstreamBytes;
    ULONG EncodeMaxWidth;           /* Encode* are zero: there is no encoder. */
    ULONG EncodeMaxHeight;
    ULONG EncodeMaxActiveSessions;
    ULONG EncodeActiveSessions;
    ULONG EncodeStateFlags;
    ULONG EncodeDmaState;
    ULONG EncodeFirmwareVersion;
    ULONG EncodeMaxBitstreamBytes;
    ULONG Reserved[8];
} PS4GPU_ESCAPE_QUERY_VIDEO_CAPS, *PPS4GPU_ESCAPE_QUERY_VIDEO_CAPS;

typedef struct _PS4GPU_ESCAPE_BO_CREATE
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONGLONG Size;
    ULONGLONG Alignment;
    ULONG  Domain;          /* PS4GPU_BO_DOMAIN_* */
    ULONG  Flags;           /* PS4GPU_BO_FLAG_* */
    /* Outputs */
    ULONG  BoHandle;
    ULONG  Reserved0;
    ULONGLONG GpuMcAddr;    /* Direct MC address (VRAM or GART) */
    ULONGLONG ActualSize;
} PS4GPU_ESCAPE_BO_CREATE, *PPS4GPU_ESCAPE_BO_CREATE;

typedef struct _PS4GPU_ESCAPE_BO_DESTROY
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  BoHandle;
    ULONG  Reserved0;
} PS4GPU_ESCAPE_BO_DESTROY, *PPS4GPU_ESCAPE_BO_DESTROY;

typedef struct _PS4GPU_ESCAPE_BO_RW
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  BoHandle;
    ULONG  IsWrite;         /* 0 = read BO -> Data, 1 = write Data -> BO */
    ULONGLONG Offset;
    ULONG  Length;          /* <= 4096 bytes inline payload */
    ULONG  Reserved0;
    UCHAR  Data[4096];
} PS4GPU_ESCAPE_BO_RW, *PPS4GPU_ESCAPE_BO_RW;

typedef struct _PS4GPU_ESCAPE_VM_CREATE
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  VmId;            /* Output: 1..15 */
    ULONG  Reserved0;
} PS4GPU_ESCAPE_VM_CREATE, *PPS4GPU_ESCAPE_VM_CREATE;

typedef struct _PS4GPU_ESCAPE_VM_DESTROY
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  VmId;
    ULONG  Reserved0;
} PS4GPU_ESCAPE_VM_DESTROY, *PPS4GPU_ESCAPE_VM_DESTROY;

typedef struct _PS4GPU_ESCAPE_VM_MAP
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  VmId;            /* 1..15 */
    ULONG  BoHandle;        /* 0 allowed on UNMAP */
    ULONGLONG GpuVa;        /* Page-aligned GPU virtual address */
    ULONGLONG BoOffset;     /* Page-aligned offset inside BO */
    ULONGLONG Size;         /* Page-aligned mapping size */
    ULONG  Flags;           /* PS4GPU_VM_FLAG_* */
    ULONG  Reserved0;
} PS4GPU_ESCAPE_VM_MAP, *PPS4GPU_ESCAPE_VM_MAP;

typedef struct _PS4GPU_ESCAPE_CS_SUBMIT
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  Ring;            /* PS4GPU_RING_* */
    ULONG  VmId;            /* 0 for kernel GART/VRAM, 1..15 for GPUVM */
    ULONGLONG IbGpuAddr;    /* 4-byte aligned GPU MC/VA address of IB */
    ULONG  IbDwords;        /* Number of DWORDs in IB */
    ULONG  Flags;
    /* Output */
    ULONGLONG Fence;
} PS4GPU_ESCAPE_CS_SUBMIT, *PPS4GPU_ESCAPE_CS_SUBMIT;

typedef struct _PS4GPU_ESCAPE_WAIT_FENCE
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  Ring;            /* PS4GPU_RING_* */
    ULONG  TimeoutMs;       /* Clamped to 5000 ms */
    ULONGLONG Fence;
    /* Output */
    ULONGLONG CompletedFence;
} PS4GPU_ESCAPE_WAIT_FENCE, *PPS4GPU_ESCAPE_WAIT_FENCE;

typedef struct _PS4GPU_ESCAPE_RUN_SELFTEST
{
    PS4GPU_ESCAPE_HEADER Header;
    LONG   SdmaStatus;
    LONG   GfxStatus;
    ULONG  SdmaDurationUs;
    ULONG  GfxDurationUs;
    ULONG  SdmaVerifyWord;
    ULONG  GfxSentinel;
    ULONGLONG SdmaFence;
    ULONGLONG GfxFence;
} PS4GPU_ESCAPE_RUN_SELFTEST, *PPS4GPU_ESCAPE_RUN_SELFTEST;

/* =========================================================================
 * Phase 3 Structures (ABI v2)
 * ========================================================================= */

typedef struct _PS4GPU_VERTEX
{
    float X;
    float Y;
    float Z;
    float W;
    float R;
    float G;
    float B;
    float A;
    float U;
    float V;
    ULONG Pad0;
    ULONG Pad1;
} PS4GPU_VERTEX, *PPS4GPU_VERTEX;

typedef struct _PS4GPU_ESCAPE_QUERY_STATS
{
    PS4GPU_ESCAPE_HEADER Header;
    /* IH v2.4 interrupt telemetry */
    ULONG  IhReady;
    ULONG  IhActive;
    ULONGLONG IrqTotalCount;
    ULONGLONG IrqGfxEopCount;
    ULONGLONG IrqComputeEopCount;
    ULONGLONG IrqSdmaCount;
    ULONGLONG IrqVblankCount;
    ULONGLONG IrqVmFaultCount;
    ULONGLONG LastVmFaultAddr;
    ULONG  LastVmFaultStatus;
    ULONG  Reserved0;
    /* 2D sDMA desktop accelerator telemetry */
    ULONG  Hw2dEnabled;
    ULONG  Hw2dFallbackDisabled;
    ULONGLONG Hw2dPresentCalls;
    ULONGLONG Hw2dPresentRects;
    ULONGLONG Hw2dBlitOps;
    ULONGLONG Hw2dFillOps;
    ULONGLONG Hw2dBytesTransferred;
    ULONGLONG Hw2dCpuFallbacks;
    /* GFX7 3D + Compute telemetry */
    ULONG  Gfx3dReady;
    LONG   Gfx3dTestStatus;
    LONG   ComputeTestStatus;
    ULONG  Reserved1;
    ULONGLONG Gfx3dDrawCount;
    ULONGLONG Gfx3dClearCount;
    ULONGLONG Gfx3dComputeCount;
    ULONG  Gfx3dTestCornerPixel;
    ULONG  Gfx3dTestCenterPixel;
} PS4GPU_ESCAPE_QUERY_STATS, *PPS4GPU_ESCAPE_QUERY_STATS;

#define PS4GPU_ACTIVITY_GFX_COMPLEX      (1UL << 0)
#define PS4GPU_ACTIVITY_SDMA0            (1UL << 1)
#define PS4GPU_ACTIVITY_SDMA1            (1UL << 2)

typedef struct _PS4GPU_ESCAPE_QUERY_ACTIVITY
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG ValidMask; /* Engines for which a hardware status read was available. */
    ULONG BusyMask;  /* Instantaneous status, not elapsed busy time; subset of ValidMask. */
} PS4GPU_ESCAPE_QUERY_ACTIVITY, *PPS4GPU_ESCAPE_QUERY_ACTIVITY;

/* PS4GPU_ESCAPE_QUERY_WDDM_STATE.StateFlags */
#define PS4GPU_WDDM_STATE_INITIALIZED          (1UL << 0)
#define PS4GPU_WDDM_STATE_ENABLED              (1UL << 1)
#define PS4GPU_WDDM_STATE_RESETTING            (1UL << 2)
#define PS4GPU_WDDM_STATE_RESTART_READY        (1UL << 3)
#define PS4GPU_WDDM_STATE_FAULT_REPORTED       (1UL << 4)
#define PS4GPU_WDDM_STATE_SW_HANDOFF           (1UL << 5)
#define PS4GPU_WDDM_STATE_QUARANTINED          (1UL << 6)
#define PS4GPU_WDDM_STATE_WARM_DMA_SEALED      (1UL << 7)
#define PS4GPU_WDDM_STATE_VIDMM_QUALIFIED      (1UL << 8)
#define PS4GPU_WDDM_STATE_VIDMM_CANCELLED      (1UL << 9)
#define PS4GPU_WDDM_STATE_VIDMM_MAP_UNCERTAIN  (1UL << 10)
/* The miniport would refuse the kernel's warm restart request. */
#define PS4GPU_WDDM_STATE_WARM_RESTART_BLOCKED (1UL << 11)

#define PS4GPU_WDDM_STATE_VERSION 3UL

typedef struct _PS4GPU_ESCAPE_QUERY_WDDM_STATE
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG Version;
    ULONG StateFlags;
    ULONG PendingHead;
    ULONG PendingTail;
    ULONG PendingCount;
    ULONG FaultedFence;
    LONG FaultStatus;
    ULONG HeadState;
    ULONG HeadEngine;
    ULONG HeadWddmFence;
    ULONG SwHandoffFence;
    ULONG GfxEngineResets; /* Since version 3. Each can restart the GPU timestamp counter. */
    ULONGLONG HeadHwFence;
    ULONGLONG LastSdmaFence;
    ULONGLONG LastGfxFence;
    ULONGLONG GfxRingNextFence;
    ULONGLONG GfxRingCompletedFence;
    ULONGLONG SdmaNextFence;
    ULONGLONG SdmaCompletedFence;
    ULONGLONG VidMmUnretiredFence;
    ULONG VidMmCompletedDirections;
    ULONG LastVmFaultStatus;
    ULONG LastVmFaultClient;
    ULONG Reserved1;
    ULONGLONG LastVmFaultAddress;
    ULONGLONG VmFaultCount;
    ULONGLONG IhOverflowCount;
    ULONGLONG HwSubmits;
    ULONGLONG QueuedHwPumps;
    ULONGLONG DeferredSoftGpu;
    ULONGLONG VirtualSubmits;
    ULONGLONG WatchdogTicks;
    ULONGLONG DmaFaults;
    ULONGLONG TdrResets;
    ULONGLONG PreemptionRequests;
    ULONGLONG PreemptionsCompleted;
} PS4GPU_ESCAPE_QUERY_WDDM_STATE, *PPS4GPU_ESCAPE_QUERY_WDDM_STATE;

/*
 * Counters of the WDDM queue (GFX ring and sDMA0) of all processes. They start with the
 * first query and only grow, so a client subtracts two queries. The driver sees a
 * completion when it looks, not when it happens: the busy time of the GPU is between
 * GpuBusyUs and GpuBusyUs + GpuUnsureUs.
 */
typedef struct _PS4GPU_ESCAPE_QUERY_WDDM_TIMES
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONGLONG GpuBusyUs;   /* Work was outstanding at both ends of the interval. */
    ULONGLONG GpuUnsureUs; /* The last work completed somewhere in the interval. */
    ULONGLONG GpuStarts;   /* IBs and copies that found the GPU without work. */
    ULONGLONG RenderUs;    /* Checking and patching P43D records in DxgkDdiRender. */
    ULONGLONG EmitUs;      /* Building IBs and copies and writing the rings. */
    ULONGLONG Submits;
    ULONGLONG QueuedAhead; /* Sum over the submissions of those in front of them. */
    ULONGLONG Stalls;      /* Attempts that left work for a later interrupt or timer. */
} PS4GPU_ESCAPE_QUERY_WDDM_TIMES, *PPS4GPU_ESCAPE_QUERY_WDDM_TIMES;

/*
 * More counters of the same queue. They start with the first query of either structure.
 * Each query demands its exact size, so neither may grow: a driver of another version
 * would refuse it. Add an operation instead.
 */
typedef struct _PS4GPU_ESCAPE_QUERY_WDDM_COUNTS
{
    PS4GPU_ESCAPE_HEADER Header;
    /* The causes add up to Stalls of PS4GPU_ESCAPE_QUERY_WDDM_TIMES. */
    ULONGLONG StallsEngine;  /* The next record needs the other engine, which had work. */
    ULONGLONG StallsSlots;   /* The GPU still read the next IB slot. */
    ULONGLONG StallsRing;    /* The GFX or sDMA ring had no room. */
    ULONGLONG StallsStream;  /* Stream output append or DrawAuto behind earlier draws. */
    ULONGLONG StallsOther;   /* The limit of copies in a batch, or records without work. */
    ULONGLONG GfxIbs;
    ULONGLONG GfxFences;     /* Submissions to the GFX ring; each has one fence. */
    ULONGLONG SdmaFences;    /* Batches of copies and empty submissions on sDMA0. */
    ULONGLONG EngineChanges; /* Submissions to another engine than the one before. */
    ULONGLONG EngineWaits;   /* Submissions with a wait for the other engine on the ring. */
    ULONGLONG PresentCopies; /* Frames that sDMA0 copied for the display. */
    ULONGLONG PresentWaitUs; /* CPU time waiting for those copies and the work before them. */
} PS4GPU_ESCAPE_QUERY_WDDM_COUNTS, *PPS4GPU_ESCAPE_QUERY_WDDM_COUNTS;

typedef struct _PS4GPU_ESCAPE_QUERY_GART
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG CapacityPages;
    ULONG UsedPages;
    ULONG LargestFreePages;
    ULONG PeakUsedPages;
    ULONG PeakEndPage; /* Exclusive high-water mark; capacity minus this was never occupied. */
    ULONG FailedFits;  /* Saturating count of valid requests with no contiguous fit. */
} PS4GPU_ESCAPE_QUERY_GART, *PPS4GPU_ESCAPE_QUERY_GART;

typedef struct _PS4GPU_ESCAPE_BLT_2D
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  BltOp;           /* PS4GPU_BLT_OP_* */
    ULONG  DstBoHandle;
    ULONG  SrcBoHandle;     /* Ignored for PS4GPU_BLT_OP_FILL */
    ULONG  FillColor32;     /* Used by PS4GPU_BLT_OP_FILL */
    ULONG  DstPitchBytes;
    ULONG  SrcPitchBytes;
    ULONG  DstX;
    ULONG  DstY;
    ULONG  SrcX;
    ULONG  SrcY;
    ULONG  Width;           /* Pixels for COPY_2D, bytes for COPY_LINEAR/FILL */
    ULONG  Height;          /* Pixels for COPY_2D, ignored for LINEAR */
    ULONG  BytesPerPixel;   /* 4 for 32-bit ARGB */
    ULONG  WaitIdle;        /* Non-zero = wait for sDMA fence before returning */
    ULONGLONG Fence;        /* Output */
} PS4GPU_ESCAPE_BLT_2D, *PPS4GPU_ESCAPE_BLT_2D;

typedef struct _PS4GPU_ESCAPE_GFX3D_CLEAR
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  TargetBoHandle;
    ULONG  Width;
    ULONG  Height;
    ULONG  PitchPixels;     /* In 32-bit pixels (must be >= Width, 64-px aligned preferred) */
    ULONG  ArgbColor;       /* 0xAARRGGBB */
    ULONG  WaitIdle;
    ULONGLONG Fence;        /* Output */
} PS4GPU_ESCAPE_GFX3D_CLEAR, *PPS4GPU_ESCAPE_GFX3D_CLEAR;

typedef struct _PS4GPU_ESCAPE_GFX3D_DRAW
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  TargetBoHandle;
    ULONG  TextureBoHandle; /* Optional: 0 if untextured */
    ULONG  Width;
    ULONG  Height;
    ULONG  PitchPixels;
    ULONG  TextureWidth;
    ULONG  TextureHeight;
    ULONG  TexturePitchPixels;
    ULONG  ClearColorArgb;  /* Used when PS4GPU_DRAW_FLAG_CLEAR_FIRST is set */
    ULONG  Flags;           /* PS4GPU_DRAW_FLAG_* */
    ULONG  VertexCount;     /* 3..PS4GPU_GFX3D_MAX_VERTICES */
    ULONG  Reserved0;
    ULONGLONG Fence;        /* Output */
    ULONG  DurationUs;      /* Output when WAIT_IDLE set */
    ULONG  Reserved1;
    PS4GPU_VERTEX Vertices[PS4GPU_GFX3D_MAX_VERTICES];
} PS4GPU_ESCAPE_GFX3D_DRAW, *PPS4GPU_ESCAPE_GFX3D_DRAW;

typedef struct _PS4GPU_ESCAPE_GFX3D_COMPUTE
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  SrcBoHandle;
    ULONG  DstBoHandle;
    ULONG  ElementCount;    /* Number of 32-bit floats to process */
    ULONG  WaitIdle;
    float  Scale;
    float  Bias;
    ULONGLONG Fence;        /* Output */
    ULONG  DurationUs;      /* Output */
    ULONG  Reserved0;
} PS4GPU_ESCAPE_GFX3D_COMPUTE, *PPS4GPU_ESCAPE_GFX3D_COMPUTE;

typedef struct _PS4GPU_ESCAPE_GFX3D_TEST
{
    PS4GPU_ESCAPE_HEADER Header;
    LONG   RenderStatus;
    LONG   ComputeStatus;
    ULONG  RenderDurationUs;
    ULONG  ComputeDurationUs;
    ULONG  CornerPixelArgb;   /* Expected ~0xFF102040 (clear background) */
    ULONG  CenterPixelArgb;   /* Expected bright interpolated RGB triangle pixel */
    ULONG  ComputeErrors;     /* 0 on exact IEEE-754 match */
    ULONG  ComputeElements;   /* Number of floats verified */
    ULONGLONG RenderFence;
    ULONGLONG ComputeFence;
} PS4GPU_ESCAPE_GFX3D_TEST, *PPS4GPU_ESCAPE_GFX3D_TEST;

typedef struct _PS4GPU_ESCAPE_PRESENT_BO
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  SrcBoHandle;
    ULONG  SrcPitchBytes;
    ULONG  SrcX;
    ULONG  SrcY;
    ULONG  DstX;
    ULONG  DstY;
    ULONG  Width;
    ULONG  Height;
    ULONG  Flags;           /* PS4GPU_PRESENT_FLAG_* */
    ULONG  Reserved0;
    ULONGLONG Fence;        /* Output */
} PS4GPU_ESCAPE_PRESENT_BO, *PPS4GPU_ESCAPE_PRESENT_BO;

/*
 * Variable-length BO read/write up to PS4GPU_BO_RW_LARGE_MAX_BYTES.
 * Caller allocates FIELD_OFFSET(PS4GPU_ESCAPE_BO_RW_LARGE, Data) + Length bytes.
 */
typedef struct _PS4GPU_ESCAPE_BO_RW_LARGE
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  BoHandle;
    ULONG  IsWrite;         /* 0 = read BO -> Data, 1 = write Data -> BO */
    ULONGLONG Offset;
    ULONG  Length;          /* 1..PS4GPU_BO_RW_LARGE_MAX_BYTES */
    ULONG  Reserved0;
    UCHAR  Data[1];
} PS4GPU_ESCAPE_BO_RW_LARGE, *PPS4GPU_ESCAPE_BO_RW_LARGE;

/*
 * Draw arbitrary vertex count (up to PS4GPU_GFX3D_MAX_BO_VERTICES) directly from
 * a user-created BO containing tightly packed PS4GPU_VERTEX records.
 */
typedef struct _PS4GPU_ESCAPE_GFX3D_DRAW_BO
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG  TargetBoHandle;
    ULONG  TargetWidth;
    ULONG  TargetHeight;
    ULONG  TargetPitchPixels;
    ULONG  TextureBoHandle;
    ULONG  TextureWidth;
    ULONG  TextureHeight;
    ULONG  TexturePitchPixels;
    ULONG  VertexBoHandle;
    ULONG  VertexCount;     /* 3..PS4GPU_GFX3D_MAX_BO_VERTICES */
    ULONGLONG VertexBoOffset; /* Byte offset into VertexBoHandle (4-byte aligned) */
    ULONG  ClearColorArgb;  /* Used when PS4GPU_DRAW_FLAG_CLEAR_FIRST is set */
    ULONG  Flags;           /* PS4GPU_DRAW_FLAG_* */
    ULONGLONG Fence;        /* Output */
    ULONG  DurationUs;      /* Output when WAIT_IDLE set */
    ULONG  Reserved0;
} PS4GPU_ESCAPE_GFX3D_DRAW_BO, *PPS4GPU_ESCAPE_GFX3D_DRAW_BO;

/*
 * Map a GTT buffer object directly into the calling process's user-mode
 * virtual address space (zero-copy coherent upload ring).
 */
typedef struct _PS4GPU_ESCAPE_BO_MAP
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG     BoHandle;
    ULONG     Flags;          /* Reserved (0) */
    /* Outputs */
    ULONGLONG UserVa;         /* Process-local user-mode virtual address */
    ULONGLONG MappedSize;     /* Mapped size in bytes */
} PS4GPU_ESCAPE_BO_MAP, *PPS4GPU_ESCAPE_BO_MAP;

/*
 * Unmap a previously user-mapped GTT buffer object.
 */
typedef struct _PS4GPU_ESCAPE_BO_UNMAP
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG     BoHandle;
    ULONG     Reserved0;
} PS4GPU_ESCAPE_BO_UNMAP, *PPS4GPU_ESCAPE_BO_UNMAP;

/*
 * Extended BO-backed 3D draw supporting optional GPU-side 4x4 column-major MVP
 * matrix transform (when PS4GPU_DRAW_FLAG_USE_MVP is set).
 */
typedef struct _PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG     TargetBoHandle;
    ULONG     TargetWidth;
    ULONG     TargetHeight;
    ULONG     TargetPitchPixels;
    ULONG     TextureBoHandle;
    ULONG     TextureWidth;
    ULONG     TextureHeight;
    ULONG     TexturePitchPixels;
    ULONG     VertexBoHandle;
    ULONG     VertexCount;      /* 3..PS4GPU_GFX3D_MAX_BO_VERTICES */
    ULONGLONG VertexBoOffset;   /* Byte offset into VertexBoHandle (4-byte aligned) */
    ULONG     ClearColorArgb;   /* Used when PS4GPU_DRAW_FLAG_CLEAR_FIRST is set */
    ULONG     Flags;            /* PS4GPU_DRAW_FLAG_* */
    float     Mvp[16];          /* Column-major 4x4 MVP matrix (when USE_MVP set) */
    ULONGLONG Fence;            /* Output */
    ULONG     DurationUs;       /* Output when WAIT_IDLE set */
    ULONG     Reserved0;
} PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX, *PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX;

/*
 * Extended BO-backed 3D draw v2: adds hardware viewport, scissor, Y_UP FBO
 * orientation, RGBA color write mask, sampler filter/wrap flags, and
 * scissored clear-only support while keeping op 19/22 ABI intact.
 */
typedef struct _PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG     TargetBoHandle;
    ULONG     TargetWidth;
    ULONG     TargetHeight;
    ULONG     TargetPitchPixels;
    ULONG     TextureBoHandle;
    ULONG     TextureWidth;
    ULONG     TextureHeight;
    ULONG     TexturePitchPixels;
    ULONG     VertexBoHandle;
    ULONG     VertexCount;      /* 0 allowed when CLEAR_ONLY set; else 3..MAX_BO_VERTICES */
    ULONGLONG VertexBoOffset;   /* Byte offset into VertexBoHandle (4-byte aligned) */
    ULONG     ClearColorArgb;   /* Used when CLEAR_FIRST or CLEAR_ONLY is set */
    ULONG     Flags;            /* PS4GPU_DRAW_FLAG_* */
    float     Mvp[16];          /* Column-major 4x4 MVP matrix (when USE_MVP set) */
    LONG      ViewportX;        /* Memory-space viewport origin X (pixels) */
    LONG      ViewportY;        /* Memory-space viewport origin Y (row 0 = top of BO) */
    ULONG     ViewportWidth;    /* Viewport width in pixels */
    ULONG     ViewportHeight;   /* Viewport height in pixels */
    ULONG     ScissorX;         /* Memory-space scissor left X (pixels, clamped) */
    ULONG     ScissorY;         /* Memory-space scissor top Y (row 0 = top of BO) */
    ULONG     ScissorWidth;     /* Scissor width in pixels */
    ULONG     ScissorHeight;    /* Scissor height in pixels */
    ULONG     ColorMask;        /* Bits 0..3 = R,G,B,A write enable (when COLOR_MASK set) */
    ULONG     Reserved0;
    ULONGLONG Fence;            /* Output */
    ULONG     DurationUs;       /* Output when WAIT_IDLE set */
    ULONG     Reserved1;
} PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2, *PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2;

/*
 * Programmable GFX7 3D draw/clear escape (op 24): executes a PS4_WDDM_3D_CMD
 * (OP_DRAW, OP_CLEAR_RTV, OP_CLEAR_DSV) using KMT BO handles while Cmd.*Address
 * fields carry byte offsets within those BOs. Reuses Ps4Gfx3dBuildWddmCmdIb().
 * With PS4_3D_DRAW_OCCLUSION, Cmd.DstAddress selects a result in
 * OcclusionBoHandle. The BO is distinct from the draw inputs and must be
 * zero-initialized so disabled render backends read back as zero.
 */
typedef struct _PS4GPU_ESCAPE_GFX3D_PROG_DRAW
{
    PS4GPU_ESCAPE_HEADER Header;
    ULONG     RtvBoHandle;
    ULONG     DsvBoHandle;
    ULONG     IbBoHandle;
    ULONG     VsCodeBoHandle;
    ULONG     PsCodeBoHandle;
    ULONG     VbBoHandle[PS4_3D_MAX_VBS];
    ULONG     VsCbBoHandle[PS4_3D_MAX_VS_CBS];
    ULONG     PsCbBoHandle[PS4_3D_MAX_PS_CBS];
    ULONG     PsSrvBoHandle[PS4_3D_MAX_PS_SRVS];
    ULONG     WaitIdle;
    ULONG     OcclusionBoHandle;
    ULONGLONG Fence;
    ULONG     DurationUs;
    ULONG     Reserved1;
    PS4_WDDM_3D_CMD Cmd;
} PS4GPU_ESCAPE_GFX3D_PROG_DRAW, *PPS4GPU_ESCAPE_GFX3D_PROG_DRAW;

#define PS4GPU_MRT_MAX_TARGETS 8UL

typedef struct _PS4GPU_MRT_TARGET
{
    ULONGLONG Address;
    ULONG Format; /* PS4_3D_FMT_B8G8R8A8_UNORM or PS4_3D_FMT_B8G8R8X8_UNORM. */
    ULONG Width;
    ULONG Height;
    ULONG PitchBytes;
    ULONG ColorWriteMask;
    ULONG BlendEnable;
} PS4GPU_MRT_TARGET, *PPS4GPU_MRT_TARGET;

/* Op 26 preserves the op 24 payload and adds RTV1..7. The PS export mask
 * describes the executable even when no framebuffer image is bound at a slot. */
typedef struct _PS4GPU_ESCAPE_GFX3D_PROG_MRT
{
    PS4GPU_ESCAPE_GFX3D_PROG_DRAW Draw;
    ULONG PsExportMask;
    ULONG RtvBoHandles[PS4GPU_MRT_MAX_TARGETS - 1UL];
    PS4GPU_MRT_TARGET Rtvs[PS4GPU_MRT_MAX_TARGETS - 1UL]; /* Address is a byte offset in the BO. */
} PS4GPU_ESCAPE_GFX3D_PROG_MRT, *PPS4GPU_ESCAPE_GFX3D_PROG_MRT;
