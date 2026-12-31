/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DXBC SM4/SM5 (SHDR/SHEX) to AMD GCN 1.1 (Sea Islands / CIK /
 *              gfx704 / Bonaire / Liverpool / Gladius) shader compiler API.
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS4_GCN_MAX_INTERP_PARAMS   32
#define PS4_GCN_MAX_INPUT_ELEMENTS  32 /* Limit of feature levels 10_1 and 11_0 */
#define PS4_GCN_MAX_SIG_ENTRIES     32

#define PS4_GCN_COMPILE_FP16_MRT0   1u
#define PS4_GCN_COMPILE_FP16_MRT1   2u
#define PS4_GCN_COMPILE_FP16_MASK   0xffu
#define PS4_GCN_COMPILE_MRT0_ONLY   0x100u
#define PS4_GCN_COMPILE_MRT        0x200u
#define PS4_GCN_COMPILE_VS_PRIMITIVE_ID 0x400u
#define PS4_GCN_COMPILE_RESOURCE_MINLOD 0x800u
#define PS4_GCN_COMPILE_VS_BINDING_MAP 0x1000u
#define PS4_GCN_COMPILE_PS_MSAA4 0x2000u
#define PS4_GCN_COMPILE_PS_MSAA8 0x4000u
#define PS4_GCN_COMPILE_PS_MSAA_CENTER 0x8000u
#define PS4_GCN_COMPILE_VS_POINT_CLIP 0x10000u
/* VS and PS: mip loads of volumes use the mip chain of the descriptor instead of the tables of
 * UsesVolumeMipLoads. Every volume that the shader reads must have such a chain, or one level. */
#define PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS 0x1000000u
#define PS4_GCN_COMPILE_PS_MSAA_MASK (PS4_GCN_COMPILE_PS_MSAA4 | PS4_GCN_COMPILE_PS_MSAA8)
/* VS only: original physical position to destination, 8 x 3 bits and 4 x 2 bits. */
#define PS4_GCN_COMPILE_VS_SRV_SHIFT 32u
#define PS4_GCN_COMPILE_VS_SAMPLER_SHIFT 56u
#define PS4_GCN_COMPILE_VS_BINDING_MASK (UINT64_C(0xffffffff) << PS4_GCN_COMPILE_VS_SRV_SHIFT)
#define PS4_GCN_PARAM_PRIMITIVE_ID 0xfeu
#define PS4_GCN_COMPILE_MRT_SHIFT  16u
#define PS4_GCN_COMPILE_MRT_MASK   (0xffu << PS4_GCN_COMPILE_MRT_SHIFT)
#define PS4_GCN_COMPILE_INTEGER_SHIFT 32u
#define PS4_GCN_COMPILE_INTEGER_MASK (UINT64_C(0xffffff) << PS4_GCN_COMPILE_INTEGER_SHIFT)
enum
{
    PS4_GCN_EXPORT_U8 = 1,
    PS4_GCN_EXPORT_S8,
    PS4_GCN_EXPORT_U16,
    PS4_GCN_EXPORT_S16,
    PS4_GCN_EXPORT_U10A2
};

#define PS4_GCN_LOGICAL_CBS        14u
#define PS4_GCN_LOGICAL_SRVS       128u
#define PS4_GCN_LOGICAL_SAMPLERS   16u
#define PS4_GCN_PHYSICAL_CBS       PS4_GCN_LOGICAL_CBS
#define PS4_GCN_PHYSICAL_SRVS      PS4_GCN_LOGICAL_SRVS
#define PS4_GCN_BASE_SRVS          16u /* Filled first; the P43D base record holds only these. */
#define PS4_GCN_PHYSICAL_SAMPLERS  PS4_GCN_LOGICAL_SAMPLERS
#define PS4_GCN_PHYSICAL_UAVS      8u

enum
{
    PS4_GCN_PS_UAV_UNORM = 1, /* Typed values match DXBC resource return types. */
    PS4_GCN_PS_UAV_SNORM,
    PS4_GCN_PS_UAV_SINT,
    PS4_GCN_PS_UAV_UINT,
    PS4_GCN_PS_UAV_FLOAT,
    PS4_GCN_PS_UAV_RAW,
    PS4_GCN_PS_UAV_STRUCTURED
};

/* The values match DXBC resource dimensions. */
enum
{
    PS4_GCN_UAV_BUFFER = 1,
    PS4_GCN_UAV_TEXTURE1D = 2,
    PS4_GCN_UAV_TEXTURE2D = 3,
    PS4_GCN_UAV_TEXTURE3D = 5,
    PS4_GCN_UAV_TEXTURE1DARRAY = 7,
    PS4_GCN_UAV_TEXTURE2DARRAY = 8
};

