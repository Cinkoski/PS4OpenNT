/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     GLSL 1.10-3.30 (Core/Compat + WineD3D) -> AMD GCN 1.1 (Bonaire/Liverpool) compiler.
 *              Targets the frozen CIK SPI/SGPR/VGPR ABI in ps4_wddm_3d.h.
 */

#ifndef PS4OGL_GLSL_GCN_H
#define PS4OGL_GLSL_GCN_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GLSL_GCN_MAX_ATTRIBS        16u
#define GLSL_GCN_MAX_UNIFORMS       128u
#define GLSL_GCN_MAX_SAMPLERS       8u
#define GLSL_GCN_MAX_DRAW_SAMPLERS  4u
#define GLSL_GCN_MAX_FRAG_OUTPUTS   8u
#define GLSL_GCN_MAX_UBOS           3u
#define GLSL_GCN_MAX_VARYINGS       16u
#define GLSL_GCN_MAX_CB0_BYTES      16384u

/* Base scalar type tags */
typedef enum _GLSL_BASE_TYPE
{
    GLSL_BT_VOID = 0,
    GLSL_BT_FLOAT = 1,
    GLSL_BT_INT = 2,
    GLSL_BT_UINT = 3,
    GLSL_BT_BOOL = 4,
    GLSL_BT_SAMPLER = 5,
    GLSL_BT_STRUCT = 6
} GLSL_BASE_TYPE;

/* Sampler dimensionality tags */
typedef enum _GLSL_SAMPLER_DIM
{
    GLSL_SAMPLER_2D = 0,
    GLSL_SAMPLER_2D_RECT = 1,
    GLSL_SAMPLER_CUBE = 2,
    GLSL_SAMPLER_3D = 3,
    GLSL_SAMPLER_2D_ARRAY = 4,
    GLSL_SAMPLER_2D_SHADOW = 5,
    GLSL_SAMPLER_BUFFER,
    GLSL_SAMPLER_BUFFER_INT,
    GLSL_SAMPLER_BUFFER_UINT,
    GLSL_SAMPLER_1D,
    GLSL_SAMPLER_1D_ARRAY
} GLSL_SAMPLER_DIM;

/* The extended draw slot places the PS table after the full VS binding table. */
#define GLSL_GCN_DRAW_PS_TBL_FROM_VS_DW 0xC0u

/* Synthetic built-in uniform IDs auto-populated by ps4ogl from native GL state */
typedef enum _GLSL_BUILTIN_UNIFORM
{
    GLSL_BUILTIN_NONE = 0,
    GLSL_BUILTIN_MVP_MATRIX = 1,        /* gl_ModelViewProjectionMatrix (mat4) */
    GLSL_BUILTIN_MV_MATRIX = 2,         /* gl_ModelViewMatrix (mat4) */
    GLSL_BUILTIN_PROJ_MATRIX = 3,       /* gl_ProjectionMatrix (mat4) */
    GLSL_BUILTIN_MV_INV_MATRIX = 4,     /* gl_ModelViewMatrixInverse (mat4) */
    GLSL_BUILTIN_PROJ_INV_MATRIX = 5,   /* gl_ProjectionMatrixInverse (mat4) */
    GLSL_BUILTIN_NORMAL_MATRIX = 6,     /* gl_NormalMatrix (mat3 -> 3 vec4 cols) */
    GLSL_BUILTIN_TEX_MATRIX_0 = 7,      /* gl_TextureMatrix[0..7] (mat4 each) */
    GLSL_BUILTIN_TEX_MATRIX_1 = 8,
    GLSL_BUILTIN_TEX_MATRIX_2 = 9,
    GLSL_BUILTIN_TEX_MATRIX_3 = 10,
    GLSL_BUILTIN_TEX_MATRIX_4 = 11,
    GLSL_BUILTIN_TEX_MATRIX_5 = 12,
    GLSL_BUILTIN_TEX_MATRIX_6 = 13,
    GLSL_BUILTIN_TEX_MATRIX_7 = 14,
    GLSL_BUILTIN_DEPTH_RANGE = 15,      /* gl_DepthRange (near, far, diff, 0) */
    GLSL_BUILTIN_FRAGCOORD_PARAMS = 16  /* (y_scale, y_bias, 0, 0) for gl_FragCoord.y */
} GLSL_BUILTIN_UNIFORM;