#define PS4_GCN_GS_MAX_OUTPUT_SCALARS 1024u
#define PS4_GCN_GS_MAX_RING_SCALARS   4095u /* All streams; keeps the GSVS ring below 128 MB. */

typedef struct PS4_GCN_PS_UAV
{
    uint16_t Stride;
    uint8_t Type;   /* PS4_GCN_PS_UAV_*, 0 without a declaration. */
    uint8_t Dim;    /* PS4_GCN_UAV_* */
    uint8_t Atomic; /* An atomic operation uses the typed view. */
} PS4_GCN_PS_UAV;
#define PS4_GCN_UNUSED_BINDING     0xffu

typedef enum _PS4_GCN_STAGE
{
    PS4_GCN_STAGE_PS = 0,
    PS4_GCN_STAGE_VS = 1,
    PS4_GCN_STAGE_CS = 2,
    PS4_GCN_STAGE_GS = 3,
    PS4_GCN_STAGE_ES = 4,
    PS4_GCN_STAGE_GS_COPY_VS = 5,
    PS4_GCN_STAGE_HS = 6,
    PS4_GCN_STAGE_DS = 7,
    PS4_GCN_STAGE_LS = 8 /* Vertex shader that feeds a hull shader. */
} PS4_GCN_STAGE;

#define PS4_GCN_PATCH_CONSTANT_REGISTERS 32u

/* Raw DXBC metadata for the experimental GS and tessellation packet builders.
 * Values retain D3D token conventions until mapped to the hardware registers. */