/* Built-in compatibility vertex attributes */
typedef enum _GLSL_BUILTIN_ATTRIB
{
    GLSL_ATTRIB_GENERIC = 0,
    GLSL_ATTRIB_GL_VERTEX = 1,
    GLSL_ATTRIB_GL_NORMAL = 2,
    GLSL_ATTRIB_GL_COLOR = 3,
    GLSL_ATTRIB_GL_SECONDARY_COLOR = 4,
    GLSL_ATTRIB_GL_FOG_COORD = 5,
    GLSL_ATTRIB_GL_TEXCOORD0 = 6,
    GLSL_ATTRIB_GL_TEXCOORD1 = 7,
    GLSL_ATTRIB_GL_TEXCOORD2 = 8,
    GLSL_ATTRIB_GL_TEXCOORD3 = 9,
    GLSL_ATTRIB_GL_TEXCOORD4 = 10,
    GLSL_ATTRIB_GL_TEXCOORD5 = 11,
    GLSL_ATTRIB_GL_TEXCOORD6 = 12,
    GLSL_ATTRIB_GL_TEXCOORD7 = 13
} GLSL_BUILTIN_ATTRIB;

typedef struct _GLSL_GCN_EXPLICIT_ATTRIB
{
    char Name[64];
    int  Location;
} GLSL_GCN_EXPLICIT_ATTRIB;

typedef struct _GLSL_GCN_FRAG_BINDING
{
    char Name[68]; /* Identifier, optionally followed by [0]. */
    int  Location;
} GLSL_GCN_FRAG_BINDING;

typedef struct _GLSL_GCN_LINK_INPUT
{
    const char *VsSource;
    const char *FsSource;
    uint32_t    ExplicitAttribCount;
    GLSL_GCN_EXPLICIT_ATTRIB ExplicitAttribs[GLSL_GCN_MAX_ATTRIBS];
    const GLSL_GCN_FRAG_BINDING *FragBindings;
    uint32_t    FragBindingCount;
    uint32_t    FragExportLimit; /* Transport limit, 0 to emit all linked locations. */
    uint32_t    FragPackMrt0; /* Request FP16 RG/BA packing for a single color target. */
    uint32_t    FragBuildBlendVariant;
} GLSL_GCN_LINK_INPUT;

typedef struct _GLSL_GCN_FRAG_OUTPUT
{
    char     Name[64];
    uint32_t Location;
    uint32_t ArraySize; /* Zero for a non-array output. */
} GLSL_GCN_FRAG_OUTPUT;

typedef struct _GLSL_GCN_ATTRIB_DESC
{
    char     Name[64];
    int      Location;       /* GL attribute location 0..15 */
    uint32_t SlotIndex;      /* Packed float4 slot in VB0: byte offset = SlotIndex * 16 */
    uint32_t GlType;         /* GL_FLOAT, GL_FLOAT_VEC2..4, GL_INT_VEC4, etc. */
    uint32_t Components;     /* 1..4 */
    uint32_t IsInt;          /* 1 if integer/unsigned integer attribute */
    uint32_t BuiltIn;        /* GLSL_BUILTIN_ATTRIB */
} GLSL_GCN_ATTRIB_DESC;

typedef struct _GLSL_GCN_UNIFORM_DESC
{
    char     Name[96];
    uint32_t GlType;         /* Exact GL enum for glGetActiveUniform */
    uint32_t BaseType;       /* GLSL_BASE_TYPE */
    uint32_t Rows;           /* 1..4 */
    uint32_t Cols;           /* 1..4 */
    uint32_t ArraySize;      /* >= 1 */
    uint32_t CbOffset;       /* Byte offset in CB0 (0xFFFFFFFFu for samplers) */
    uint32_t ElementStride;  /* Byte stride per array element in CB0 (16/32/48/64) */
    int      SamplerSlot;    /* 0..7 for samplers, -1 otherwise */
    uint32_t SamplerDim;     /* GLSL_SAMPLER_DIM */
    uint32_t BuiltIn;        /* GLSL_BUILTIN_UNIFORM */
} GLSL_GCN_UNIFORM_DESC;