typedef struct _PS4_GCN_ADVANCED_STAGE_INFO
{
    uint32_t ShaderType; /* DXBC program type: GS=2, HS=3, DS=4 */
    uint32_t GsInputPrimitive, GsOutputTopology, GsMaxVertices, GsInstances;
    uint32_t GsStreamMask; /* Declared output streams; bit 0 without dcl_stream. */
    uint32_t InputControlPoints, OutputControlPoints; /* DS can explicitly declare no control-point inputs. */
    uint32_t TessDomain, TessPartitioning, TessOutputPrimitive;
    /* Four-bit masks indexed by DXBC register: HS writes or DS inputs. */
    uint8_t PatchConstantMask[PS4_GCN_PATCH_CONSTANT_REGISTERS];
    /* Four-bit masks of the control-point inputs, by register: the VS outputs
     * that any HS phase reads, or the HS outputs that the DS reads. */
    uint8_t ControlPointMask[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t HasControlPointPhase; /* Zero: the HS copies its input control points. */
    uint8_t ControlPointOutputMask[PS4_GCN_MAX_SIG_ENTRIES]; /* HS control-point phase. */
    uint8_t OutputPointReadMask[PS4_GCN_MAX_SIG_ENTRIES]; /* vocp in the HS fork and join phases. */
    uint32_t UsesPrimitiveId; /* HS or DS reads vPrim. */
} PS4_GCN_ADVANCED_STAGE_INFO;

int Ps4GcnReadAdvancedStageInfo(const uint32_t *Tokens, uint32_t Dwords, PS4_GCN_ADVANCED_STAGE_INFO *Out);
int Ps4GcnTessStagesMatch(const PS4_GCN_ADVANCED_STAGE_INFO *Hs, const PS4_GCN_ADVANCED_STAGE_INFO *Ds);

#define PS4_GCN_SO_SLOTS          4u
#define PS4_GCN_SO_STREAMS        4u
#define PS4_GCN_SO_STREAM_DWORDS  128u
#define PS4_GCN_SO_MAX_ENTRIES    (PS4_GCN_SO_STREAMS * PS4_GCN_SO_STREAM_DWORDS)
#define PS4_GCN_SO_GAP_REGISTER   UINT32_MAX

/* Internal representation of D3D11 SO declaration fields. */
typedef struct _PS4_GCN_SO_ENTRY
{
    uint32_t Stream, OutputSlot, Register, RegisterMask;
} PS4_GCN_SO_ENTRY;

typedef struct _PS4_GCN_SO_LAYOUT
{
    uint16_t EntryOffsets[PS4_GCN_SO_MAX_ENTRIES]; /* Destination DWORD offset per declaration entry. */
    uint16_t SlotDwords[PS4_GCN_SO_SLOTS];         /* Footprint, including holes; not the binding stride. */
    uint8_t SlotStreams[PS4_GCN_SO_SLOTS];         /* Meaningful only for slots with nonzero footprint. */
} PS4_GCN_SO_LAYOUT;

/* Private VS variant only: byte offset from the table pointer in s[0:1].
 * The draw must supply a raw writable, bounds-checked GFX7 V# here. */
#define PS4_GCN_VS_SO_DESC_OFFSET 0xa0u
#define PS4_GCN_VS_SO_SLOTS_DESC_OFFSET 0x250u

/* Preserves declaration order within each slot; leaves Out unchanged on error. */
int Ps4GcnBuildSoLayout(const PS4_GCN_SO_ENTRY *Entries, uint32_t Count, PS4_GCN_SO_LAYOUT *Out);

typedef enum _PS4_GCN_SO_CURSOR_MODE
{
    PS4_GCN_SO_UNBOUND,
    PS4_GCN_SO_EXPLICIT,
    PS4_GCN_SO_APPEND
} PS4_GCN_SO_CURSOR_MODE;

typedef struct _PS4_GCN_SO_TARGET
{
    PS4_GCN_SO_CURSOR_MODE Mode;
    uint32_t SizeDwords;
    uint32_t StartDwords; /* Only valid for EXPLICIT. */
} PS4_GCN_SO_TARGET;

/* BufferBytes == 0 denotes an unbound slot. EXPLICIT supplies a DWORD
 * immediate; APPEND selects a memory restore of the selected allocation's
 * GPU cursor, which holds bytes, not the previous slot's immediate.
 * Does not modify Out on failure. */
int Ps4GcnPlanSoTarget(uint32_t BufferBytes, uint32_t ByteOffset, PS4_GCN_SO_TARGET *Out);

typedef struct _PS4_GCN_SO_COMPONENT
{
    uint8_t Register, Component, OutputSlot, Stream;
    uint16_t OffsetDwords;
} PS4_GCN_SO_COMPONENT;

typedef struct _PS4_GCN_SO_SLOT0_DECL
{
    uint16_t StrideBytes, FootprintDwords, ComponentCount;
    PS4_GCN_SO_COMPONENT Components[PS4_GCN_SO_STREAM_DWORDS];
} PS4_GCN_SO_SLOT0_DECL;

typedef struct _PS4_GCN_SO_DECL
{
    uint16_t StrideBytes[PS4_GCN_SO_SLOTS];
    uint16_t FootprintDwords[PS4_GCN_SO_SLOTS];
    uint8_t SlotStreams[PS4_GCN_SO_SLOTS];
    uint16_t ComponentCount;
    PS4_GCN_SO_COMPONENT Components[PS4_GCN_SO_MAX_ENTRIES];
} PS4_GCN_SO_DECL;

/* Owns the normalized component list; no DDI declaration pointers survive.
 * Source masks are checked against the actual shader separately. */
int Ps4GcnBuildSoSlot0Decl(const PS4_GCN_SO_ENTRY *Entries, uint32_t Count, uint32_t StrideBytes,
                         PS4_GCN_SO_SLOT0_DECL *Out);
int Ps4GcnBuildSoDecl(const PS4_GCN_SO_ENTRY *Entries, uint32_t Count,
                     const uint32_t *StrideBytes, uint32_t StrideCount, PS4_GCN_SO_DECL *Out);

/* System value enum matching D3D10_SB_NAME / D3D10DDI_SYSTEM_VALUE */
typedef enum _PS4_GCN_SYSVAL
{
    PS4_SV_UNDEFINED        = 0,
    PS4_SV_POSITION         = 1,
    PS4_SV_CLIP_DISTANCE    = 2,
    PS4_SV_CULL_DISTANCE    = 3,
    PS4_SV_RENDERTARGET_IDX = 4,
    PS4_SV_VIEWPORT_IDX     = 5,
    PS4_SV_VERTEX_ID        = 6,
    PS4_SV_PRIMITIVE_ID     = 7,
    PS4_SV_INSTANCE_ID      = 8,
    PS4_SV_IS_FRONT_FACE    = 9,
    PS4_SV_SAMPLE_INDEX     = 10,
    PS4_SV_TARGET           = 64
} PS4_GCN_SYSVAL;

typedef struct _PS4_GCN_SIG_ENTRY
{
    uint32_t SystemValue;       /* PS4_GCN_SYSVAL (0 for user semantics) */
    uint32_t Register;          /* Shader v#/o# register index */
    uint32_t Mask;              /* Component mask [3:0] = xyzw */
    uint32_t SemanticIndex;     /* Semantic index (from DDI SgnIdx / ISGN) */
    uint32_t InterpolationMode; /* 0=default/linear, 1=constant/flat, 4=noperspective */
} PS4_GCN_SIG_ENTRY;

#define PS4_GCN_LINKAGE_NAME_BYTES 64u

typedef struct _PS4_GCN_LINKAGE_ENTRY
{
    uint32_t Register, Index, Mask, ComponentType;
    char Name[PS4_GCN_LINKAGE_NAME_BYTES];
} PS4_GCN_LINKAGE_ENTRY;

typedef struct _PS4_GCN_LINKAGE_SIGNATURE
{
    uint32_t Valid, Count;
    PS4_GCN_LINKAGE_ENTRY Entries[PS4_GCN_MAX_SIG_ENTRIES];
} PS4_GCN_LINKAGE_SIGNATURE;

int Ps4GcnReadLinkageSignature(const uint8_t *Chunk, uint32_t Size, uint32_t Tag,
                              PS4_GCN_STAGE Stage, PS4_GCN_LINKAGE_SIGNATURE *Out);
int Ps4GcnReadDxbcLinkageSignature(const uint8_t *Dxbc, uint32_t Size,
                                  PS4_GCN_STAGE Stage,
                                  PS4_GCN_LINKAGE_SIGNATURE *Out);
typedef enum _PS4_GCN_COMPONENT_LINKAGE_RESULT
{
    PS4_GCN_COMPONENT_LINKAGE_LEGACY,
    PS4_GCN_COMPONENT_LINKAGE_DEFAULT,
    PS4_GCN_COMPONENT_LINKAGE_DIRECT,
    PS4_GCN_COMPONENT_LINKAGE_REMAP
} PS4_GCN_COMPONENT_LINKAGE_RESULT;

typedef struct _PS4_GCN_COMPONENT_LINKAGE
{
    uint8_t PsMask;
    uint8_t SourceRegister[4]; /* Indexed by PS lane; 0xff for unused lanes. */
    uint8_t SourceLane[4]; /* Indexed by PS lane; 0xff for unused lanes. */
} PS4_GCN_COMPONENT_LINKAGE;

/* Out is populated only for DIRECT/REMAP. */
PS4_GCN_COMPONENT_LINKAGE_RESULT
Ps4GcnPlanComponentLinkage(const PS4_GCN_LINKAGE_SIGNATURE *Vs,
                          const PS4_GCN_LINKAGE_SIGNATURE *Ps, uint32_t PsRegister,
                          PS4_GCN_COMPONENT_LINKAGE *Out);

typedef struct _PS4_GCN_PS_LANES
{
    /* Indexed by SPI input. Each two-bit lane stores source XOR destination. */
    uint8_t Xor[PS4_GCN_MAX_INTERP_PARAMS];
    /* Zero keeps the original SPI input; nonzero is replacement index + 1. */
    uint8_t Input[PS4_GCN_MAX_INTERP_PARAMS][4];
} PS4_GCN_PS_LANES;

uint8_t Ps4GcnPackComponentLinkage(const PS4_GCN_COMPONENT_LINKAGE *Plan);

/* An input slot from here to 127 names a vertex buffer behind that slot of the VS SRV table: a
 * raw buffer whose width is the vertex stride. For records without vertex buffers 4..31. */
#define PS4_GCN_FIRST_VB_SRV 100u

typedef struct _PS4_GCN_INPUT_ELEMENT
{
    uint32_t InputSlot;         /* Vertex buffer slot 0..31, or from PS4_GCN_FIRST_VB_SRV */
    uint32_t AlignedByteOffset; /* Byte offset within vertex stride */
    uint32_t DxgiFormat;        /* DXGI_FORMAT value */
    uint32_t InputRegister;     /* VS v# input register index */
    uint32_t InputSlotClass;    /* 0 = per-vertex, 1 = per-instance */
    uint32_t InstanceStepRate;  /* Instance step rate when per-instance */
} PS4_GCN_INPUT_ELEMENT;

/*
 * A shader with more registers than VGPRs keeps some in scratch memory. It then
 * has this bit in PgmRsrc2 and reads the swizzled V# of the scratch ring from
 * PS4_3D_*_TBL_SCRATCH of ps4_3d_srv_table.h in the table of its stage. The
 * hardware adds the byte offset of the wave behind the other system SGPRs.
 */
#define PS4_GCN_RSRC2_SCRATCH_EN    1u

typedef struct _PS4_GCN_PROGRAM
{
    PS4_GCN_STAGE Stage;
    uint32_t *Code;             /* Heap-allocated GCN 1.1 instruction DWORDs */
    uint32_t CodeDwords;
    uint32_t CodeBytes;
    uint32_t PgmRsrc1;          /* SPI_SHADER_PGM_RSRC1_* */
    uint32_t PgmRsrc2;          /* SPI_SHADER_PGM_RSRC2_* */
    uint32_t ParamCount;        /* VS exported params or PS input params (0..16) */
    uint32_t PsInputEna;        /* PS SPI_PS_INPUT_ENA / SPI_PS_INPUT_ADDR */
    uint32_t VsDistanceMasks;   /* VS packed position slots: clip [7:0], cull [15:8] */
    uint32_t PsInputCntl[PS4_GCN_MAX_INTERP_PARAMS]; /* SPI_PS_INPUT_CNTL_0..31 */
    uint8_t  ParamRegMap[PS4_GCN_MAX_INTERP_PARAMS]; /* VS: o# reg per EXP_PARAM; PS: v# reg per attr */
    uint32_t UsesKill;          /* 1 if PS can suppress rasterized samples */
    uint32_t UsesVolumeMipLoads;
    uint32_t UsesDepthOut;      /* 1 if PS exports oDepth (SV_Depth) */
    uint32_t IteratesSamples;   /* PS uses sample interpolation or sample index. */
    uint32_t ExportsSampleMask;
    uint32_t ForceEarlyDepthStencil;
    uint32_t ColorOutputMask;   /* Logical SV_Target slots declared by the PS */
    uint32_t UsesInstanceId;    /* 1 if VS reads SV_InstanceID or per-instance VB */
    uint32_t NumVgprs;
    uint32_t NumSgprs;
    uint8_t CbSlots[PS4_GCN_PHYSICAL_CBS]; /* Logical b# per physical slot */
    uint8_t SrvSlots[PS4_GCN_PHYSICAL_SRVS]; /* Logical t# per physical slot */
    uint8_t TextureSrvDims[PS4_GCN_PHYSICAL_SRVS]; /* DXBC texture dimension; zero for non-textures */
    uint8_t SamplerSlots[PS4_GCN_PHYSICAL_SAMPLERS]; /* Logical s# per physical slot */
    uint32_t UsedVbMask;        /* Bitmask of vb0..vb3 used */
    uint32_t UsedUavMask;       /* Bitmask of u0..u7 used (CS/PS) */
    PS4_GCN_PS_UAV PsUavs[PS4_GCN_PHYSICAL_UAVS];
    uint32_t UsedUavCounterMask; /* Bitmask of CS or PS slots using hidden counters */
    uint32_t ThreadGroupSize[3];/* CS dcl_thread_group X, Y, Z */
    uint32_t LdsBytes;          /* Total TGSM / LDS bytes allocated (CS) */
    uint32_t ScratchBytesPerWave; /* Whole KiB; zero without PS4_GCN_RSRC2_SCRATCH_EN */
    char     ErrorMsg[256];
} PS4_GCN_PROGRAM;

#define PS4_GCN_MAX_INTERFACE_SLOTS 253u

int Ps4GcnReadDynamicLinkage(const uint32_t *Code, uint32_t Dwords,
                            uint32_t *InterfaceCount);

int Ps4GcnCompileDxbcLinked(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    const uint32_t *FunctionTableIds,
    uint32_t FunctionTableCount,
    const uint32_t *PointerData,
    uint32_t PointerDataCount,
    const PS4_GCN_PS_LANES *Lanes,
    PS4_GCN_PROGRAM *pOut);

/* The copy VS exports a misc position vector when either flag is set. */
#define PS4_GCN_GS_WRITES_LAYER    1u
#define PS4_GCN_GS_WRITES_VIEWPORT 2u
/* Where Ps4GcnCompileDxbcGsLayer sends the primitives of other layers. */
#define PS4_GCN_GS_EMPTY_VIEWPORT  15u

/* GS user SGPR counts without and with a descriptor-table pointer in s[8:9]. */
#define PS4_GCN_GS_USER_SGPRS       8u
#define PS4_GCN_GS_TABLE_USER_SGPRS 10u
/* Copy VS user SGPR counts without and with stream output. */
#define PS4_GCN_COPY_VS_USER_SGPRS    4u
#define PS4_GCN_COPY_VS_SO_USER_SGPRS 6u

typedef struct _PS4_GCN_POINT_GS_LAYOUT
{
    uint8_t InputMask[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t EsItemDwords;
    uint32_t GsVertexDwords; /* One byte per output stream, stream 0 lowest. */
    uint32_t MaxVertices;    /* Across all streams. */
    uint32_t OutputPrimitive, InputVertices, Instances;
    uint32_t OutputFlags; /* PS4_GCN_GS_WRITES_* */
    uint32_t UsesPrimitiveId;
} PS4_GCN_POINT_GS_LAYOUT;

/*
 * Legacy GFX7 pipeline pieces; these do not configure or allocate rings.
 * Full ALU/control-flow SM4/5 lowering for point/line/triangle and adjacency
 * input, point/line/triangle output, runtime-bounded emit/cut and up to 32
 * hardware invocations. Several output streams require point output; without
 * stream output only stream 0 leaves the pipeline. UAVs and Texture3D loads above mip 0 are rejected.
 * GS: s[0:3] linear ESGS read, s[4:7] swizzled GSVS write. A GS with CBs, SRVs
 * or samplers also gets s[8:9] = address of a table with the PS table layout,
 * including CB0 and SRV0. The GSVS byte offset and the wave ID follow the 8 or
 * 10 user SGPRs. v0, v1 and v3..v6 contain the ESGS DWORD offsets of the input
 * vertices, v2 the primitive ID, v7 the instance ID.
 * Copy VS: s[0:3] linear GSVS read; 4 user SGPRs, v0 = copy vertex ID. An
 * SV_PrimitiveID output gets an extra PS4_GCN_PARAM_PRIMITIVE_ID parameter.
 * All programs are owned by the caller on success; no code is returned on failure.
 */
int Ps4GcnCompileDxbcPointGs(const uint32_t *Code, uint32_t Dwords,
                            PS4_GCN_POINT_GS_LAYOUT *Layout,
                            PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs);

/* The same programs, whose output stream Stream reaches the rasterizer in place of stream 0. */
int Ps4GcnCompileDxbcGsRasterStream(const uint32_t *Code, uint32_t Dwords, uint32_t Stream,
                                   PS4_GCN_POINT_GS_LAYOUT *Layout,
                                   PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs);

/* Another copy VS for the GS that Ps4GcnCompileDxbcGsRasterStream makes. It exports no layer, only
 * a viewport: the one the GS wrote, or 0, for the primitives of Layer, and
 * PS4_GCN_GS_EMPTY_VIEWPORT, which must not cover a pixel, for all others. */
int Ps4GcnCompileDxbcGsLayer(const uint32_t *Code, uint32_t Dwords, uint32_t Stream, uint32_t Layer,
                             PS4_GCN_PROGRAM *CopyVs);

/*
 * The same with stream output and up to four point streams. RasterizedStream is
 * 0..3 or UINT32_MAX; only its outputs are exported. The copy VS has 6 user
 * SGPRs: s[4:5] = address of a table with the four slot descriptors at
 * PS4_GCN_VS_SO_SLOTS_DESC_OFFSET. SO_CONFIG, the write index and four buffer
 * offsets follow. It stores nothing while the VGT reports no streamout
 * vertices, so the same program also draws without bound buffers.
 */
int Ps4GcnCompileDxbcGsStreamOutput(const uint32_t *Code, uint32_t Dwords,
                                   const PS4_GCN_SO_ENTRY *SoEntries, uint32_t SoEntryCount,
                                   const uint32_t *SoStrideBytes, uint32_t SoStrideCount,
                                   uint32_t RasterizedStream, PS4_GCN_POINT_GS_LAYOUT *Layout,
                                   PS4_GCN_PROGRAM *Gs, PS4_GCN_PROGRAM *CopyVs);

/*
 * VS as ES: same user SGPRs and input VGPRs as VS, then s16 = ESGS byte offset.
 * The caller supplies an aligned descriptor-table byte offset for the swizzled
 * write descriptor and ensures that VS and GS semantics match register for register.
 * Options may only hold PS4_GCN_COMPILE_VS_BINDING_MAP with its map and
 * PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS.
 */
int Ps4GcnCompileDxbcPointEs(const uint32_t *Code, uint32_t Dwords,
                            const PS4_GCN_INPUT_ELEMENT *InputLayout, uint32_t InputCount, uint64_t Options,
                            const PS4_GCN_POINT_GS_LAYOUT *Layout, uint32_t RingDescOffset,
                            PS4_GCN_PROGRAM *Es);

#define PS4_GCN_LS_SLOT_BYTES  16u
#define PS4_GCN_LS_UNUSED_SLOT 0xffu

/* One LS output vertex in LDS: a 16-byte slot for every register that the HS
 * reads, in register order. The HS finds input control point c of the patch p at
 * (p * input control points + c) * VertexBytes. */
typedef struct _PS4_GCN_LS_LAYOUT
{
    uint8_t InputMask[PS4_GCN_MAX_SIG_ENTRIES];
    uint8_t Slot[PS4_GCN_MAX_SIG_ENTRIES]; /* PS4_GCN_LS_UNUSED_SLOT when not read. */
    uint32_t VertexBytes;
} PS4_GCN_LS_LAYOUT;

/* Fails and leaves Out unchanged when the HS and the DS do not link. */
int Ps4GcnPlanLsLayout(const PS4_GCN_ADVANCED_STAGE_INFO *Hs, const PS4_GCN_ADVANCED_STAGE_INFO *Ds,
                       PS4_GCN_LS_LAYOUT *Out);

/*
 * Everything that the LS, HS and DS of one pipeline have to agree on. The
 * programs take the patches per thread group P from a user SGPR, so the layout
 * does not contain it.
 *
 * LDS of a thread group:
 *   (p * InputControlPoints + c) * Ls.VertexBytes            input point c of patch p
 *   P * InputControlPoints * Ls.VertexBytes +
 *       (p * OutputControlPoints + c) * HsPointBytes         output point that a phase reads
 * Off-chip block of a thread group:
 *   (p * OutputControlPoints + c) * PointBytes               output point c of patch p
 *   P * OutputControlPoints * PointBytes + p * PatchBytes    patch constants of patch p
 * Tess factors of a thread group, on GFX7:
 *   0                                                        control word, 0x80000000
 *   4 + p * FactorDwords * 4                                 factors of patch p
 */
typedef struct _PS4_GCN_TESS_LAYOUT
{
    PS4_GCN_LS_LAYOUT Ls;
    uint32_t InputControlPoints, OutputControlPoints;
    /* The HS outputs that the DS reads, with slots like those of the LS. */
    uint8_t PointMask[PS4_GCN_MAX_SIG_ENTRIES];
    uint8_t PointSlot[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t PointBytes;
    /* The HS outputs that a fork or join phase reads back. */
    uint8_t HsPointMask[PS4_GCN_MAX_SIG_ENTRIES];
    uint8_t HsPointSlot[PS4_GCN_MAX_SIG_ENTRIES];
    uint32_t HsPointBytes;
    /* The patch constants and factors that the DS reads. */
    uint8_t PatchMask[PS4_GCN_PATCH_CONSTANT_REGISTERS];
    uint8_t PatchSlot[PS4_GCN_PATCH_CONSTANT_REGISTERS];
    uint32_t PatchBytes;
    uint32_t TessDomain;   /* 1 isoline, 2 tri, 3 quad */
    uint32_t FactorDwords; /* 2, 4 or 6 */
    uint32_t LdsBytesPerPatch, OffchipBytesPerPatch;
    uint32_t UsesPrimitiveId; /* The HS or the DS reads it; see IA_MULTI_VGT_PARAM. */
} PS4_GCN_TESS_LAYOUT;

/* Fails and leaves Out unchanged when the HS and the DS do not link. */
int Ps4GcnPlanTessLayout(const PS4_GCN_ADVANCED_STAGE_INFO *Hs, const PS4_GCN_ADVANCED_STAGE_INFO *Ds,
                         PS4_GCN_TESS_LAYOUT *Out);

/*
 * Hull shader. User SGPRs:
 *   s[0:1]   address of a table with the PS table layout, including SRV0
 *   s[2:5]   CB0 V#
 *   s[6:9]   off-chip ring, a raw V# without stride
 *   s[10:13] tess factor ring, a raw V# without stride
 *   s14      patches per thread group
 *   s15      not used
 * The hardware adds s16 = off-chip byte offset (OC_LDS_EN, in PgmRsrc2) and
 * s17 = tess factor byte offset; v0 = patch primitive ID, v1 = IDs.
 *
 * All output control points of a patch have to be in one thread group. The group
 * may span waves: the program has an s_barrier when a phase reads output points.
 */
int Ps4GcnCompileDxbcHs(const uint32_t *Code, uint32_t Dwords, const PS4_GCN_TESS_LAYOUT *Layout,
                        PS4_GCN_PROGRAM *Hs);

/*
 * Domain shader as the hardware VS. Descriptor table, resources, outputs,
 * parameter exports and Options are those of a vertex shader, so it links to the
 * pixel shader in the same way. User SGPRs:
 *   s[0:1]   address of a table with the VS table layout
 *   s[2:5]   CB0 V#
 *   s[6:9]   off-chip ring, as for the HS
 *   s10      patches per thread group, as for the HS
 *   s[11:15] not used
 * The hardware adds s16, which holds nothing without stream output, and s17 =
 * off-chip byte offset (OC_LDS_EN, in PgmRsrc2); v0 = U, v1 = V, v2 = patch in the thread group and, when PgmRsrc1 asks for it,
 * v3 = patch primitive ID. PS4_GCN_COMPILE_VS_PRIMITIVE_ID exports the latter.
 * VsSrvTableOffset is that of Ps4GcnCompileDxbcWithVsSrvTable.
 */
int Ps4GcnCompileDxbcDs(const uint32_t *Code, uint32_t Dwords,
                        const PS4_GCN_SIG_ENTRY *OutputSig, uint32_t OutputSigCount,
                        uint64_t Options, uint32_t VsSrvTableOffset,
                        const PS4_GCN_TESS_LAYOUT *Layout, PS4_GCN_PROGRAM *Ds);

/*
 * Domain shader as ES in front of a geometry shader. User SGPRs and VGPRs are those
 * of Ps4GcnCompileDxbcDs. The hardware adds s16 = off-chip byte offset, s17, which
 * holds nothing, and s18 = ESGS byte offset. GsLayout and RingDescOffset are those of
 * Ps4GcnCompileDxbcPointEs; tessellation never makes primitives with adjacency.
 */
int Ps4GcnCompileDxbcDsEs(const uint32_t *Code, uint32_t Dwords, uint32_t VsSrvTableOffset,
                          const PS4_GCN_TESS_LAYOUT *Layout, const PS4_GCN_POINT_GS_LAYOUT *GsLayout,
                          uint32_t RingDescOffset, PS4_GCN_PROGRAM *Es);

/*
 * Domain shader as the hardware VS with stream output to up to four buffers, whose V#s
 * are those of Ps4GcnCompileDxbcVsSoSlots. PgmRsrc2 always enables the four buffer
 * offsets s[18:21], so the off-chip byte offset is in s22.
 */
int Ps4GcnCompileDxbcDsSo(const uint32_t *Code, uint32_t Dwords,
                          const PS4_GCN_SIG_ENTRY *OutputSig, uint32_t OutputSigCount,
                          uint64_t Options, uint32_t VsSrvTableOffset,
                          const PS4_GCN_SO_ENTRY *Entries, uint32_t EntryCount,
                          const uint32_t StrideBytes[PS4_GCN_SO_SLOTS],
                          const PS4_GCN_TESS_LAYOUT *Layout, PS4_GCN_PROGRAM *Ds);

/*
 * VS as LS: same user SGPRs as VS; v0 = vertex ID, v1 = index of the vertex in
 * the thread group, v3 = instance ID. PgmRsrc1 holds VGPR_COMP_CNT. The caller
 * adds LDS_SIZE to PgmRsrc2 because it depends on the patches per thread group.
 */
int Ps4GcnCompileDxbcLs(const uint32_t *Code, uint32_t Dwords,
                       const PS4_GCN_INPUT_ELEMENT *InputLayout, uint32_t InputCount,
                       const PS4_GCN_LS_LAYOUT *Layout, PS4_GCN_PROGRAM *Ls);

/*
 * Compile a DXBC SM4/SM5 shader into AMD GCN 1.1 (gfx704 / Bonaire) machine code.
 *
 * pCode may point either to:
 *   1. A raw SHDR/SHEX token stream (as passed by D3D11 DDI pfnCreateVertexShader
 *      / pfnCreatePixelShader: pCode[0] = version token, pCode[1] = dword count),
 *   2. A full 'DXBC' container (magic 0x43425844, containing SHDR/SHEX + ISGN/OSGN).
 *
 * The FP16 options pack the selected MRT exports when present, leaving
 * other exports unchanged. The FP16 bits refer to logical color output indices.
 * MRT0_ONLY omits color exports for unbound slots 1-7.
 * MRT filters outputs by the logical slot mask at MRT_SHIFT and emits
 * consecutive hardware export indices in ascending logical slot order.
 *
 * CodeDwords may be 0 for raw SHDR/SHEX (uses pCode[1]) or must be the container
 * dword length for full 'DXBC' containers.
 *
 * Returns 0 on success, non-zero error code on failure (with pOut->ErrorMsg set).
 */
int
Ps4GcnCompileDxbc(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    PS4_GCN_PROGRAM *pOut);

/* Compiler-only layout: pass 0 for legacy or an offset >= 0x400 from VS
 * s[0:1], aligned to 32 bytes.
 * The block holds 8 x 32-byte SRVs, then 8 x 16-byte DIM records, then
 * optionally 8 groups of 12 x 32-byte volume mip descriptors.
 * Samplers still use the PS table and its remap.
 * The caller must provision the block without overlapping other GPU data.
 */
int
Ps4GcnCompileDxbcWithVsSrvTable(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    uint64_t Options,
    uint32_t VsSrvTableOffset,
    PS4_GCN_PROGRAM *pOut);

int
Ps4GcnCompileDxbcPsWithLanes(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    uint64_t Options,
    const PS4_GCN_PS_LANES *Lanes,
    PS4_GCN_PROGRAM *pOut);

/* Private stream/slot-zero VS variant. The caller supplies the explicit stride,
 * bounds-checked descriptor, PGM_RSRC2, VGT cursor state and synchronization. */
int
Ps4GcnCompileDxbcVsSo(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    const PS4_GCN_SO_ENTRY *Entries,
    uint32_t EntryCount,
    uint32_t StrideBytes,
    PS4_GCN_PROGRAM *pOut);

/* Private direct SO pass supporting up to four output slots in stream zero. */
int
Ps4GcnCompileDxbcVsSoSlots(
    const uint32_t *pCode,
    uint32_t CodeDwords,
    const PS4_GCN_SIG_ENTRY *pInputSig,
    uint32_t InputSigCount,
    const PS4_GCN_SIG_ENTRY *pOutputSig,
    uint32_t OutputSigCount,
    const PS4_GCN_INPUT_ELEMENT *pInputLayout,
    uint32_t InputElementCount,
    const PS4_GCN_SO_ENTRY *Entries,
    uint32_t EntryCount,
    const uint32_t *StrideBytes,
    uint32_t StrideCount,
    PS4_GCN_PROGRAM *pOut);

void
Ps4GcnFreeProgram(
    PS4_GCN_PROGRAM *pProg);

#ifdef __cplusplus
}
#endif