typedef struct _GLSL_GCN_UBO_DESC
{
    char     BlockName[64];
    uint32_t CbSlot;         /* Hardware CB slot 1..3 */
    uint32_t ByteSize;       /* std140 block byte size */
    int      ExplicitBinding;/* layout(binding=N), or -1 */
} GLSL_GCN_UBO_DESC;

typedef struct _GLSL_GCN_STAGE_OUT
{
    uint32_t *Code;          /* malloc'd GCN 1.1 instruction dwords */
    uint32_t  CodeDwords;
    uint32_t  CodeBytes;
    uint32_t  PgmRsrc1;
    uint32_t  PgmRsrc2;
    uint32_t  NumVgprs;
    uint32_t  NumSgprs;
    uint32_t  UsedCbMask;
    uint32_t  UsedSrvMask;
    uint32_t  UsedSamplerMask;
    uint32_t  UsedVbMask;
    uint32_t  UsesKill;
    uint32_t  UsesDepthOut;
    uint32_t  ColorExportMask; /* Logical draw slots backed by packed EXP MRT instructions. */
    uint32_t  PackedMrt0; /* MRT0 uses compressed FP16 export instead of 32_ABGR. */
    uint32_t  CanPackMrt0;
    uint32_t  UsesInstanceId;
    uint32_t  UsesVertexId;
    uint32_t  PsInputEna;
    uint32_t  ParamCount;
    uint32_t  PsInputCntl[GLSL_GCN_MAX_VARYINGS];
} GLSL_GCN_STAGE_OUT;

typedef struct _GLSL_GCN_PROGRAM_OUT
{
    GLSL_GCN_STAGE_OUT    Vs;
    GLSL_GCN_STAGE_OUT    Ps;
    GLSL_GCN_STAGE_OUT    PsBlend;
    GLSL_GCN_FRAG_OUTPUT  FragOutputs[GLSL_GCN_MAX_FRAG_OUTPUTS];
    uint32_t              FragOutputCount;
    GLSL_GCN_ATTRIB_DESC  Attribs[GLSL_GCN_MAX_ATTRIBS];
    uint32_t              AttribCount;
    uint32_t              VertexStrideBytes; /* AttribCount * 16 */
    GLSL_GCN_UNIFORM_DESC Uniforms[GLSL_GCN_MAX_UNIFORMS];
    uint32_t              UniformCount;
    uint32_t              Cb0Bytes;          /* 16-byte aligned CB0 size (>= 16) */
    uint32_t              FragCoordParamsOffset; /* Byte offset in CB0, or 0xFFFFFFFFu */
    GLSL_GCN_UBO_DESC     Ubos[GLSL_GCN_MAX_UBOS];
    uint32_t              UboCount;
    int                   SamplerUniformIdx[GLSL_GCN_MAX_SAMPLERS];
    uint8_t               DrawSamplerIndex[GLSL_GCN_MAX_SAMPLERS]; /* one-based; 0 for no filtering */
    uint32_t              SamplerCount;
    char                  ErrorLog[512];
} GLSL_GCN_PROGRAM_OUT;

int GlslGcnValidateShaderSyntax(
    const char *Source,
    int IsFragment,
    char *ErrorLog,
    size_t ErrorLogSize);

/*
 * Compile and link a GLSL VS + FS pair to AMD GCN 1.1 (Bonaire/gfx704) machine code.
 * Returns 1 on success, 0 on error (Out->ErrorLog explains why).
 * Caller must release Out via GlslGcnFreeProgram() when done.
 */
int GlslGcnLinkProgram(
    const GLSL_GCN_LINK_INPUT *Input,
    GLSL_GCN_PROGRAM_OUT *Out);

void GlslGcnFreeProgram(
    GLSL_GCN_PROGRAM_OUT *Out);

#ifdef __cplusplus
}
#endif

#endif /* PS4OGL_GLSL_GCN_H */
