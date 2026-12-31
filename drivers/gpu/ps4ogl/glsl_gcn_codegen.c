/*
 * PROJECT:     LiberNT Sony PS4 OpenGL ICD
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     GLSL 1.10-3.30 (Core/Compat + WineD3D) -> AMD GCN 1.1 (Bonaire/gfx704)
 *              linker and machine-code generator targeting ps4_wddm_3d.h ABI.
 */

#include "glsl_gcn_priv.h"

/* ============================================================================
 * Section 1: AMD GCN 1.1 (CIK / Bonaire gfx704) ISA Encoder & Core State
 * ============================================================================ */

/* Standard GCN source operand encodings */
#define GCN_SRC_SGPR(n)         ((uint32_t)(n))
#define GCN_SRC_VCC_LO          106u
#define GCN_SRC_VCC_HI          107u
#define GCN_SRC_M0              124u
#define GCN_SRC_EXEC_LO         126u
#define GCN_SRC_EXEC_HI         127u
#define GCN_SRC_ZERO            128u
#define GCN_SRC_ONE_INT         129u
#define GCN_SRC_TWO_INT         130u
#define GCN_SRC_FOUR_INT        132u
#define GCN_SRC_NEG1_INT        193u
#define GCN_SRC_HALF_F32        240u
#define GCN_SRC_NEG_HALF_F32    241u
#define GCN_SRC_ONE_F32         242u
#define GCN_SRC_NEG_ONE_F32     243u
#define GCN_SRC_TWO_F32         244u
#define GCN_SRC_NEG_TWO_F32     245u
#define GCN_SRC_FOUR_F32        246u
#define GCN_SRC_LITERAL         255u
#define GCN_VSRC(n)             (256u + (uint32_t)(n))

/* Fixed SGPR ABI layout (frozen CIK descriptor table in ps4_gfx3d.c) */
#define SGPR_DESC_LO            0u   /* s[0:1]   descriptor table pointer */
#define SGPR_IN_CB0             2u   /* s[2:5]   inline CB0 V# */
#define SGPR_IN_VB0             6u   /* s[6:9]   VS inline VB0 V# */
#define SGPR_IN_SRV0            6u   /* s[6:13]  PS inline SRV0 T# */
#define SGPR_VS_BASE_VERTEX     10u  /* s10      StartVertex / BaseVertex */
#define SGPR_VS_START_INST      11u  /* s11      StartInstance */
#define SGPR_VS_VB0_STRIDE      12u  /* s12      VB0 stride in bytes */
#define SGPR_PS_RTV_WIDTH       14u  /* s14      RTV width */
#define SGPR_PS_RTV_HEIGHT      15u  /* s15      RTV height */
#define SGPR_PS_PRIM_MASK       16u  /* s16      SPI prim_mask -> m0 */
#define SGPR_CB0                20u  /* s[20:23] CB0 V# (4-aligned) */
#define SGPR_VB0                24u  /* s[24:27] VS VB0 V# (4-aligned) */
#define SGPR_VS_TMP_V           28u  /* s[28:31] VS temp V# (CB1..3) */
#define SGPR_PS_SRV0            24u  /* s[24:31] PS SRV0 T# (4-aligned) */
#define SGPR_PS_TMP_T           32u  /* s[32:39] PS temp T# / V# (4-aligned) */
#define SGPR_PS_SAMP0           40u  /* s[40:43] PS preloaded SAMP0 S# */
#define SGPR_PS_TMP_S           44u  /* s[44:47] PS temp S# / SRV_DIM4 */
#define SGPR_SCRATCH0           48u  /* s[48:51] scalar scratch */
#define SGPR_CF_BASE            52u  /* s[52:101] CF EXEC stack (2-aligned pairs) */
#define SGPR_CF_LIMIT           100u /* max allocatable pair start (100..101) */

/* Descriptor table DWORD offsets (s[0:1] base) */
#define DESC_CB_DW(slot)        (0x00u + ((slot) * 4u))
#define DESC_VS_VB_DW(slot)     (0x10u + ((slot) * 4u))
#define DESC_PS_SRV_DW(slot)    (0x10u + ((slot) * 8u))
#define DESC_PS_SAMP_DW(slot)   (0x50u + ((slot) * 4u))
#define DESC_PS_DIM_DW(slot)    (0x60u + ((slot) * 4u))

/* SOP1 opcodes (GCN 1.1 / CIK / Bonaire) */
#define SOP1_MOV_B32            0x03u
#define SOP1_MOV_B64            0x04u
#define SOP1_NOT_B64            0x08u
#define SOP1_WQM_B64            0x0Au
#define SOP1_AND_SAVEEXEC_B64   0x24u

/* SOP2 opcodes */
#define SOP2_ADD_U32            0x00u
#define SOP2_SUB_U32            0x01u
#define SOP2_ADD_I32            0x02u
#define SOP2_SUB_I32            0x03u
#define SOP2_AND_B32            0x0Eu
#define SOP2_AND_B64            0x0Fu
#define SOP2_OR_B32             0x10u
#define SOP2_OR_B64             0x11u
#define SOP2_XOR_B32            0x12u
#define SOP2_XOR_B64            0x13u
#define SOP2_ANDN2_B64          0x15u
#define SOP2_LSHL_B32           0x1Eu
#define SOP2_MUL_I32            0x26u

/* SOPP opcodes */
#define SOPP_NOP                0x00u
#define SOPP_ENDPGM             0x01u
#define SOPP_BRANCH             0x02u
#define SOPP_CBRANCH_SCC0       0x04u
#define SOPP_CBRANCH_SCC1       0x05u
#define SOPP_CBRANCH_VCCZ       0x06u
#define SOPP_CBRANCH_VCCNZ      0x07u
#define SOPP_CBRANCH_EXECZ      0x08u
#define SOPP_CBRANCH_EXECNZ     0x09u
#define SOPP_WAITCNT            0x0Cu

/* Waitcnt immediates (CIK/SI: bits 3:0=vmcnt, 6:4=expcnt, 11:8=lgkmcnt) */
#define WAITCNT_VMCNT0          0x0F70u
#define WAITCNT_LGKMCNT0        0x007Fu
#define WAITCNT_ALL             0x0070u

/* SMRD opcodes */
#define SMRD_LOAD_DWORD         0x00u
#define SMRD_LOAD_DWORDX2       0x01u
#define SMRD_LOAD_DWORDX4       0x02u
#define SMRD_LOAD_DWORDX8       0x03u
#define SMRD_BUFFER_LOAD_DWORD  0x08u
#define SMRD_BUFFER_LOAD_DWORDX4 0x0Au

/* VOP1 opcodes */
#define VOP1_MOV_B32            0x01u
#define VOP1_CVT_F32_I32        0x05u
#define VOP1_CVT_F32_U32        0x06u
#define VOP1_CVT_U32_F32        0x07u
#define VOP1_CVT_I32_F32        0x08u
#define VOP1_CVT_F16_F32        0x0Au
#define VOP1_CVT_F32_F16        0x0Bu
#define VOP1_FRACT_F32          0x20u
#define VOP1_TRUNC_F32          0x21u
#define VOP1_CEIL_F32           0x22u
#define VOP1_RNDNE_F32          0x23u
#define VOP1_FLOOR_F32          0x24u
#define VOP1_EXP_F32            0x25u
#define VOP1_LOG_F32            0x27u
#define VOP1_RCP_F32            0x2Au
#define VOP1_RSQ_F32            0x2Eu
#define VOP1_SQRT_F32           0x33u
#define VOP1_SIN_F32            0x35u
#define VOP1_COS_F32            0x36u
#define VOP1_NOT_B32            0x37u
#define VOP1_BFREV_B32          0x38u
#define VOP1_FFBH_U32           0x39u
#define VOP1_FFBL_B32           0x3Au
#define VOP1_FFBH_I32           0x3Bu
#define VOP1_FREXP_EXP_I32_F32  0x3Fu
#define VOP1_FREXP_MANT_F32     0x40u

/* VOP2 opcodes */
#define VOP2_CNDMASK_B32        0x00u
#define VOP2_ADD_F32            0x03u
#define VOP2_SUB_F32            0x04u
#define VOP2_SUBREV_F32         0x05u
#define VOP2_MUL_F32            0x08u
#define VOP2_MIN_F32            0x0Fu
#define VOP2_MAX_F32            0x10u
#define VOP2_MIN_I32            0x11u
#define VOP2_MAX_I32            0x12u
#define VOP2_MIN_U32            0x13u
#define VOP2_MAX_U32            0x14u
#define VOP2_LSHRREV_B32        0x16u
#define VOP2_ASHRREV_I32        0x18u
#define VOP2_LSHLREV_B32        0x1Au
#define VOP2_AND_B32            0x1Bu
#define VOP2_OR_B32             0x1Cu
#define VOP2_XOR_B32            0x1Du
#define VOP2_MAC_F32            0x1Fu
#define VOP2_ADD_I32            0x25u
#define VOP2_SUB_I32            0x26u
#define VOP2_SUBREV_I32         0x27u
#define VOP2_LDEXP_F32          0x2Bu

/* VOP3 opcodes */
#define VOP3_CMP_LT_F32         0x001u
#define VOP3_CMP_EQ_F32         0x002u
#define VOP3_CMP_LE_F32         0x003u
#define VOP3_CMP_GT_F32         0x004u
#define VOP3_CMP_LG_F32         0x005u
#define VOP3_CMP_GE_F32         0x006u
#define VOP3_CMP_O_F32          0x007u
#define VOP3_CMP_U_F32          0x008u
#define VOP3_CMP_NEQ_F32        0x00Du
#define VOP3_CMP_LT_I32         0x081u
#define VOP3_CMP_EQ_I32         0x082u
#define VOP3_CMP_LE_I32         0x083u
#define VOP3_CMP_GT_I32         0x084u
#define VOP3_CMP_NE_I32         0x085u
#define VOP3_CMP_GE_I32         0x086u
#define VOP3_CMP_LT_U32         0x0C1u
#define VOP3_CMP_EQ_U32         0x0C2u
#define VOP3_CMP_LE_U32         0x0C3u
#define VOP3_CMP_GT_U32         0x0C4u
#define VOP3_CMP_NE_U32         0x0C5u
#define VOP3_CMP_GE_U32         0x0C6u
#define VOP3_CNDMASK_B32        0x100u
#define VOP3_ADD_F32            0x103u
#define VOP3_SUB_F32            0x104u
#define VOP3_MUL_F32            0x108u
#define VOP3_MIN_F32            0x10Fu
#define VOP3_MAX_F32            0x110u
#define VOP3_BCNT_U32_B32       0x122u
#define VOP3_CVT_PKRTZ_F16_F32  0x12Fu
#define VOP3_MAD_F32            0x141u
#define VOP3_CUBEID_F32         0x144u
#define VOP3_CUBESC_F32         0x145u
#define VOP3_CUBETC_F32         0x146u
#define VOP3_CUBEMA_F32         0x147u
#define VOP3_BFE_U32            0x148u
#define VOP3_BFE_I32            0x149u

#define GFX7_IMG_RSRC_TYPE_SHIFT 28u /* SQ_IMG_RSRC_WORD3.TYPE */
#define GFX7_IMG_RSRC_TYPE_CUBE  0xBu
#define VOP3_BFI_B32            0x14Au
#define VOP3_FMA_F32            0x14Bu
#define VOP3_MED3_F32           0x157u
#define VOP3_MED3_I32           0x158u
#define VOP3_MED3_U32           0x159u
#define VOP3_MUL_LO_U32         0x169u
#define VOP3_MUL_HI_U32         0x16Au
#define VOP3_MUL_LO_I32         0x16Bu
#define VOP3_MUL_HI_I32         0x16Cu

/* VINTRP opcodes */
#define VINTRP_P1_F32           0u
#define VINTRP_P2_F32           1u
#define VINTRP_MOV_F32          2u

/* DS opcodes */
#define DS_SWIZZLE_B32          0x35u

/* MUBUF opcodes */
#define MUBUF_LOAD_FORMAT_XYZW  0x03u
#define MUBUF_LOAD_DWORD        0x0Cu
#define MUBUF_LOAD_DWORDX4      0x0Eu

/* MIMG opcodes (CIK / Bonaire) */
#define MIMG_LOAD               0x00u
#define MIMG_LOAD_MIP           0x01u
#define MIMG_SAMPLE             0x20u
#define MIMG_SAMPLE_D           0x22u
#define MIMG_SAMPLE_L           0x24u
#define MIMG_SAMPLE_B           0x25u
#define MIMG_SAMPLE_LZ          0x27u
#define MIMG_SAMPLE_C           0x28u
#define MIMG_SAMPLE_C_D         0x2Au
#define MIMG_SAMPLE_C_L         0x2Cu
#define MIMG_SAMPLE_C_B         0x2Du
#define MIMG_SAMPLE_C_LZ        0x2Fu
#define MIMG_SAMPLE_O           0x30u
#define MIMG_SAMPLE_D_O         0x32u
#define MIMG_SAMPLE_L_O         0x34u
#define MIMG_SAMPLE_B_O         0x35u
#define MIMG_SAMPLE_LZ_O        0x37u
#define MIMG_SAMPLE_C_O         0x38u
#define MIMG_SAMPLE_C_D_O       0x3Au
#define MIMG_SAMPLE_C_L_O       0x3Cu
#define MIMG_SAMPLE_C_B_O       0x3Du
#define MIMG_SAMPLE_C_LZ_O      0x3Fu

/* EXP targets */
#define EXP_TGT_MRT(n)          ((uint32_t)(n))
#define EXP_TGT_MRTZ            8u
#define EXP_TGT_NULL            9u
#define EXP_TGT_POS(n)          (12u + (uint32_t)(n))
#define EXP_TGT_PARAM(n)        (32u + (uint32_t)(n))

/* Float bit constants */
#define F32_BITS_ZERO           0x00000000u
#define F32_BITS_ONE            0x3F800000u
#define F32_BITS_HALF           0x3F000000u
#define F32_BITS_NEG_ONE        0xBF800000u
#define F32_BITS_INV_2PI        0x3E22F983u /* 1 / (2*pi) */
#define F32_BITS_LOG2E          0x3FB8AA3Bu /* 1 / ln(2) */
#define F32_BITS_LN2            0x3F317218u /* ln(2) */
#define F32_BITS_PI             0x40490FDBu
#define F32_BITS_HALF_PI        0x3FC90FDBu
#define F32_BITS_DEG2RAD        0x3C8EFA35u /* pi / 180 */
#define F32_BITS_RAD2DEG        0x42652EE1u /* 180 / pi */

static uint32_t
f32_to_u32(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

/* ============================================================================
 * Codegen Limits & Shared Program Reflection Structures
 * ============================================================================ */

#define CG_MAX_CODE_DWORDS      65536u
#define CG_MAX_VARS             256u
#define CG_MAX_SCOPES           32u
#define CG_MAX_FUNCS            64u
#define CG_MAX_CF_DEPTH         24u
#define CG_MAX_UBO_FIELDS       64u
#define CG_MAX_CALL_DEPTH       12u
#define CG_MAX_VAL_SLOTS        64u /* max scalar slots in one rvalue (e.g. mat4[4] or struct) */

typedef struct _CG_UBO_FIELD
{
    char      name[64];
    GLSL_TYPE type;
    uint32_t  byte_offset;
    uint32_t  array_stride;
    uint32_t  matrix_stride;
} CG_UBO_FIELD;

typedef struct _CG_UBO_INFO
{
    char         block_name[64];
    char         inst_name[64];
    uint32_t     cb_slot;       /* 1..3 */
    uint32_t     byte_size;
    int          explicit_binding;
    CG_UBO_FIELD fields[CG_MAX_UBO_FIELDS];
    uint32_t     field_count;
} CG_UBO_INFO;

typedef struct _CG_VARYING_INFO
{
    char      name[64];
    GLSL_TYPE type;
    uint32_t  param_slot;   /* starting SPI param index 0..15 */
    uint32_t  slot_count;   /* vec4 slots consumed (1..4) */
    uint8_t   is_flat;
    uint8_t   is_nopersp;
    uint8_t   is_builtin;   /* 1=gl_FrontColor/gl_Color, 2=gl_SecondaryColor, 3=gl_TexCoord[k], 4=gl_FogFragCoord */
    uint8_t   builtin_idx;
} CG_VARYING_INFO;

typedef struct _CG_PS_OUT_INFO
{
    const AST_NODE *decl; /* NULL for a built-in output. */
    int       mrt_index;
    uint32_t  vgpr_base;
    uint8_t   written;
} CG_PS_OUT_INFO;

typedef struct _CG_PROGRAM_LAYOUT
{
    GLSL_GCN_PROGRAM_OUT *out;
    uint32_t              draw_sampler_count;
    CG_UBO_INFO           ubos[GLSL_GCN_MAX_UBOS];
    uint32_t              ubo_count;
    CG_VARYING_INFO       varyings[GLSL_GCN_MAX_VARYINGS];
    uint32_t              varying_count;
    uint32_t              total_param_slots;
    uint8_t               vs_uses_vertex_id;
    uint8_t               vs_uses_instance_id;
    uint8_t               vs_uses_point_size;
    uint8_t               ps_uses_kill;
    uint8_t               ps_needs_wqm;
    uint8_t               ps_uses_frag_coord;
    uint8_t               ps_uses_front_facing;
    uint8_t               ps_uses_depth_out;
    uint8_t               ps_uses_persp;
    uint8_t               ps_uses_linear;
    uint32_t              ps_frag_data_mask;
} CG_PROGRAM_LAYOUT;

/* Variable storage kind inside a stage */
typedef enum _CG_VAR_KIND
{
    VAR_LOCAL = 0,          /* VGPR slots [vgpr_base .. vgpr_base + slots - 1] */
    VAR_CONST = 1,          /* compile-time constant scalar/vector (fallback to VGPR) */
    VAR_UNIFORM_CB0 = 2,    /* uniform in CB0 (offset in byte_off, stride in elem_stride) */
    VAR_UNIFORM_SAMPLER = 3,/* sampler (slot in sampler_slot, array_len in type.array_len) */
    VAR_UNIFORM_STRUCT = 4, /* struct uniform flattened in CB0 (base byte_off) */
    VAR_UBO_BLOCK = 5,      /* named UBO instance (ubo_idx) */
    VAR_UBO_FIELD = 6,      /* uninstanced UBO member (ubo_idx, field_idx) */
    VAR_ATTRIB = 7,         /* VS input attribute (vgpr_base, 4 VGPRs fetched in prologue) */
    VAR_VARYING_OUT = 8,    /* VS output varying (vgpr_base, 4*slots VGPRs) */
    VAR_VARYING_IN = 9,     /* PS input varying (vgpr_base, 4*slots VGPRs) */
    VAR_PS_OUT = 10,        /* PS MRT output (vgpr_base, 4 VGPRs) */
    VAR_BUILTIN = 11        /* special built-in (builtin_id) */
} CG_VAR_KIND;

typedef enum _CG_BUILTIN_VAR
{
    BVAR_NONE = 0,
    BVAR_GL_POSITION,
    BVAR_GL_POINTSIZE,
    BVAR_GL_VERTEX_ID,
    BVAR_GL_INSTANCE_ID,
    BVAR_GL_FRAG_COORD,
    BVAR_GL_FRONT_FACING,
    BVAR_GL_FRAG_COLOR,
    BVAR_GL_FRAG_DATA,
    BVAR_GL_FRAG_DEPTH,
    BVAR_GL_POINT_COORD,
    BVAR_GL_DEPTH_RANGE,
    BVAR_GL_TEXCOORD_ARR,
    BVAR_GL_TEXMATRIX_ARR
} CG_BUILTIN_VAR;

typedef struct _CG_VAR
{
    char        name[64];
    GLSL_TYPE   type;
    CG_VAR_KIND kind;
    uint32_t    scope_depth;
    uint32_t    vgpr_base;
    uint32_t    byte_off;      /* CB0 offset or UBO field offset */
    uint32_t    elem_stride;   /* CB0 array element stride */
    uint32_t    cb_slot;       /* 0 for CB0, 1..3 for UBO */
    int         sampler_slot;  /* 0..7 or -1 */
    uint32_t    ubo_idx;
    uint32_t    ubo_field_idx;
    uint32_t    builtin_id;
    uint32_t    ps_out_idx;
    uint8_t     has_const_i32;
    int32_t     const_i32;
    uint8_t     has_const_f32;
    float       const_f32;
} CG_VAR;

/* Compiled expression value (contiguous VGPRs or sampler ref) */
typedef struct _CG_VAL
{
    GLSL_TYPE type;
    uint32_t  vgpr;           /* base VGPR holding packed scalar components */
    uint32_t  nregs;          /* number of scalar VGPRs (1..64) */
    int       is_sampler;
    int       sampler_slot;
    uint8_t   sampler_dim;
    int       is_const_i32;
    int32_t   const_i32;
    int       is_const_f32;
    float     const_f32;
} CG_VAL;

typedef struct _CG_ARG_INDEX
{
    const AST_NODE *expr;
    CG_VAL value;
    struct _CG_ARG_INDEX *next;
} CG_ARG_INDEX;

/* Lvalue descriptor for assignments, inc/dec, and out/inout params */
typedef struct _CG_LVAL
{
    GLSL_TYPE type;           /* type of the addressed lvalue */
    uint32_t  vgpr_base;      /* base VGPR of storage (for static or dynamic indexing) */
    uint32_t  total_elems;    /* >0 if dynamic indexing into vgpr array */
    int       has_dyn_idx;
    uint32_t  dyn_idx_vgpr;
    int       has_swizzle;
    int       dyn_swizzle;
    uint32_t  dyn_vector_width;
    uint32_t  dyn_aggregate_count;
    struct { uint32_t width, stride; } dyn_aggregates[8]; /* At least two registers per selection axis. */
    uint8_t   swz_len;
    uint8_t   swz[4];
    int       is_ps_out;
    uint32_t  ps_out_idx;
    int       is_frag_depth;
    int       is_discarded_builtin; /* e.g. gl_PointSize (no HW export needed) */
} CG_LVAL;

typedef struct _CG_LOOP_FRAME
{
    uint32_t sgpr_break;  /* 2-SGPR pair accumulating lanes that executed break */
    uint32_t sgpr_cont;   /* 2-SGPR pair accumulating lanes that executed continue */
    int      is_switch;   /* 1 if switch (break only, continue targets enclosing loop) */
} CG_LOOP_FRAME;

typedef struct _CG_FUNC_FRAME
{
    GLSL_TYPE ret_type;
    uint32_t  ret_vgpr;
    uint32_t  ret_nregs;
    uint32_t  sgpr_ret_mask; /* 2-SGPR pair accumulating lanes that executed return */
    uint8_t   has_ret_mask;
} CG_FUNC_FRAME;

typedef struct _CG_STAGE
{
    int                    is_ps;
    const GLSL_PARSE_UNIT *unit;
    CG_PROGRAM_LAYOUT     *layout;
    GLSL_GCN_STAGE_OUT    *stage_out;

    /* Machine code buffer */
    uint32_t              *code;
    uint32_t               code_len;
    uint32_t               code_cap;

    /* Register allocation */
    uint32_t               vgpr_cur;
    uint32_t               max_vgpr_used;
    uint32_t               max_sgpr_used;
    uint32_t               sgpr_cf_cursor; /* allocates pairs from SGPR_CF_BASE..SGPR_CF_LIMIT */
    uint32_t               sgpr_live_mask; /* PS live mask pair when Kill/WQM/EarlyRet, else 0 */
    uint8_t                has_live_mask;

    /* Built-in VGPRs */
    uint32_t               v_pos_out;      /* VS gl_Position (4 VGPRs) */
    uint32_t               v_vertex_id;    /* VS gl_VertexID */
    uint32_t               v_instance_id;  /* VS gl_InstanceID */
    uint32_t               v_persp_ij;     /* PS v0..v1 */
    uint32_t               v_linear_ij;    /* PS optional linear ij */
    uint32_t               v_frag_coord;   /* PS gl_FragCoord (4 VGPRs) */
    uint32_t               v_front_facing; /* PS gl_FrontFacing (1 VGPR, -1 or 0) */
    uint32_t               v_frag_depth;   /* PS gl_FragDepth (1 VGPR) */
    uint8_t                frag_depth_written;

    /* PS outputs */
    CG_PS_OUT_INFO         ps_outs[CG_MAX_VARS];
    uint32_t               ps_out_count;

    /* Symbol table */
    CG_VAR                 vars[CG_MAX_VARS];
    uint32_t               var_count;
    uint32_t               scope_depth;
    uint32_t               function_var_base;

    /* Functions in this translation unit */
    const AST_NODE        *funcs[CG_MAX_FUNCS];
    uint32_t               func_count;

    /* Active control-flow & call frames */
    CG_LOOP_FRAME          loop_stack[CG_MAX_CF_DEPTH];
    uint32_t               loop_depth;
    CG_FUNC_FRAME          func_stack[CG_MAX_CALL_DEPTH];
    uint32_t               func_depth;

    /* Cached SRV/SAMP/CB slot in temp SGPRs (invalidated across CF merges) */
    int                    failed;
    char                   error[256];
} CG_STAGE;

/* ============================================================================
 * Error & Code Buffer Helpers
 * ============================================================================ */

static void
cg_fail(CG_STAGE *c, const char *fmt, ...)
{
    va_list ap;
    if (c->failed)
        return;
    c->failed = 1;
    va_start(ap, fmt);
    vsnprintf(c->error, sizeof(c->error), fmt, ap);
    va_end(ap);
}

static void
track_sgpr(CG_STAGE *c, uint32_t s, uint32_t count)
{
    if (s < 104u && count > 0u)
    {
        uint32_t hi = s + count - 1u;
        if (hi < 104u && hi > c->max_sgpr_used)
            c->max_sgpr_used = hi;
    }
}

static void
track_vgpr(CG_STAGE *c, uint32_t v, uint32_t count)
{
    if (v < 256u && count > 0u)
    {
        uint32_t hi = v + count - 1u;
        if (hi < 256u && hi > c->max_vgpr_used)
            c->max_vgpr_used = hi;
    }
}

static uint32_t
alloc_vgprs(CG_STAGE *c, uint32_t count)
{
    uint32_t base;
    if (count == 0u)
        return c->vgpr_cur;
    if (c->vgpr_cur + count > 256u)
    {
        cg_fail(c, "VGPR budget exhausted (>256 VGPRs)");
        return 0u;
    }
    base = c->vgpr_cur;
    c->vgpr_cur += count;
    track_vgpr(c, base, count);
    return base;
}

static uint32_t
alloc_cf_sgpr_pair(CG_STAGE *c)
{
    uint32_t s;
    if (c->sgpr_cf_cursor > SGPR_CF_LIMIT)
    {
        cg_fail(c, "SGPR control-flow stack overflow");
        return SGPR_CF_BASE;
    }
    s = c->sgpr_cf_cursor;
    c->sgpr_cf_cursor += 2u;
    track_sgpr(c, s, 2u);
    return s;
}

static void
free_cf_sgpr_pair(CG_STAGE *c, uint32_t s)
{
    if (c->sgpr_cf_cursor >= SGPR_CF_BASE + 2u && c->sgpr_cf_cursor - 2u == s)
        c->sgpr_cf_cursor -= 2u;
}

static void
emit_dw(CG_STAGE *c, uint32_t dw)
{
    if (c->failed)
        return;
    if (c->code_len >= c->code_cap)
    {
        uint32_t ncap = (c->code_cap == 0u) ? 512u : (c->code_cap * 2u);
        uint32_t *nb;
        if (ncap > CG_MAX_CODE_DWORDS)
        {
            cg_fail(c, "shader exceeded %u instruction dwords", CG_MAX_CODE_DWORDS);
            return;
        }
        nb = (uint32_t *)realloc(c->code, (size_t)ncap * sizeof(uint32_t));
        if (!nb)
        {
            cg_fail(c, "out of memory growing GCN code buffer");
            return;
        }
        c->code = nb;
        c->code_cap = ncap;
    }
    c->code[c->code_len++] = dw;
}

/* ============================================================================
 * GCN 1.1 (Bonaire) Instruction Emitters
 * ============================================================================ */

static void
emit_sop1(CG_STAGE *c, uint32_t op, uint32_t sdst, uint32_t ssrc0)
{
    uint32_t is64 = (op == SOP1_MOV_B64 || op == SOP1_NOT_B64 ||
                     op == SOP1_WQM_B64 || op == SOP1_AND_SAVEEXEC_B64) ? 2u : 1u;
    track_sgpr(c, sdst, is64);
    track_sgpr(c, ssrc0, is64);
    emit_dw(c, 0xBE800000u | ((sdst & 0x7Fu) << 16) | ((op & 0xFFu) << 8) | (ssrc0 & 0xFFu));
}

static void
emit_sop1_imm(CG_STAGE *c, uint32_t op, uint32_t sdst, uint32_t imm)
{
    track_sgpr(c, sdst, 1u);
    emit_dw(c, 0xBE800000u | ((sdst & 0x7Fu) << 16) | ((op & 0xFFu) << 8) | GCN_SRC_LITERAL);
    emit_dw(c, imm);
}

static void
emit_sop2(CG_STAGE *c, uint32_t op, uint32_t sdst, uint32_t ssrc0, uint32_t ssrc1)
{
    uint32_t is64 = (op == SOP2_AND_B64 || op == SOP2_OR_B64 ||
                     op == SOP2_XOR_B64 || op == SOP2_ANDN2_B64) ? 2u : 1u;
    track_sgpr(c, sdst, is64);
    track_sgpr(c, ssrc0, is64);
    track_sgpr(c, ssrc1, is64);
    emit_dw(c, 0x80000000u | ((op & 0x7Fu) << 23) | ((sdst & 0x7Fu) << 16) |
               ((ssrc1 & 0xFFu) << 8) | (ssrc0 & 0xFFu));
}

static uint32_t
emit_sopp(CG_STAGE *c, uint32_t op, uint16_t simm16)
{
    uint32_t pos = c->code_len;
    emit_dw(c, 0xBF800000u | ((op & 0x7Fu) << 16) | (uint32_t)simm16);
    return pos;
}

static void
patch_sopp_branch(CG_STAGE *c, uint32_t br_pc, uint32_t target_pc)
{
    int32_t rel;
    if (c->failed || br_pc >= c->code_len)
        return;
    rel = (int32_t)target_pc - (int32_t)br_pc - 1;
    if (rel < -32768 || rel > 32767)
    {
        cg_fail(c, "branch target out of 16-bit signed range (%d dwords)", rel);
        return;
    }
    c->code[br_pc] = (c->code[br_pc] & 0xFFFF0000u) | ((uint32_t)(uint16_t)(int16_t)rel);
}

static void
emit_waitcnt(CG_STAGE *c, uint16_t imm)
{
    emit_sopp(c, SOPP_WAITCNT, imm);
}

static void
emit_smrd_imm(CG_STAGE *c, uint32_t op, uint32_t sdst, uint32_t sbase, uint32_t dw_off)
{
    uint32_t dcnt = (op == SMRD_LOAD_DWORDX8) ? 8u :
                    (op == SMRD_LOAD_DWORDX4 || op == SMRD_BUFFER_LOAD_DWORDX4) ? 4u :
                    (op == SMRD_LOAD_DWORDX2) ? 2u : 1u;
    uint32_t bcnt = (op >= SMRD_BUFFER_LOAD_DWORD) ? 4u : 2u;
    track_sgpr(c, sdst, dcnt);
    track_sgpr(c, sbase, bcnt);
    if (dw_off <= 0xFFu)
    {
        emit_dw(c, 0xC0000000u | ((op & 0x1Fu) << 22) | ((sdst & 0x7Fu) << 15) |
                   (((sbase >> 1) & 0x3Fu) << 9) | (1u << 8) | (dw_off & 0xFFu));
    }
    else
    {
        /* SMRD imm=0 takes BYTE offset in an SGPR! */
        uint32_t so = SGPR_SCRATCH0 + 3u;
        emit_sop1_imm(c, SOP1_MOV_B32, so, dw_off << 2);
        emit_dw(c, 0xC0000000u | ((op & 0x1Fu) << 22) | ((sdst & 0x7Fu) << 15) |
                   (((sbase >> 1) & 0x3Fu) << 9) | (0u << 8) | (so & 0xFFu));
    }
}

static void
emit_vop1(CG_STAGE *c, uint32_t op, uint32_t vdst, uint32_t src0)
{
    track_vgpr(c, vdst, 1u);
    if (src0 >= 256u) track_vgpr(c, src0 - 256u, 1u);
    else track_sgpr(c, src0, 1u);
    emit_dw(c, 0x7E000000u | ((vdst & 0xFFu) << 17) | ((op & 0xFFu) << 9) | (src0 & 0x1FFu));
}

static void
emit_vop1_imm(CG_STAGE *c, uint32_t op, uint32_t vdst, uint32_t imm)
{
    track_vgpr(c, vdst, 1u);
    emit_dw(c, 0x7E000000u | ((vdst & 0xFFu) << 17) | ((op & 0xFFu) << 9) | GCN_SRC_LITERAL);
    emit_dw(c, imm);
}

/* Inline constant helper for VOP1/VOP2/VOP3 */
static uint32_t
gcn_inline_const_u32(uint32_t bits)
{
    if (bits <= 64u) return 128u + bits;
    if (bits >= 0xFFFFFFF0u) return 192u + (0u - bits); /* -1..-16 -> 193..208 */
    if (bits == 0x3F000000u) return GCN_SRC_HALF_F32;
    if (bits == 0xBF000000u) return GCN_SRC_NEG_HALF_F32;
    if (bits == 0x3F800000u) return GCN_SRC_ONE_F32;
    if (bits == 0xBF800000u) return GCN_SRC_NEG_ONE_F32;
    if (bits == 0x40000000u) return GCN_SRC_TWO_F32;
    if (bits == 0xC0000000u) return GCN_SRC_NEG_TWO_F32;
    if (bits == 0x40800000u) return GCN_SRC_FOUR_F32;
    if (bits == 0xC0800000u) return 247u; /* -4.0 */
    return GCN_SRC_LITERAL;
}

static void
emit_v_mov_imm(CG_STAGE *c, uint32_t vdst, uint32_t bits)
{
    uint32_t ic = gcn_inline_const_u32(bits);
    if (ic != GCN_SRC_LITERAL)
        emit_vop1(c, VOP1_MOV_B32, vdst, ic);
    else
        emit_vop1_imm(c, VOP1_MOV_B32, vdst, bits);
}

static void
emit_v_mov_f32(CG_STAGE *c, uint32_t vdst, float f)
{
    emit_v_mov_imm(c, vdst, f32_to_u32(f));
}

static void
emit_vop2(CG_STAGE *c, uint32_t op, uint32_t vdst, uint32_t src0, uint32_t vsrc1)
{
    track_vgpr(c, vdst, 1u);
    track_vgpr(c, vsrc1, 1u);
    if (src0 >= 256u) track_vgpr(c, src0 - 256u, 1u);
    else track_sgpr(c, src0, 1u);
    emit_dw(c, ((op & 0x3Fu) << 25) | ((vdst & 0xFFu) << 17) |
               ((vsrc1 & 0xFFu) << 9) | (src0 & 0x1FFu));
}

static void
emit_vop2_imm(CG_STAGE *c, uint32_t op, uint32_t vdst, uint32_t imm, uint32_t vsrc1)
{
    uint32_t ic = gcn_inline_const_u32(imm);
    if (ic != GCN_SRC_LITERAL)
    {
        emit_vop2(c, op, vdst, ic, vsrc1);
        return;
    }
    track_vgpr(c, vdst, 1u);
    track_vgpr(c, vsrc1, 1u);
    emit_dw(c, ((op & 0x3Fu) << 25) | ((vdst & 0xFFu) << 17) |
               ((vsrc1 & 0xFFu) << 9) | GCN_SRC_LITERAL);
    emit_dw(c, imm);
}

static void
emit_vop3(CG_STAGE *c, uint32_t op, uint32_t vdst,
          uint32_t src0, uint32_t src1, uint32_t src2,
          uint32_t abs3, uint32_t neg3, uint32_t clamp)
{
    uint32_t dw0, dw1;
    if (op < 0x100u) track_sgpr(c, vdst, 2u);
    else             track_vgpr(c, vdst, 1u);
    if (src0 >= 256u) track_vgpr(c, src0 - 256u, 1u); else track_sgpr(c, src0, 1u);
    if (src1 >= 256u) track_vgpr(c, src1 - 256u, 1u); else track_sgpr(c, src1, 1u);
    if (src2 >= 256u) track_vgpr(c, src2 - 256u, 1u); else track_sgpr(c, src2, 1u);
    dw0 = 0xD0000000u | ((op & 0x1FFu) << 17) | ((clamp & 1u) << 11) |
          ((abs3 & 7u) << 8) | (vdst & 0xFFu);
    dw1 = ((neg3 & 7u) << 29) | ((src2 & 0x1FFu) << 18) |
          ((src1 & 0x1FFu) << 9) | (src0 & 0x1FFu);
    emit_dw(c, dw0);
    emit_dw(c, dw1);
}

static void
emit_vintrp(CG_STAGE *c, uint32_t op, uint32_t vdst, uint32_t vsrc, uint32_t attr, uint32_t chan)
{
    track_vgpr(c, vdst, 1u);
    if (op != VINTRP_MOV_F32)
        track_vgpr(c, vsrc, 1u);
    emit_dw(c, 0xC8000000u | ((vdst & 0xFFu) << 18) | ((op & 3u) << 16) |
               ((attr & 0x3Fu) << 10) | ((chan & 3u) << 8) | (vsrc & 0xFFu));
}

static void
emit_ds_swizzle(CG_STAGE *c, uint32_t vdst, uint32_t vsrc, uint16_t offset16)
{
    track_vgpr(c, vdst, 1u);
    track_vgpr(c, vsrc, 1u);
    emit_dw(c, 0xD8000000u | (DS_SWIZZLE_B32 << 18) | (uint32_t)offset16);
    emit_dw(c, ((vdst & 0xFFu) << 24) | (vsrc & 0xFFu));
}

static void
emit_mubuf(CG_STAGE *c, uint32_t op, uint32_t vdata, uint32_t vaddr,
           uint32_t srsrc, uint32_t soff, uint32_t offen, uint32_t idxen, uint32_t imm_off)
{
    uint32_t dcnt = (op == MUBUF_LOAD_DWORDX4 || op == MUBUF_LOAD_FORMAT_XYZW) ? 4u : 1u;
    uint32_t acnt = offen + idxen;
    track_vgpr(c, vdata, dcnt);
    if (acnt) track_vgpr(c, vaddr, acnt);
    track_sgpr(c, srsrc, 4u);
    if (soff < 104u) track_sgpr(c, soff, 1u);
    emit_dw(c, 0xE0000000u | ((op & 0x7Fu) << 18) | ((idxen & 1u) << 13) |
               ((offen & 1u) << 12) | (imm_off & 0xFFFu));
    emit_dw(c, ((soff & 0xFFu) << 24) | (((srsrc >> 2) & 0x1Fu) << 16) |
               ((vdata & 0xFFu) << 8) | (acnt ? (vaddr & 0xFFu) : 0u));
}

static void
emit_mimg(CG_STAGE *c, uint32_t op, uint32_t vdata, uint32_t dcnt,
          uint32_t vaddr, uint32_t acnt, uint32_t srsrc, uint32_t ssamp,
          uint32_t dmask, uint32_t unorm, uint32_t da)
{
    track_vgpr(c, vdata, dcnt);
    track_vgpr(c, vaddr, acnt);
    track_sgpr(c, srsrc, 8u);
    if (op >= MIMG_SAMPLE)
        track_sgpr(c, ssamp, 4u);
    emit_dw(c, 0xF0000000u | ((op & 0x7Fu) << 18) | ((da & 1u) << 14) |
               ((unorm & 1u) << 12) | ((dmask & 0xFu) << 8));
    emit_dw(c, (((op >= MIMG_SAMPLE ? (ssamp >> 2) : 0u) & 0x1Fu) << 21) |
               (((srsrc >> 2) & 0x1Fu) << 16) | ((vdata & 0xFFu) << 8) | (vaddr & 0xFFu));
}

static void
emit_exp(CG_STAGE *c, uint32_t tgt,
         uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3,
         uint32_t en, uint32_t done, uint32_t vm)
{
    uint32_t e0 = (en & 1u) ? (v0 & 0xFFu) : 0u;
    uint32_t e1 = (en & 2u) ? (v1 & 0xFFu) : 0u;
    uint32_t e2 = (en & 4u) ? (v2 & 0xFFu) : 0u;
    uint32_t e3 = (en & 8u) ? (v3 & 0xFFu) : 0u;
    if (en & 1u) track_vgpr(c, v0, 1u);
    if (en & 2u) track_vgpr(c, v1, 1u);
    if (en & 4u) track_vgpr(c, v2, 1u);
    if (en & 8u) track_vgpr(c, v3, 1u);
    emit_dw(c, 0xF8000000u | ((vm & 1u) << 12) | ((done & 1u) << 11) |
               ((tgt & 0x3Fu) << 4) | (en & 0xFu));
    emit_dw(c, (e3 << 24) | (e2 << 16) | (e1 << 8) | e0);
}

/* ============================================================================
 * Section 2: Type Layout, AST Pre-Scan, and Program Linker / Reflection
 * ============================================================================ */

static uint32_t
align_up(uint32_t v, uint32_t a)
{
    if (a <= 1u) return v;
    return (v + a - 1u) & ~(a - 1u);
}

static uint32_t
type_scalar_count(const GLSL_PARSE_UNIT *u, const GLSL_TYPE *t)
{
    uint32_t elem = 1u;
    if (t->base == GLSL_BT_VOID || t->base == GLSL_BT_SAMPLER)
        return 0u;
    if (t->base == GLSL_BT_STRUCT)
    {
        elem = 0u;
        if (u && t->struct_idx >= 0 && (uint32_t)t->struct_idx < u->struct_count)
        {
            const GLSL_STRUCT_DEF *sd = &u->structs[t->struct_idx];
            for (uint32_t i = 0u; i < sd->field_count; ++i)
                elem += type_scalar_count(u, &sd->fields[i].type);
        }
    }
    else
    {
        uint32_t r = t->rows ? t->rows : 1u;
        uint32_t c = t->cols ? t->cols : 1u;
        elem = r * c;
    }
    if (t->array_len > 0u)
        elem *= t->array_len;
    return elem;
}

static uint32_t
type_vec4_slots(const GLSL_PARSE_UNIT *u, const GLSL_TYPE *t)
{
    uint32_t elem = 1u;
    if (t->base == GLSL_BT_VOID || t->base == GLSL_BT_SAMPLER)
        return 0u;
    if (t->base == GLSL_BT_STRUCT)
    {
        elem = 0u;
        if (u && t->struct_idx >= 0 && (uint32_t)t->struct_idx < u->struct_count)
        {
            const GLSL_STRUCT_DEF *sd = &u->structs[t->struct_idx];
            for (uint32_t i = 0u; i < sd->field_count; ++i)
                elem += type_vec4_slots(u, &sd->fields[i].type);
        }
        if (elem == 0u) elem = 1u;
    }
    else
    {
        elem = t->cols ? (uint32_t)t->cols : 1u;
    }
    if (t->array_len > 0u)
        elem *= t->array_len;
    return elem ? elem : 1u;
}

static void
std140_type_layout(const GLSL_PARSE_UNIT *u, const GLSL_TYPE *t,
                   uint32_t *out_align, uint32_t *out_size,
                   uint32_t *out_arr_stride, uint32_t *out_mat_stride)
{
    uint32_t align = 4u, size = 4u, arr_stride = 0u, mat_stride = 16u;
    GLSL_TYPE elem_t = *t;
    elem_t.array_len = 0u;

    if (elem_t.base == GLSL_BT_STRUCT)
    {
        uint32_t max_a = 16u;
        uint32_t off = 0u;
        if (u && elem_t.struct_idx >= 0 && (uint32_t)elem_t.struct_idx < u->struct_count)
        {
            const GLSL_STRUCT_DEF *sd = &u->structs[elem_t.struct_idx];
            for (uint32_t i = 0u; i < sd->field_count; ++i)
            {
                uint32_t fa, fs, fas, fms;
                std140_type_layout(u, &sd->fields[i].type, &fa, &fs, &fas, &fms);
                if (fa > max_a) max_a = fa;
                off = align_up(off, fa) + fs;
            }
        }
        align = align_up(max_a, 16u);
        size = align_up(off, align);
    }
    else if (elem_t.cols > 1u)
    {
        /* Column-major matrix: C columns, each aligned to vec4 (16 B) in std140 */
        align = 16u;
        mat_stride = 16u;
        size = (uint32_t)elem_t.cols * 16u;
    }
    else
    {
        uint32_t r = elem_t.rows ? elem_t.rows : 1u;
        if (r == 1u)      { align = 4u;  size = 4u;  }
        else if (r == 2u) { align = 8u;  size = 8u;  }
        else if (r == 3u) { align = 16u; size = 12u; }
        else              { align = 16u; size = 16u; }
    }

    if (t->array_len > 0u)
    {
        align = align_up(align, 16u);
        arr_stride = align_up(size, 16u);
        size = arr_stride * (uint32_t)t->array_len;
    }

    if (out_align)      *out_align = align;
    if (out_size)       *out_size = size;
    if (out_arr_stride) *out_arr_stride = arr_stride;
    if (out_mat_stride) *out_mat_stride = mat_stride;
}

typedef struct _PRESCAN_INFO
{
    uint32_t builtin_uniform_mask; /* bit (GLSL_BUILTIN_UNIFORM) */
    uint32_t builtin_attrib_mask;  /* bit (GLSL_BUILTIN_ATTRIB) */
    uint32_t texcoord_mask;        /* bits 0..7 for gl_TexCoord[k] */
    uint8_t  uses_gl_front_color;
    uint8_t  uses_gl_color_in;
    uint8_t  uses_gl_front_sec_color;
    uint8_t  uses_gl_sec_color_in;
    uint8_t  uses_gl_fog_frag_coord;
    uint8_t  uses_vertex_id;
    uint8_t  uses_instance_id;
    uint8_t  uses_point_size;
    uint8_t  uses_kill;
    uint8_t  needs_wqm;
    uint8_t  uses_frag_coord;
    uint8_t  uses_front_facing;
    uint8_t  uses_frag_depth;
    uint8_t  uses_frag_color;
    uint32_t frag_data_mask;       /* bits 0..7 for gl_FragData[k] */
    uint8_t  uses_tex_sample;
    uint8_t  has_early_ret;
} PRESCAN_INFO;

static int
is_implicit_lod_tex_fn(const char *nm)
{
    return strcmp(nm, "texture") == 0 ||
           strcmp(nm, "texture1D") == 0 ||
           strcmp(nm, "texture2D") == 0 ||
           strcmp(nm, "textureCube") == 0 ||
           strcmp(nm, "texture3D") == 0 ||
           strcmp(nm, "texture2DRect") == 0 ||
           strcmp(nm, "shadow1D") == 0 ||
           strcmp(nm, "shadow1DProj") == 0 ||
           strcmp(nm, "shadow2D") == 0 ||
           strcmp(nm, "shadow2DProj") == 0 ||
           strcmp(nm, "textureOffset") == 0 ||
           strcmp(nm, "textureProj") == 0 ||
           strcmp(nm, "textureProjOffset") == 0 ||
           strcmp(nm, "texture1DProj") == 0 ||
           strcmp(nm, "texture2DProj") == 0 ||
           strcmp(nm, "texture3DProj") == 0 ||
           strcmp(nm, "texture2DRectProj") == 0;
}

static int
is_any_tex_fn(const char *nm)
{
    return is_implicit_lod_tex_fn(nm) ||
           strcmp(nm, "textureLod") == 0 ||
           strcmp(nm, "texture2DLod") == 0 ||
           strcmp(nm, "textureCubeLod") == 0 ||
           strcmp(nm, "textureGrad") == 0 ||
           strcmp(nm, "textureLodOffset") == 0 ||
           strcmp(nm, "textureGradOffset") == 0 ||
           strcmp(nm, "textureProjLod") == 0 ||
           strcmp(nm, "textureProjLodOffset") == 0 ||
           strcmp(nm, "textureProjGrad") == 0 ||
           strcmp(nm, "textureProjGradOffset") == 0 ||
           strcmp(nm, "texelFetch") == 0 ||
           strcmp(nm, "texelFetchOffset") == 0 ||
           strcmp(nm, "textureSize") == 0;
}

static void
prescan_node(const AST_NODE *n, int is_ps, PRESCAN_INFO *ps, int depth_in_cf)
{
    if (!n)
        return;
    switch (n->kind)
    {
        case AST_IDENT:
        {
            const char *s = n->u.ident.name;
            if (!s) break;
            if (strncmp(s, "gl_", 3) != 0) break;
            if (strcmp(s, "gl_ModelViewProjectionMatrix") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_MVP_MATRIX);
            else if (strcmp(s, "gl_ModelViewMatrix") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_MV_MATRIX);
            else if (strcmp(s, "gl_ProjectionMatrix") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_PROJ_MATRIX);
            else if (strcmp(s, "gl_ModelViewMatrixInverse") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_MV_INV_MATRIX);
            else if (strcmp(s, "gl_ProjectionMatrixInverse") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_PROJ_INV_MATRIX);
            else if (strcmp(s, "gl_NormalMatrix") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_NORMAL_MATRIX);
            else if (strcmp(s, "gl_DepthRange") == 0)
                ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_DEPTH_RANGE);
            else if (strcmp(s, "gl_Vertex") == 0)
                ps->builtin_attrib_mask |= (1u << GLSL_ATTRIB_GL_VERTEX);
            else if (strcmp(s, "gl_Normal") == 0)
                ps->builtin_attrib_mask |= (1u << GLSL_ATTRIB_GL_NORMAL);
            else if (strcmp(s, "gl_Color") == 0)
            {
                if (!is_ps) ps->builtin_attrib_mask |= (1u << GLSL_ATTRIB_GL_COLOR);
                else        ps->uses_gl_color_in = 1u;
            }
            else if (strcmp(s, "gl_SecondaryColor") == 0)
            {
                if (!is_ps) ps->builtin_attrib_mask |= (1u << GLSL_ATTRIB_GL_SECONDARY_COLOR);
                else        ps->uses_gl_sec_color_in = 1u;
            }
            else if (strcmp(s, "gl_FogCoord") == 0)
                ps->builtin_attrib_mask |= (1u << GLSL_ATTRIB_GL_FOG_COORD);
            else if (strncmp(s, "gl_MultiTexCoord", 16) == 0 && s[16] >= '0' && s[16] <= '7' && s[17] == '\0')
                ps->builtin_attrib_mask |= (1u << (GLSL_ATTRIB_GL_TEXCOORD0 + (uint32_t)(s[16] - '0')));
            else if (strcmp(s, "gl_FrontColor") == 0 || strcmp(s, "gl_BackColor") == 0)
                ps->uses_gl_front_color = 1u;
            else if (strcmp(s, "gl_FrontSecondaryColor") == 0 || strcmp(s, "gl_BackSecondaryColor") == 0)
                ps->uses_gl_front_sec_color = 1u;
            else if (strcmp(s, "gl_FogFragCoord") == 0)
                ps->uses_gl_fog_frag_coord = 1u;
            else if (strcmp(s, "gl_VertexID") == 0)
                ps->uses_vertex_id = 1u;
            else if (strcmp(s, "gl_InstanceID") == 0)
                ps->uses_instance_id = 1u;
            else if (strcmp(s, "gl_PointSize") == 0)
                ps->uses_point_size = 1u;
            else if (strcmp(s, "gl_FragCoord") == 0)
                ps->uses_frag_coord = 1u;
            else if (strcmp(s, "gl_FrontFacing") == 0)
                ps->uses_front_facing = 1u;
            else if (strcmp(s, "gl_FragDepth") == 0)
                ps->uses_frag_depth = 1u;
            else if (strcmp(s, "gl_FragColor") == 0)
                ps->uses_frag_color = 1u;
            break;
        }
        case AST_INDEX:
        {
            if (n->u.index.base && n->u.index.base->kind == AST_IDENT && n->u.index.base->u.ident.name)
            {
                const char *bn = n->u.index.base->u.ident.name;
                int has_c = (n->u.index.index && n->u.index.index->kind == AST_LIT_INT);
                int32_t cv = has_c ? n->u.index.index->u.ival : -1;
                if (strcmp(bn, "gl_TexCoord") == 0)
                {
                    if (has_c && cv >= 0 && cv < 8) ps->texcoord_mask |= (1u << cv);
                    else ps->texcoord_mask |= 0x0Fu; /* conservative 4 slots on dynamic index */
                }
                else if (strcmp(bn, "gl_TextureMatrix") == 0)
                {
                    if (has_c && cv >= 0 && cv < 8)
                        ps->builtin_uniform_mask |= (1u << (GLSL_BUILTIN_TEX_MATRIX_0 + (uint32_t)cv));
                    else
                        ps->builtin_uniform_mask |= (0xFu << GLSL_BUILTIN_TEX_MATRIX_0);
                }
                else if (strcmp(bn, "gl_FragData") == 0)
                {
                    if (has_c && cv >= 0 && cv < 8) ps->frag_data_mask |= (1u << cv);
                    else ps->frag_data_mask |= 0x0Fu;
                }
            }
            prescan_node(n->u.index.base, is_ps, ps, depth_in_cf);
            prescan_node(n->u.index.index, is_ps, ps, depth_in_cf);
            break;
        }
        case AST_CALL:
        {
            const char *fn = n->u.call.name;
            if (!n->u.call.is_type_ctor && fn)
            {
                if (strcmp(fn, "dFdx") == 0 || strcmp(fn, "dFdy") == 0 || strcmp(fn, "fwidth") == 0)
                    ps->needs_wqm = 1u;
                if (is_implicit_lod_tex_fn(fn))
                    ps->needs_wqm = 1u;
                if (is_any_tex_fn(fn))
                    ps->uses_tex_sample = 1u;
                if (strcmp(fn, "ftransform") == 0)
                {
                    ps->builtin_uniform_mask |= (1u << GLSL_BUILTIN_MVP_MATRIX);
                    ps->builtin_attrib_mask |= (1u << GLSL_ATTRIB_GL_VERTEX);
                }
            }
            for (uint32_t i = 0u; i < n->u.call.args.count; ++i)
                prescan_node(n->u.call.args.items[i], is_ps, ps, depth_in_cf);
            break;
        }
        case AST_DISCARD:
            ps->uses_kill = 1u;
            break;
        case AST_RETURN:
            if (depth_in_cf > 0)
                ps->has_early_ret = 1u;
            prescan_node(n->u.ret_stmt.expr, is_ps, ps, depth_in_cf);
            break;
        case AST_UNARY:
            prescan_node(n->u.unary.operand, is_ps, ps, depth_in_cf);
            break;
        case AST_BINARY:
            prescan_node(n->u.binary.lhs, is_ps, ps, depth_in_cf);
            prescan_node(n->u.binary.rhs, is_ps, ps, depth_in_cf);
            break;
        case AST_TERNARY:
            prescan_node(n->u.ternary.cond, is_ps, ps, depth_in_cf);
            prescan_node(n->u.ternary.then_e, is_ps, ps, depth_in_cf);
            prescan_node(n->u.ternary.else_e, is_ps, ps, depth_in_cf);
            break;
        case AST_ASSIGN:
            prescan_node(n->u.assign.lhs, is_ps, ps, depth_in_cf);
            prescan_node(n->u.assign.rhs, is_ps, ps, depth_in_cf);
            break;
        case AST_FIELD:
            prescan_node(n->u.field.base, is_ps, ps, depth_in_cf);
            break;
        case AST_INCDEC:
            prescan_node(n->u.incdec.operand, is_ps, ps, depth_in_cf);
            break;
        case AST_ARRAY_CTOR:
            for (uint32_t i = 0u; i < n->u.array_ctor.args.count; ++i)
                prescan_node(n->u.array_ctor.args.items[i], is_ps, ps, depth_in_cf);
            break;
        case AST_BLOCK:
            for (uint32_t i = 0u; i < n->u.block.stmts.count; ++i)
                prescan_node(n->u.block.stmts.items[i], is_ps, ps, depth_in_cf);
            break;
        case AST_VAR_DECL:
            for (const AST_NODE *d = n; d; d = d->u.var_decl.next_decl)
                prescan_node(d->u.var_decl.init, is_ps, ps, depth_in_cf);
            break;
        case AST_EXPR_STMT:
            prescan_node(n->u.expr_stmt.expr, is_ps, ps, depth_in_cf);
            break;
        case AST_IF:
            prescan_node(n->u.if_stmt.cond, is_ps, ps, depth_in_cf);
            prescan_node(n->u.if_stmt.then_s, is_ps, ps, depth_in_cf + 1);
            prescan_node(n->u.if_stmt.else_s, is_ps, ps, depth_in_cf + 1);
            break;
        case AST_FOR:
            prescan_node(n->u.for_stmt.init, is_ps, ps, depth_in_cf);
            prescan_node(n->u.for_stmt.cond, is_ps, ps, depth_in_cf + 1);
            prescan_node(n->u.for_stmt.step, is_ps, ps, depth_in_cf + 1);
            prescan_node(n->u.for_stmt.body, is_ps, ps, depth_in_cf + 1);
            break;
        case AST_WHILE:
        case AST_DO_WHILE:
            prescan_node(n->u.while_stmt.cond, is_ps, ps, depth_in_cf + 1);
            prescan_node(n->u.while_stmt.body, is_ps, ps, depth_in_cf + 1);
            break;
        case AST_SWITCH:
            prescan_node(n->u.switch_stmt.expr, is_ps, ps, depth_in_cf);
            for (uint32_t i = 0u; i < n->u.switch_stmt.cases.count; ++i)
                prescan_node(n->u.switch_stmt.cases.items[i], is_ps, ps, depth_in_cf + 1);
            break;
        case AST_CASE:
            for (uint32_t i = 0u; i < n->u.case_stmt.stmts.count; ++i)
                prescan_node(n->u.case_stmt.stmts.items[i], is_ps, ps, depth_in_cf);
            break;
        case AST_FUNC_DEF:
            prescan_node(n->u.func_def.body, is_ps, ps, 0);
            break;
        case AST_UNIT:
            for (uint32_t i = 0u; i < n->u.unit.decls.count; ++i)
                prescan_node(n->u.unit.decls.items[i], is_ps, ps, 0);
            break;
        default:
            break;
    }
}

static int
find_uniform_by_name(const GLSL_GCN_PROGRAM_OUT *out, const char *name)
{
    for (uint32_t i = 0u; i < out->UniformCount; ++i)
    {
        if (strcmp(out->Uniforms[i].Name, name) == 0)
            return (int)i;
    }
    return -1;
}

static int
add_leaf_uniform(GLSL_GCN_PROGRAM_OUT *out, const char *name, const GLSL_TYPE *ty,
                 uint32_t builtin, uint32_t *io_cb0_off, char *err, size_t err_sz)
{
    int existing = find_uniform_by_name(out, name);
    if (existing >= 0)
        return existing;

    if (out->UniformCount >= GLSL_GCN_MAX_UNIFORMS)
    {
        snprintf(err, err_sz, "too many uniforms (>%u)", GLSL_GCN_MAX_UNIFORMS);
        return -1;
    }

    uint32_t idx = out->UniformCount;
    GLSL_GCN_UNIFORM_DESC *u = &out->Uniforms[idx];
    memset(u, 0, sizeof(*u));
    snprintf(u->Name, sizeof(u->Name), "%s", name);
    u->GlType = glsl_type_to_gl_enum(ty);
    u->BaseType = ty->base;
    u->Rows = ty->rows ? ty->rows : 1u;
    u->Cols = ty->cols ? ty->cols : 1u;
    u->ArraySize = ty->array_len ? ty->array_len : 1u;
    u->SamplerSlot = -1;
    u->BuiltIn = builtin;

    if (ty->base == GLSL_BT_SAMPLER)
    {
        uint32_t cnt = u->ArraySize;
        if (out->SamplerCount + cnt > GLSL_GCN_MAX_SAMPLERS)
        {
            snprintf(err, err_sz, "too many texture samplers (>%u)", GLSL_GCN_MAX_SAMPLERS);
            return -1;
        }
        u->CbOffset = 0xFFFFFFFFu;
        u->ElementStride = 0u;
        u->SamplerSlot = (int)out->SamplerCount;
        u->SamplerDim = ty->sampler_dim;
        for (uint32_t k = 0u; k < cnt; ++k)
            out->SamplerUniformIdx[out->SamplerCount + k] = (int)idx;
        out->SamplerCount += cnt;
    }
    else
    {
        uint32_t elem_stride = (u->Cols > 1u) ? (u->Cols * 16u) : 16u;
        uint32_t total = elem_stride * u->ArraySize;
        uint32_t off = align_up(*io_cb0_off, 16u);
        if (off + total > GLSL_GCN_MAX_CB0_BYTES)
        {
            snprintf(err, err_sz, "CB0 uniform storage exceeds %u bytes", GLSL_GCN_MAX_CB0_BYTES);
            return -1;
        }
        u->CbOffset = off;
        u->ElementStride = elem_stride;
        *io_cb0_off = off + total;
    }

    out->UniformCount++;
    return (int)idx;
}

static int
register_uniform_recursive(GLSL_GCN_PROGRAM_OUT *out, const GLSL_PARSE_UNIT *unit,
                           const char *prefix, const GLSL_TYPE *ty,
                           uint32_t *io_cb0_off, char *err, size_t err_sz)
{
    if (ty->base == GLSL_BT_STRUCT)
    {
        if (!unit || ty->struct_idx < 0 || (uint32_t)ty->struct_idx >= unit->struct_count)
        {
            snprintf(err, err_sz, "invalid struct uniform '%s'", prefix);
            return 0;
        }
        const GLSL_STRUCT_DEF *sd = &unit->structs[ty->struct_idx];
        uint32_t arr_n = ty->array_len ? ty->array_len : 1u;
        for (uint32_t a = 0u; a < arr_n; ++a)
        {
            for (uint32_t f = 0u; f < sd->field_count; ++f)
            {
                char fname[96];
                if (ty->array_len > 0u)
                    snprintf(fname, sizeof(fname), "%s[%u].%s", prefix, a, sd->fields[f].name);
                else
                    snprintf(fname, sizeof(fname), "%s.%s", prefix, sd->fields[f].name);
                if (!register_uniform_recursive(out, unit, fname, &sd->fields[f].type, io_cb0_off, err, err_sz))
                    return 0;
            }
        }
        return 1;
    }
    return add_leaf_uniform(out, prefix, ty, GLSL_BUILTIN_NONE, io_cb0_off, err, err_sz) >= 0;
}

static uint32_t
cb0_struct_size(const GLSL_PARSE_UNIT *unit, const GLSL_TYPE *ty)
{
    uint32_t sz = 0u;
    if (ty->base == GLSL_BT_STRUCT)
    {
        if (unit && ty->struct_idx >= 0 && (uint32_t)ty->struct_idx < unit->struct_count)
        {
            const GLSL_STRUCT_DEF *sd = &unit->structs[ty->struct_idx];
            for (uint32_t f = 0u; f < sd->field_count; ++f)
                sz += cb0_struct_size(unit, &sd->fields[f].type);
        }
    }
    else if (ty->base == GLSL_BT_SAMPLER)
    {
        return 0u;
    }
    else
    {
        uint32_t cols = ty->cols ? ty->cols : 1u;
        sz = (cols > 1u) ? (cols * 16u) : 16u;
    }
    if (ty->array_len > 0u)
        sz *= ty->array_len;
    return sz;
}

static int
register_ubo(CG_PROGRAM_LAYOUT *L, const GLSL_PARSE_UNIT *unit, const AST_NODE *blk,
             char *err, size_t err_sz)
{
    for (uint32_t i = 0u; i < L->ubo_count; ++i)
    {
        if (strcmp(L->ubos[i].block_name, blk->u.iface_block.block_name) == 0)
            return 1;
    }
    if (L->ubo_count >= GLSL_GCN_MAX_UBOS)
    {
        snprintf(err, err_sz, "too many uniform blocks (>%u, hardware CB1..CB3)", GLSL_GCN_MAX_UBOS);
        return 0;
    }

    uint32_t idx = L->ubo_count++;
    CG_UBO_INFO *ub = &L->ubos[idx];
    memset(ub, 0, sizeof(*ub));
    snprintf(ub->block_name, sizeof(ub->block_name), "%s", blk->u.iface_block.block_name);
    snprintf(ub->inst_name, sizeof(ub->inst_name), "%s", blk->u.iface_block.inst_name);
    ub->cb_slot = 1u + idx;
    ub->explicit_binding = blk->u.iface_block.binding;

    uint32_t off = 0u;
    for (uint32_t f = 0u; f < blk->u.iface_block.field_count; ++f)
    {
        if (ub->field_count >= CG_MAX_UBO_FIELDS)
        {
            snprintf(err, err_sz, "UBO '%s' has too many fields (>%u)", ub->block_name, CG_MAX_UBO_FIELDS);
            return 0;
        }
        const AST_BLOCK_FIELD *bf = &blk->u.iface_block.fields[f];
        CG_UBO_FIELD *uf = &ub->fields[ub->field_count++];
        uint32_t fa, fs, fas, fms;
        memset(uf, 0, sizeof(*uf));
        snprintf(uf->name, sizeof(uf->name), "%s", bf->name);
        uf->type = bf->type;
        std140_type_layout(unit, &bf->type, &fa, &fs, &fas, &fms);
        off = align_up(off, fa);
        uf->byte_offset = off;
        uf->array_stride = fas;
        uf->matrix_stride = fms;
        off += fs;
    }
    ub->byte_size = align_up(off, 16u);
    if (ub->byte_size < 16u) ub->byte_size = 16u;

    GLSL_GCN_UBO_DESC *od = &L->out->Ubos[idx];
    memset(od, 0, sizeof(*od));
    snprintf(od->BlockName, sizeof(od->BlockName), "%s", ub->block_name);
    od->CbSlot = ub->cb_slot;
    od->ByteSize = ub->byte_size;
    od->ExplicitBinding = ub->explicit_binding;
    L->out->UboCount = L->ubo_count;
    return 1;
}

static int
add_varying(CG_PROGRAM_LAYOUT *L, const GLSL_PARSE_UNIT *u,
            const char *name, const GLSL_TYPE *ty,
            uint8_t is_builtin, uint8_t builtin_idx,
            char *err, size_t err_sz)
{
    for (uint32_t i = 0u; i < L->varying_count; ++i)
    {
        if (is_builtin && L->varyings[i].is_builtin == is_builtin &&
            L->varyings[i].builtin_idx == builtin_idx)
            return (int)i;
        if (!is_builtin && !L->varyings[i].is_builtin &&
            strcmp(L->varyings[i].name, name) == 0)
            return (int)i;
    }
    uint32_t slots = type_vec4_slots(u, ty);
    if (L->varying_count >= GLSL_GCN_MAX_VARYINGS ||
        L->total_param_slots + slots > GLSL_GCN_MAX_VARYINGS)
    {
        snprintf(err, err_sz, "too many VS->PS varyings (>%u vec4 slots)", GLSL_GCN_MAX_VARYINGS);
        return -1;
    }

    uint32_t vi = L->varying_count++;
    CG_VARYING_INFO *v = &L->varyings[vi];
    memset(v, 0, sizeof(*v));
    snprintf(v->name, sizeof(v->name), "%s", name);
    v->type = *ty;
    v->param_slot = L->total_param_slots;
    v->slot_count = slots;
    v->is_flat = ty->is_flat || (ty->base == GLSL_BT_INT || ty->base == GLSL_BT_UINT || ty->base == GLSL_BT_BOOL);
    v->is_nopersp = (!v->is_flat && ty->is_nopersp) ? 1u : 0u;
    v->is_builtin = is_builtin;
    v->builtin_idx = builtin_idx;
    L->total_param_slots += slots;

    if (!v->is_flat)
    {
        if (v->is_nopersp) L->ps_uses_linear = 1u;
        else               L->ps_uses_persp = 1u;
    }
    return (int)vi;
}

static int
link_program_layout(const GLSL_GCN_LINK_INPUT *in,
                    const GLSL_PARSE_UNIT *vs_u, const GLSL_PARSE_UNIT *fs_u,
                    CG_PROGRAM_LAYOUT *L, GLSL_GCN_PROGRAM_OUT *out)
{
    PRESCAN_INFO vs_ps, fs_ps;
    uint32_t cb0_off = 0u;
    uint32_t used_loc_mask = 0u;

    memset(L, 0, sizeof(*L));
    L->out = out;
    out->FragCoordParamsOffset = 0xFFFFFFFFu;
    for (uint32_t i = 0u; i < GLSL_GCN_MAX_SAMPLERS; ++i)
        out->SamplerUniformIdx[i] = -1;

    memset(&vs_ps, 0, sizeof(vs_ps));
    memset(&fs_ps, 0, sizeof(fs_ps));
    prescan_node(vs_u->root, 0, &vs_ps, 0);
    prescan_node(fs_u->root, 1, &fs_ps, 0);

    L->vs_uses_vertex_id   = vs_ps.uses_vertex_id;
    L->vs_uses_instance_id = vs_ps.uses_instance_id;
    L->vs_uses_point_size  = vs_ps.uses_point_size;
    L->ps_uses_kill        = fs_ps.uses_kill;
    L->ps_needs_wqm        = fs_ps.needs_wqm;
    L->ps_uses_frag_coord  = fs_ps.uses_frag_coord;
    L->ps_uses_front_facing = fs_ps.uses_front_facing;
    L->ps_uses_depth_out   = fs_ps.uses_frag_depth;
    L->ps_frag_data_mask   = fs_ps.frag_data_mask;

    /* 1. Collect vertex attributes (generic VS inputs) */
    for (uint32_t i = 0u; i < vs_u->root->u.unit.decls.count; ++i)
    {
        const AST_NODE *d = vs_u->root->u.unit.decls.items[i];
        if (d->kind != AST_VAR_DECL) continue;
        for (const AST_NODE *v = d; v; v = v->u.var_decl.next_decl)
        {
            if (v->u.var_decl.storage != GLSL_STOR_IN) continue;
            if (strncmp(v->u.var_decl.name, "gl_", 3) == 0) continue;
            if (out->AttribCount >= GLSL_GCN_MAX_ATTRIBS)
            {
                snprintf(out->ErrorLog, sizeof(out->ErrorLog),
                         "too many vertex attributes (>%u)", GLSL_GCN_MAX_ATTRIBS);
                return 0;
            }
            GLSL_GCN_ATTRIB_DESC *a = &out->Attribs[out->AttribCount];
            memset(a, 0, sizeof(*a));
            snprintf(a->Name, sizeof(a->Name), "%s", v->u.var_decl.name);
            a->Location = v->u.var_decl.location;
            if (a->Location < 0 && in)
            {
                for (uint32_t k = 0u; k < in->ExplicitAttribCount; ++k)
                {
                    if (strcmp(in->ExplicitAttribs[k].Name, a->Name) == 0)
                    {
                        a->Location = in->ExplicitAttribs[k].Location;
                        break;
                    }
                }
            }
            if (a->Location >= 0 && a->Location < (int)GLSL_GCN_MAX_ATTRIBS)
                used_loc_mask |= (1u << (uint32_t)a->Location);
            a->SlotIndex = out->AttribCount;
            a->GlType = glsl_type_to_gl_enum(&v->u.var_decl.type);
            a->Components = v->u.var_decl.type.rows ? v->u.var_decl.type.rows : 1u;
            a->IsInt = (v->u.var_decl.type.base == GLSL_BT_INT ||
                        v->u.var_decl.type.base == GLSL_BT_UINT) ? 1u : 0u;
            a->BuiltIn = GLSL_ATTRIB_GENERIC;
            out->AttribCount++;
        }
    }

    /* 1b. Add referenced compatibility built-in vertex attributes */
    {
        static const struct { uint32_t bi; const char *name; int def_loc; uint32_t comps; } kBiAttribs[] = {
            { GLSL_ATTRIB_GL_VERTEX,          "gl_Vertex",          0, 4 },
            { GLSL_ATTRIB_GL_NORMAL,          "gl_Normal",          2, 3 },
            { GLSL_ATTRIB_GL_COLOR,           "gl_Color",           3, 4 },
            { GLSL_ATTRIB_GL_SECONDARY_COLOR, "gl_SecondaryColor",  4, 4 },
            { GLSL_ATTRIB_GL_FOG_COORD,       "gl_FogCoord",        5, 1 },
            { GLSL_ATTRIB_GL_TEXCOORD0,       "gl_MultiTexCoord0",  8, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD1,       "gl_MultiTexCoord1",  9, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD2,       "gl_MultiTexCoord2", 10, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD3,       "gl_MultiTexCoord3", 11, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD4,       "gl_MultiTexCoord4", 12, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD5,       "gl_MultiTexCoord5", 13, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD6,       "gl_MultiTexCoord6", 14, 4 },
            { GLSL_ATTRIB_GL_TEXCOORD7,       "gl_MultiTexCoord7", 15, 4 },
        };
        for (uint32_t i = 0u; i < sizeof(kBiAttribs) / sizeof(kBiAttribs[0]); ++i)
        {
            if ((vs_ps.builtin_attrib_mask & (1u << kBiAttribs[i].bi)) == 0u)
                continue;
            if (out->AttribCount >= GLSL_GCN_MAX_ATTRIBS)
            {
                snprintf(out->ErrorLog, sizeof(out->ErrorLog),
                         "too many vertex attributes (>%u)", GLSL_GCN_MAX_ATTRIBS);
                return 0;
            }
            GLSL_GCN_ATTRIB_DESC *a = &out->Attribs[out->AttribCount];
            memset(a, 0, sizeof(*a));
            snprintf(a->Name, sizeof(a->Name), "%s", kBiAttribs[i].name);
            if ((used_loc_mask & (1u << (uint32_t)kBiAttribs[i].def_loc)) == 0u)
            {
                a->Location = kBiAttribs[i].def_loc;
                used_loc_mask |= (1u << (uint32_t)kBiAttribs[i].def_loc);
            }
            else
            {
                a->Location = -1;
            }
            a->SlotIndex = out->AttribCount;
            GLSL_TYPE bt = glsl_type_vec(GLSL_BT_FLOAT, (uint8_t)kBiAttribs[i].comps);
            a->GlType = glsl_type_to_gl_enum(&bt);
            a->Components = kBiAttribs[i].comps;
            a->IsInt = 0u;
            a->BuiltIn = kBiAttribs[i].bi;
            out->AttribCount++;
        }
    }

    /* Auto-assign remaining unlocated generic attributes */
    for (uint32_t i = 0u; i < out->AttribCount; ++i)
    {
        if (out->Attribs[i].BuiltIn == GLSL_ATTRIB_GENERIC && out->Attribs[i].Location < 0)
        {
            for (int loc = 0; loc < (int)GLSL_GCN_MAX_ATTRIBS; ++loc)
            {
                if ((used_loc_mask & (1u << (uint32_t)loc)) == 0u)
                {
                    out->Attribs[i].Location = loc;
                    used_loc_mask |= (1u << (uint32_t)loc);
                    break;
                }
            }
        }
    }
    out->VertexStrideBytes = out->AttribCount * 16u;

    /* 2. Collect user uniforms & UBOs from both VS and FS */
    for (int st = 0; st < 2; ++st)
    {
        const GLSL_PARSE_UNIT *u = (st == 0) ? vs_u : fs_u;
        for (uint32_t i = 0u; i < u->root->u.unit.decls.count; ++i)
        {
            const AST_NODE *d = u->root->u.unit.decls.items[i];
            if (d->kind == AST_VAR_DECL)
            {
                for (const AST_NODE *v = d; v; v = v->u.var_decl.next_decl)
                {
                    if (v->u.var_decl.storage != GLSL_STOR_UNIFORM) continue;
                    if (!register_uniform_recursive(out, u, v->u.var_decl.name,
                                                    &v->u.var_decl.type, &cb0_off,
                                                    out->ErrorLog, sizeof(out->ErrorLog)))
                        return 0;
                }
            }
            else if (d->kind == AST_INTERFACE_BLOCK && d->u.iface_block.storage == GLSL_STOR_UNIFORM)
            {
                if (!register_ubo(L, u, d, out->ErrorLog, sizeof(out->ErrorLog)))
                    return 0;
            }
        }
    }

    /* 3. Add referenced built-in uniforms (matrices, gl_DepthRange, FragCoordParams) */
    {
        uint32_t bmask = vs_ps.builtin_uniform_mask | fs_ps.builtin_uniform_mask;
        static const struct { uint32_t id; const char *name; uint8_t rows; uint8_t cols; } kBiUnis[] = {
            { GLSL_BUILTIN_MVP_MATRIX,      "gl_ModelViewProjectionMatrix", 4, 4 },
            { GLSL_BUILTIN_MV_MATRIX,       "gl_ModelViewMatrix",           4, 4 },
            { GLSL_BUILTIN_PROJ_MATRIX,     "gl_ProjectionMatrix",          4, 4 },
            { GLSL_BUILTIN_MV_INV_MATRIX,   "gl_ModelViewMatrixInverse",    4, 4 },
            { GLSL_BUILTIN_PROJ_INV_MATRIX, "gl_ProjectionMatrixInverse",   4, 4 },
            { GLSL_BUILTIN_NORMAL_MATRIX,   "gl_NormalMatrix",              3, 3 },
            { GLSL_BUILTIN_TEX_MATRIX_0,    "gl_TextureMatrix[0]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_1,    "gl_TextureMatrix[1]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_2,    "gl_TextureMatrix[2]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_3,    "gl_TextureMatrix[3]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_4,    "gl_TextureMatrix[4]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_5,    "gl_TextureMatrix[5]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_6,    "gl_TextureMatrix[6]",          4, 4 },
            { GLSL_BUILTIN_TEX_MATRIX_7,    "gl_TextureMatrix[7]",          4, 4 },
            { GLSL_BUILTIN_DEPTH_RANGE,     "gl_DepthRange",                4, 1 },
        };
        for (uint32_t i = 0u; i < sizeof(kBiUnis) / sizeof(kBiUnis[0]); ++i)
        {
            if ((bmask & (1u << kBiUnis[i].id)) == 0u)
                continue;
            GLSL_TYPE bt = glsl_type_make(GLSL_BT_FLOAT, kBiUnis[i].rows, kBiUnis[i].cols);
            if (add_leaf_uniform(out, kBiUnis[i].name, &bt, kBiUnis[i].id,
                                 &cb0_off, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
                return 0;
        }
        if (L->ps_uses_frag_coord)
        {
            GLSL_TYPE fc_t = glsl_type_vec(GLSL_BT_FLOAT, 4);
            int u_idx = add_leaf_uniform(out, "__ps4_fragcoord_params", &fc_t,
                                         GLSL_BUILTIN_FRAGCOORD_PARAMS,
                                         &cb0_off, out->ErrorLog, sizeof(out->ErrorLog));
            if (u_idx < 0)
                return 0;
            out->FragCoordParamsOffset = out->Uniforms[u_idx].CbOffset;
        }
    }

    out->Cb0Bytes = align_up(cb0_off, 16u);
    if (out->Cb0Bytes < 16u)
        out->Cb0Bytes = 16u;

    /* 4. Link VS outputs <-> PS inputs (varyings) */
    /* 4a. Built-in compat varyings (gl_FrontColor/gl_Color, gl_SecondaryColor, gl_TexCoord, gl_FogFragCoord) */
    if (vs_ps.uses_gl_front_color || fs_ps.uses_gl_color_in)
    {
        GLSL_TYPE v4 = glsl_type_vec(GLSL_BT_FLOAT, 4);
        if (add_varying(L, vs_u, "gl_Color", &v4, 1u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
            return 0;
    }
    if (vs_ps.uses_gl_front_sec_color || fs_ps.uses_gl_sec_color_in)
    {
        GLSL_TYPE v4 = glsl_type_vec(GLSL_BT_FLOAT, 4);
        if (add_varying(L, vs_u, "gl_SecondaryColor", &v4, 2u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
            return 0;
    }
    {
        uint32_t tcm = vs_ps.texcoord_mask | fs_ps.texcoord_mask;
        for (uint32_t k = 0u; k < 8u; ++k)
        {
            if (tcm & (1u << k))
            {
                char tname[32];
                GLSL_TYPE v4 = glsl_type_vec(GLSL_BT_FLOAT, 4);
                snprintf(tname, sizeof(tname), "gl_TexCoord[%u]", k);
                if (add_varying(L, vs_u, tname, &v4, 3u, (uint8_t)k, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
                    return 0;
            }
        }
    }
    if (vs_ps.uses_gl_fog_frag_coord || fs_ps.uses_gl_fog_frag_coord)
    {
        GLSL_TYPE f1 = glsl_type_float();
        if (add_varying(L, vs_u, "gl_FogFragCoord", &f1, 4u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
            return 0;
    }

    /* 4b. User varyings declared in FS (and VS outputs so ordering is deterministic) */
    for (uint32_t i = 0u; i < fs_u->root->u.unit.decls.count; ++i)
    {
        const AST_NODE *d = fs_u->root->u.unit.decls.items[i];
        if (d->kind == AST_VAR_DECL)
        {
            for (const AST_NODE *v = d; v; v = v->u.var_decl.next_decl)
            {
                if (v->u.var_decl.storage != GLSL_STOR_IN &&
                    v->u.var_decl.storage != GLSL_STOR_VARYING)
                    continue;
                if (strncmp(v->u.var_decl.name, "gl_", 3) == 0) continue;
                if (add_varying(L, fs_u, v->u.var_decl.name, &v->u.var_decl.type,
                                0u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
                    return 0;
            }
        }
        else if (d->kind == AST_INTERFACE_BLOCK && d->u.iface_block.storage == GLSL_STOR_IN)
        {
            for (uint32_t f = 0u; f < d->u.iface_block.field_count; ++f)
            {
                const AST_BLOCK_FIELD *bf = &d->u.iface_block.fields[f];
                if (add_varying(L, fs_u, bf->name, &bf->type,
                                0u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
                    return 0;
            }
        }
    }
    /* Also include any VS-only output varyings so VS codegen still has valid storage */
    for (uint32_t i = 0u; i < vs_u->root->u.unit.decls.count; ++i)
    {
        const AST_NODE *d = vs_u->root->u.unit.decls.items[i];
        if (d->kind == AST_VAR_DECL)
        {
            for (const AST_NODE *v = d; v; v = v->u.var_decl.next_decl)
            {
                if (v->u.var_decl.storage != GLSL_STOR_OUT &&
                    v->u.var_decl.storage != GLSL_STOR_VARYING)
                    continue;
                if (strncmp(v->u.var_decl.name, "gl_", 3) == 0) continue;
                if (add_varying(L, vs_u, v->u.var_decl.name, &v->u.var_decl.type,
                                0u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
                    return 0;
            }
        }
        else if (d->kind == AST_INTERFACE_BLOCK && d->u.iface_block.storage == GLSL_STOR_OUT)
        {
            for (uint32_t f = 0u; f < d->u.iface_block.field_count; ++f)
            {
                const AST_BLOCK_FIELD *bf = &d->u.iface_block.fields[f];
                if (add_varying(L, vs_u, bf->name, &bf->type,
                                0u, 0u, out->ErrorLog, sizeof(out->ErrorLog)) < 0)
                    return 0;
            }
        }
    }

    /* Populate PS SPI_PS_INPUT_CNTL[] for all param slots */
    out->Ps.ParamCount = L->total_param_slots;
    for (uint32_t vi = 0u; vi < L->varying_count; ++vi)
    {
        const CG_VARYING_INFO *v = &L->varyings[vi];
        for (uint32_t s = 0u; s < v->slot_count; ++s)
        {
            uint32_t slot = v->param_slot + s;
            out->Ps.PsInputCntl[slot] = slot | (v->is_flat ? (1u << 10) : 0u);
        }
    }

    return 1;
}

/* ============================================================================
 * Section 3: Value/LValue Representation, CB0/UBO Loads, & Expression Lowering
 * ============================================================================ */

static CG_VAL emit_call_expr(CG_STAGE *c, const AST_NODE *n);

static CG_VAL
val_zero(void)
{
    CG_VAL v;
    memset(&v, 0, sizeof(v));
    v.type = glsl_type_void();
    v.sampler_slot = -1;
    return v;
}

static CG_VAR *
find_var(CG_STAGE *c, const char *name)
{
    for (int i = (int)c->var_count - 1; i >= 0; --i)
    {
        if ((uint32_t)i < c->function_var_base && c->vars[i].scope_depth != 0u)
            continue;
        if (strcmp(c->vars[i].name, name) == 0)
            return &c->vars[i];
    }
    return NULL;
}

static CG_VAR *
add_var(CG_STAGE *c, const char *name, const GLSL_TYPE *ty, CG_VAR_KIND kind)
{
    if (c->var_count >= CG_MAX_VARS)
    {
        cg_fail(c, "too many variables in stage (>%u)", CG_MAX_VARS);
        return NULL;
    }
    CG_VAR *v = &c->vars[c->var_count++];
    memset(v, 0, sizeof(*v));
    snprintf(v->name, sizeof(v->name), "%s", name);
    v->type = *ty;
    v->kind = kind;
    v->scope_depth = c->scope_depth;
    v->sampler_slot = -1;
    return v;
}

static uint32_t
ensure_cb_vsharp(CG_STAGE *c, uint32_t cb_slot)
{
    c->stage_out->UsedCbMask |= (1u << cb_slot);
    if (cb_slot == 0u)
        return SGPR_CB0;
    uint32_t dst = c->is_ps ? SGPR_PS_TMP_T : SGPR_VS_TMP_V;
    emit_smrd_imm(c, SMRD_LOAD_DWORDX4, dst, SGPR_DESC_LO, DESC_CB_DW(cb_slot));
    emit_waitcnt(c, WAITCNT_LGKMCNT0);
    return dst;
}

static void
load_cb_static_dwords(CG_STAGE *c, uint32_t cb_slot, uint32_t byte_off,
                      uint32_t dst_vgpr, uint32_t count)
{
    uint32_t srsrc = ensure_cb_vsharp(c, cb_slot);
    uint32_t i = 0u;
    while (i < count)
    {
        uint32_t cur_off = byte_off + i * 4u;
        if (count - i >= 4u && (cur_off & 15u) == 0u)
        {
            emit_smrd_imm(c, SMRD_BUFFER_LOAD_DWORDX4, SGPR_SCRATCH0, srsrc, cur_off >> 2);
            emit_waitcnt(c, WAITCNT_LGKMCNT0);
            for (uint32_t k = 0u; k < 4u; ++k)
                emit_vop1(c, VOP1_MOV_B32, dst_vgpr + i + k, GCN_SRC_SGPR(SGPR_SCRATCH0 + k));
            i += 4u;
        }
        else
        {
            emit_smrd_imm(c, SMRD_BUFFER_LOAD_DWORD, SGPR_SCRATCH0, srsrc, cur_off >> 2);
            emit_waitcnt(c, WAITCNT_LGKMCNT0);
            emit_vop1(c, VOP1_MOV_B32, dst_vgpr + i, GCN_SRC_SGPR(SGPR_SCRATCH0));
            i += 1u;
        }
    }
}

static void
load_cb_dyn_dwords(CG_STAGE *c, uint32_t cb_slot, uint32_t v_byte_off,
                   uint32_t static_off, uint32_t dst_vgpr, uint32_t count)
{
    uint32_t srsrc = ensure_cb_vsharp(c, cb_slot);
    uint32_t mark = c->vgpr_cur;
    for (uint32_t i = 0u; i < count; ++i)
    {
        uint32_t off = static_off + i * 4u;
        if (off <= 4095u)
        {
            emit_mubuf(c, MUBUF_LOAD_DWORD, dst_vgpr + i, v_byte_off, srsrc, GCN_SRC_ZERO, 1u, 0u, off);
        }
        else
        {
            uint32_t vt = alloc_vgprs(c, 1u);
            emit_vop2_imm(c, VOP2_ADD_I32, vt, off, v_byte_off);
            emit_mubuf(c, MUBUF_LOAD_DWORD, dst_vgpr + i, vt, srsrc, GCN_SRC_ZERO, 1u, 0u, 0u);
            c->vgpr_cur = mark;
        }
    }
    emit_waitcnt(c, WAITCNT_VMCNT0);
}

static void
load_cb_type_into(CG_STAGE *c, uint32_t cb_slot, uint32_t static_off,
                  int has_dyn, uint32_t v_dyn_off,
                  const GLSL_TYPE *ty, int is_std140, uint32_t dst_vgpr)
{
    uint32_t arr_n = ty->array_len ? ty->array_len : 1u;
    GLSL_TYPE elem = *ty;
    elem.array_len = 0u;
    uint32_t elem_stride = 0u;

    if (ty->array_len > 0u)
    {
        if (is_std140)
            std140_type_layout(c->unit, ty, NULL, NULL, &elem_stride, NULL);
        else
            elem_stride = cb0_struct_size(c->unit, &elem);
    }

    uint32_t reg_cur = dst_vgpr;
    for (uint32_t a = 0u; a < arr_n; ++a)
    {
        uint32_t a_off = static_off + a * elem_stride;
        if (elem.base == GLSL_BT_STRUCT)
        {
            const GLSL_STRUCT_DEF *sd = &c->unit->structs[elem.struct_idx];
            uint32_t f_off = 0u;
            for (uint32_t f = 0u; f < sd->field_count; ++f)
            {
                if (is_std140)
                {
                    uint32_t fa, fs;
                    std140_type_layout(c->unit, &sd->fields[f].type, &fa, &fs, NULL, NULL);
                    f_off = align_up(f_off, fa);
                    load_cb_type_into(c, cb_slot, a_off + f_off, has_dyn, v_dyn_off,
                                      &sd->fields[f].type, 1, reg_cur);
                    f_off += fs;
                }
                else
                {
                    load_cb_type_into(c, cb_slot, a_off + f_off, has_dyn, v_dyn_off,
                                      &sd->fields[f].type, 0, reg_cur);
                    f_off += cb0_struct_size(c->unit, &sd->fields[f].type);
                }
                reg_cur += type_scalar_count(c->unit, &sd->fields[f].type);
            }
        }
        else
        {
            uint32_t cols = elem.cols ? elem.cols : 1u;
            uint32_t rows = elem.rows ? elem.rows : 1u;
            for (uint32_t col = 0u; col < cols; ++col)
            {
                uint32_t col_off = a_off + col * 16u;
                if (has_dyn)
                    load_cb_dyn_dwords(c, cb_slot, v_dyn_off, col_off, reg_cur, rows);
                else
                    load_cb_static_dwords(c, cb_slot, col_off, reg_cur, rows);
                reg_cur += rows;
            }
        }
    }
}

static CG_VAL
load_cb_value(CG_STAGE *c, uint32_t cb_slot, uint32_t static_off,
              int has_dyn, uint32_t v_dyn_off, const GLSL_TYPE *ty, int is_std140)
{
    uint32_t n = type_scalar_count(c->unit, ty);
    if (n == 0u || n > CG_MAX_VAL_SLOTS)
    {
        cg_fail(c, "constant buffer value too large (%u scalars)", n);
        return val_zero();
    }
    uint32_t v = alloc_vgprs(c, n);
    load_cb_type_into(c, cb_slot, static_off, has_dyn, v_dyn_off, ty, is_std140, v);
    CG_VAL r = val_zero();
    r.type = *ty;
    r.vgpr = v;
    r.nregs = n;
    return r;
}

static void
emit_bool_to_vcc(CG_STAGE *c, uint32_t v_bool)
{
    emit_vop3(c, VOP3_CMP_NE_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(v_bool), 0u, 0u, 0u, 0u);
}

static int
is_scalar_value(const GLSL_TYPE *type)
{
    return type->rows == 1u && type->cols == 1u && type->array_len == 0u;
}

static int
validate_scalar_condition(CG_STAGE *c, const CG_VAL *cond, const char *what)
{
    if (c->failed)
        return 0;
    if (cond->type.base == GLSL_BT_BOOL && is_scalar_value(&cond->type))
        return 1;
    cg_fail(c, "%s condition must be a scalar bool", what);
    return 0;
}

static void
emit_vcc_to_bool(CG_STAGE *c, uint32_t vdst)
{
    emit_vop3(c, VOP3_CNDMASK_B32, vdst, GCN_SRC_ZERO, GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
}

static void
emit_convert_scalar(CG_STAGE *c, uint32_t vdst, uint32_t vsrc,
                    uint8_t dst_bt, uint8_t src_bt)
{
    if (dst_bt == src_bt)
    {
        if (vdst != vsrc)
            emit_vop1(c, VOP1_MOV_B32, vdst, GCN_VSRC(vsrc));
        return;
    }
    if (dst_bt == GLSL_BT_FLOAT)
    {
        if (src_bt == GLSL_BT_INT)
            emit_vop1(c, VOP1_CVT_F32_I32, vdst, GCN_VSRC(vsrc));
        else if (src_bt == GLSL_BT_UINT)
            emit_vop1(c, VOP1_CVT_F32_U32, vdst, GCN_VSRC(vsrc));
        else if (src_bt == GLSL_BT_BOOL)
        {
            emit_bool_to_vcc(c, vsrc);
            emit_vop3(c, VOP3_CNDMASK_B32, vdst, GCN_SRC_ZERO, GCN_SRC_ONE_F32, GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        return;
    }
    if (dst_bt == GLSL_BT_INT || dst_bt == GLSL_BT_UINT)
    {
        if (src_bt == GLSL_BT_FLOAT)
            emit_vop1(c, (dst_bt == GLSL_BT_INT) ? VOP1_CVT_I32_F32 : VOP1_CVT_U32_F32,
                      vdst, GCN_VSRC(vsrc));
        else if (src_bt == GLSL_BT_BOOL)
        {
            emit_bool_to_vcc(c, vsrc);
            emit_vop3(c, VOP3_CNDMASK_B32, vdst, GCN_SRC_ZERO, GCN_SRC_ONE_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        else if (vdst != vsrc)
        {
            emit_vop1(c, VOP1_MOV_B32, vdst, GCN_VSRC(vsrc));
        }
        return;
    }
    if (dst_bt == GLSL_BT_BOOL)
    {
        if (src_bt == GLSL_BT_FLOAT)
            emit_vop3(c, VOP3_CMP_NEQ_F32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(vsrc), 0u, 0u, 0u, 0u);
        else
            emit_bool_to_vcc(c, vsrc);
        emit_vcc_to_bool(c, vdst);
    }
}

static CG_VAL
convert_val_base(CG_STAGE *c, CG_VAL v, uint8_t dst_bt)
{
    if (v.type.base == dst_bt || v.type.base == GLSL_BT_STRUCT || v.type.base == GLSL_BT_SAMPLER)
        return v;
    uint32_t d = alloc_vgprs(c, v.nregs);
    for (uint32_t i = 0u; i < v.nregs; ++i)
        emit_convert_scalar(c, d + i, v.vgpr + i, dst_bt, v.type.base);
    CG_VAL r = val_zero();
    r.type = v.type;
    r.type.base = dst_bt;
    r.vgpr = d;
    r.nregs = v.nregs;
    if (v.is_const_i32 && dst_bt == GLSL_BT_FLOAT)
    {
        r.is_const_f32 = 1;
        r.const_f32 = (float)v.const_i32;
    }
    else if (v.is_const_i32 && dst_bt == GLSL_BT_UINT)
    {
        r.is_const_i32 = 1;
        r.const_i32 = v.const_i32;
    }
    return r;
}

static CG_VAL
val_from_f32(CG_STAGE *c, float f)
{
    CG_VAL r = val_zero();
    r.type = glsl_type_float();
    r.vgpr = alloc_vgprs(c, 1u);
    r.nregs = 1u;
    r.is_const_f32 = 1;
    r.const_f32 = f;
    emit_v_mov_f32(c, r.vgpr, f);
    return r;
}

static CG_VAL
val_from_i32(CG_STAGE *c, int32_t x)
{
    CG_VAL r = val_zero();
    r.type = glsl_type_int();
    r.vgpr = alloc_vgprs(c, 1u);
    r.nregs = 1u;
    r.is_const_i32 = 1;
    r.const_i32 = x;
    emit_v_mov_imm(c, r.vgpr, (uint32_t)x);
    return r;
}

static CG_VAL
val_from_u32(CG_STAGE *c, uint32_t x)
{
    CG_VAL r = val_zero();
    r.type = glsl_type_uint();
    r.vgpr = alloc_vgprs(c, 1u);
    r.nregs = 1u;
    r.is_const_i32 = 1;
    r.const_i32 = (int32_t)x;
    emit_v_mov_imm(c, r.vgpr, x);
    return r;
}

static CG_VAL
val_from_bool(CG_STAGE *c, int b)
{
    CG_VAL r = val_zero();
    r.type = glsl_type_bool();
    r.vgpr = alloc_vgprs(c, 1u);
    r.nregs = 1u;
    r.is_const_i32 = 1;
    r.const_i32 = b ? 1 : 0;
    emit_v_mov_imm(c, r.vgpr, b ? 0xFFFFFFFFu : 0u);
    return r;
}

static void
emit_udiv_mod(CG_STAGE *c, uint32_t vq_out, uint32_t vr_out, uint32_t va, uint32_t vb)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t vy  = alloc_vgprs(c, 1u);
    uint32_t ve  = alloc_vgprs(c, 1u);
    uint32_t vt  = alloc_vgprs(c, 1u);
    uint32_t vq  = alloc_vgprs(c, 1u);
    uint32_t vr  = alloc_vgprs(c, 1u);
    uint32_t vq1 = alloc_vgprs(c, 1u);
    uint32_t vr1 = alloc_vgprs(c, 1u);

    emit_vop1(c, VOP1_CVT_F32_U32, vy, GCN_VSRC(vb));
    emit_vop1(c, VOP1_RCP_F32, vy, GCN_VSRC(vy));
    emit_vop2_imm(c, VOP2_MUL_F32, vy, 0x4F7FFFFEu, vy);
    emit_vop1(c, VOP1_CVT_U32_F32, vy, GCN_VSRC(vy));

    emit_vop3(c, VOP3_MUL_LO_U32, ve, GCN_VSRC(vb), GCN_VSRC(vy), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_SUB_I32, ve, GCN_SRC_ZERO, ve);
    emit_vop3(c, VOP3_MUL_HI_U32, vt, GCN_VSRC(ve), GCN_VSRC(vy), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_ADD_I32, vy, GCN_VSRC(vy), vt);

    emit_vop3(c, VOP3_MUL_HI_U32, vq, GCN_VSRC(va), GCN_VSRC(vy), 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_MUL_LO_U32, vt, GCN_VSRC(vq), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_SUB_I32, vr, GCN_VSRC(va), vt);

    for (uint32_t step = 0u; step < 2u; ++step)
    {
        emit_vop2(c, VOP2_ADD_I32, vq1, GCN_SRC_ONE_INT, vq);
        emit_vop2(c, VOP2_SUB_I32, vr1, GCN_VSRC(vr), vb);
        emit_vop3(c, VOP3_CMP_GE_U32, GCN_SRC_VCC_LO, GCN_VSRC(vr), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CNDMASK_B32, vq, GCN_VSRC(vq), GCN_VSRC(vq1), GCN_SRC_VCC_LO, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CNDMASK_B32, vr, GCN_VSRC(vr), GCN_VSRC(vr1), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }

    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(vb), 0u, 0u, 0u, 0u);
    if (vq_out != 0xFFFFFFFFu)
        emit_vop3(c, VOP3_CNDMASK_B32, vq_out, GCN_VSRC(vq), GCN_SRC_ZERO, GCN_SRC_VCC_LO, 0u, 0u, 0u);
    if (vr_out != 0xFFFFFFFFu)
        emit_vop3(c, VOP3_CNDMASK_B32, vr_out, GCN_VSRC(vr), GCN_SRC_ZERO, GCN_SRC_VCC_LO, 0u, 0u, 0u);

    c->vgpr_cur = mark;
}

static void
emit_idiv_mod(CG_STAGE *c, uint32_t vq_out, uint32_t vr_out, uint32_t va, uint32_t vb)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t vabs_a = alloc_vgprs(c, 1u);
    uint32_t vabs_b = alloc_vgprs(c, 1u);
    uint32_t vneg   = alloc_vgprs(c, 1u);
    uint32_t vq     = alloc_vgprs(c, 1u);
    uint32_t vr     = alloc_vgprs(c, 1u);
    uint32_t vsign  = alloc_vgprs(c, 1u);

    emit_vop2(c, VOP2_SUB_I32, vneg, GCN_SRC_ZERO, va);
    emit_vop2(c, VOP2_MAX_I32, vabs_a, GCN_VSRC(va), vneg);
    emit_vop2(c, VOP2_SUB_I32, vneg, GCN_SRC_ZERO, vb);
    emit_vop2(c, VOP2_MAX_I32, vabs_b, GCN_VSRC(vb), vneg);

    emit_udiv_mod(c, vq, vr, vabs_a, vabs_b);

    if (vq_out != 0xFFFFFFFFu)
    {
        emit_vop2(c, VOP2_XOR_B32, vsign, GCN_VSRC(va), vb);
        emit_vop3(c, VOP3_CMP_LT_I32, GCN_SRC_VCC_LO, GCN_VSRC(vsign), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
        emit_vop2(c, VOP2_SUB_I32, vneg, GCN_SRC_ZERO, vq);
        emit_vop3(c, VOP3_CNDMASK_B32, vq_out, GCN_VSRC(vq), GCN_VSRC(vneg), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }
    if (vr_out != 0xFFFFFFFFu)
    {
        emit_vop3(c, VOP3_CMP_LT_I32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
        emit_vop2(c, VOP2_SUB_I32, vneg, GCN_SRC_ZERO, vr);
        emit_vop3(c, VOP3_CNDMASK_B32, vr_out, GCN_VSRC(vr), GCN_VSRC(vneg), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }

    c->vgpr_cur = mark;
}

static int
parse_swizzle(const char *s, uint32_t max_comp, uint8_t out_swz[4], uint8_t *out_len)
{
    size_t len = strlen(s);
    int set = -1;
    if (len < 1u || len > 4u) return 0;
    for (size_t i = 0u; i < len; ++i)
    {
        int cset = -1;
        uint8_t idx = 0u;
        switch (s[i])
        {
            case 'x': cset = 0; idx = 0; break;
            case 'y': cset = 0; idx = 1; break;
            case 'z': cset = 0; idx = 2; break;
            case 'w': cset = 0; idx = 3; break;
            case 'r': cset = 1; idx = 0; break;
            case 'g': cset = 1; idx = 1; break;
            case 'b': cset = 1; idx = 2; break;
            case 'a': cset = 1; idx = 3; break;
            case 's': cset = 2; idx = 0; break;
            case 't': cset = 2; idx = 1; break;
            case 'p': cset = 2; idx = 2; break;
            case 'q': cset = 2; idx = 3; break;
            default: return 0;
        }
        if (set < 0) set = cset;
        else if (set != cset) return 0;
        if (idx >= max_comp) return 0;
        out_swz[i] = idx;
    }
    *out_len = (uint8_t)len;
    return 1;
}

static int
find_struct_field_info(const GLSL_PARSE_UNIT *u, int16_t sidx, const char *fname,
                       uint32_t *out_reg_off, uint32_t *out_cb0_off, uint32_t *out_std140_off,
                       GLSL_TYPE *out_type)
{
    if (!u || sidx < 0 || (uint32_t)sidx >= u->struct_count)
        return 0;
    const GLSL_STRUCT_DEF *sd = &u->structs[sidx];
    uint32_t r_off = 0u, c_off = 0u, s_off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; ++i)
    {
        uint32_t fa, fs;
        std140_type_layout(u, &sd->fields[i].type, &fa, &fs, NULL, NULL);
        s_off = align_up(s_off, fa);
        if (strcmp(sd->fields[i].name, fname) == 0)
        {
            if (out_reg_off)    *out_reg_off = r_off;
            if (out_cb0_off)    *out_cb0_off = c_off;
            if (out_std140_off) *out_std140_off = s_off;
            if (out_type)       *out_type = sd->fields[i].type;
            return 1;
        }
        r_off += type_scalar_count(u, &sd->fields[i].type);
        c_off += cb0_struct_size(u, &sd->fields[i].type);
        s_off += fs;
    }
    return 0;
}

static CG_VAL emit_expr(CG_STAGE *c, const AST_NODE *n);
static CG_VAL emit_expr_with_indices(CG_STAGE *c, const AST_NODE *n, CG_ARG_INDEX **indices);
static void emit_cf_restore_exec(CG_STAGE *c, uint32_t s_save);

typedef struct _CB_REF
{
    int       valid;
    uint32_t  cb_slot;
    int       is_std140;
    uint32_t  static_off;
    int       has_dyn;
    uint32_t  v_dyn_off;
    GLSL_TYPE type;
} CB_REF;

static CB_REF
try_resolve_cb_ref(CG_STAGE *c, const AST_NODE *n)
{
    CB_REF r;
    memset(&r, 0, sizeof(r));
    if (!n) return r;

    if (n->kind == AST_IDENT)
    {
        CG_VAR *v = find_var(c, n->u.ident.name);
        if (!v) return r;
        if (v->kind == VAR_UNIFORM_CB0 || v->kind == VAR_UNIFORM_STRUCT)
        {
            r.valid = 1;
            r.cb_slot = 0u;
            r.is_std140 = 0;
            r.static_off = v->byte_off;
            r.type = v->type;
            return r;
        }
        if (v->kind == VAR_UBO_FIELD)
        {
            const CG_UBO_INFO *ub = &c->layout->ubos[v->ubo_idx];
            const CG_UBO_FIELD *uf = &ub->fields[v->ubo_field_idx];
            r.valid = 1;
            r.cb_slot = ub->cb_slot;
            r.is_std140 = 1;
            r.static_off = uf->byte_offset;
            r.type = uf->type;
            return r;
        }
        return r;
    }

    if (n->kind == AST_FIELD)
    {
        if (n->u.field.base->kind == AST_IDENT)
        {
            CG_VAR *v = find_var(c, n->u.field.base->u.ident.name);
            if (v && v->kind == VAR_UBO_BLOCK)
            {
                const CG_UBO_INFO *ub = &c->layout->ubos[v->ubo_idx];
                for (uint32_t f = 0u; f < ub->field_count; ++f)
                {
                    if (strcmp(ub->fields[f].name, n->u.field.field) == 0)
                    {
                        r.valid = 1;
                        r.cb_slot = ub->cb_slot;
                        r.is_std140 = 1;
                        r.static_off = ub->fields[f].byte_offset;
                        r.type = ub->fields[f].type;
                        return r;
                    }
                }
            }
        }
        if (strcmp(n->u.field.field, ".length()") == 0)
            return r;
        CB_REF base = try_resolve_cb_ref(c, n->u.field.base);
        if (base.valid && base.type.base == GLSL_BT_STRUCT && base.type.array_len == 0u)
        {
            uint32_t cb0_o, std_o;
            GLSL_TYPE ft;
            if (find_struct_field_info(c->unit, base.type.struct_idx, n->u.field.field,
                                       NULL, &cb0_o, &std_o, &ft))
            {
                base.static_off += base.is_std140 ? std_o : cb0_o;
                base.type = ft;
                return base;
            }
        }
        return r;
    }

    if (n->kind == AST_INDEX)
    {
        if (n->u.index.base->kind == AST_IDENT &&
            strcmp(n->u.index.base->u.ident.name, "gl_TextureMatrix") == 0 &&
            n->u.index.index->kind == AST_LIT_INT)
        {
            char nm[32];
            snprintf(nm, sizeof(nm), "gl_TextureMatrix[%d]", n->u.index.index->u.ival);
            int ui = find_uniform_by_name(c->layout->out, nm);
            if (ui >= 0)
            {
                r.valid = 1;
                r.cb_slot = 0u;
                r.is_std140 = 0;
                r.static_off = c->layout->out->Uniforms[ui].CbOffset;
                r.type = glsl_type_mat(4, 4);
                return r;
            }
        }
        CB_REF base = try_resolve_cb_ref(c, n->u.index.base);
        if (!base.valid) return r;

        if (base.type.array_len > 0u)
        {
            GLSL_TYPE elem = base.type;
            elem.array_len = 0u;
            uint32_t stride = 0u;
            if (base.is_std140)
                std140_type_layout(c->unit, &base.type, NULL, NULL, &stride, NULL);
            else
                stride = cb0_struct_size(c->unit, &elem);

            CG_VAL idx = emit_expr(c, n->u.index.index);
            if (idx.is_const_i32 && idx.const_i32 >= 0)
            {
                base.static_off += (uint32_t)idx.const_i32 * stride;
            }
            else
            {
                uint32_t v_mul = alloc_vgprs(c, 1u);
                uint32_t v_str = alloc_vgprs(c, 1u);
                emit_v_mov_imm(c, v_str, stride);
                emit_vop3(c, VOP3_MUL_LO_U32, v_mul, GCN_VSRC(idx.vgpr), GCN_VSRC(v_str), 0u, 0u, 0u, 0u);
                if (base.has_dyn)
                    emit_vop2(c, VOP2_ADD_I32, v_mul, GCN_VSRC(base.v_dyn_off), v_mul);
                base.has_dyn = 1;
                base.v_dyn_off = v_mul;
            }
            base.type = elem;
            return base;
        }
        else if (base.type.cols > 1u)
        {
            CG_VAL idx = emit_expr(c, n->u.index.index);
            if (idx.is_const_i32 && idx.const_i32 >= 0)
            {
                base.static_off += (uint32_t)idx.const_i32 * 16u;
            }
            else
            {
                uint32_t v_mul = alloc_vgprs(c, 1u);
                emit_vop2(c, VOP2_LSHLREV_B32, v_mul, GCN_SRC_FOUR_INT, idx.vgpr);
                if (base.has_dyn)
                    emit_vop2(c, VOP2_ADD_I32, v_mul, GCN_VSRC(base.v_dyn_off), v_mul);
                base.has_dyn = 1;
                base.v_dyn_off = v_mul;
            }
            base.type.cols = 1u;
            return base;
        }
        else if (base.type.rows > 1u)
        {
            CG_VAL idx = emit_expr(c, n->u.index.index);
            if (idx.is_const_i32 && idx.const_i32 >= 0)
            {
                base.static_off += (uint32_t)idx.const_i32 * 4u;
            }
            else
            {
                uint32_t v_mul = alloc_vgprs(c, 1u);
                emit_vop2(c, VOP2_LSHLREV_B32, v_mul, GCN_SRC_TWO_INT, idx.vgpr);
                if (base.has_dyn)
                    emit_vop2(c, VOP2_ADD_I32, v_mul, GCN_VSRC(base.v_dyn_off), v_mul);
                base.has_dyn = 1;
                base.v_dyn_off = v_mul;
            }
            base.type.rows = 1u;
            return base;
        }
    }
    return r;
}

static void
validate_subscript(CG_STAGE *c, const GLSL_TYPE *base, const CG_VAL *idx)
{
    if ((idx->type.base != GLSL_BT_INT && idx->type.base != GLSL_BT_UINT) ||
        !is_scalar_value(&idx->type))
    {
        cg_fail(c, "subscript must be a scalar integer");
        return;
    }
    uint32_t count = base->array_len ? base->array_len :
                     base->cols > 1u ? base->cols : base->rows;
    if (idx->is_const_i32 && (uint32_t)idx->const_i32 >= count)
        cg_fail(c, "constant %s out of bounds",
                base->array_len ? "array index" :
                base->cols > 1u ? "matrix column" : "vector index");
}

static void
append_lval_index(CG_STAGE *c, CG_LVAL *lv, uint32_t idx, uint32_t count)
{
    if (lv->has_dyn_idx)
    {
        /* Keep one comparison key for the complete register selection. */
        uint32_t width = gcn_inline_const_u32(count);
        uint32_t key = alloc_vgprs(c, 1u);
        int literal = width == GCN_SRC_LITERAL;
        if (literal)
        {
            uint32_t temp = alloc_vgprs(c, 1u);
            if (c->failed) return;
            emit_v_mov_imm(c, temp, count);
            width = GCN_VSRC(temp);
        }
        emit_vop3(c, VOP3_MUL_LO_U32, key, GCN_VSRC(lv->dyn_idx_vgpr), width, 0u, 0u, 0u, 0u);
        if (literal) c->vgpr_cur--;
        emit_vop2(c, VOP2_ADD_I32, key, GCN_VSRC(idx), key);
        lv->dyn_idx_vgpr = key;
        lv->total_elems *= count;
    }
    else
    {
        lv->dyn_idx_vgpr = idx;
        lv->total_elems = count;
        lv->has_dyn_idx = 1;
    }
}

static void
append_aggregate_index(CG_STAGE *c, CG_LVAL *lv, uint32_t idx, uint32_t count, uint32_t stride)
{
    if (count == 1u) return;
    if (lv->dyn_aggregate_count == sizeof(lv->dyn_aggregates) / sizeof(lv->dyn_aggregates[0]))
    {
        cg_fail(c, "too many nested dynamic aggregate indices");
        return;
    }
    uint32_t axis = lv->dyn_aggregate_count++;
    lv->dyn_aggregates[axis].width = count;
    lv->dyn_aggregates[axis].stride = stride;
    append_lval_index(c, lv, idx, count);
}

static CG_LVAL
emit_lval_with_indices(CG_STAGE *c, const AST_NODE *n, const CG_ARG_INDEX *indices)
{
    CG_LVAL lv;
    memset(&lv, 0, sizeof(lv));
    if (!n || c->failed) return lv;

    if (n->kind == AST_IDENT)
    {
        const char *nm = n->u.ident.name;
        if (strcmp(nm, "gl_Position") == 0 && !c->is_ps)
        {
            lv.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
            lv.vgpr_base = c->v_pos_out;
            return lv;
        }
        if (strcmp(nm, "gl_PointSize") == 0 && !c->is_ps)
        {
            lv.type = glsl_type_float();
            lv.is_discarded_builtin = 1;
            return lv;
        }
        if (strcmp(nm, "gl_FragDepth") == 0 && c->is_ps)
        {
            lv.type = glsl_type_float();
            lv.vgpr_base = c->v_frag_depth;
            lv.is_frag_depth = 1;
            return lv;
        }
        if (strcmp(nm, "gl_FragColor") == 0 && c->is_ps)
        {
            for (uint32_t i = 0u; i < c->ps_out_count; ++i)
            {
                if (!c->ps_outs[i].decl && c->ps_outs[i].mrt_index == 0)
                {
                    lv.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
                    lv.vgpr_base = c->ps_outs[i].vgpr_base;
                    lv.is_ps_out = 1;
                    lv.ps_out_idx = i;
                    return lv;
                }
            }
        }
        if (strcmp(nm, "gl_FrontColor") == 0 || strcmp(nm, "gl_BackColor") == 0)
            nm = "gl_Color";
        else if (strcmp(nm, "gl_FrontSecondaryColor") == 0 || strcmp(nm, "gl_BackSecondaryColor") == 0)
            nm = "gl_SecondaryColor";

        CG_VAR *v = find_var(c, nm);
        if (!v)
        {
            cg_fail(c, "undeclared lvalue '%s'", n->u.ident.name);
            return lv;
        }
        lv.type = v->type;
        lv.vgpr_base = v->vgpr_base;
        if (v->kind == VAR_PS_OUT)
        {
            lv.is_ps_out = 1;
            lv.ps_out_idx = v->ps_out_idx;
        }
        return lv;
    }

    if (n->kind == AST_FIELD)
    {
        if (n->u.field.base->kind == AST_IDENT)
        {
            CG_VAR *fv = find_var(c, n->u.field.field);
            if (fv && fv->kind == VAR_VARYING_OUT && !find_var(c, n->u.field.base->u.ident.name))
            {
                lv.type = fv->type;
                lv.vgpr_base = fv->vgpr_base;
                return lv;
            }
        }
        CG_LVAL base = emit_lval_with_indices(c, n->u.field.base, indices);
        if (c->failed || base.is_discarded_builtin) return base;

        if (base.type.base == GLSL_BT_STRUCT && base.type.array_len == 0u)
        {
            uint32_t r_off;
            GLSL_TYPE ft;
            if (!find_struct_field_info(c->unit, base.type.struct_idx, n->u.field.field,
                                        &r_off, NULL, NULL, &ft))
            {
                cg_fail(c, "unknown struct field '%s'", n->u.field.field);
                return lv;
            }
            base.vgpr_base += r_off;
            base.type = ft;
            return base;
        }
        if (base.type.cols == 1u && base.type.array_len == 0u && base.type.rows >= 1u)
        {
            uint8_t swz[4] = {0}, slen = 0u, used = 0u;
            if (!parse_swizzle(n->u.field.field, base.type.rows, swz, &slen))
            {
                cg_fail(c, "invalid lvalue swizzle '.%s'", n->u.field.field);
                return lv;
            }
            for (uint32_t k = 0u; k < slen; ++k)
            {
                if (base.has_swizzle)
                    swz[k] = base.swz[swz[k]];
                if (used & (1u << swz[k]))
                {
                    cg_fail(c, "duplicate component in lvalue swizzle '.%s'", n->u.field.field);
                    return lv;
                }
                used |= (uint8_t)(1u << swz[k]);
            }
            base.has_swizzle = 1;
            base.swz_len = slen;
            memcpy(base.swz, swz, 4);
            base.type.rows = slen;
            return base;
        }
        cg_fail(c, "invalid field lvalue '.%s'", n->u.field.field);
        return lv;
    }

    if (n->kind == AST_INDEX)
    {
        if (n->u.index.base->kind == AST_IDENT &&
            strcmp(n->u.index.base->u.ident.name, "gl_TexCoord") == 0 &&
            n->u.index.index->kind == AST_LIT_INT)
        {
            char tn[32];
            snprintf(tn, sizeof(tn), "gl_TexCoord[%d]", n->u.index.index->u.ival);
            CG_VAR *v = find_var(c, tn);
            if (v)
            {
                lv.type = v->type;
                lv.vgpr_base = v->vgpr_base;
                return lv;
            }
        }
        if (n->u.index.base->kind == AST_IDENT && c->is_ps &&
            strcmp(n->u.index.base->u.ident.name, "gl_FragData") == 0 &&
            n->u.index.index->kind == AST_LIT_INT)
        {
            int32_t k = n->u.index.index->u.ival;
            for (uint32_t i = 0u; i < c->ps_out_count; ++i)
            {
                if (!c->ps_outs[i].decl && c->ps_outs[i].mrt_index == k)
                {
                    lv.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
                    lv.vgpr_base = c->ps_outs[i].vgpr_base;
                    lv.is_ps_out = 1;
                    lv.ps_out_idx = i;
                    return lv;
                }
            }
        }

        CG_LVAL base = emit_lval_with_indices(c, n->u.index.base, indices);
        if (c->failed || base.is_discarded_builtin) return base;
        const CG_ARG_INDEX *saved = indices;
        while (saved && saved->expr != n)
            saved = saved->next;
        if (!saved && base.has_dyn_idx &&
            n->u.index.index->kind != AST_LIT_INT)
        {
            uint32_t snapshot = alloc_vgprs(c, 1u);
            emit_vop1(c, VOP1_MOV_B32, snapshot, GCN_VSRC(base.dyn_idx_vgpr));
            base.dyn_idx_vgpr = snapshot;
        }
        CG_VAL idx = saved ? saved->value : emit_expr(c, n->u.index.index);
        if (c->failed) return lv;
        if (base.type.array_len || base.type.cols > 1u || base.type.rows > 1u)
            validate_subscript(c, &base.type, &idx);
        if (c->failed) return lv;

        if (base.type.array_len > 0u)
        {
            GLSL_TYPE elem = base.type;
            elem.array_len = 0u;
            uint32_t eregs = type_scalar_count(c->unit, &elem);
            if (idx.is_const_i32)
            {
                base.vgpr_base += (uint32_t)idx.const_i32 * eregs;
                base.type = elem;
                return base;
            }
            append_aggregate_index(c, &base, idx.vgpr, base.type.array_len, eregs);
            base.type = elem;
            return base;
        }
        if (base.type.cols > 1u)
        {
            uint32_t eregs = base.type.rows;
            if (idx.is_const_i32)
            {
                base.vgpr_base += (uint32_t)idx.const_i32 * eregs;
                base.type.cols = 1u;
                return base;
            }
            append_aggregate_index(c, &base, idx.vgpr, base.type.cols, eregs);
            base.type.cols = 1u;
            return base;
        }
        if (base.type.rows > 1u)
        {
            if (idx.is_const_i32)
            {
                base.vgpr_base += base.has_swizzle ? base.swz[idx.const_i32] : (uint32_t)idx.const_i32;
                base.has_swizzle = 0;
                base.type.rows = 1u;
                return base;
            }
            append_lval_index(c, &base, idx.vgpr, base.type.rows);
            base.dyn_vector_width = base.type.rows;
            base.dyn_swizzle = base.has_swizzle;
            base.has_swizzle = 0;
            base.type.rows = 1u;
            return base;
        }
    }

    cg_fail(c, "expression is not assignable");
    return lv;
}

static CG_LVAL
emit_lval(CG_STAGE *c, const AST_NODE *n)
{
    return emit_lval_with_indices(c, n, NULL);
}

static uint32_t
indexed_lval_reg(const CG_LVAL *lv, uint32_t elem, uint32_t comp)
{
    uint32_t base = lv->vgpr_base;

    if (lv->dyn_vector_width)
    {
        uint32_t selector = elem % lv->dyn_vector_width;
        elem /= lv->dyn_vector_width;
        comp = lv->dyn_swizzle ? lv->swz[selector] : selector;
    }
    else if (lv->has_swizzle)
        comp = lv->swz[comp];
    for (uint32_t a = lv->dyn_aggregate_count; a > 0u; --a)
    {
        uint32_t width = lv->dyn_aggregates[a - 1u].width;
        base += (elem % width) * lv->dyn_aggregates[a - 1u].stride;
        elem /= width;
    }
    return base + comp;
}

static CG_VAL
read_lval(CG_STAGE *c, const CG_LVAL *lv)
{
    CG_VAL r = val_zero();
    if (c->failed) return r;
    if (lv->is_discarded_builtin)
        return val_from_f32(c, 1.0f);

    uint32_t n = type_scalar_count(c->unit, &lv->type);
    uint32_t d = alloc_vgprs(c, n);
    r.type = lv->type;
    r.vgpr = d;
    r.nregs = n;

    if (lv->has_dyn_idx)
    {
        for (uint32_t k = 0u; k < n; ++k)
            emit_vop1(c, VOP1_MOV_B32, d + k, GCN_VSRC(indexed_lval_reg(lv, 0u, k)));
        for (uint32_t e = 1u; e < lv->total_elems; ++e)
        {
            uint32_t ic = gcn_inline_const_u32(e);
            if (ic != GCN_SRC_LITERAL)
                emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, ic, GCN_VSRC(lv->dyn_idx_vgpr), 0u, 0u, 0u, 0u);
            else
            {
                uint32_t vt = alloc_vgprs(c, 1u);
                emit_v_mov_imm(c, vt, e);
                emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_VSRC(vt), GCN_VSRC(lv->dyn_idx_vgpr), 0u, 0u, 0u, 0u);
                c->vgpr_cur--;
            }
            for (uint32_t k = 0u; k < n; ++k)
            {
                uint32_t src = indexed_lval_reg(lv, e, k);
                emit_vop3(c, VOP3_CNDMASK_B32, d + k, GCN_VSRC(d + k), GCN_VSRC(src), GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
        }
    }
    else if (lv->has_swizzle)
    {
        for (uint32_t k = 0u; k < lv->swz_len; ++k)
            emit_vop1(c, VOP1_MOV_B32, d + k, GCN_VSRC(lv->vgpr_base + lv->swz[k]));
    }
    else
    {
        for (uint32_t k = 0u; k < n; ++k)
            emit_vop1(c, VOP1_MOV_B32, d + k, GCN_VSRC(lv->vgpr_base + k));
    }
    return r;
}

static void
store_lval(CG_STAGE *c, const CG_LVAL *lv, CG_VAL val)
{
    if (c->failed || lv->is_discarded_builtin)
        return;
    if (lv->is_ps_out)
        c->ps_outs[lv->ps_out_idx].written = 1u;
    if (lv->is_frag_depth)
        c->frag_depth_written = 1u;

    if (lv->type.base != val.type.base && lv->type.base != GLSL_BT_STRUCT)
        val = convert_val_base(c, val, lv->type.base);

    uint32_t n = type_scalar_count(c->unit, &lv->type);
    if (lv->has_dyn_idx)
    {
        for (uint32_t e = 0u; e < lv->total_elems; ++e)
        {
            uint32_t ic = gcn_inline_const_u32(e);
            if (ic != GCN_SRC_LITERAL)
                emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, ic, GCN_VSRC(lv->dyn_idx_vgpr), 0u, 0u, 0u, 0u);
            else
            {
                uint32_t vt = alloc_vgprs(c, 1u);
                emit_v_mov_imm(c, vt, e);
                emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_VSRC(vt), GCN_VSRC(lv->dyn_idx_vgpr), 0u, 0u, 0u, 0u);
                c->vgpr_cur--;
            }
            for (uint32_t k = 0u; k < n; ++k)
            {
                uint32_t dst = indexed_lval_reg(lv, e, k);
                uint32_t src = val.vgpr + ((k < val.nregs) ? k : 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, dst, GCN_VSRC(dst), GCN_VSRC(src), GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
        }
    }
    else if (lv->has_swizzle)
    {
        for (uint32_t k = 0u; k < lv->swz_len; ++k)
        {
            uint32_t src = val.vgpr + ((k < val.nregs) ? k : 0u);
            emit_vop1(c, VOP1_MOV_B32, lv->vgpr_base + lv->swz[k], GCN_VSRC(src));
        }
    }
    else
    {
        for (uint32_t k = 0u; k < n; ++k)
        {
            uint32_t src = val.vgpr + ((k < val.nregs) ? k : 0u);
            emit_vop1(c, VOP1_MOV_B32, lv->vgpr_base + k, GCN_VSRC(src));
        }
    }
}

static CG_VAL
emit_binary_op_vals(CG_STAGE *c, AST_OP op, CG_VAL a, CG_VAL b)
{
    if (c->failed) return val_zero();
    const int shift = op == OP_SHL || op == OP_SHR;

    /* Matrix multiplication: mat * mat, mat * vec, vec * mat */
    if (op == OP_MUL && (a.type.cols > 1u || b.type.cols > 1u) &&
        !(a.nregs == 1u || b.nregs == 1u))
    {
        if (a.type.base != GLSL_BT_FLOAT) a = convert_val_base(c, a, GLSL_BT_FLOAT);
        if (b.type.base != GLSL_BT_FLOAT) b = convert_val_base(c, b, GLSL_BT_FLOAT);

        if (a.type.cols > 1u && b.type.cols == 1u)
        {
            uint32_t ra = a.type.rows, ca = a.type.cols;
            uint32_t d = alloc_vgprs(c, ra);
            for (uint32_t r = 0u; r < ra; ++r)
            {
                emit_vop2(c, VOP2_MUL_F32, d + r, GCN_VSRC(a.vgpr + 0u * ra + r), b.vgpr + 0u);
                for (uint32_t col = 1u; col < ca; ++col)
                {
                    emit_vop3(c, VOP3_MAD_F32, d + r,
                              GCN_VSRC(a.vgpr + col * ra + r),
                              GCN_VSRC(b.vgpr + col),
                              GCN_VSRC(d + r), 0u, 0u, 0u);
                }
            }
            CG_VAL res = val_zero();
            res.type = glsl_type_vec(GLSL_BT_FLOAT, (uint8_t)ra);
            res.vgpr = d;
            res.nregs = ra;
            return res;
        }
        if (a.type.cols == 1u && b.type.cols > 1u)
        {
            uint32_t rb = b.type.rows, cb = b.type.cols;
            uint32_t d = alloc_vgprs(c, cb);
            for (uint32_t col = 0u; col < cb; ++col)
            {
                emit_vop2(c, VOP2_MUL_F32, d + col, GCN_VSRC(a.vgpr + 0u), b.vgpr + col * rb + 0u);
                for (uint32_t r = 1u; r < rb; ++r)
                {
                    emit_vop3(c, VOP3_MAD_F32, d + col,
                              GCN_VSRC(a.vgpr + r),
                              GCN_VSRC(b.vgpr + col * rb + r),
                              GCN_VSRC(d + col), 0u, 0u, 0u);
                }
            }
            CG_VAL res = val_zero();
            res.type = glsl_type_vec(GLSL_BT_FLOAT, (uint8_t)cb);
            res.vgpr = d;
            res.nregs = cb;
            return res;
        }
        if (a.type.cols > 1u && b.type.cols > 1u)
        {
            uint32_t ra = a.type.rows, ca = a.type.cols, cb = b.type.cols, rb = b.type.rows;
            uint32_t kmax = (ca < rb) ? ca : rb;
            uint32_t d = alloc_vgprs(c, cb * ra);
            for (uint32_t col = 0u; col < cb; ++col)
            {
                for (uint32_t r = 0u; r < ra; ++r)
                {
                    uint32_t dst = d + col * ra + r;
                    emit_vop2(c, VOP2_MUL_F32, dst,
                              GCN_VSRC(a.vgpr + 0u * ra + r),
                              b.vgpr + col * rb + 0u);
                    for (uint32_t k = 1u; k < kmax; ++k)
                    {
                        emit_vop3(c, VOP3_MAD_F32, dst,
                                  GCN_VSRC(a.vgpr + k * ra + r),
                                  GCN_VSRC(b.vgpr + col * rb + k),
                                  GCN_VSRC(dst), 0u, 0u, 0u);
                    }
                }
            }
            CG_VAL res = val_zero();
            res.type = glsl_type_mat((uint8_t)cb, (uint8_t)ra);
            res.vgpr = d;
            res.nregs = cb * ra;
            return res;
        }
    }

    if (shift)
    {
        if ((a.type.base != GLSL_BT_INT && a.type.base != GLSL_BT_UINT) ||
            (b.type.base != GLSL_BT_INT && b.type.base != GLSL_BT_UINT) ||
            a.type.array_len || a.type.is_unsized_array ||
            b.type.array_len || b.type.is_unsized_array ||
            a.type.cols != 1u || b.type.cols != 1u ||
            (b.type.rows != 1u && b.type.rows != a.type.rows))
        {
            cg_fail(c, "shift requires integer scalar or vector operands and a scalar or matching shift count");
            return val_zero();
        }
    }
    else if (a.type.base != b.type.base)
    {
        if (a.type.base == GLSL_BT_FLOAT || b.type.base == GLSL_BT_FLOAT)
        {
            if (a.type.base != GLSL_BT_FLOAT) a = convert_val_base(c, a, GLSL_BT_FLOAT);
            if (b.type.base != GLSL_BT_FLOAT) b = convert_val_base(c, b, GLSL_BT_FLOAT);
        }
        else if (a.type.base == GLSL_BT_UINT || b.type.base == GLSL_BT_UINT)
        {
            if (a.type.base != GLSL_BT_UINT) a = convert_val_base(c, a, GLSL_BT_UINT);
            if (b.type.base != GLSL_BT_UINT) b = convert_val_base(c, b, GLSL_BT_UINT);
        }
    }

    if (op == OP_EQ || op == OP_NE || op == OP_LT || op == OP_LE || op == OP_GT || op == OP_GE)
    {
        uint32_t n = (a.nregs > b.nregs) ? a.nregs : b.nregs;
        uint32_t d = alloc_vgprs(c, 1u);
        uint32_t vt = alloc_vgprs(c, 1u);
        uint32_t cmp_op = 0u;
        uint8_t bt = a.type.base;

        if (bt == GLSL_BT_FLOAT)
        {
            switch (op)
            {
                case OP_EQ: cmp_op = VOP3_CMP_EQ_F32;  break;
                case OP_NE: cmp_op = VOP3_CMP_NEQ_F32; break;
                case OP_LT: cmp_op = VOP3_CMP_LT_F32;  break;
                case OP_LE: cmp_op = VOP3_CMP_LE_F32;  break;
                case OP_GT: cmp_op = VOP3_CMP_GT_F32;  break;
                default:    cmp_op = VOP3_CMP_GE_F32;  break;
            }
        }
        else if (bt == GLSL_BT_INT)
        {
            switch (op)
            {
                case OP_EQ: cmp_op = VOP3_CMP_EQ_I32; break;
                case OP_NE: cmp_op = VOP3_CMP_NE_I32; break;
                case OP_LT: cmp_op = VOP3_CMP_LT_I32; break;
                case OP_LE: cmp_op = VOP3_CMP_LE_I32; break;
                case OP_GT: cmp_op = VOP3_CMP_GT_I32; break;
                default:    cmp_op = VOP3_CMP_GE_I32; break;
            }
        }
        else
        {
            switch (op)
            {
                case OP_EQ: cmp_op = VOP3_CMP_EQ_U32; break;
                case OP_NE: cmp_op = VOP3_CMP_NE_U32; break;
                case OP_LT: cmp_op = VOP3_CMP_LT_U32; break;
                case OP_LE: cmp_op = VOP3_CMP_LE_U32; break;
                case OP_GT: cmp_op = VOP3_CMP_GT_U32; break;
                default:    cmp_op = VOP3_CMP_GE_U32; break;
            }
        }

        for (uint32_t i = 0u; i < n; ++i)
        {
            uint32_t va = a.vgpr + ((i < a.nregs) ? i : 0u);
            uint32_t vb = b.vgpr + ((i < b.nregs) ? i : 0u);
            if (bt == GLSL_BT_BOOL)
            {
                uint32_t na = alloc_vgprs(c, 1u);
                uint32_t nb = alloc_vgprs(c, 1u);
                emit_bool_to_vcc(c, va); emit_vcc_to_bool(c, na);
                emit_bool_to_vcc(c, vb); emit_vcc_to_bool(c, nb);
                emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_VSRC(na), GCN_VSRC(nb), 0u, 0u, 0u, 0u);
                c->vgpr_cur -= 2u;
            }
            else
            {
                emit_vop3(c, cmp_op, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
            }
            emit_vcc_to_bool(c, (i == 0u) ? d : vt);
            if (i > 0u)
                emit_vop2(c, (op == OP_NE) ? VOP2_OR_B32 : VOP2_AND_B32, d, GCN_VSRC(d), vt);
        }
        c->vgpr_cur--;
        CG_VAL res = val_zero();
        res.type = glsl_type_bool();
        res.vgpr = d;
        res.nregs = 1u;
        return res;
    }

    if (op == OP_LXOR)
    {
        uint32_t d = alloc_vgprs(c, 1u);
        uint32_t na = alloc_vgprs(c, 1u);
        uint32_t nb = alloc_vgprs(c, 1u);
        emit_bool_to_vcc(c, a.vgpr); emit_vcc_to_bool(c, na);
        emit_bool_to_vcc(c, b.vgpr); emit_vcc_to_bool(c, nb);
        emit_vop2(c, VOP2_XOR_B32, d, GCN_VSRC(na), nb);
        c->vgpr_cur -= 2u;
        CG_VAL res = val_zero();
        res.type = glsl_type_bool();
        res.vgpr = d;
        res.nregs = 1u;
        return res;
    }

    uint32_t n = (a.nregs >= b.nregs) ? a.nregs : b.nregs;
    GLSL_TYPE rtype = shift || a.nregs >= b.nregs ? a.type : b.type;
    uint32_t d = alloc_vgprs(c, n);
    uint8_t bt = rtype.base;

    for (uint32_t i = 0u; i < n; ++i)
    {
        uint32_t va = a.vgpr + ((i < a.nregs) ? i : 0u);
        uint32_t vb = b.vgpr + ((i < b.nregs) ? i : 0u);
        uint32_t vd = d + i;

        if (bt == GLSL_BT_FLOAT)
        {
            switch (op)
            {
                case OP_ADD: emit_vop2(c, VOP2_ADD_F32, vd, GCN_VSRC(va), vb); break;
                case OP_SUB: emit_vop2(c, VOP2_SUB_F32, vd, GCN_VSRC(va), vb); break;
                case OP_MUL: emit_vop2(c, VOP2_MUL_F32, vd, GCN_VSRC(va), vb); break;
                case OP_DIV:
                {
                    uint32_t vrcp = alloc_vgprs(c, 1u);
                    emit_vop1(c, VOP1_RCP_F32, vrcp, GCN_VSRC(vb));
                    emit_vop2(c, VOP2_MUL_F32, vd, GCN_VSRC(va), vrcp);
                    c->vgpr_cur--;
                    break;
                }
                default:
                    cg_fail(c, "unsupported float binary op %d", (int)op);
                    return val_zero();
            }
        }
        else
        {
            switch (op)
            {
                case OP_ADD: emit_vop2(c, VOP2_ADD_I32, vd, GCN_VSRC(va), vb); break;
                case OP_SUB: emit_vop2(c, VOP2_SUB_I32, vd, GCN_VSRC(va), vb); break;
                case OP_MUL:
                    emit_vop3(c, (bt == GLSL_BT_INT) ? VOP3_MUL_LO_I32 : VOP3_MUL_LO_U32,
                              vd, GCN_VSRC(va), GCN_VSRC(vb), 0u, 0u, 0u, 0u);
                    break;
                case OP_DIV:
                    if (bt == GLSL_BT_INT) emit_idiv_mod(c, vd, 0xFFFFFFFFu, va, vb);
                    else                   emit_udiv_mod(c, vd, 0xFFFFFFFFu, va, vb);
                    break;
                case OP_MOD:
                    if (bt == GLSL_BT_INT) emit_idiv_mod(c, 0xFFFFFFFFu, vd, va, vb);
                    else                   emit_udiv_mod(c, 0xFFFFFFFFu, vd, va, vb);
                    break;
                case OP_BAND: emit_vop2(c, VOP2_AND_B32, vd, GCN_VSRC(va), vb); break;
                case OP_BOR:  emit_vop2(c, VOP2_OR_B32,  vd, GCN_VSRC(va), vb); break;
                case OP_BXOR: emit_vop2(c, VOP2_XOR_B32, vd, GCN_VSRC(va), vb); break;
                case OP_SHL:  emit_vop2(c, VOP2_LSHLREV_B32, vd, GCN_VSRC(vb), va); break;
                case OP_SHR:
                    emit_vop2(c, (bt == GLSL_BT_INT) ? VOP2_ASHRREV_I32 : VOP2_LSHRREV_B32,
                              vd, GCN_VSRC(vb), va);
                    break;
                default:
                    cg_fail(c, "unsupported integer binary op %d", (int)op);
                    return val_zero();
            }
        }
    }

    CG_VAL res = val_zero();
    res.type = rtype;
    res.vgpr = d;
    res.nregs = n;
    if (a.is_const_i32 && b.is_const_i32 && n == 1u && bt != GLSL_BT_FLOAT)
    {
        uint32_t left = (uint32_t)a.const_i32, right = (uint32_t)b.const_i32;
        uint32_t bits;
        if (op == OP_ADD || op == OP_SUB || op == OP_MUL)
        {
            bits = op == OP_ADD ? left + right : op == OP_SUB ? left - right : left * right;
            res.is_const_i32 = 1;
            memcpy(&res.const_i32, &bits, sizeof(bits));
        }
    }
    return res;
}

static CG_VAL
emit_expr(CG_STAGE *c, const AST_NODE *n)
{
    return emit_expr_with_indices(c, n, NULL);
}

static CG_VAL
emit_expr_with_indices(CG_STAGE *c, const AST_NODE *n, CG_ARG_INDEX **indices)
{
    if (!n || c->failed)
        return val_zero();

    if (n->kind == AST_IDENT || n->kind == AST_FIELD || n->kind == AST_INDEX)
    {
        if (!(n->kind == AST_FIELD && strcmp(n->u.field.field, ".length()") == 0))
        {
            CB_REF cb = try_resolve_cb_ref(c, n);
            if (cb.valid && cb.type.base != GLSL_BT_SAMPLER)
                return load_cb_value(c, cb.cb_slot, cb.static_off, cb.has_dyn, cb.v_dyn_off,
                                     &cb.type, cb.is_std140);
        }
    }

    switch (n->kind)
    {
        case AST_LIT_FLOAT: return val_from_f32(c, n->u.fval);
        case AST_LIT_INT:   return val_from_i32(c, n->u.ival);
        case AST_LIT_UINT:  return val_from_u32(c, n->u.uval);
        case AST_LIT_BOOL:  return val_from_bool(c, n->u.bval);

        case AST_IDENT:
        {
            const char *nm = n->u.ident.name;
            if (strcmp(nm, "gl_Position") == 0 && !c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
                r.vgpr = c->v_pos_out;
                r.nregs = 4u;
                return r;
            }
            if (strcmp(nm, "gl_VertexID") == 0 && !c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_int();
                r.vgpr = c->v_vertex_id;
                r.nregs = 1u;
                return r;
            }
            if (strcmp(nm, "gl_InstanceID") == 0 && !c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_int();
                r.vgpr = c->v_instance_id;
                r.nregs = 1u;
                return r;
            }
            if (strcmp(nm, "gl_FragCoord") == 0 && c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
                r.vgpr = c->v_frag_coord;
                r.nregs = 4u;
                return r;
            }
            if (strcmp(nm, "gl_FrontFacing") == 0 && c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_bool();
                r.vgpr = c->v_front_facing;
                r.nregs = 1u;
                return r;
            }
            if (strcmp(nm, "gl_FragDepth") == 0 && c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_float();
                r.vgpr = c->v_frag_depth;
                r.nregs = 1u;
                return r;
            }
            if (strcmp(nm, "gl_FragColor") == 0 && c->is_ps && c->ps_out_count > 0u)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
                r.vgpr = c->ps_outs[0].vgpr_base;
                r.nregs = 4u;
                return r;
            }
            if (strcmp(nm, "gl_PointCoord") == 0 && c->is_ps)
            {
                CG_VAL r = val_zero();
                r.type = glsl_type_vec(GLSL_BT_FLOAT, 2);
                r.vgpr = alloc_vgprs(c, 2u);
                r.nregs = 2u;
                emit_v_mov_f32(c, r.vgpr + 0u, 0.5f);
                emit_v_mov_f32(c, r.vgpr + 1u, 0.5f);
                return r;
            }
            if (strcmp(nm, "gl_FrontColor") == 0 || strcmp(nm, "gl_BackColor") == 0)
                nm = "gl_Color";
            else if (strcmp(nm, "gl_FrontSecondaryColor") == 0 || strcmp(nm, "gl_BackSecondaryColor") == 0)
                nm = "gl_SecondaryColor";

            CG_VAR *v = find_var(c, nm);
            if (!v)
            {
                cg_fail(c, "undeclared identifier '%s'", n->u.ident.name);
                return val_zero();
            }
            if (v->kind == VAR_UNIFORM_SAMPLER)
            {
                CG_VAL r = val_zero();
                r.type = v->type;
                r.is_sampler = 1;
                r.sampler_slot = v->sampler_slot;
                r.sampler_dim = v->type.sampler_dim;
                return r;
            }
            CG_VAL r = val_zero();
            r.type = v->type;
            r.vgpr = v->vgpr_base;
            r.nregs = type_scalar_count(c->unit, &v->type);
            if (v->has_const_i32) { r.is_const_i32 = 1; r.const_i32 = v->const_i32; }
            if (v->has_const_f32) { r.is_const_f32 = 1; r.const_f32 = v->const_f32; }
            return r;
        }

        case AST_FIELD:
        {
            const char *fn = n->u.field.field;
            if (n->u.field.base->kind == AST_IDENT &&
                strcmp(n->u.field.base->u.ident.name, "gl_DepthRange") == 0)
            {
                int ui = find_uniform_by_name(c->layout->out, "gl_DepthRange");
                if (ui < 0) { cg_fail(c, "gl_DepthRange uniform missing"); return val_zero(); }
                uint32_t comp = 0u;
                if (strcmp(fn, "near") == 0)      comp = 0u;
                else if (strcmp(fn, "far") == 0)  comp = 1u;
                else if (strcmp(fn, "diff") == 0) comp = 2u;
                else { cg_fail(c, "unknown gl_DepthRange field '%s'", fn); return val_zero(); }
                GLSL_TYPE ft = glsl_type_float();
                return load_cb_value(c, 0u, c->layout->out->Uniforms[ui].CbOffset + comp * 4u,
                                     0, 0u, &ft, 0);
            }
            if (n->u.field.base->kind == AST_IDENT && !find_var(c, n->u.field.base->u.ident.name))
            {
                CG_VAR *fv = find_var(c, fn);
                if (fv && (fv->kind == VAR_VARYING_IN || fv->kind == VAR_VARYING_OUT))
                {
                    CG_VAL r = val_zero();
                    r.type = fv->type;
                    r.vgpr = fv->vgpr_base;
                    r.nregs = type_scalar_count(c->unit, &fv->type);
                    return r;
                }
            }
            if (strcmp(fn, ".length()") == 0)
            {
                CB_REF cb = try_resolve_cb_ref(c, n->u.field.base);
                GLSL_TYPE bt;
                if (cb.valid) bt = cb.type;
                else { CG_VAL bv = emit_expr(c, n->u.field.base); bt = bv.type; }
                int32_t len = (bt.array_len > 0u) ? (int32_t)bt.array_len :
                              (bt.cols > 1u) ? (int32_t)bt.cols : (int32_t)bt.rows;
                return val_from_i32(c, len);
            }

            CG_VAL base = emit_expr_with_indices(c, n->u.field.base, indices);
            if (c->failed) return val_zero();
            if (base.type.base == GLSL_BT_STRUCT && base.type.array_len == 0u)
            {
                uint32_t r_off;
                GLSL_TYPE ft;
                if (!find_struct_field_info(c->unit, base.type.struct_idx, fn,
                                            &r_off, NULL, NULL, &ft))
                {
                    cg_fail(c, "unknown struct field '%s'", fn);
                    return val_zero();
                }
                CG_VAL r = val_zero();
                r.type = ft;
                r.vgpr = base.vgpr + r_off;
                r.nregs = type_scalar_count(c->unit, &ft);
                return r;
            }
            if (base.type.cols == 1u && base.type.array_len == 0u)
            {
                uint8_t swz[4], slen = 0u;
                if (!parse_swizzle(fn, base.type.rows, swz, &slen))
                {
                    cg_fail(c, "invalid swizzle '.%s'", fn);
                    return val_zero();
                }
                uint32_t d = alloc_vgprs(c, slen);
                for (uint32_t k = 0u; k < slen; ++k)
                    emit_vop1(c, VOP1_MOV_B32, d + k, GCN_VSRC(base.vgpr + swz[k]));
                CG_VAL r = val_zero();
                r.type = glsl_type_vec((GLSL_BASE_TYPE)base.type.base, slen);
                r.vgpr = d;
                r.nregs = slen;
                return r;
            }
            cg_fail(c, "invalid field access '.%s'", fn);
            return val_zero();
        }

        case AST_INDEX:
        {
            if (n->u.index.base->kind == AST_IDENT &&
                strcmp(n->u.index.base->u.ident.name, "gl_TexCoord") == 0 &&
                n->u.index.index->kind == AST_LIT_INT)
            {
                char tn[32];
                snprintf(tn, sizeof(tn), "gl_TexCoord[%d]", n->u.index.index->u.ival);
                CG_VAR *v = find_var(c, tn);
                if (v)
                {
                    CG_VAL r = val_zero();
                    r.type = v->type;
                    r.vgpr = v->vgpr_base;
                    r.nregs = 4u;
                    return r;
                }
            }
            if (n->u.index.base->kind == AST_IDENT)
            {
                CG_VAR *v = find_var(c, n->u.index.base->u.ident.name);
                if (v && v->kind == VAR_UNIFORM_SAMPLER)
                {
                    if (!v->type.array_len)
                    {
                        cg_fail(c, "cannot index a non-array sampler");
                        return val_zero();
                    }
                    CG_VAL idx = emit_expr(c, n->u.index.index);
                    if (c->failed) return val_zero();
                    validate_subscript(c, &v->type, &idx);
                    if (c->failed) return val_zero();
                    if (!idx.is_const_i32)
                    {
                        cg_fail(c, "sampler array index must be a compile-time constant");
                        return val_zero();
                    }
                    uint32_t slot = (uint32_t)v->sampler_slot + (uint32_t)idx.const_i32;
                    if (v->sampler_slot < 0 || slot >= GLSL_GCN_MAX_SAMPLERS)
                    {
                        cg_fail(c, "sampler array element exceeds the hardware slot limit");
                        return val_zero();
                    }
                    CG_VAL r = val_zero();
                    r.type = v->type;
                    r.type.array_len = 0u;
                    r.is_sampler = 1;
                    r.sampler_slot = slot;
                    r.sampler_dim = v->type.sampler_dim;
                    return r;
                }
            }

            CG_VAL base = emit_expr_with_indices(c, n->u.index.base, indices);
            CG_VAL idx  = emit_expr(c, n->u.index.index);
            if (c->failed) return val_zero();
            if (indices)
            {
                CG_ARG_INDEX *saved = malloc(sizeof(*saved));
                if (!saved)
                {
                    cg_fail(c, "out of memory while saving function argument index");
                    return val_zero();
                }
                saved->expr = n;
                saved->value = idx;
                saved->next = *indices;
                *indices = saved;
                if (!idx.is_const_i32)
                {
                    saved->value.vgpr = alloc_vgprs(c, 1u);
                    emit_vop1(c, VOP1_MOV_B32, saved->value.vgpr, GCN_VSRC(idx.vgpr));
                }
            }

            uint32_t total = 0u, eregs = 1u;
            GLSL_TYPE et = base.type;
            if (base.type.array_len > 0u)
            {
                total = base.type.array_len;
                et.array_len = 0u;
                eregs = type_scalar_count(c->unit, &et);
            }
            else if (base.type.cols > 1u)
            {
                total = base.type.cols;
                et.cols = 1u;
                eregs = base.type.rows;
            }
            else if (base.type.rows > 1u)
            {
                total = base.type.rows;
                et.rows = 1u;
                eregs = 1u;
            }
            else
            {
                cg_fail(c, "cannot index scalar value");
                return val_zero();
            }

            validate_subscript(c, &base.type, &idx);
            if (c->failed) return val_zero();
            if (idx.is_const_i32)
            {
                CG_VAL r = val_zero();
                r.type = et;
                r.vgpr = base.vgpr + (uint32_t)idx.const_i32 * eregs;
                r.nregs = eregs;
                return r;
            }
            uint32_t d = alloc_vgprs(c, eregs);
            for (uint32_t k = 0u; k < eregs; ++k)
                emit_vop1(c, VOP1_MOV_B32, d + k, GCN_VSRC(base.vgpr + k));
            for (uint32_t e = 1u; e < total; ++e)
            {
                uint32_t ic = gcn_inline_const_u32(e);
                if (ic != GCN_SRC_LITERAL)
                    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, ic, GCN_VSRC(idx.vgpr), 0u, 0u, 0u, 0u);
                else
                {
                    uint32_t vt = alloc_vgprs(c, 1u);
                    emit_v_mov_imm(c, vt, e);
                    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_VSRC(vt), GCN_VSRC(idx.vgpr), 0u, 0u, 0u, 0u);
                    c->vgpr_cur--;
                }
                for (uint32_t k = 0u; k < eregs; ++k)
                    emit_vop3(c, VOP3_CNDMASK_B32, d + k, GCN_VSRC(d + k),
                              GCN_VSRC(base.vgpr + e * eregs + k), GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            CG_VAL r = val_zero();
            r.type = et;
            r.vgpr = d;
            r.nregs = eregs;
            return r;
        }

        case AST_ARRAY_CTOR:
        {
            GLSL_TYPE at = n->u.array_ctor.elem_type;
            at.array_len = n->u.array_ctor.count;
            uint32_t eregs = type_scalar_count(c->unit, &n->u.array_ctor.elem_type);
            uint32_t total = eregs * at.array_len;
            uint32_t d = alloc_vgprs(c, total);
            for (uint32_t i = 0u; i < at.array_len; ++i)
            {
                CG_VAL ev = emit_expr(c, n->u.array_ctor.args.items[i]);
                if (ev.type.base != at.base && at.base != GLSL_BT_STRUCT)
                    ev = convert_val_base(c, ev, at.base);
                for (uint32_t k = 0u; k < eregs; ++k)
                    emit_vop1(c, VOP1_MOV_B32, d + i * eregs + k,
                              GCN_VSRC(ev.vgpr + ((k < ev.nregs) ? k : 0u)));
            }
            CG_VAL r = val_zero();
            r.type = at;
            r.vgpr = d;
            r.nregs = total;
            return r;
        }

        case AST_UNARY:
        {
            CG_VAL v = emit_expr(c, n->u.unary.operand);
            if (c->failed) return val_zero();
            if (n->u.unary.op == OP_POS) return v;
            uint32_t d = alloc_vgprs(c, v.nregs);
            for (uint32_t i = 0u; i < v.nregs; ++i)
            {
                if (n->u.unary.op == OP_NEG)
                {
                    if (v.type.base == GLSL_BT_FLOAT)
                        emit_vop2_imm(c, VOP2_XOR_B32, d + i, 0x80000000u, v.vgpr + i);
                    else
                        emit_vop2(c, VOP2_SUB_I32, d + i, GCN_SRC_ZERO, v.vgpr + i);
                }
                else if (n->u.unary.op == OP_BNOT)
                {
                    emit_vop1(c, VOP1_NOT_B32, d + i, GCN_VSRC(v.vgpr + i));
                }
                else if (n->u.unary.op == OP_LNOT)
                {
                    emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                              GCN_VSRC(v.vgpr + i), 0u, 0u, 0u, 0u);
                    emit_vcc_to_bool(c, d + i);
                }
            }
            CG_VAL r = val_zero();
            r.type = (n->u.unary.op == OP_LNOT) ? glsl_type_bool() : v.type;
            r.vgpr = d;
            r.nregs = v.nregs;
            if (n->u.unary.op == OP_NEG && v.is_const_i32 && v.nregs == 1u)
            {
                uint32_t bits = 0u - (uint32_t)v.const_i32;
                r.is_const_i32 = 1;
                memcpy(&r.const_i32, &bits, sizeof(bits));
            }
            if (n->u.unary.op == OP_NEG && v.is_const_f32 && v.nregs == 1u)
            {
                r.is_const_f32 = 1;
                r.const_f32 = -v.const_f32;
            }
            return r;
        }

        case AST_BINARY:
        {
            AST_OP op = n->u.binary.op;
            if (op == OP_COMMA)
            {
                (void)emit_expr(c, n->u.binary.lhs);
                return emit_expr(c, n->u.binary.rhs);
            }
            if (op == OP_LAND || op == OP_LOR)
            {
                uint32_t d = alloc_vgprs(c, 1u);
                CG_VAL a = emit_expr(c, n->u.binary.lhs);
                uint32_t s_save = alloc_cf_sgpr_pair(c);
                emit_bool_to_vcc(c, a.vgpr);
                emit_vcc_to_bool(c, d);
                if (op == OP_LAND)
                {
                    emit_sop1(c, SOP1_AND_SAVEEXEC_B64, s_save, GCN_SRC_VCC_LO);
                }
                else
                {
                    emit_sop1(c, SOP1_MOV_B64, s_save, GCN_SRC_EXEC_LO);
                    emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
                }
                uint32_t br = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
                CG_VAL b = emit_expr(c, n->u.binary.rhs);
                emit_bool_to_vcc(c, b.vgpr);
                emit_vcc_to_bool(c, d);
                patch_sopp_branch(c, br, c->code_len);
                emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_save);
                free_cf_sgpr_pair(c, s_save);
                CG_VAL r = val_zero();
                r.type = glsl_type_bool();
                r.vgpr = d;
                r.nregs = 1u;
                return r;
            }
            CG_VAL a = emit_expr(c, n->u.binary.lhs);
            CG_VAL b = emit_expr(c, n->u.binary.rhs);
            return emit_binary_op_vals(c, op, a, b);
        }

        case AST_TERNARY:
        {
            CG_VAL cond = emit_expr(c, n->u.ternary.cond);
            if (!validate_scalar_condition(c, &cond, "ternary")) return val_zero();
            uint32_t s_save = alloc_cf_sgpr_pair(c);
            uint32_t s_else = alloc_cf_sgpr_pair(c);
            if (c->failed) return val_zero();
            emit_bool_to_vcc(c, cond.vgpr);
            emit_sop1(c, SOP1_AND_SAVEEXEC_B64, s_save, GCN_SRC_VCC_LO);
            emit_sop2(c, SOP2_ANDN2_B64, s_else, s_save, GCN_SRC_EXEC_LO);

            uint32_t br_then = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
            CG_VAL tv = emit_expr(c, n->u.ternary.then_e);
            patch_sopp_branch(c, br_then, c->code_len);
            emit_cf_restore_exec(c, s_else);
            uint32_t br_else = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
            CG_VAL ev = emit_expr(c, n->u.ternary.else_e);
            patch_sopp_branch(c, br_else, c->code_len);
            emit_cf_restore_exec(c, s_save);
            if (c->failed) return val_zero();

            if (tv.type.base != ev.type.base && tv.type.base != GLSL_BT_STRUCT)
            {
                if (tv.type.base == GLSL_BT_FLOAT || ev.type.base == GLSL_BT_FLOAT)
                {
                    tv = convert_val_base(c, tv, GLSL_BT_FLOAT);
                    ev = convert_val_base(c, ev, GLSL_BT_FLOAT);
                }
                else if (tv.type.base == GLSL_BT_UINT || ev.type.base == GLSL_BT_UINT)
                {
                    tv = convert_val_base(c, tv, GLSL_BT_UINT);
                    ev = convert_val_base(c, ev, GLSL_BT_UINT);
                }
            }
            uint32_t cnt = (tv.nregs >= ev.nregs) ? tv.nregs : ev.nregs;
            uint32_t d = alloc_vgprs(c, cnt);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_VCC_LO, s_else);
            for (uint32_t i = 0u; i < cnt; ++i)
            {
                uint32_t vt = tv.vgpr + ((i < tv.nregs) ? i : 0u);
                uint32_t ve = ev.vgpr + ((i < ev.nregs) ? i : 0u);
                emit_vop3(c, VOP3_CNDMASK_B32, d + i, GCN_VSRC(vt), GCN_VSRC(ve),
                          GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            free_cf_sgpr_pair(c, s_else);
            free_cf_sgpr_pair(c, s_save);
            CG_VAL r = val_zero();
            r.type = (tv.nregs >= ev.nregs) ? tv.type : ev.type;
            r.vgpr = d;
            r.nregs = cnt;
            return r;
        }

        case AST_ASSIGN:
        {
            CG_LVAL lv = emit_lval(c, n->u.assign.lhs);
            CG_VAL rhs = emit_expr(c, n->u.assign.rhs);
            if (c->failed) return val_zero();
            if (n->u.assign.op != OP_ASSIGN)
            {
                CG_VAL cur = read_lval(c, &lv);
                AST_OP bop = OP_ADD;
                switch (n->u.assign.op)
                {
                    case OP_ADD_ASSIGN:  bop = OP_ADD;  break;
                    case OP_SUB_ASSIGN:  bop = OP_SUB;  break;
                    case OP_MUL_ASSIGN:  bop = OP_MUL;  break;
                    case OP_DIV_ASSIGN:  bop = OP_DIV;  break;
                    case OP_MOD_ASSIGN:  bop = OP_MOD;  break;
                    case OP_BAND_ASSIGN: bop = OP_BAND; break;
                    case OP_BOR_ASSIGN:  bop = OP_BOR;  break;
                    case OP_BXOR_ASSIGN: bop = OP_BXOR; break;
                    case OP_SHL_ASSIGN:  bop = OP_SHL;  break;
                    case OP_SHR_ASSIGN:  bop = OP_SHR;  break;
                    default: break;
                }
                rhs = emit_binary_op_vals(c, bop, cur, rhs);
            }
            if (lv.has_swizzle || lv.dyn_swizzle)
            {
                uint32_t nelems = lv.has_dyn_idx ? lv.total_elems : 1u;
                uint32_t ncomps = lv.has_swizzle ? lv.swz_len : 1u;
                int overlap = 0;
                for (uint32_t e = 0u; e < nelems && !overlap; ++e)
                    for (uint32_t k = 0u; k < ncomps; ++k)
                    {
                        uint32_t dst = indexed_lval_reg(&lv, e, k);
                        if (dst >= rhs.vgpr && dst - rhs.vgpr < rhs.nregs)
                        {
                            overlap = 1;
                            break;
                        }
                    }
                if (overlap)
                {
                    uint32_t copy = alloc_vgprs(c, rhs.nregs);
                    for (uint32_t k = 0u; k < rhs.nregs; ++k)
                        emit_vop1(c, VOP1_MOV_B32, copy + k, GCN_VSRC(rhs.vgpr + k));
                    rhs.vgpr = copy;
                }
            }
            store_lval(c, &lv, rhs);
            return rhs;
        }

        case AST_INCDEC:
        {
            CG_LVAL lv = emit_lval(c, n->u.incdec.operand);
            CG_VAL old = read_lval(c, &lv);
            if (c->failed) return val_zero();
            CG_VAL one = (old.type.base == GLSL_BT_FLOAT) ? val_from_f32(c, 1.0f) :
                         (old.type.base == GLSL_BT_UINT)  ? val_from_u32(c, 1u)   :
                                                            val_from_i32(c, 1);
            int is_inc = (n->u.incdec.op == OP_PRE_INC || n->u.incdec.op == OP_POST_INC);
            int is_pre = (n->u.incdec.op == OP_PRE_INC || n->u.incdec.op == OP_PRE_DEC);
            CG_VAL nv = emit_binary_op_vals(c, is_inc ? OP_ADD : OP_SUB, old, one);
            store_lval(c, &lv, nv);
            return is_pre ? nv : old;
        }

        case AST_CALL:
            return emit_call_expr(c, n);

        default:
            cg_fail(c, "unexpected AST expression kind %d", (int)n->kind);
            return val_zero();
    }
}

/* ============================================================================
 * Section 4a: Constructors & Math/Geo/Matrix/Bit/Pack Built-in Functions
 * ============================================================================ */

static void
emit_f32_abs(CG_STAGE *c, uint32_t vdst, uint32_t vsrc)
{
    emit_vop2_imm(c, VOP2_AND_B32, vdst, 0x7FFFFFFFu, vsrc);
}

static void
emit_f32_neg(CG_STAGE *c, uint32_t vdst, uint32_t vsrc)
{
    emit_vop2_imm(c, VOP2_XOR_B32, vdst, 0x80000000u, vsrc);
}

static void
emit_f32_sin(CG_STAGE *c, uint32_t vdst, uint32_t vsrc)
{
    uint32_t vt = alloc_vgprs(c, 1u);
    emit_vop2_imm(c, VOP2_MUL_F32, vt, F32_BITS_INV_2PI, vsrc);
    emit_vop1(c, VOP1_SIN_F32, vdst, GCN_VSRC(vt));
    c->vgpr_cur--;
}

static void
emit_f32_cos(CG_STAGE *c, uint32_t vdst, uint32_t vsrc)
{
    uint32_t vt = alloc_vgprs(c, 1u);
    emit_vop2_imm(c, VOP2_MUL_F32, vt, F32_BITS_INV_2PI, vsrc);
    emit_vop1(c, VOP1_COS_F32, vdst, GCN_VSRC(vt));
    c->vgpr_cur--;
}

static void
emit_f32_exp(CG_STAGE *c, uint32_t vdst, uint32_t vsrc)
{
    uint32_t vt = alloc_vgprs(c, 1u);
    emit_vop2_imm(c, VOP2_MUL_F32, vt, F32_BITS_LOG2E, vsrc);
    emit_vop1(c, VOP1_EXP_F32, vdst, GCN_VSRC(vt));
    c->vgpr_cur--;
}

static void
emit_f32_log(CG_STAGE *c, uint32_t vdst, uint32_t vsrc)
{
    uint32_t vt = alloc_vgprs(c, 1u);
    emit_vop1(c, VOP1_LOG_F32, vt, GCN_VSRC(vsrc));
    emit_vop2_imm(c, VOP2_MUL_F32, vdst, F32_BITS_LN2, vt);
    c->vgpr_cur--;
}

/* Minimax atan(x) for x in [0, 1], extended to all R via range reduction */
static void
emit_f32_atan1(CG_STAGE *c, uint32_t vdst, uint32_t vx)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t va  = alloc_vgprs(c, 1u);
    uint32_t vt  = alloc_vgprs(c, 1u);
    uint32_t vt2 = alloc_vgprs(c, 1u);
    uint32_t vp  = alloc_vgprs(c, 1u);
    uint32_t vc  = alloc_vgprs(c, 1u);
    uint32_t vgt = alloc_vgprs(c, 1u);

    emit_f32_abs(c, va, vx);
    emit_vop3(c, VOP3_CMP_GT_F32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_SRC_ONE_F32, 0u, 0u, 0u, 0u);
    emit_vcc_to_bool(c, vgt);

    emit_vop1(c, VOP1_RCP_F32, vt, GCN_VSRC(va));
    emit_bool_to_vcc(c, vgt);
    emit_vop3(c, VOP3_CNDMASK_B32, vt, GCN_VSRC(va), GCN_VSRC(vt), GCN_SRC_VCC_LO, 0u, 0u, 0u);

    /* p(t) = t * (0.9998660 + t^2 * (-0.3302995 + t^2 * (0.1801410 + t^2 * (-0.0851330 + t^2 * 0.0208351)))) */
    emit_vop2(c, VOP2_MUL_F32, vt2, GCN_VSRC(vt), vt);
    emit_v_mov_f32(c, vp, 0.0208351f);
    emit_v_mov_f32(c, vc, -0.0851330f);
    emit_vop3(c, VOP3_MAD_F32, vp, GCN_VSRC(vp), GCN_VSRC(vt2), GCN_VSRC(vc), 0u, 0u, 0u);
    emit_v_mov_f32(c, vc, 0.1801410f);
    emit_vop3(c, VOP3_MAD_F32, vp, GCN_VSRC(vp), GCN_VSRC(vt2), GCN_VSRC(vc), 0u, 0u, 0u);
    emit_v_mov_f32(c, vc, -0.3302995f);
    emit_vop3(c, VOP3_MAD_F32, vp, GCN_VSRC(vp), GCN_VSRC(vt2), GCN_VSRC(vc), 0u, 0u, 0u);
    emit_v_mov_f32(c, vc, 0.9998660f);
    emit_vop3(c, VOP3_MAD_F32, vp, GCN_VSRC(vp), GCN_VSRC(vt2), GCN_VSRC(vc), 0u, 0u, 0u);
    emit_vop2(c, VOP2_MUL_F32, vp, GCN_VSRC(vp), vt);

    /* if |x| > 1: res = pi/2 - vp */
    emit_v_mov_imm(c, vc, F32_BITS_HALF_PI);
    emit_vop2(c, VOP2_SUB_F32, vt, GCN_VSRC(vc), vp);
    emit_bool_to_vcc(c, vgt);
    emit_vop3(c, VOP3_CNDMASK_B32, vp, GCN_VSRC(vp), GCN_VSRC(vt), GCN_SRC_VCC_LO, 0u, 0u, 0u);

    /* Restore sign of x */
    emit_vop2_imm(c, VOP2_AND_B32, vc, 0x80000000u, vx);
    emit_vop2(c, VOP2_OR_B32, vdst, GCN_VSRC(vp), vc);
    c->vgpr_cur = mark;
}

static void
emit_f32_atan2(CG_STAGE *c, uint32_t vdst, uint32_t vy, uint32_t vx)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t vrcp = alloc_vgprs(c, 1u);
    uint32_t vq   = alloc_vgprs(c, 1u);
    uint32_t va   = alloc_vgprs(c, 1u);
    uint32_t vpi  = alloc_vgprs(c, 1u);
    uint32_t vadj = alloc_vgprs(c, 1u);

    emit_vop1(c, VOP1_RCP_F32, vrcp, GCN_VSRC(vx));
    emit_vop2(c, VOP2_MUL_F32, vq, GCN_VSRC(vy), vrcp);
    emit_f32_atan1(c, va, vq);

    /* If x < 0: add pi if y >= 0, subtract pi if y < 0 */
    emit_v_mov_imm(c, vpi, F32_BITS_PI);
    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO, GCN_VSRC(vy), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
    emit_vop2(c, VOP2_SUB_F32, vadj, GCN_VSRC(va), vpi);
    emit_vop2(c, VOP2_ADD_F32, vq, GCN_VSRC(va), vpi);
    emit_vop3(c, VOP3_CNDMASK_B32, vadj, GCN_VSRC(vq), GCN_VSRC(vadj), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO, GCN_VSRC(vx), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, va, GCN_VSRC(va), GCN_VSRC(vadj), GCN_SRC_VCC_LO, 0u, 0u, 0u);

    /* If x == 0: +/- pi/2 (or 0 if y == 0) */
    emit_v_mov_imm(c, vpi, F32_BITS_HALF_PI);
    emit_vop2_imm(c, VOP2_AND_B32, vq, 0x80000000u, vy);
    emit_vop2(c, VOP2_OR_B32, vadj, GCN_VSRC(vpi), vq);
    emit_vop3(c, VOP3_CMP_EQ_F32, GCN_SRC_VCC_LO, GCN_VSRC(vy), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, vadj, GCN_VSRC(vadj), GCN_SRC_ZERO, GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CMP_EQ_F32, GCN_SRC_VCC_LO, GCN_VSRC(vx), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, vdst, GCN_VSRC(va), GCN_VSRC(vadj), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    c->vgpr_cur = mark;
}

static void
emit_f32_acos(CG_STAGE *c, uint32_t vdst, uint32_t vx)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t v1 = alloc_vgprs(c, 1u);
    uint32_t v2 = alloc_vgprs(c, 1u);
    /* acos(x) = atan2(sqrt(max(0, 1 - x*x)), x) */
    emit_vop2(c, VOP2_MUL_F32, v1, GCN_VSRC(vx), vx);
    emit_vop2(c, VOP2_SUB_F32, v1, GCN_SRC_ONE_F32, v1);
    emit_vop2(c, VOP2_MAX_F32, v1, GCN_SRC_ZERO, v1);
    emit_vop1(c, VOP1_SQRT_F32, v2, GCN_VSRC(v1));
    emit_f32_atan2(c, vdst, v2, vx);
    c->vgpr_cur = mark;
}

static void
emit_f32_asin(CG_STAGE *c, uint32_t vdst, uint32_t vx)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t v1 = alloc_vgprs(c, 1u);
    emit_f32_acos(c, v1, vx);
    emit_vop2_imm(c, VOP2_SUB_F32, vdst, F32_BITS_HALF_PI, v1);
    c->vgpr_cur = mark;
}

/* Try type / struct constructor call. Returns 1 if matched. */
static int
try_emit_constructor(CG_STAGE *c, const char *name, const CG_VAL *args, uint32_t argc, CG_VAL *out)
{
    GLSL_TYPE dst = glsl_type_void();
    int is_ctor = 0;

    if (strcmp(name, "float") == 0)      { dst = glsl_type_float(); is_ctor = 1; }
    else if (strcmp(name, "int") == 0)   { dst = glsl_type_int();   is_ctor = 1; }
    else if (strcmp(name, "uint") == 0)  { dst = glsl_type_uint();  is_ctor = 1; }
    else if (strcmp(name, "bool") == 0)  { dst = glsl_type_bool();  is_ctor = 1; }
    else if (strcmp(name, "vec2") == 0)  { dst = glsl_type_vec(GLSL_BT_FLOAT, 2); is_ctor = 1; }
    else if (strcmp(name, "vec3") == 0)  { dst = glsl_type_vec(GLSL_BT_FLOAT, 3); is_ctor = 1; }
    else if (strcmp(name, "vec4") == 0)  { dst = glsl_type_vec(GLSL_BT_FLOAT, 4); is_ctor = 1; }
    else if (strcmp(name, "ivec2") == 0) { dst = glsl_type_vec(GLSL_BT_INT, 2);   is_ctor = 1; }
    else if (strcmp(name, "ivec3") == 0) { dst = glsl_type_vec(GLSL_BT_INT, 3);   is_ctor = 1; }
    else if (strcmp(name, "ivec4") == 0) { dst = glsl_type_vec(GLSL_BT_INT, 4);   is_ctor = 1; }
    else if (strcmp(name, "uvec2") == 0) { dst = glsl_type_vec(GLSL_BT_UINT, 2);  is_ctor = 1; }
    else if (strcmp(name, "uvec3") == 0) { dst = glsl_type_vec(GLSL_BT_UINT, 3);  is_ctor = 1; }
    else if (strcmp(name, "uvec4") == 0) { dst = glsl_type_vec(GLSL_BT_UINT, 4);  is_ctor = 1; }
    else if (strcmp(name, "bvec2") == 0) { dst = glsl_type_vec(GLSL_BT_BOOL, 2);  is_ctor = 1; }
    else if (strcmp(name, "bvec3") == 0) { dst = glsl_type_vec(GLSL_BT_BOOL, 3);  is_ctor = 1; }
    else if (strcmp(name, "bvec4") == 0) { dst = glsl_type_vec(GLSL_BT_BOOL, 4);  is_ctor = 1; }
    else if (strcmp(name, "mat2") == 0 || strcmp(name, "mat2x2") == 0) { dst = glsl_type_mat(2, 2); is_ctor = 1; }
    else if (strcmp(name, "mat3") == 0 || strcmp(name, "mat3x3") == 0) { dst = glsl_type_mat(3, 3); is_ctor = 1; }
    else if (strcmp(name, "mat4") == 0 || strcmp(name, "mat4x4") == 0) { dst = glsl_type_mat(4, 4); is_ctor = 1; }
    else if (strcmp(name, "mat2x3") == 0) { dst = glsl_type_mat(2, 3); is_ctor = 1; }
    else if (strcmp(name, "mat2x4") == 0) { dst = glsl_type_mat(2, 4); is_ctor = 1; }
    else if (strcmp(name, "mat3x2") == 0) { dst = glsl_type_mat(3, 2); is_ctor = 1; }
    else if (strcmp(name, "mat3x4") == 0) { dst = glsl_type_mat(3, 4); is_ctor = 1; }
    else if (strcmp(name, "mat4x2") == 0) { dst = glsl_type_mat(4, 2); is_ctor = 1; }
    else if (strcmp(name, "mat4x3") == 0) { dst = glsl_type_mat(4, 3); is_ctor = 1; }

    if (!is_ctor)
    {
        for (uint32_t s = 0u; s < c->unit->struct_count; ++s)
        {
            if (strcmp(c->unit->structs[s].name, name) == 0)
            {
                const GLSL_STRUCT_DEF *sd = &c->unit->structs[s];
                dst = glsl_type_void();
                dst.base = GLSL_BT_STRUCT;
                dst.rows = 1u;
                dst.cols = 1u;
                dst.struct_idx = (int16_t)s;
                uint32_t total = type_scalar_count(c->unit, &dst);
                uint32_t d = alloc_vgprs(c, total);
                uint32_t cur = 0u;
                for (uint32_t f = 0u; f < sd->field_count; ++f)
                {
                    uint32_t fn = type_scalar_count(c->unit, &sd->fields[f].type);
                    if (f < argc)
                    {
                        CG_VAL av = args[f];
                        if (av.type.base != sd->fields[f].type.base && sd->fields[f].type.base != GLSL_BT_STRUCT)
                            av = convert_val_base(c, av, sd->fields[f].type.base);
                        for (uint32_t k = 0u; k < fn; ++k)
                            emit_vop1(c, VOP1_MOV_B32, d + cur + k,
                                      GCN_VSRC(av.vgpr + ((k < av.nregs) ? k : 0u)));
                    }
                    else
                    {
                        for (uint32_t k = 0u; k < fn; ++k)
                            emit_v_mov_imm(c, d + cur + k, 0u);
                    }
                    cur += fn;
                }
                CG_VAL r = val_zero();
                r.type = dst;
                r.vgpr = d;
                r.nregs = total;
                *out = r;
                return 1;
            }
        }
        return 0;
    }

    uint32_t n = (uint32_t)dst.cols * (uint32_t)dst.rows;
    uint32_t d = alloc_vgprs(c, n);
    CG_VAL r = val_zero();
    r.type = dst;
    r.vgpr = d;
    r.nregs = n;

    if (dst.cols > 1u)
    {
        if (argc == 1u && args[0].nregs == 1u)
        {
            CG_VAL s0 = convert_val_base(c, args[0], GLSL_BT_FLOAT);
            for (uint32_t col = 0u; col < dst.cols; ++col)
            {
                for (uint32_t row = 0u; row < dst.rows; ++row)
                {
                    if (col == row)
                        emit_vop1(c, VOP1_MOV_B32, d + col * dst.rows + row, GCN_VSRC(s0.vgpr));
                    else
                        emit_v_mov_imm(c, d + col * dst.rows + row, 0u);
                }
            }
        }
        else if (argc == 1u && args[0].type.cols > 1u)
        {
            CG_VAL m0 = convert_val_base(c, args[0], GLSL_BT_FLOAT);
            for (uint32_t col = 0u; col < dst.cols; ++col)
            {
                for (uint32_t row = 0u; row < dst.rows; ++row)
                {
                    if (col < m0.type.cols && row < m0.type.rows)
                        emit_vop1(c, VOP1_MOV_B32, d + col * dst.rows + row,
                                  GCN_VSRC(m0.vgpr + col * m0.type.rows + row));
                    else if (col == row)
                        emit_v_mov_imm(c, d + col * dst.rows + row, F32_BITS_ONE);
                    else
                        emit_v_mov_imm(c, d + col * dst.rows + row, 0u);
                }
            }
        }
        else
        {
            uint32_t cur = 0u;
            for (uint32_t a = 0u; a < argc && cur < n; ++a)
            {
                CG_VAL av = convert_val_base(c, args[a], GLSL_BT_FLOAT);
                for (uint32_t k = 0u; k < av.nregs && cur < n; ++k, ++cur)
                    emit_vop1(c, VOP1_MOV_B32, d + cur, GCN_VSRC(av.vgpr + k));
            }
            while (cur < n)
                emit_v_mov_imm(c, d + cur++, 0u);
        }
        *out = r;
        return 1;
    }

    /* Scalar or vector constructor */
    if (argc == 1u && args[0].nregs == 1u)
    {
        CG_VAL s0 = convert_val_base(c, args[0], dst.base);
        for (uint32_t i = 0u; i < n; ++i)
            emit_vop1(c, VOP1_MOV_B32, d + i, GCN_VSRC(s0.vgpr));
        if (n == 1u)
        {
            if (s0.is_const_i32) { r.is_const_i32 = 1; r.const_i32 = s0.const_i32; }
            if (s0.is_const_f32) { r.is_const_f32 = 1; r.const_f32 = s0.const_f32; }
        }
    }
    else
    {
        uint32_t cur = 0u;
        for (uint32_t a = 0u; a < argc && cur < n; ++a)
        {
            CG_VAL av = convert_val_base(c, args[a], dst.base);
            for (uint32_t k = 0u; k < av.nregs && cur < n; ++k, ++cur)
                emit_vop1(c, VOP1_MOV_B32, d + cur, GCN_VSRC(av.vgpr + k));
        }
        while (cur < n)
            emit_v_mov_imm(c, d + cur++, 0u);
    }
    *out = r;
    return 1;
}

static void
emit_mat_det3(CG_STAGE *c, uint32_t vdst,
              uint32_t a00, uint32_t a01, uint32_t a02,
              uint32_t a10, uint32_t a11, uint32_t a12,
              uint32_t a20, uint32_t a21, uint32_t a22)
{
    uint32_t mark = c->vgpr_cur;
    uint32_t t0 = alloc_vgprs(c, 1u);
    uint32_t t1 = alloc_vgprs(c, 1u);
    uint32_t m0 = alloc_vgprs(c, 1u);
    uint32_t m1 = alloc_vgprs(c, 1u);
    uint32_t m2 = alloc_vgprs(c, 1u);

    emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(a11), a22);
    emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(a12), a21);
    emit_vop2(c, VOP2_SUB_F32, m0, GCN_VSRC(t0), t1);

    emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(a10), a22);
    emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(a12), a20);
    emit_vop2(c, VOP2_SUB_F32, m1, GCN_VSRC(t0), t1);

    emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(a10), a21);
    emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(a11), a20);
    emit_vop2(c, VOP2_SUB_F32, m2, GCN_VSRC(t0), t1);

    emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(a00), m0);
    emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(a01), m1);
    emit_vop2(c, VOP2_SUB_F32, t0, GCN_VSRC(t0), t1);
    emit_vop3(c, VOP3_MAD_F32, vdst, GCN_VSRC(a02), GCN_VSRC(m2), GCN_VSRC(t0), 0u, 0u, 0u);
    c->vgpr_cur = mark;
}

static CG_VAL
emit_mat_inverse(CG_STAGE *c, CG_VAL m)
{
    uint32_t dim = m.type.cols;
    uint32_t d = alloc_vgprs(c, dim * dim);
    CG_VAL r = val_zero();
    r.type = m.type;
    r.vgpr = d;
    r.nregs = dim * dim;

    if (dim == 2u)
    {
        uint32_t mark = c->vgpr_cur;
        uint32_t t0 = alloc_vgprs(c, 1u);
        uint32_t t1 = alloc_vgprs(c, 1u);
        uint32_t inv = alloc_vgprs(c, 1u);
        uint32_t m00 = m.vgpr + 0u, m10 = m.vgpr + 1u, m01 = m.vgpr + 2u, m11 = m.vgpr + 3u;
        emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(m00), m11);
        emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(m01), m10);
        emit_vop2(c, VOP2_SUB_F32, t0, GCN_VSRC(t0), t1);
        emit_vop1(c, VOP1_RCP_F32, inv, GCN_VSRC(t0));
        emit_vop2(c, VOP2_MUL_F32, d + 0u, GCN_VSRC(m11), inv);
        emit_f32_neg(c, t0, m10);
        emit_vop2(c, VOP2_MUL_F32, d + 1u, GCN_VSRC(t0), inv);
        emit_f32_neg(c, t0, m01);
        emit_vop2(c, VOP2_MUL_F32, d + 2u, GCN_VSRC(t0), inv);
        emit_vop2(c, VOP2_MUL_F32, d + 3u, GCN_VSRC(m00), inv);
        c->vgpr_cur = mark;
        return r;
    }

    if (dim == 3u)
    {
        uint32_t mark = c->vgpr_cur;
        uint32_t det = alloc_vgprs(c, 1u);
        uint32_t inv = alloc_vgprs(c, 1u);
        uint32_t t0 = alloc_vgprs(c, 1u);
        uint32_t t1 = alloc_vgprs(c, 1u);
        /* M(row, col) = m.vgpr + col*3 + row */
        uint32_t M[3][3];
        for (uint32_t col = 0u; col < 3u; ++col)
            for (uint32_t row = 0u; row < 3u; ++row)
                M[row][col] = m.vgpr + col * 3u + row;
        for (uint32_t row = 0u; row < 3u; ++row)
        {
            for (uint32_t col = 0u; col < 3u; ++col)
            {
                uint32_t r0 = (row + 1u) % 3u, r1 = (row + 2u) % 3u;
                uint32_t c0 = (col + 1u) % 3u, c1 = (col + 2u) % 3u;
                emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(M[r0][c0]), M[r1][c1]);
                emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(M[r0][c1]), M[r1][c0]);
                /* Adjugate = transpose of cofactor matrix -> dst(col, row) = d + row*3 + col */
                emit_vop2(c, VOP2_SUB_F32, d + row * 3u + col, GCN_VSRC(t0), t1);
            }
        }
        emit_vop2(c, VOP2_MUL_F32, det, GCN_VSRC(M[0][0]), d + 0u);
        emit_vop3(c, VOP3_MAD_F32, det, GCN_VSRC(M[0][1]), GCN_VSRC(d + 1u), GCN_VSRC(det), 0u, 0u, 0u);
        emit_vop3(c, VOP3_MAD_F32, det, GCN_VSRC(M[0][2]), GCN_VSRC(d + 2u), GCN_VSRC(det), 0u, 0u, 0u);
        emit_vop1(c, VOP1_RCP_F32, inv, GCN_VSRC(det));
        for (uint32_t i = 0u; i < 9u; ++i)
            emit_vop2(c, VOP2_MUL_F32, d + i, GCN_VSRC(d + i), inv);
        c->vgpr_cur = mark;
        return r;
    }

    if (dim == 4u)
    {
        uint32_t mark = c->vgpr_cur;
        uint32_t det = alloc_vgprs(c, 1u);
        uint32_t inv = alloc_vgprs(c, 1u);
        uint32_t M[4][4];
        for (uint32_t col = 0u; col < 4u; ++col)
            for (uint32_t row = 0u; row < 4u; ++row)
                M[row][col] = m.vgpr + col * 4u + row;
        for (uint32_t row = 0u; row < 4u; ++row)
        {
            for (uint32_t col = 0u; col < 4u; ++col)
            {
                uint32_t rs[3], cs[3], ri = 0u, ci = 0u;
                for (uint32_t k = 0u; k < 4u; ++k) { if (k != row) rs[ri++] = k; if (k != col) cs[ci++] = k; }
                uint32_t dst = d + row * 4u + col;
                emit_mat_det3(c, dst,
                              M[rs[0]][cs[0]], M[rs[0]][cs[1]], M[rs[0]][cs[2]],
                              M[rs[1]][cs[0]], M[rs[1]][cs[1]], M[rs[1]][cs[2]],
                              M[rs[2]][cs[0]], M[rs[2]][cs[1]], M[rs[2]][cs[2]]);
                if ((row + col) & 1u)
                    emit_f32_neg(c, dst, dst);
            }
        }
        emit_vop2(c, VOP2_MUL_F32, det, GCN_VSRC(M[0][0]), d + 0u);
        emit_vop3(c, VOP3_MAD_F32, det, GCN_VSRC(M[0][1]), GCN_VSRC(d + 1u), GCN_VSRC(det), 0u, 0u, 0u);
        emit_vop3(c, VOP3_MAD_F32, det, GCN_VSRC(M[0][2]), GCN_VSRC(d + 2u), GCN_VSRC(det), 0u, 0u, 0u);
        emit_vop3(c, VOP3_MAD_F32, det, GCN_VSRC(M[0][3]), GCN_VSRC(d + 3u), GCN_VSRC(det), 0u, 0u, 0u);
        emit_vop1(c, VOP1_RCP_F32, inv, GCN_VSRC(det));
        for (uint32_t i = 0u; i < 16u; ++i)
            emit_vop2(c, VOP2_MUL_F32, d + i, GCN_VSRC(d + i), inv);
        c->vgpr_cur = mark;
        return r;
    }

    return r;
}

/* Try math, trig, exp, common, geo, matrix, relational, bit, pack/unpack built-ins.
 * Returns 1 if matched, 0 otherwise. */
static int
try_emit_math_builtin(CG_STAGE *c, const AST_NODE *call_node, const char *fn,
                      const CG_VAL *args, uint32_t argc, const CG_ARG_INDEX *out_index,
                      CG_VAL *out)
{
    /* Legacy ftransform() */
    if (strcmp(fn, "ftransform") == 0 && argc == 0u)
    {
        int mi = find_uniform_by_name(c->layout->out, "gl_ModelViewProjectionMatrix");
        CG_VAR *vv = find_var(c, "gl_Vertex");
        if (mi < 0 || !vv)
        {
            cg_fail(c, "ftransform() missing gl_ModelViewProjectionMatrix or gl_Vertex");
            return 1;
        }
        GLSL_TYPE mt = glsl_type_mat(4, 4);
        CG_VAL mv = load_cb_value(c, 0u, c->layout->out->Uniforms[mi].CbOffset, 0, 0u, &mt, 0);
        CG_VAL vval = val_zero();
        vval.type = vv->type;
        vval.vgpr = vv->vgpr_base;
        vval.nregs = 4u;
        *out = emit_binary_op_vals(c, OP_MUL, mv, vval);
        return 1;
    }

    /* noise1/2/3/4 (GLSL spec permits returning 0) */
    if (strcmp(fn, "noise1") == 0 || strcmp(fn, "noise2") == 0 ||
        strcmp(fn, "noise3") == 0 || strcmp(fn, "noise4") == 0)
    {
        uint32_t n = (uint32_t)(fn[5] - '0');
        uint32_t d = alloc_vgprs(c, n);
        for (uint32_t i = 0u; i < n; ++i) emit_v_mov_imm(c, d + i, 0u);
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_FLOAT, (uint8_t)n);
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    if (argc == 0u) return 0;

    /* Component-wise 1-arg float functions */
    if (argc == 1u && (
        strcmp(fn, "radians") == 0 || strcmp(fn, "degrees") == 0 ||
        strcmp(fn, "sin") == 0 || strcmp(fn, "cos") == 0 || strcmp(fn, "tan") == 0 ||
        strcmp(fn, "asin") == 0 || strcmp(fn, "acos") == 0 || strcmp(fn, "atan") == 0 ||
        strcmp(fn, "sinh") == 0 || strcmp(fn, "cosh") == 0 || strcmp(fn, "tanh") == 0 ||
        strcmp(fn, "asinh") == 0 || strcmp(fn, "acosh") == 0 || strcmp(fn, "atanh") == 0 ||
        strcmp(fn, "exp") == 0 || strcmp(fn, "log") == 0 ||
        strcmp(fn, "exp2") == 0 || strcmp(fn, "log2") == 0 ||
        strcmp(fn, "sqrt") == 0 || strcmp(fn, "inversesqrt") == 0 ||
        strcmp(fn, "floor") == 0 || strcmp(fn, "trunc") == 0 ||
        strcmp(fn, "round") == 0 || strcmp(fn, "roundEven") == 0 ||
        strcmp(fn, "ceil") == 0 || strcmp(fn, "fract") == 0))
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
        {
            uint32_t va = a.vgpr + i, vd = d + i;
            if (strcmp(fn, "radians") == 0)      emit_vop2_imm(c, VOP2_MUL_F32, vd, F32_BITS_DEG2RAD, va);
            else if (strcmp(fn, "degrees") == 0) emit_vop2_imm(c, VOP2_MUL_F32, vd, F32_BITS_RAD2DEG, va);
            else if (strcmp(fn, "sin") == 0)     emit_f32_sin(c, vd, va);
            else if (strcmp(fn, "cos") == 0)     emit_f32_cos(c, vd, va);
            else if (strcmp(fn, "tan") == 0)
            {
                uint32_t vs = alloc_vgprs(c, 1u), vc = alloc_vgprs(c, 1u);
                emit_f32_sin(c, vs, va);
                emit_f32_cos(c, vc, va);
                emit_vop1(c, VOP1_RCP_F32, vc, GCN_VSRC(vc));
                emit_vop2(c, VOP2_MUL_F32, vd, GCN_VSRC(vs), vc);
                c->vgpr_cur -= 2u;
            }
            else if (strcmp(fn, "asin") == 0)    emit_f32_asin(c, vd, va);
            else if (strcmp(fn, "acos") == 0)    emit_f32_acos(c, vd, va);
            else if (strcmp(fn, "atan") == 0)    emit_f32_atan1(c, vd, va);
            else if (strcmp(fn, "sinh") == 0 || strcmp(fn, "cosh") == 0 || strcmp(fn, "tanh") == 0)
            {
                uint32_t ep = alloc_vgprs(c, 1u), em = alloc_vgprs(c, 1u), t = alloc_vgprs(c, 1u);
                emit_f32_exp(c, ep, va);
                emit_f32_neg(c, t, va);
                emit_f32_exp(c, em, t);
                if (fn[0] == 's')
                {
                    emit_vop2(c, VOP2_SUB_F32, t, GCN_VSRC(ep), em);
                    emit_vop2(c, VOP2_MUL_F32, vd, GCN_SRC_HALF_F32, t);
                }
                else if (fn[0] == 'c')
                {
                    emit_vop2(c, VOP2_ADD_F32, t, GCN_VSRC(ep), em);
                    emit_vop2(c, VOP2_MUL_F32, vd, GCN_SRC_HALF_F32, t);
                }
                else
                {
                    uint32_t num = alloc_vgprs(c, 1u);
                    emit_vop2(c, VOP2_SUB_F32, num, GCN_VSRC(ep), em);
                    emit_vop2(c, VOP2_ADD_F32, t, GCN_VSRC(ep), em);
                    emit_vop1(c, VOP1_RCP_F32, t, GCN_VSRC(t));
                    emit_vop2(c, VOP2_MUL_F32, vd, GCN_VSRC(num), t);
                    c->vgpr_cur--;
                }
                c->vgpr_cur -= 3u;
            }
            else if (strcmp(fn, "asinh") == 0 || strcmp(fn, "acosh") == 0)
            {
                uint32_t t2 = alloc_vgprs(c, 1u);
                emit_vop2(c, VOP2_MUL_F32, t2, GCN_VSRC(va), va);
                if (fn[1] == 's')
                    emit_vop2(c, VOP2_ADD_F32, t2, GCN_SRC_ONE_F32, t2);
                else
                {
                    emit_vop2(c, VOP2_SUBREV_F32, t2, GCN_SRC_ONE_F32, t2);
                    emit_vop2(c, VOP2_MAX_F32, t2, GCN_SRC_ZERO, t2);
                }
                emit_vop1(c, VOP1_SQRT_F32, t2, GCN_VSRC(t2));
                emit_vop2(c, VOP2_ADD_F32, t2, GCN_VSRC(va), t2);
                emit_f32_log(c, vd, t2);
                c->vgpr_cur--;
            }
            else if (strcmp(fn, "atanh") == 0)
            {
                uint32_t t0 = alloc_vgprs(c, 1u), t1 = alloc_vgprs(c, 1u);
                emit_vop2(c, VOP2_ADD_F32, t0, GCN_SRC_ONE_F32, va);
                emit_vop2(c, VOP2_SUB_F32, t1, GCN_SRC_ONE_F32, va);
                emit_vop1(c, VOP1_RCP_F32, t1, GCN_VSRC(t1));
                emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(t0), t1);
                emit_f32_log(c, t0, t0);
                emit_vop2(c, VOP2_MUL_F32, vd, GCN_SRC_HALF_F32, t0);
                c->vgpr_cur -= 2u;
            }
            else if (strcmp(fn, "exp") == 0)         emit_f32_exp(c, vd, va);
            else if (strcmp(fn, "log") == 0)         emit_f32_log(c, vd, va);
            else if (strcmp(fn, "exp2") == 0)        emit_vop1(c, VOP1_EXP_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "log2") == 0)        emit_vop1(c, VOP1_LOG_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "sqrt") == 0)        emit_vop1(c, VOP1_SQRT_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "inversesqrt") == 0) emit_vop1(c, VOP1_RSQ_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "floor") == 0)       emit_vop1(c, VOP1_FLOOR_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "trunc") == 0)       emit_vop1(c, VOP1_TRUNC_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "round") == 0 || strcmp(fn, "roundEven") == 0)
                emit_vop1(c, VOP1_RNDNE_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "ceil") == 0)        emit_vop1(c, VOP1_CEIL_F32, vd, GCN_VSRC(va));
            else if (strcmp(fn, "fract") == 0)       emit_vop1(c, VOP1_FRACT_F32, vd, GCN_VSRC(va));
        }
        CG_VAL r = val_zero();
        r.type = a.type;
        r.vgpr = d;
        r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* atan(y, x) */
    if (strcmp(fn, "atan") == 0 && argc == 2u)
    {
        CG_VAL y = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL x = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t n = (y.nregs >= x.nregs) ? y.nregs : x.nregs;
        uint32_t d = alloc_vgprs(c, n);
        for (uint32_t i = 0u; i < n; ++i)
            emit_f32_atan2(c, d + i, y.vgpr + (i < y.nregs ? i : 0u), x.vgpr + (i < x.nregs ? i : 0u));
        CG_VAL r = val_zero();
        r.type = (y.nregs >= x.nregs) ? y.type : x.type;
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    /* pow(x, y) */
    if (strcmp(fn, "pow") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL b = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t n = (a.nregs >= b.nregs) ? a.nregs : b.nregs;
        uint32_t d = alloc_vgprs(c, n);
        uint32_t vt = alloc_vgprs(c, 1u);
        for (uint32_t i = 0u; i < n; ++i)
        {
            uint32_t va = a.vgpr + (i < a.nregs ? i : 0u);
            uint32_t vb = b.vgpr + (i < b.nregs ? i : 0u);
            emit_vop1(c, VOP1_LOG_F32, vt, GCN_VSRC(va));
            emit_vop2(c, VOP2_MUL_F32, vt, GCN_VSRC(vt), vb);
            emit_vop1(c, VOP1_EXP_F32, d + i, GCN_VSRC(vt));
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = (a.nregs >= b.nregs) ? a.type : b.type;
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    /* abs / sign */
    if ((strcmp(fn, "abs") == 0 || strcmp(fn, "sign") == 0) && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, a.nregs);
        uint32_t vt = alloc_vgprs(c, 1u);
        for (uint32_t i = 0u; i < a.nregs; ++i)
        {
            uint32_t va = a.vgpr + i, vd = d + i;
            if (strcmp(fn, "abs") == 0)
            {
                if (a.type.base == GLSL_BT_FLOAT)
                    emit_f32_abs(c, vd, va);
                else if (a.type.base == GLSL_BT_INT)
                {
                    emit_vop2(c, VOP2_SUB_I32, vt, GCN_SRC_ZERO, va);
                    emit_vop2(c, VOP2_MAX_I32, vd, GCN_VSRC(va), vt);
                }
                else
                    emit_vop1(c, VOP1_MOV_B32, vd, GCN_VSRC(va));
            }
            else
            {
                if (a.type.base == GLSL_BT_FLOAT)
                {
                    emit_vop3(c, VOP3_CMP_GT_F32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vd, GCN_SRC_ZERO, GCN_SRC_ONE_F32, GCN_SRC_VCC_LO, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vd, GCN_VSRC(vd), GCN_SRC_NEG_ONE_F32, GCN_SRC_VCC_LO, 0u, 0u, 0u);
                }
                else
                {
                    emit_vop3(c, VOP3_CMP_GT_I32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vd, GCN_SRC_ZERO, GCN_SRC_ONE_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CMP_LT_I32, GCN_SRC_VCC_LO, GCN_VSRC(va), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
                    emit_vop3(c, VOP3_CNDMASK_B32, vd, GCN_VSRC(vd), GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
                }
            }
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = a.type;
        r.vgpr = d;
        r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* mod(x, y) = x - y * floor(x / y) */
    if (strcmp(fn, "mod") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL b = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t n = (a.nregs >= b.nregs) ? a.nregs : b.nregs;
        uint32_t d = alloc_vgprs(c, n);
        uint32_t vt = alloc_vgprs(c, 1u);
        for (uint32_t i = 0u; i < n; ++i)
        {
            uint32_t va = a.vgpr + (i < a.nregs ? i : 0u);
            uint32_t vb = b.vgpr + (i < b.nregs ? i : 0u);
            emit_vop1(c, VOP1_RCP_F32, vt, GCN_VSRC(vb));
            emit_vop2(c, VOP2_MUL_F32, vt, GCN_VSRC(va), vt);
            emit_vop1(c, VOP1_FLOOR_F32, vt, GCN_VSRC(vt));
            emit_vop2(c, VOP2_MUL_F32, vt, GCN_VSRC(vb), vt);
            emit_vop2(c, VOP2_SUB_F32, d + i, GCN_VSRC(va), vt);
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = (a.nregs >= b.nregs) ? a.type : b.type;
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    /* modf(x, out i) */
    if (strcmp(fn, "modf") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t di = alloc_vgprs(c, a.nregs);
        uint32_t df = alloc_vgprs(c, a.nregs);
        for (uint32_t k = 0u; k < a.nregs; ++k)
        {
            emit_vop1(c, VOP1_TRUNC_F32, di + k, GCN_VSRC(a.vgpr + k));
            emit_vop2(c, VOP2_SUB_F32, df + k, GCN_VSRC(a.vgpr + k), di + k);
        }
        CG_VAL iv = val_zero();
        iv.type = a.type; iv.vgpr = di; iv.nregs = a.nregs;
        CG_LVAL lv = emit_lval_with_indices(c, call_node->u.call.args.items[1], out_index);
        store_lval(c, &lv, iv);
        CG_VAL r = val_zero();
        r.type = a.type; r.vgpr = df; r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* min / max */
    if ((strcmp(fn, "min") == 0 || strcmp(fn, "max") == 0) && argc == 2u)
    {
        CG_VAL a = args[0], b = args[1];
        if (a.type.base != b.type.base)
        {
            if (a.type.base == GLSL_BT_FLOAT || b.type.base == GLSL_BT_FLOAT)
            {
                a = convert_val_base(c, a, GLSL_BT_FLOAT);
                b = convert_val_base(c, b, GLSL_BT_FLOAT);
            }
            else if (a.type.base == GLSL_BT_UINT || b.type.base == GLSL_BT_UINT)
            {
                a = convert_val_base(c, a, GLSL_BT_UINT);
                b = convert_val_base(c, b, GLSL_BT_UINT);
            }
        }
        uint32_t n = (a.nregs >= b.nregs) ? a.nregs : b.nregs;
        uint32_t d = alloc_vgprs(c, n);
        int is_min = (fn[1] == 'i');
        uint32_t op = (a.type.base == GLSL_BT_FLOAT) ? (is_min ? VOP2_MIN_F32 : VOP2_MAX_F32) :
                      (a.type.base == GLSL_BT_INT)   ? (is_min ? VOP2_MIN_I32 : VOP2_MAX_I32) :
                                                       (is_min ? VOP2_MIN_U32 : VOP2_MAX_U32);
        for (uint32_t i = 0u; i < n; ++i)
            emit_vop2(c, op, d + i, GCN_VSRC(a.vgpr + (i < a.nregs ? i : 0u)),
                      b.vgpr + (i < b.nregs ? i : 0u));
        CG_VAL r = val_zero();
        r.type = (a.nregs >= b.nregs) ? a.type : b.type;
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    /* clamp(x, lo, hi) -> v_med3_* */
    if (strcmp(fn, "clamp") == 0 && argc == 3u)
    {
        CG_VAL x = args[0], lo = args[1], hi = args[2];
        if (x.type.base == GLSL_BT_FLOAT || lo.type.base == GLSL_BT_FLOAT || hi.type.base == GLSL_BT_FLOAT)
        {
            x  = convert_val_base(c, x,  GLSL_BT_FLOAT);
            lo = convert_val_base(c, lo, GLSL_BT_FLOAT);
            hi = convert_val_base(c, hi, GLSL_BT_FLOAT);
        }
        else if (x.type.base != lo.type.base || x.type.base != hi.type.base)
        {
            lo = convert_val_base(c, lo, x.type.base);
            hi = convert_val_base(c, hi, x.type.base);
        }
        uint32_t n = x.nregs;
        uint32_t d = alloc_vgprs(c, n);
        uint32_t op = (x.type.base == GLSL_BT_FLOAT) ? VOP3_MED3_F32 :
                      (x.type.base == GLSL_BT_INT)   ? VOP3_MED3_I32 : VOP3_MED3_U32;
        for (uint32_t i = 0u; i < n; ++i)
            emit_vop3(c, op, d + i,
                      GCN_VSRC(x.vgpr + i),
                      GCN_VSRC(lo.vgpr + (i < lo.nregs ? i : 0u)),
                      GCN_VSRC(hi.vgpr + (i < hi.nregs ? i : 0u)), 0u, 0u, 0u);
        CG_VAL r = val_zero();
        r.type = x.type;
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    /* mix(x, y, a) — supports both float lerp and bool/bvec select */
    if (strcmp(fn, "mix") == 0 && argc == 3u)
    {
        CG_VAL x = args[0], y = args[1], a = args[2];
        uint32_t n = (x.nregs >= y.nregs) ? x.nregs : y.nregs;
        uint32_t d = alloc_vgprs(c, n);
        if (a.type.base == GLSL_BT_BOOL)
        {
            if (x.type.base != y.type.base) y = convert_val_base(c, y, x.type.base);
            for (uint32_t i = 0u; i < n; ++i)
            {
                emit_bool_to_vcc(c, a.vgpr + (i < a.nregs ? i : 0u));
                emit_vop3(c, VOP3_CNDMASK_B32, d + i,
                          GCN_VSRC(x.vgpr + (i < x.nregs ? i : 0u)),
                          GCN_VSRC(y.vgpr + (i < y.nregs ? i : 0u)),
                          GCN_SRC_VCC_LO, 0u, 0u, 0u);
            }
            CG_VAL r = val_zero();
            r.type = (x.nregs >= y.nregs) ? x.type : y.type;
            r.vgpr = d;
            r.nregs = n;
            *out = r;
            return 1;
        }
        x = convert_val_base(c, x, GLSL_BT_FLOAT);
        y = convert_val_base(c, y, GLSL_BT_FLOAT);
        a = convert_val_base(c, a, GLSL_BT_FLOAT);
        uint32_t vt = alloc_vgprs(c, 1u);
        for (uint32_t i = 0u; i < n; ++i)
        {
            uint32_t vx = x.vgpr + (i < x.nregs ? i : 0u);
            uint32_t vy = y.vgpr + (i < y.nregs ? i : 0u);
            uint32_t va = a.vgpr + (i < a.nregs ? i : 0u);
            emit_vop2(c, VOP2_SUB_F32, vt, GCN_VSRC(vy), vx);
            emit_vop3(c, VOP3_MAD_F32, d + i, GCN_VSRC(vt), GCN_VSRC(va), GCN_VSRC(vx), 0u, 0u, 0u);
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = (x.nregs >= y.nregs) ? x.type : y.type;
        r.vgpr = d;
        r.nregs = n;
        *out = r;
        return 1;
    }

    /* step(edge, x) */
    if (strcmp(fn, "step") == 0 && argc == 2u)
    {
        CG_VAL e = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL x = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t n = x.nregs;
        uint32_t d = alloc_vgprs(c, n);
        for (uint32_t i = 0u; i < n; ++i)
        {
            emit_vop3(c, VOP3_CMP_GE_F32, GCN_SRC_VCC_LO,
                      GCN_VSRC(x.vgpr + i), GCN_VSRC(e.vgpr + (i < e.nregs ? i : 0u)),
                      0u, 0u, 0u, 0u);
            emit_vop3(c, VOP3_CNDMASK_B32, d + i, GCN_SRC_ZERO, GCN_SRC_ONE_F32,
                      GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        CG_VAL r = val_zero();
        r.type = x.type; r.vgpr = d; r.nregs = n;
        *out = r;
        return 1;
    }

    /* smoothstep(e0, e1, x) */
    if (strcmp(fn, "smoothstep") == 0 && argc == 3u)
    {
        CG_VAL e0 = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL e1 = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        CG_VAL x  = convert_val_base(c, args[2], GLSL_BT_FLOAT);
        uint32_t n = x.nregs;
        uint32_t d = alloc_vgprs(c, n);
        uint32_t t0 = alloc_vgprs(c, 1u), t1 = alloc_vgprs(c, 1u), v3 = alloc_vgprs(c, 1u);
        emit_v_mov_f32(c, v3, 3.0f);
        for (uint32_t i = 0u; i < n; ++i)
        {
            uint32_t ve0 = e0.vgpr + (i < e0.nregs ? i : 0u);
            uint32_t ve1 = e1.vgpr + (i < e1.nregs ? i : 0u);
            uint32_t vx  = x.vgpr + i;
            emit_vop2(c, VOP2_SUB_F32, t0, GCN_VSRC(vx), ve0);
            emit_vop2(c, VOP2_SUB_F32, t1, GCN_VSRC(ve1), ve0);
            emit_vop1(c, VOP1_RCP_F32, t1, GCN_VSRC(t1));
            emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(t0), t1);
            emit_vop3(c, VOP3_MED3_F32, t0, GCN_VSRC(t0), GCN_SRC_ZERO, GCN_SRC_ONE_F32, 0u, 0u, 0u);
            /* t * t * (3 - 2*t) */
            emit_vop3(c, VOP3_MAD_F32, t1, GCN_SRC_NEG_TWO_F32, GCN_VSRC(t0), GCN_VSRC(v3), 0u, 0u, 0u);
            emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(t0), t0);
            emit_vop2(c, VOP2_MUL_F32, d + i, GCN_VSRC(t0), t1);
        }
        c->vgpr_cur -= 3u;
        CG_VAL r = val_zero();
        r.type = x.type; r.vgpr = d; r.nregs = n;
        *out = r;
        return 1;
    }

    /* fma(a, b, c) */
    if (strcmp(fn, "fma") == 0 && argc == 3u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL b = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        CG_VAL k = convert_val_base(c, args[2], GLSL_BT_FLOAT);
        uint32_t n = a.nregs;
        if (b.nregs > n) n = b.nregs;
        if (k.nregs > n) n = k.nregs;
        uint32_t d = alloc_vgprs(c, n);
        for (uint32_t i = 0u; i < n; ++i)
            emit_vop3(c, VOP3_FMA_F32, d + i,
                      GCN_VSRC(a.vgpr + (i < a.nregs ? i : 0u)),
                      GCN_VSRC(b.vgpr + (i < b.nregs ? i : 0u)),
                      GCN_VSRC(k.vgpr + (i < k.nregs ? i : 0u)), 0u, 0u, 0u);
        CG_VAL r = val_zero();
        r.type = (a.nregs == n) ? a.type : (b.nregs == n) ? b.type : k.type;
        r.vgpr = d; r.nregs = n;
        *out = r;
        return 1;
    }

    /* isnan / isinf */
    if ((strcmp(fn, "isnan") == 0 || strcmp(fn, "isinf") == 0) && argc == 1u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, a.nregs);
        if (fn[2] == 'n')
        {
            for (uint32_t i = 0u; i < a.nregs; ++i)
            {
                emit_vop3(c, VOP3_CMP_U_F32, GCN_SRC_VCC_LO,
                          GCN_VSRC(a.vgpr + i), GCN_VSRC(a.vgpr + i), 0u, 0u, 0u, 0u);
                emit_vcc_to_bool(c, d + i);
            }
        }
        else
        {
            uint32_t vt = alloc_vgprs(c, 1u), vinf = alloc_vgprs(c, 1u);
            emit_v_mov_imm(c, vinf, 0x7F800000u);
            for (uint32_t i = 0u; i < a.nregs; ++i)
            {
                emit_f32_abs(c, vt, a.vgpr + i);
                emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO,
                          GCN_VSRC(vt), GCN_VSRC(vinf), 0u, 0u, 0u, 0u);
                emit_vcc_to_bool(c, d + i);
            }
            c->vgpr_cur -= 2u;
        }
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_BOOL, a.type.rows);
        r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* Bit-cast conversions */
    if ((strcmp(fn, "floatBitsToInt") == 0 || strcmp(fn, "floatBitsToUint") == 0 ||
         strcmp(fn, "intBitsToFloat") == 0 || strcmp(fn, "uintBitsToFloat") == 0) && argc == 1u)
    {
        CG_VAL r = args[0];
        if (strcmp(fn, "floatBitsToInt") == 0)       r.type.base = GLSL_BT_INT;
        else if (strcmp(fn, "floatBitsToUint") == 0) r.type.base = GLSL_BT_UINT;
        else                                         r.type.base = GLSL_BT_FLOAT;
        r.is_const_i32 = 0;
        r.is_const_f32 = 0;
        *out = r;
        return 1;
    }

    /* frexp(x, out exp) / ldexp(x, exp) */
    if (strcmp(fn, "frexp") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t dm = alloc_vgprs(c, a.nregs);
        uint32_t de = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
        {
            emit_vop1(c, VOP1_FREXP_MANT_F32, dm + i, GCN_VSRC(a.vgpr + i));
            emit_vop1(c, VOP1_FREXP_EXP_I32_F32, de + i, GCN_VSRC(a.vgpr + i));
        }
        CG_VAL ev = val_zero();
        ev.type = glsl_type_vec(GLSL_BT_INT, a.type.rows);
        ev.vgpr = de; ev.nregs = a.nregs;
        CG_LVAL lv = emit_lval_with_indices(c, call_node->u.call.args.items[1], out_index);
        store_lval(c, &lv, ev);
        CG_VAL r = val_zero();
        r.type = a.type; r.vgpr = dm; r.nregs = a.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "ldexp") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL e = convert_val_base(c, args[1], GLSL_BT_INT);
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_vop2(c, VOP2_LDEXP_F32, d + i, GCN_VSRC(a.vgpr + i), e.vgpr + (i < e.nregs ? i : 0u));
        CG_VAL r = val_zero();
        r.type = a.type; r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* Geometric built-ins */
    if (strcmp(fn, "dot") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL b = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u);
        emit_vop2(c, VOP2_MUL_F32, d, GCN_VSRC(a.vgpr), b.vgpr);
        for (uint32_t i = 1u; i < a.nregs && i < b.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, d, GCN_VSRC(a.vgpr + i), GCN_VSRC(b.vgpr + i), GCN_VSRC(d), 0u, 0u, 0u);
        CG_VAL r = val_zero();
        r.type = glsl_type_float(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "length") == 0 && argc == 1u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u);
        if (a.nregs == 1u)
        {
            emit_f32_abs(c, d, a.vgpr);
        }
        else
        {
            emit_vop2(c, VOP2_MUL_F32, d, GCN_VSRC(a.vgpr), a.vgpr);
            for (uint32_t i = 1u; i < a.nregs; ++i)
                emit_vop3(c, VOP3_MAD_F32, d, GCN_VSRC(a.vgpr + i), GCN_VSRC(a.vgpr + i), GCN_VSRC(d), 0u, 0u, 0u);
            emit_vop1(c, VOP1_SQRT_F32, d, GCN_VSRC(d));
        }
        CG_VAL r = val_zero();
        r.type = glsl_type_float(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "distance") == 0 && argc == 2u)
    {
        CG_VAL diff = emit_binary_op_vals(c, OP_SUB, args[0], args[1]);
        CG_VAL a = convert_val_base(c, diff, GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u);
        emit_vop2(c, VOP2_MUL_F32, d, GCN_VSRC(a.vgpr), a.vgpr);
        for (uint32_t i = 1u; i < a.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, d, GCN_VSRC(a.vgpr + i), GCN_VSRC(a.vgpr + i), GCN_VSRC(d), 0u, 0u, 0u);
        emit_vop1(c, VOP1_SQRT_F32, d, GCN_VSRC(d));
        CG_VAL r = val_zero();
        r.type = glsl_type_float(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "normalize") == 0 && argc == 1u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, a.nregs);
        uint32_t vlen = alloc_vgprs(c, 1u);
        emit_vop2(c, VOP2_MUL_F32, vlen, GCN_VSRC(a.vgpr), a.vgpr);
        for (uint32_t i = 1u; i < a.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, vlen, GCN_VSRC(a.vgpr + i), GCN_VSRC(a.vgpr + i), GCN_VSRC(vlen), 0u, 0u, 0u);
        emit_vop1(c, VOP1_RSQ_F32, vlen, GCN_VSRC(vlen));
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_vop2(c, VOP2_MUL_F32, d + i, GCN_VSRC(a.vgpr + i), vlen);
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = a.type; r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "cross") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL b = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 3u);
        uint32_t t = alloc_vgprs(c, 1u);
        /* x = a.y*b.z - a.z*b.y, y = a.z*b.x - a.x*b.z, z = a.x*b.y - a.y*b.x */
        emit_vop2(c, VOP2_MUL_F32, d + 0u, GCN_VSRC(a.vgpr + 1u), b.vgpr + 2u);
        emit_vop2(c, VOP2_MUL_F32, t,      GCN_VSRC(a.vgpr + 2u), b.vgpr + 1u);
        emit_vop2(c, VOP2_SUB_F32, d + 0u, GCN_VSRC(d + 0u), t);
        emit_vop2(c, VOP2_MUL_F32, d + 1u, GCN_VSRC(a.vgpr + 2u), b.vgpr + 0u);
        emit_vop2(c, VOP2_MUL_F32, t,      GCN_VSRC(a.vgpr + 0u), b.vgpr + 2u);
        emit_vop2(c, VOP2_SUB_F32, d + 1u, GCN_VSRC(d + 1u), t);
        emit_vop2(c, VOP2_MUL_F32, d + 2u, GCN_VSRC(a.vgpr + 0u), b.vgpr + 1u);
        emit_vop2(c, VOP2_MUL_F32, t,      GCN_VSRC(a.vgpr + 1u), b.vgpr + 0u);
        emit_vop2(c, VOP2_SUB_F32, d + 2u, GCN_VSRC(d + 2u), t);
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_FLOAT, 3); r.vgpr = d; r.nregs = 3u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "faceforward") == 0 && argc == 3u)
    {
        CG_VAL N = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL I = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        CG_VAL Nref = convert_val_base(c, args[2], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, N.nregs);
        uint32_t dp = alloc_vgprs(c, 1u), neg = alloc_vgprs(c, 1u);
        emit_vop2(c, VOP2_MUL_F32, dp, GCN_VSRC(Nref.vgpr), I.vgpr);
        for (uint32_t i = 1u; i < Nref.nregs && i < I.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, dp, GCN_VSRC(Nref.vgpr + i), GCN_VSRC(I.vgpr + i), GCN_VSRC(dp), 0u, 0u, 0u);
        emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO, GCN_VSRC(dp), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
        for (uint32_t i = 0u; i < N.nregs; ++i)
        {
            emit_f32_neg(c, neg, N.vgpr + i);
            emit_vop3(c, VOP3_CNDMASK_B32, d + i, GCN_VSRC(neg), GCN_VSRC(N.vgpr + i), GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        c->vgpr_cur -= 2u;
        CG_VAL r = val_zero();
        r.type = N.type; r.vgpr = d; r.nregs = N.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "reflect") == 0 && argc == 2u)
    {
        /* I - 2 * dot(N, I) * N */
        CG_VAL I = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL N = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, I.nregs);
        uint32_t k = alloc_vgprs(c, 1u);
        emit_vop2(c, VOP2_MUL_F32, k, GCN_VSRC(N.vgpr), I.vgpr);
        for (uint32_t i = 1u; i < N.nregs && i < I.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, k, GCN_VSRC(N.vgpr + i), GCN_VSRC(I.vgpr + i), GCN_VSRC(k), 0u, 0u, 0u);
        emit_vop2(c, VOP2_MUL_F32, k, GCN_SRC_NEG_TWO_F32, k);
        for (uint32_t i = 0u; i < I.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, d + i, GCN_VSRC(k), GCN_VSRC(N.vgpr + i), GCN_VSRC(I.vgpr + i), 0u, 0u, 0u);
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = I.type; r.vgpr = d; r.nregs = I.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "refract") == 0 && argc == 3u)
    {
        /* k = 1 - eta*eta*(1 - dot(N,I)^2); if k < 0: 0 else eta*I - (eta*dot + sqrt(k))*N */
        CG_VAL I   = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL N   = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        CG_VAL eta = convert_val_base(c, args[2], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, I.nregs);
        uint32_t dp = alloc_vgprs(c, 1u), k = alloc_vgprs(c, 1u), t = alloc_vgprs(c, 1u), c2 = alloc_vgprs(c, 1u);
        emit_vop2(c, VOP2_MUL_F32, dp, GCN_VSRC(N.vgpr), I.vgpr);
        for (uint32_t i = 1u; i < N.nregs && i < I.nregs; ++i)
            emit_vop3(c, VOP3_MAD_F32, dp, GCN_VSRC(N.vgpr + i), GCN_VSRC(I.vgpr + i), GCN_VSRC(dp), 0u, 0u, 0u);
        emit_vop2(c, VOP2_MUL_F32, t, GCN_VSRC(dp), dp);
        emit_vop2(c, VOP2_SUB_F32, t, GCN_SRC_ONE_F32, t);
        emit_vop2(c, VOP2_MUL_F32, k, GCN_VSRC(eta.vgpr), eta.vgpr);
        emit_vop2(c, VOP2_MUL_F32, t, GCN_VSRC(k), t);
        emit_vop2(c, VOP2_SUB_F32, k, GCN_SRC_ONE_F32, t);
        emit_vop2(c, VOP2_MAX_F32, t, GCN_SRC_ZERO, k);
        emit_vop1(c, VOP1_SQRT_F32, t, GCN_VSRC(t));
        emit_vop3(c, VOP3_MAD_F32, c2, GCN_VSRC(eta.vgpr), GCN_VSRC(dp), GCN_VSRC(t), 0u, 0u, 0u);
        emit_f32_neg(c, c2, c2);
        emit_vop3(c, VOP3_CMP_GE_F32, GCN_SRC_VCC_LO, GCN_VSRC(k), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
        for (uint32_t i = 0u; i < I.nregs; ++i)
        {
            emit_vop2(c, VOP2_MUL_F32, t, GCN_VSRC(eta.vgpr), I.vgpr + i);
            emit_vop3(c, VOP3_MAD_F32, t, GCN_VSRC(c2), GCN_VSRC(N.vgpr + i), GCN_VSRC(t), 0u, 0u, 0u);
            emit_vop3(c, VOP3_CNDMASK_B32, d + i, GCN_SRC_ZERO, GCN_VSRC(t), GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        c->vgpr_cur -= 4u;
        CG_VAL r = val_zero();
        r.type = I.type; r.vgpr = d; r.nregs = I.nregs;
        *out = r;
        return 1;
    }

    /* Matrix built-ins */
    if (strcmp(fn, "matrixCompMult") == 0 && argc == 2u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL b = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_vop2(c, VOP2_MUL_F32, d + i, GCN_VSRC(a.vgpr + i), b.vgpr + i);
        CG_VAL r = val_zero();
        r.type = a.type; r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "outerProduct") == 0 && argc == 2u)
    {
        CG_VAL cv = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        CG_VAL rv = convert_val_base(c, args[1], GLSL_BT_FLOAT);
        uint32_t rows = cv.type.rows, cols = rv.type.rows;
        uint32_t d = alloc_vgprs(c, cols * rows);
        for (uint32_t col = 0u; col < cols; ++col)
            for (uint32_t row = 0u; row < rows; ++row)
                emit_vop2(c, VOP2_MUL_F32, d + col * rows + row,
                          GCN_VSRC(cv.vgpr + row), rv.vgpr + col);
        CG_VAL r = val_zero();
        r.type = glsl_type_mat((uint8_t)cols, (uint8_t)rows);
        r.vgpr = d; r.nregs = cols * rows;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "transpose") == 0 && argc == 1u)
    {
        CG_VAL m = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t oc = m.type.rows, orow = m.type.cols;
        uint32_t d = alloc_vgprs(c, oc * orow);
        for (uint32_t col = 0u; col < oc; ++col)
            for (uint32_t row = 0u; row < orow; ++row)
                emit_vop1(c, VOP1_MOV_B32, d + col * orow + row,
                          GCN_VSRC(m.vgpr + row * m.type.rows + col));
        CG_VAL r = val_zero();
        r.type = glsl_type_mat((uint8_t)oc, (uint8_t)orow);
        r.vgpr = d; r.nregs = oc * orow;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "determinant") == 0 && argc == 1u)
    {
        CG_VAL m = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u);
        if (m.type.cols == 2u)
        {
            uint32_t t0 = alloc_vgprs(c, 1u), t1 = alloc_vgprs(c, 1u);
            emit_vop2(c, VOP2_MUL_F32, t0, GCN_VSRC(m.vgpr + 0u), m.vgpr + 3u);
            emit_vop2(c, VOP2_MUL_F32, t1, GCN_VSRC(m.vgpr + 2u), m.vgpr + 1u);
            emit_vop2(c, VOP2_SUB_F32, d, GCN_VSRC(t0), t1);
            c->vgpr_cur -= 2u;
        }
        else if (m.type.cols == 3u)
        {
            emit_mat_det3(c, d,
                          m.vgpr + 0u, m.vgpr + 3u, m.vgpr + 6u,
                          m.vgpr + 1u, m.vgpr + 4u, m.vgpr + 7u,
                          m.vgpr + 2u, m.vgpr + 5u, m.vgpr + 8u);
        }
        else if (m.type.cols == 4u)
        {
            uint32_t M[4][4];
            for (uint32_t col = 0u; col < 4u; ++col)
                for (uint32_t row = 0u; row < 4u; ++row)
                    M[row][col] = m.vgpr + col * 4u + row;
            uint32_t tmp = alloc_vgprs(c, 1u);
            emit_v_mov_imm(c, d, 0u);
            for (uint32_t col = 0u; col < 4u; ++col)
            {
                uint32_t cs[3], ci = 0u;
                for (uint32_t k = 0u; k < 4u; ++k) if (k != col) cs[ci++] = k;
                emit_mat_det3(c, tmp,
                              M[1][cs[0]], M[1][cs[1]], M[1][cs[2]],
                              M[2][cs[0]], M[2][cs[1]], M[2][cs[2]],
                              M[3][cs[0]], M[3][cs[1]], M[3][cs[2]]);
                if (col & 1u) emit_f32_neg(c, tmp, tmp);
                emit_vop3(c, VOP3_MAD_F32, d, GCN_VSRC(M[0][col]), GCN_VSRC(tmp), GCN_VSRC(d), 0u, 0u, 0u);
            }
            c->vgpr_cur--;
        }
        CG_VAL r = val_zero();
        r.type = glsl_type_float(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "inverse") == 0 && argc == 1u)
    {
        *out = emit_mat_inverse(c, convert_val_base(c, args[0], GLSL_BT_FLOAT));
        return 1;
    }

    /* Vector relational built-ins */
    if ((strcmp(fn, "lessThan") == 0 || strcmp(fn, "lessThanEqual") == 0 ||
         strcmp(fn, "greaterThan") == 0 || strcmp(fn, "greaterThanEqual") == 0 ||
         strcmp(fn, "equal") == 0 || strcmp(fn, "notEqual") == 0) && argc == 2u)
    {
        CG_VAL a = args[0], b = args[1];
        uint32_t n = a.nregs;
        uint32_t d = alloc_vgprs(c, n);
        uint32_t op = VOP3_CMP_EQ_F32;
        if (a.type.base == GLSL_BT_FLOAT)
        {
            if (strcmp(fn, "lessThan") == 0)              op = VOP3_CMP_LT_F32;
            else if (strcmp(fn, "lessThanEqual") == 0)    op = VOP3_CMP_LE_F32;
            else if (strcmp(fn, "greaterThan") == 0)      op = VOP3_CMP_GT_F32;
            else if (strcmp(fn, "greaterThanEqual") == 0) op = VOP3_CMP_GE_F32;
            else if (strcmp(fn, "equal") == 0)            op = VOP3_CMP_EQ_F32;
            else                                          op = VOP3_CMP_NEQ_F32;
        }
        else if (a.type.base == GLSL_BT_INT)
        {
            if (strcmp(fn, "lessThan") == 0)              op = VOP3_CMP_LT_I32;
            else if (strcmp(fn, "lessThanEqual") == 0)    op = VOP3_CMP_LE_I32;
            else if (strcmp(fn, "greaterThan") == 0)      op = VOP3_CMP_GT_I32;
            else if (strcmp(fn, "greaterThanEqual") == 0) op = VOP3_CMP_GE_I32;
            else if (strcmp(fn, "equal") == 0)            op = VOP3_CMP_EQ_I32;
            else                                          op = VOP3_CMP_NE_I32;
        }
        else
        {
            if (strcmp(fn, "lessThan") == 0)              op = VOP3_CMP_LT_U32;
            else if (strcmp(fn, "lessThanEqual") == 0)    op = VOP3_CMP_LE_U32;
            else if (strcmp(fn, "greaterThan") == 0)      op = VOP3_CMP_GT_U32;
            else if (strcmp(fn, "greaterThanEqual") == 0) op = VOP3_CMP_GE_U32;
            else if (strcmp(fn, "equal") == 0)            op = VOP3_CMP_EQ_U32;
            else                                          op = VOP3_CMP_NE_U32;
        }
        for (uint32_t i = 0u; i < n; ++i)
        {
            emit_vop3(c, op, GCN_SRC_VCC_LO,
                      GCN_VSRC(a.vgpr + i), GCN_VSRC(b.vgpr + (i < b.nregs ? i : 0u)),
                      0u, 0u, 0u, 0u);
            emit_vcc_to_bool(c, d + i);
        }
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_BOOL, a.type.rows);
        r.vgpr = d; r.nregs = n;
        *out = r;
        return 1;
    }
    if ((strcmp(fn, "any") == 0 || strcmp(fn, "all") == 0) && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, 1u), vt = alloc_vgprs(c, 1u);
        emit_bool_to_vcc(c, a.vgpr);
        emit_vcc_to_bool(c, d);
        for (uint32_t i = 1u; i < a.nregs; ++i)
        {
            emit_bool_to_vcc(c, a.vgpr + i);
            emit_vcc_to_bool(c, vt);
            emit_vop2(c, (fn[1] == 'n') ? VOP2_OR_B32 : VOP2_AND_B32, d, GCN_VSRC(d), vt);
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = glsl_type_bool(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "not") == 0 && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
        {
            emit_vop3(c, VOP3_CMP_EQ_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO,
                      GCN_VSRC(a.vgpr + i), 0u, 0u, 0u, 0u);
            emit_vcc_to_bool(c, d + i);
        }
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_BOOL, a.type.rows);
        r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* Bitfield / bit-manipulation built-ins */
    if (strcmp(fn, "bitfieldExtract") == 0 && argc == 3u)
    {
        CG_VAL v = args[0], off = args[1], bits = args[2];
        uint32_t d = alloc_vgprs(c, v.nregs);
        uint32_t op = (v.type.base == GLSL_BT_INT) ? VOP3_BFE_I32 : VOP3_BFE_U32;
        for (uint32_t i = 0u; i < v.nregs; ++i)
            emit_vop3(c, op, d + i, GCN_VSRC(v.vgpr + i),
                      GCN_VSRC(off.vgpr), GCN_VSRC(bits.vgpr), 0u, 0u, 0u);
        CG_VAL r = val_zero();
        r.type = v.type; r.vgpr = d; r.nregs = v.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "bitfieldInsert") == 0 && argc == 4u)
    {
        CG_VAL base = args[0], ins = args[1], off = args[2], bits = args[3];
        uint32_t d = alloc_vgprs(c, base.nregs);
        uint32_t mask = alloc_vgprs(c, 1u), sh = alloc_vgprs(c, 1u), vone = alloc_vgprs(c, 1u);
        /* mask = ((1u << bits) - 1u) << off */
        emit_v_mov_imm(c, vone, 1u);
        emit_vop2(c, VOP2_LSHLREV_B32, mask, GCN_VSRC(bits.vgpr), vone);
        emit_vop2(c, VOP2_SUB_I32, mask, GCN_VSRC(mask), vone);
        emit_vop2(c, VOP2_LSHLREV_B32, mask, GCN_VSRC(off.vgpr), mask);
        for (uint32_t i = 0u; i < base.nregs; ++i)
        {
            emit_vop2(c, VOP2_LSHLREV_B32, sh, GCN_VSRC(off.vgpr), ins.vgpr + (i < ins.nregs ? i : 0u));
            emit_vop3(c, VOP3_BFI_B32, d + i, GCN_VSRC(mask), GCN_VSRC(sh), GCN_VSRC(base.vgpr + i), 0u, 0u, 0u);
        }
        c->vgpr_cur -= 3u;
        CG_VAL r = val_zero();
        r.type = base.type; r.vgpr = d; r.nregs = base.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "bitfieldReverse") == 0 && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_vop1(c, VOP1_BFREV_B32, d + i, GCN_VSRC(a.vgpr + i));
        CG_VAL r = val_zero();
        r.type = a.type; r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "bitCount") == 0 && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_vop3(c, VOP3_BCNT_U32_B32, d + i, GCN_VSRC(a.vgpr + i), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_INT, a.type.rows);
        r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "findLSB") == 0 && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, a.nregs);
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_vop1(c, VOP1_FFBL_B32, d + i, GCN_VSRC(a.vgpr + i));
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_INT, a.type.rows);
        r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "findMSB") == 0 && argc == 1u)
    {
        /* GCN v_ffbh_* counts from MSB (0..31, or -1 if 0/-1); GLSL returns LSB index 31-k or -1 */
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, a.nregs);
        uint32_t vt = alloc_vgprs(c, 1u), vsub = alloc_vgprs(c, 1u);
        uint32_t op = (a.type.base == GLSL_BT_INT) ? VOP1_FFBH_I32 : VOP1_FFBH_U32;
        for (uint32_t i = 0u; i < a.nregs; ++i)
        {
            emit_vop1(c, op, vt, GCN_VSRC(a.vgpr + i));
            emit_vop2(c, VOP2_SUB_I32, vsub, gcn_inline_const_u32(31u), vt);
            emit_vop3(c, VOP3_CMP_LT_I32, GCN_SRC_VCC_LO, GCN_VSRC(vt), GCN_SRC_ZERO, 0u, 0u, 0u, 0u);
            emit_vop3(c, VOP3_CNDMASK_B32, d + i, GCN_VSRC(vsub), GCN_SRC_NEG1_INT, GCN_SRC_VCC_LO, 0u, 0u, 0u);
        }
        c->vgpr_cur -= 2u;
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_INT, a.type.rows);
        r.vgpr = d; r.nregs = a.nregs;
        *out = r;
        return 1;
    }

    /* Pack / unpack built-ins */
    if (strcmp(fn, "packHalf2x16") == 0 && argc == 1u)
    {
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u);
        emit_vop3(c, VOP3_CVT_PKRTZ_F16_F32, d, GCN_VSRC(a.vgpr), GCN_VSRC(a.vgpr + 1u), 0u, 0u, 0u, 0u);
        CG_VAL r = val_zero();
        r.type = glsl_type_uint(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if (strcmp(fn, "unpackHalf2x16") == 0 && argc == 1u)
    {
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, 2u);
        uint32_t vt = alloc_vgprs(c, 1u);
        emit_vop1(c, VOP1_CVT_F32_F16, d + 0u, GCN_VSRC(a.vgpr));
        emit_vop2(c, VOP2_LSHRREV_B32, vt, gcn_inline_const_u32(16u), a.vgpr);
        emit_vop1(c, VOP1_CVT_F32_F16, d + 1u, GCN_VSRC(vt));
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_FLOAT, 2); r.vgpr = d; r.nregs = 2u;
        *out = r;
        return 1;
    }
    if ((strcmp(fn, "packUnorm2x16") == 0 || strcmp(fn, "packSnorm2x16") == 0) && argc == 1u)
    {
        int is_sn = (fn[4] == 'S');
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u), t0 = alloc_vgprs(c, 1u), t1 = alloc_vgprs(c, 1u);
        uint32_t scale = f32_to_u32(is_sn ? 32767.0f : 65535.0f);
        uint32_t lo = is_sn ? GCN_SRC_NEG_ONE_F32 : GCN_SRC_ZERO;
        for (uint32_t k = 0u; k < 2u; ++k)
        {
            uint32_t tk = (k == 0u) ? t0 : t1;
            emit_vop3(c, VOP3_MED3_F32, tk, GCN_VSRC(a.vgpr + k), lo, GCN_SRC_ONE_F32, 0u, 0u, 0u);
            emit_vop2_imm(c, VOP2_MUL_F32, tk, scale, tk);
            emit_vop1(c, VOP1_RNDNE_F32, tk, GCN_VSRC(tk));
            emit_vop1(c, is_sn ? VOP1_CVT_I32_F32 : VOP1_CVT_U32_F32, tk, GCN_VSRC(tk));
            emit_vop2_imm(c, VOP2_AND_B32, tk, 0xFFFFu, tk);
        }
        emit_vop2(c, VOP2_LSHLREV_B32, t1, gcn_inline_const_u32(16u), t1);
        emit_vop2(c, VOP2_OR_B32, d, GCN_VSRC(t0), t1);
        c->vgpr_cur -= 2u;
        CG_VAL r = val_zero();
        r.type = glsl_type_uint(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if ((strcmp(fn, "unpackUnorm2x16") == 0 || strcmp(fn, "unpackSnorm2x16") == 0) && argc == 1u)
    {
        int is_sn = (fn[6] == 'S');
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, 2u), vt = alloc_vgprs(c, 1u);
        uint32_t inv = f32_to_u32(is_sn ? (1.0f / 32767.0f) : (1.0f / 65535.0f));
        for (uint32_t k = 0u; k < 2u; ++k)
        {
            emit_vop3(c, is_sn ? VOP3_BFE_I32 : VOP3_BFE_U32, vt,
                      GCN_VSRC(a.vgpr), gcn_inline_const_u32(k * 16u), gcn_inline_const_u32(16u),
                      0u, 0u, 0u);
            emit_vop1(c, is_sn ? VOP1_CVT_F32_I32 : VOP1_CVT_F32_U32, d + k, GCN_VSRC(vt));
            emit_vop2_imm(c, VOP2_MUL_F32, d + k, inv, d + k);
            if (is_sn)
                emit_vop3(c, VOP3_MED3_F32, d + k, GCN_VSRC(d + k), GCN_SRC_NEG_ONE_F32, GCN_SRC_ONE_F32, 0u, 0u, 0u);
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_FLOAT, 2); r.vgpr = d; r.nregs = 2u;
        *out = r;
        return 1;
    }
    if ((strcmp(fn, "packUnorm4x8") == 0 || strcmp(fn, "packSnorm4x8") == 0) && argc == 1u)
    {
        int is_sn = (fn[4] == 'S');
        CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
        uint32_t d = alloc_vgprs(c, 1u), vt = alloc_vgprs(c, 1u);
        uint32_t scale = f32_to_u32(is_sn ? 127.0f : 255.0f);
        uint32_t lo = is_sn ? GCN_SRC_NEG_ONE_F32 : GCN_SRC_ZERO;
        emit_v_mov_imm(c, d, 0u);
        for (uint32_t k = 0u; k < 4u; ++k)
        {
            emit_vop3(c, VOP3_MED3_F32, vt, GCN_VSRC(a.vgpr + k), lo, GCN_SRC_ONE_F32, 0u, 0u, 0u);
            emit_vop2_imm(c, VOP2_MUL_F32, vt, scale, vt);
            emit_vop1(c, VOP1_RNDNE_F32, vt, GCN_VSRC(vt));
            emit_vop1(c, is_sn ? VOP1_CVT_I32_F32 : VOP1_CVT_U32_F32, vt, GCN_VSRC(vt));
            emit_vop2_imm(c, VOP2_AND_B32, vt, 0xFFu, vt);
            if (k > 0u)
                emit_vop2(c, VOP2_LSHLREV_B32, vt, gcn_inline_const_u32(k * 8u), vt);
            emit_vop2(c, VOP2_OR_B32, d, GCN_VSRC(d), vt);
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = glsl_type_uint(); r.vgpr = d; r.nregs = 1u;
        *out = r;
        return 1;
    }
    if ((strcmp(fn, "unpackUnorm4x8") == 0 || strcmp(fn, "unpackSnorm4x8") == 0) && argc == 1u)
    {
        int is_sn = (fn[6] == 'S');
        CG_VAL a = args[0];
        uint32_t d = alloc_vgprs(c, 4u), vt = alloc_vgprs(c, 1u);
        uint32_t inv = f32_to_u32(is_sn ? (1.0f / 127.0f) : (1.0f / 255.0f));
        for (uint32_t k = 0u; k < 4u; ++k)
        {
            emit_vop3(c, is_sn ? VOP3_BFE_I32 : VOP3_BFE_U32, vt,
                      GCN_VSRC(a.vgpr), gcn_inline_const_u32(k * 8u), gcn_inline_const_u32(8u),
                      0u, 0u, 0u);
            emit_vop1(c, is_sn ? VOP1_CVT_F32_I32 : VOP1_CVT_F32_U32, d + k, GCN_VSRC(vt));
            emit_vop2_imm(c, VOP2_MUL_F32, d + k, inv, d + k);
            if (is_sn)
                emit_vop3(c, VOP3_MED3_F32, d + k, GCN_VSRC(d + k), GCN_SRC_NEG_ONE_F32, GCN_SRC_ONE_F32, 0u, 0u, 0u);
        }
        c->vgpr_cur--;
        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_FLOAT, 4); r.vgpr = d; r.nregs = 4u;
        *out = r;
        return 1;
    }

    return 0;
}

/* ============================================================================
 * Section 4b: Derivatives, PS Texture Sampling, & User Function Inlining
 * ============================================================================ */

static void emit_stmt(CG_STAGE *c, const AST_NODE *n);

static int
load_draw_srv_samp(CG_STAGE *c, uint32_t slot, uint32_t *out_srsrc, uint32_t *out_ssamp, int need_samp)
{
    uint32_t base = c->is_ps ? 0u : GLSL_GCN_DRAW_PS_TBL_FROM_VS_DW;
    uint32_t sslot = 0u;
    int emitted = 0;

    if (need_samp)
    {
        uint8_t *index = &c->layout->out->DrawSamplerIndex[slot];
        if (*index == 0u)
        {
            if (c->layout->draw_sampler_count == GLSL_GCN_MAX_DRAW_SAMPLERS)
            {
                cg_fail(c, "more than %u independent filtering samplers in one draw",
                        GLSL_GCN_MAX_DRAW_SAMPLERS);
                return 0;
            }
            *index = (uint8_t)++c->layout->draw_sampler_count;
        }
        sslot = (uint32_t)*index - 1u;
    }

    c->stage_out->UsedSrvMask |= (1u << slot);
    if (slot == 0u && c->is_ps)
    {
        *out_srsrc = SGPR_PS_SRV0;
    }
    else
    {
        emit_smrd_imm(c, SMRD_LOAD_DWORDX8, SGPR_PS_TMP_T, SGPR_DESC_LO, base + DESC_PS_SRV_DW(slot));
        *out_srsrc = SGPR_PS_TMP_T;
        emitted = 1;
    }

    if (need_samp)
    {
        c->stage_out->UsedSamplerMask |= (1u << sslot);
        if (sslot == 0u && c->is_ps)
        {
            *out_ssamp = SGPR_PS_SAMP0;
        }
        else
        {
            emit_smrd_imm(c, SMRD_LOAD_DWORDX4, SGPR_PS_TMP_S, SGPR_DESC_LO,
                          base + DESC_PS_SAMP_DW(sslot));
            *out_ssamp = SGPR_PS_TMP_S;
            emitted = 1;
        }
    }
    else
    {
        *out_ssamp = 0u;
    }

    if (emitted)
        emit_waitcnt(c, WAITCNT_LGKMCNT0);
    return 1;
}

static uint32_t
load_draw_srv_dim4(CG_STAGE *c, uint32_t slot)
{
    uint32_t base = c->is_ps ? 0u : GLSL_GCN_DRAW_PS_TBL_FROM_VS_DW;
    c->stage_out->UsedSrvMask |= (1u << slot);
    emit_smrd_imm(c, SMRD_LOAD_DWORDX4, SGPR_PS_TMP_S, SGPR_DESC_LO, base + DESC_PS_DIM_DW(slot));
    emit_waitcnt(c, WAITCNT_LGKMCNT0);
    return SGPR_PS_TMP_S;
}

static int
try_emit_deriv_builtin(CG_STAGE *c, const char *fn, const CG_VAL *args, uint32_t argc, CG_VAL *out)
{
    int is_dx = (strcmp(fn, "dFdx") == 0 || strcmp(fn, "dFdxCoarse") == 0 || strcmp(fn, "dFdxFine") == 0);
    int is_dy = (strcmp(fn, "dFdy") == 0 || strcmp(fn, "dFdyCoarse") == 0 || strcmp(fn, "dFdyFine") == 0);
    int is_fw = (strcmp(fn, "fwidth") == 0 || strcmp(fn, "fwidthCoarse") == 0 || strcmp(fn, "fwidthFine") == 0);
    if (!is_dx && !is_dy && !is_fw)
        return 0;
    if (argc != 1u)
        return 0;

    CG_VAL a = convert_val_base(c, args[0], GLSL_BT_FLOAT);
    uint32_t d = alloc_vgprs(c, a.nregs);

    if (!c->is_ps)
    {
        for (uint32_t i = 0u; i < a.nregs; ++i)
            emit_v_mov_imm(c, d + i, 0u);
    }
    else
    {
        uint32_t t0 = alloc_vgprs(c, 1u);
        uint32_t t1 = alloc_vgprs(c, 1u);
        uint32_t t2 = alloc_vgprs(c, 1u);
        for (uint32_t i = 0u; i < a.nregs; ++i)
        {
            uint32_t va = a.vgpr + i;
            if (is_dx)
            {
                emit_ds_swizzle(c, t1, va, 0x80F5u); /* quad_perm[1,1,3,3] */
                emit_ds_swizzle(c, t0, va, 0x80A0u); /* quad_perm[0,0,2,2] */
                emit_waitcnt(c, WAITCNT_LGKMCNT0);
                emit_vop2(c, VOP2_SUB_F32, d + i, GCN_VSRC(t1), t0);
            }
            else if (is_dy)
            {
                emit_ds_swizzle(c, t1, va, 0x80EEu); /* quad_perm[2,3,2,3] */
                emit_ds_swizzle(c, t0, va, 0x8044u); /* quad_perm[0,1,0,1] */
                emit_waitcnt(c, WAITCNT_LGKMCNT0);
                emit_vop2(c, VOP2_SUB_F32, d + i, GCN_VSRC(t1), t0);
            }
            else
            {
                emit_ds_swizzle(c, t1, va, 0x80F5u);
                emit_ds_swizzle(c, t0, va, 0x80A0u);
                emit_waitcnt(c, WAITCNT_LGKMCNT0);
                emit_vop2(c, VOP2_SUB_F32, t2, GCN_VSRC(t1), t0);
                emit_f32_abs(c, t2, t2);
                emit_ds_swizzle(c, t1, va, 0x80EEu);
                emit_ds_swizzle(c, t0, va, 0x8044u);
                emit_waitcnt(c, WAITCNT_LGKMCNT0);
                emit_vop2(c, VOP2_SUB_F32, t0, GCN_VSRC(t1), t0);
                emit_f32_abs(c, t0, t0);
                emit_vop2(c, VOP2_ADD_F32, d + i, GCN_VSRC(t2), t0);
            }
        }
        c->vgpr_cur -= 3u;
    }

    CG_VAL r = val_zero();
    r.type = a.type;
    r.vgpr = d;
    r.nregs = a.nregs;
    *out = r;
    return 1;
}

static void
emit_pack_tex_offset(CG_STAGE *c, uint32_t vdst, const CG_VAL *off)
{
    uint32_t vt = alloc_vgprs(c, 1u);
    emit_vop2_imm(c, VOP2_AND_B32, vdst, 0x3Fu, off->vgpr + 0u);
    if (off->nregs >= 2u)
    {
        emit_vop2_imm(c, VOP2_AND_B32, vt, 0x3Fu, off->vgpr + 1u);
        emit_vop2(c, VOP2_LSHLREV_B32, vt, gcn_inline_const_u32(8u), vt);
        emit_vop2(c, VOP2_OR_B32, vdst, GCN_VSRC(vdst), vt);
    }
    if (off->nregs >= 3u)
    {
        emit_vop2_imm(c, VOP2_AND_B32, vt, 0x3Fu, off->vgpr + 2u);
        emit_vop2(c, VOP2_LSHLREV_B32, vt, gcn_inline_const_u32(16u), vt);
        emit_vop2(c, VOP2_OR_B32, vdst, GCN_VSRC(vdst), vt);
    }
    c->vgpr_cur--;
}

static void
emit_cube_gradient(CG_STAGE *c, uint32_t dst, uint32_t grad,
                   uint32_t face, uint32_t odd, uint32_t even,
                   uint32_t s, uint32_t t, uint32_t invma)
{
    uint32_t dzs = alloc_vgprs(c, 1u), dyt = alloc_vgprs(c, 1u);
    uint32_t dxt = alloc_vgprs(c, 1u), dma = alloc_vgprs(c, 1u);
    uint32_t ds = dst, dt = dst + 1u;
    uint32_t dx = grad, dy = grad + 1u, dz = grad + 2u;

    /* Differentiate the selected face's projection, including its major-axis divisor. */
    emit_vop2(c, VOP2_XOR_B32, dzs, GCN_VSRC(odd), dx);
    emit_vop2(c, VOP2_XOR_B32, dyt, GCN_VSRC(odd), dz);
    emit_f32_neg(c, dxt, dy);
    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO, GCN_VSRC(face), GCN_SRC_FOUR_F32, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, ds, GCN_VSRC(dzs), GCN_VSRC(dx), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, dt, GCN_VSRC(dxt), GCN_VSRC(dyt), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, dma, GCN_VSRC(dz), GCN_VSRC(dy), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop2(c, VOP2_XOR_B32, dzs, GCN_VSRC(even), dz);
    emit_vop3(c, VOP3_CMP_LT_F32, GCN_SRC_VCC_LO, GCN_VSRC(face), GCN_SRC_TWO_F32, 0u, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, ds, GCN_VSRC(ds), GCN_VSRC(dzs), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, dt, GCN_VSRC(dt), GCN_VSRC(dxt), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop3(c, VOP3_CNDMASK_B32, dma, GCN_VSRC(dma), GCN_VSRC(dx), GCN_SRC_VCC_LO, 0u, 0u, 0u);
    emit_vop2(c, VOP2_XOR_B32, dma, GCN_VSRC(odd), dma);
    emit_vop2(c, VOP2_MUL_F32, dma, GCN_SRC_TWO_F32, dma);
    emit_vop2(c, VOP2_MUL_F32, dzs, GCN_VSRC(s), dma);
    emit_vop2(c, VOP2_MUL_F32, dyt, GCN_VSRC(t), dma);
    emit_vop2(c, VOP2_SUB_F32, ds, GCN_VSRC(ds), dzs);
    emit_vop2(c, VOP2_SUB_F32, dt, GCN_VSRC(dt), dyt);
    emit_vop2(c, VOP2_MUL_F32, ds, GCN_VSRC(invma), ds);
    emit_vop2(c, VOP2_MUL_F32, dt, GCN_VSRC(invma), dt);
    c->vgpr_cur -= 4u;
}

static int
is_texture_arg(const CG_VAL *arg, uint32_t components, GLSL_BASE_TYPE base)
{
    return arg->nregs == components && arg->type.rows == components &&
           arg->type.cols == 1u && arg->type.array_len == 0u &&
           (arg->type.base == base ||
            (base == GLSL_BT_FLOAT &&
             (arg->type.base == GLSL_BT_INT || arg->type.base == GLSL_BT_UINT)));
}

static int
try_emit_texture_builtin(CG_STAGE *c, const char *fn, const CG_VAL *args, uint32_t argc, CG_VAL *out)
{
    if (argc < 1u || !args[0].is_sampler)
        return 0;

    uint32_t slot = (uint32_t)args[0].sampler_slot;
    uint8_t sdim = args[0].sampler_dim;
    int is_shadow = (sdim == GLSL_SAMPLER_2D_SHADOW);
    int is_rect   = (sdim == GLSL_SAMPLER_2D_RECT);
    int is_cube   = (sdim == GLSL_SAMPLER_CUBE);
    int is_1d     = (sdim == GLSL_SAMPLER_1D);
    int is_arr_1d = (sdim == GLSL_SAMPLER_1D_ARRAY);
    int is_3d     = (sdim == GLSL_SAMPLER_3D);
    int is_arr    = is_arr_1d || (sdim == GLSL_SAMPLER_2D_ARRAY);
    uint32_t spatial_components = (is_1d || is_arr_1d) ? 1u : (is_cube || is_3d) ? 3u : 2u;
    uint32_t coord_components = spatial_components + (is_arr ? 1u : 0u);

    if (args[0].type.array_len != 0u && is_any_tex_fn(fn))
    {
        cg_fail(c, "'%s' requires one sampler, not a sampler array", fn);
        return 1;
    }

    if (sdim == GLSL_SAMPLER_BUFFER || sdim == GLSL_SAMPLER_BUFFER_INT ||
        sdim == GLSL_SAMPLER_BUFFER_UINT)
    {
        CG_VAL r = val_zero();
        if (strcmp(fn, "textureSize") == 0 && argc == 1u)
        {
            uint32_t dims = load_draw_srv_dim4(c, slot);
            r.type = glsl_type_int();
            r.nregs = 1u;
            r.vgpr = alloc_vgprs(c, 1u);
            emit_vop1(c, VOP1_MOV_B32, r.vgpr, GCN_SRC_SGPR(dims));
        }
        else if (strcmp(fn, "texelFetch") == 0 && argc == 2u && is_texture_arg(&args[1], 1u, GLSL_BT_INT))
        {
            uint32_t srsrc, unused;
            GLSL_BASE_TYPE base = sdim == GLSL_SAMPLER_BUFFER_INT ? GLSL_BT_INT :
                                  sdim == GLSL_SAMPLER_BUFFER_UINT ? GLSL_BT_UINT : GLSL_BT_FLOAT;
            load_draw_srv_samp(c, slot, &srsrc, &unused, 0);
            r.type = glsl_type_vec(base, 4);
            r.nregs = 4u;
            r.vgpr = alloc_vgprs(c, 4u);
            emit_mubuf(c, MUBUF_LOAD_FORMAT_XYZW, r.vgpr, args[1].vgpr,
                       srsrc, GCN_SRC_ZERO, 0u, 1u, 0u);
            emit_waitcnt(c, WAITCNT_VMCNT0);
        }
        else
        {
            cg_fail(c, "invalid '%s' overload for a buffer sampler", fn);
            return 1;
        }
        *out = r;
        return 1;
    }

    if (!c->is_ps && is_shadow)
    {
        cg_fail(c, "sampler type for '%s' is not supported in a PS4 vertex shader", fn);
        return 1;
    }

    /* textureSize(sampler, [lod]) */
    if (strcmp(fn, "textureSize") == 0)
    {
        int has_lod = !is_rect;
        if (argc != (has_lod ? 2u : 1u) || (has_lod && !is_texture_arg(&args[1], 1u, GLSL_BT_INT)))
        {
            cg_fail(c, is_rect ? "textureSize for a rectangle sampler takes no LOD" :
                                 "textureSize requires an integer LOD");
            return 1;
        }
        uint32_t sdim4 = load_draw_srv_dim4(c, slot);
        uint32_t comps = is_cube ? 2u : coord_components;
        uint32_t d = alloc_vgprs(c, comps);
        uint32_t vlod = has_lod ? args[1].vgpr : 0u;
        for (uint32_t i = 0u; i < comps; ++i)
        {
            emit_vop1(c, VOP1_MOV_B32, d + i, GCN_SRC_SGPR(sdim4 + i));
            if (has_lod && i < spatial_components)
            {
                emit_vop2(c, VOP2_LSHRREV_B32, d + i, GCN_VSRC(vlod), d + i);
                emit_vop2(c, VOP2_MAX_I32, d + i, GCN_SRC_ONE_INT, d + i);
            }
        }
        CG_VAL r = val_zero();
        r.type = is_1d ? glsl_type_int() : glsl_type_vec(GLSL_BT_INT, (uint8_t)comps);
        r.vgpr = d;
        r.nregs = comps;
        *out = r;
        return 1;
    }

    /* texelFetch / texelFetchOffset */
    if (strcmp(fn, "texelFetch") == 0 || strcmp(fn, "texelFetchOffset") == 0)
    {
        int has_lod = !is_rect;
        int is_off = strcmp(fn, "texelFetchOffset") == 0;
        uint32_t off_idx = has_lod ? 3u : 2u;
        if (is_cube || is_shadow || argc != off_idx + (uint32_t)is_off ||
            !is_texture_arg(&args[1], coord_components, GLSL_BT_INT) ||
            (has_lod && !is_texture_arg(&args[2], 1u, GLSL_BT_INT)) ||
            (is_off && !is_texture_arg(&args[off_idx], spatial_components, GLSL_BT_INT)))
        {
            cg_fail(c, "invalid '%s' overload for this sampler and integer arguments", fn);
            return 1;
        }
        uint32_t srsrc = 0u, ssamp = 0u;
        if (!load_draw_srv_samp(c, slot, &srsrc, &ssamp, 0))
            return 1;
        uint32_t acnt = coord_components + (has_lod ? 1u : 0u);
        uint32_t vaddr = alloc_vgprs(c, acnt);
        for (uint32_t i = 0u; i < coord_components; ++i)
        {
            uint32_t vp = args[1].vgpr + i;
            if (is_off && i < spatial_components)
                emit_vop2(c, VOP2_ADD_I32, vaddr + i, GCN_VSRC(vp), args[off_idx].vgpr + i);
            else
                emit_vop1(c, VOP1_MOV_B32, vaddr + i, GCN_VSRC(vp));
        }
        if (has_lod)
            emit_vop1(c, VOP1_MOV_B32, vaddr + coord_components, GCN_VSRC(args[2].vgpr));

        uint32_t vres = alloc_vgprs(c, 4u);
        emit_mimg(c, has_lod ? MIMG_LOAD_MIP : MIMG_LOAD, vres, 4u, vaddr, acnt,
                  srsrc, 0u, 0xFu, 1u, is_arr ? 1u : 0u);
        emit_waitcnt(c, WAITCNT_VMCNT0);

        CG_VAL r = val_zero();
        r.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
        r.vgpr = vres;
        r.nregs = 4u;
        *out = r;
        return 1;
    }

    /* Classify sampling variant */
    int is_proj = 0, is_lod = 0, is_grad = 0, is_off = 0, is_legacy_shadow = 0;
    if (strcmp(fn, "texture") == 0 || strcmp(fn, "texture2D") == 0 ||
        strcmp(fn, "texture3D") == 0 || strcmp(fn, "textureCube") == 0 ||
        strcmp(fn, "texture2DRect") == 0 || strcmp(fn, "texture1D") == 0)
    {
        /* standard */
    }
    else if (strcmp(fn, "shadow2D") == 0 || strcmp(fn, "shadow1D") == 0)
    {
        is_shadow = 1;
        is_legacy_shadow = 1;
    }
    else if (strcmp(fn, "shadow2DProj") == 0 || strcmp(fn, "shadow1DProj") == 0)
    {
        is_shadow = 1;
        is_legacy_shadow = 1;
        is_proj = 1;
    }
    else if (strcmp(fn, "textureProj") == 0 || strcmp(fn, "texture2DProj") == 0 ||
             strcmp(fn, "texture3DProj") == 0 || strcmp(fn, "texture2DRectProj") == 0 ||
             strcmp(fn, "texture1DProj") == 0)
    {
        is_proj = 1;
    }
    else if (strcmp(fn, "textureLod") == 0 || strcmp(fn, "texture2DLod") == 0 ||
             strcmp(fn, "textureCubeLod") == 0 || strcmp(fn, "texture3DLod") == 0 ||
             strcmp(fn, "texture1DLod") == 0)
    {
        is_lod = 1;
    }
    else if (strcmp(fn, "textureProjLod") == 0 || strcmp(fn, "texture2DProjLod") == 0)
    {
        is_proj = 1;
        is_lod = 1;
    }
    else if (strcmp(fn, "textureGrad") == 0)
    {
        is_grad = 1;
    }
    else if (strcmp(fn, "textureProjGrad") == 0)
    {
        is_proj = 1;
        is_grad = 1;
    }
    else if (strcmp(fn, "textureOffset") == 0)
    {
        is_off = 1;
    }
    else if (strcmp(fn, "textureProjOffset") == 0)
    {
        is_proj = 1;
        is_off = 1;
    }
    else if (strcmp(fn, "textureLodOffset") == 0)
    {
        is_lod = 1;
        is_off = 1;
    }
    else if (strcmp(fn, "textureProjLodOffset") == 0)
    {
        is_proj = 1;
        is_lod = 1;
        is_off = 1;
    }
    else if (strcmp(fn, "textureGradOffset") == 0)
    {
        is_grad = 1;
        is_off = 1;
    }
    else if (strcmp(fn, "textureProjGradOffset") == 0)
    {
        is_proj = 1;
        is_grad = 1;
        is_off = 1;
    }
    else
    {
        return 0;
    }

    if ((is_arr && is_proj) || (is_cube && (is_proj || is_off)) || (is_rect && is_lod))
    {
        cg_fail(c, "invalid '%s' overload for this sampler type", fn);
        return 1;
    }
    uint32_t off_arg = is_grad ? 4u : is_lod ? 3u : 2u;
    uint32_t base_argc = off_arg + (uint32_t)is_off;
    int has_bias = !is_lod && !is_grad && !is_rect && argc == base_argc + 1u;
    if (argc != base_argc && !has_bias)
    {
        cg_fail(c, "invalid argument count for '%s'", fn);
        return 1;
    }
    if (has_bias && !c->is_ps)
    {
        cg_fail(c, "texture bias is only available in fragment shaders");
        return 1;
    }
    uint32_t input_components = is_proj && is_shadow ? 4u : coord_components + (is_proj || is_shadow);
    if ((!is_texture_arg(&args[1], input_components, GLSL_BT_FLOAT) &&
         !(is_proj && is_texture_arg(&args[1], 4u, GLSL_BT_FLOAT))) ||
        (is_lod && !is_texture_arg(&args[2], 1u, GLSL_BT_FLOAT)) ||
        (is_grad && (!is_texture_arg(&args[2], spatial_components, GLSL_BT_FLOAT) ||
                     !is_texture_arg(&args[3], spatial_components, GLSL_BT_FLOAT))) ||
        (is_off && !is_texture_arg(&args[off_arg], spatial_components, GLSL_BT_INT)) ||
        (has_bias && !is_texture_arg(&args[base_argc], 1u, GLSL_BT_FLOAT)))
    {
        cg_fail(c, "invalid coordinate, LOD, gradient, offset or bias type for '%s'", fn);
        return 1;
    }

    uint32_t srsrc = 0u, ssamp = 0u;
    if (!load_draw_srv_samp(c, slot, &srsrc, &ssamp, 1))
        return 1;

    CG_VAL coord = convert_val_base(c, args[1], GLSL_BT_FLOAT);
    uint32_t ncoord_in = coord_components;

    /* Projective division: divide coords (and shadow ref) by last component of P */
    uint32_t vcoord_base = coord.vgpr;
    uint32_t vzref = 0u;
    if (is_proj)
    {
        uint32_t p_last = coord.nregs - 1u;
        uint32_t vinvq = alloc_vgprs(c, 1u);
        uint32_t vproj = alloc_vgprs(c, ncoord_in + (is_shadow ? 1u : 0u));
        emit_vop1(c, VOP1_RCP_F32, vinvq, GCN_VSRC(coord.vgpr + p_last));
        for (uint32_t i = 0u; i < ncoord_in; ++i)
            emit_vop2(c, VOP2_MUL_F32, vproj + i, GCN_VSRC(coord.vgpr + i), vinvq);
        if (is_shadow)
        {
            emit_vop2(c, VOP2_MUL_F32, vproj + ncoord_in, GCN_VSRC(coord.vgpr + 2u), vinvq);
            vzref = vproj + ncoord_in;
        }
        vcoord_base = vproj;
    }
    else if (is_shadow)
    {
        vzref = coord.vgpr + ncoord_in;
    }

    /* Count MIMG vaddr VGPRs (GCN order: [off] [bias] [zref] [derivs] coords [lod]) */
    uint32_t gradient_coords = is_cube ? 2u : spatial_components;
    uint32_t deriv_n = is_grad ? (gradient_coords * 2u) : 0u;
    uint32_t acnt = (is_off ? 1u : 0u) + (has_bias ? 1u : 0u) + (is_shadow ? 1u : 0u) +
                    deriv_n + ncoord_in + (is_lod ? 1u : 0u);
    uint32_t vaddr = alloc_vgprs(c, acnt);
    uint32_t cur = 0u;

    /* 1. Offset */
    if (is_off)
    {
        emit_pack_tex_offset(c, vaddr + cur++, &args[off_arg]);
    }

    /* 2. Bias */
    if (has_bias)
    {
        CG_VAL bv = convert_val_base(c, args[base_argc], GLSL_BT_FLOAT);
        emit_vop1(c, VOP1_MOV_B32, vaddr + cur++, GCN_VSRC(bv.vgpr));
    }

    /* 3. Shadow compare reference */
    if (is_shadow)
        emit_vop1(c, VOP1_MOV_B32, vaddr + cur++, GCN_VSRC(vzref));

    /* 4. Gradients dPdx, dPdy */
    uint32_t grad_base = vaddr + cur;
    CG_VAL ddx = val_zero(), ddy = val_zero();
    if (is_grad)
    {
        ddx = convert_val_base(c, args[2], GLSL_BT_FLOAT);
        ddy = convert_val_base(c, args[3], GLSL_BT_FLOAT);
    }
    if (is_cube)
        cur += deriv_n;
    else if (is_grad)
    {
        for (uint32_t i = 0u; i < gradient_coords; ++i)
            emit_vop1(c, VOP1_MOV_B32, vaddr + cur++, GCN_VSRC(ddx.vgpr + i));
        for (uint32_t i = 0u; i < gradient_coords; ++i)
            emit_vop1(c, VOP1_MOV_B32, vaddr + cur++, GCN_VSRC(ddy.vgpr + i));
    }

    /* 5. Coordinates */
    if (is_cube)
    {
        uint32_t vx = vcoord_base + 0u, vy = vcoord_base + 1u, vz = vcoord_base + 2u;
        uint32_t vsc = alloc_vgprs(c, 1u), vtc = alloc_vgprs(c, 1u);
        uint32_t vma = alloc_vgprs(c, 1u), vid = alloc_vgprs(c, 1u), v15 = alloc_vgprs(c, 1u);
        emit_vop3(c, VOP3_CUBESC_F32, vsc, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
        emit_vop3(c, VOP3_CUBETC_F32, vtc, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
        emit_vop3(c, VOP3_CUBEMA_F32, vma, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
        emit_vop3(c, VOP3_CUBEID_F32, vid, GCN_VSRC(vx), GCN_VSRC(vy), GCN_VSRC(vz), 0u, 0u, 0u);
        emit_f32_abs(c, vma, vma);
        emit_vop1(c, VOP1_RCP_F32, vma, GCN_VSRC(vma));
        /* GFX7 cube views use [1,2] coordinates; a per-face array view uses [0,1]. */
        emit_vop3(c, VOP3_BFE_U32, v15, GCN_SRC_SGPR(srsrc + 3u),
                  gcn_inline_const_u32(GFX7_IMG_RSRC_TYPE_SHIFT), GCN_SRC_FOUR_INT, 0u, 0u, 0u);
        emit_vop3(c, VOP3_CMP_EQ_I32, GCN_SRC_VCC_LO, GCN_VSRC(v15),
                  gcn_inline_const_u32(GFX7_IMG_RSRC_TYPE_CUBE), 0u, 0u, 0u, 0u);
        emit_v_mov_imm(c, v15, 0x3FC00000u);
        emit_vop3(c, VOP3_CNDMASK_B32, v15, GCN_SRC_HALF_F32, GCN_VSRC(v15), GCN_SRC_VCC_LO, 0u, 0u, 0u);
        if (is_grad)
        {
            uint32_t odd = alloc_vgprs(c, 1u), even = alloc_vgprs(c, 1u);
            emit_vop1(c, VOP1_CVT_U32_F32, odd, GCN_VSRC(vid));
            emit_vop2(c, VOP2_LSHLREV_B32, odd, gcn_inline_const_u32(31u), odd);
            emit_vop2_imm(c, VOP2_XOR_B32, even, 0x80000000u, odd);
            emit_vop2(c, VOP2_MUL_F32, vsc, GCN_VSRC(vsc), vma);
            emit_vop2(c, VOP2_MUL_F32, vtc, GCN_VSRC(vtc), vma);
            emit_cube_gradient(c, grad_base, ddx.vgpr, vid, odd, even, vsc, vtc, vma);
            emit_cube_gradient(c, grad_base + 2u, ddy.vgpr, vid, odd, even, vsc, vtc, vma);
            emit_vop2(c, VOP2_ADD_F32, vaddr + cur + 0u, GCN_VSRC(v15), vsc);
            emit_vop2(c, VOP2_ADD_F32, vaddr + cur + 1u, GCN_VSRC(v15), vtc);
            c->vgpr_cur -= 2u;
        }
        else
        {
            emit_vop3(c, VOP3_MAD_F32, vaddr + cur + 0u, GCN_VSRC(vsc), GCN_VSRC(vma), GCN_VSRC(v15), 0u, 0u, 0u);
            emit_vop3(c, VOP3_MAD_F32, vaddr + cur + 1u, GCN_VSRC(vtc), GCN_VSRC(vma), GCN_VSRC(v15), 0u, 0u, 0u);
        }
        emit_vop1(c, VOP1_MOV_B32, vaddr + cur + 2u, GCN_VSRC(vid));
        cur += 3u;
        c->vgpr_cur -= 5u;
    }
    else
    {
        for (uint32_t i = 0u; i < ncoord_in; ++i)
        {
            uint32_t src = vcoord_base + i;
            if (is_arr && i == spatial_components)
            {
                uint32_t layer = vaddr + cur++;
                emit_vop2(c, VOP2_ADD_F32, layer, GCN_SRC_HALF_F32, src);
                emit_vop1(c, VOP1_FLOOR_F32, layer, GCN_VSRC(layer));
            }
            else
                emit_vop1(c, VOP1_MOV_B32, vaddr + cur++, GCN_VSRC(src));
        }
    }

    /* 6. Explicit LOD */
    if (is_lod)
    {
        CG_VAL lv = convert_val_base(c, args[2], GLSL_BT_FLOAT);
        emit_vop1(c, VOP1_MOV_B32, vaddr + cur++, GCN_VSRC(lv.vgpr));
    }

    /* Choose MIMG opcode */
    uint32_t op = MIMG_SAMPLE;
    if (is_shadow)
    {
        if (is_grad)     op = is_off ? MIMG_SAMPLE_C_D_O : MIMG_SAMPLE_C_D;
        else if (is_lod) op = is_off ? MIMG_SAMPLE_C_L_O : MIMG_SAMPLE_C_L;
        else if (has_bias) op = is_off ? MIMG_SAMPLE_C_B_O : MIMG_SAMPLE_C_B;
        else             op = is_off ? MIMG_SAMPLE_C_O   : MIMG_SAMPLE_C;
    }
    else if (is_grad)    op = is_off ? MIMG_SAMPLE_D_O : MIMG_SAMPLE_D;
    else if (is_lod)     op = is_off ? MIMG_SAMPLE_L_O : MIMG_SAMPLE_L;
    else if (has_bias)   op = is_off ? MIMG_SAMPLE_B_O : MIMG_SAMPLE_B;
    else if (!c->is_ps)  op = is_off ? MIMG_SAMPLE_LZ_O : MIMG_SAMPLE_LZ;
    else                 op = is_off ? MIMG_SAMPLE_O   : MIMG_SAMPLE;

    uint32_t da = (is_cube || is_arr) ? 1u : 0u;
    uint32_t unorm = is_rect ? 1u : 0u;

    if (is_shadow)
    {
        uint32_t vres = alloc_vgprs(c, is_legacy_shadow ? 4u : 1u);
        emit_mimg(c, op, vres, 1u, vaddr, acnt, srsrc, ssamp, 0x1u, unorm, da);
        emit_waitcnt(c, WAITCNT_VMCNT0);
        if (is_legacy_shadow)
        {
            emit_vop1(c, VOP1_MOV_B32, vres + 1u, GCN_VSRC(vres));
            emit_vop1(c, VOP1_MOV_B32, vres + 2u, GCN_VSRC(vres));
            emit_v_mov_imm(c, vres + 3u, F32_BITS_ONE);
        }
        CG_VAL r = val_zero();
        r.type = is_legacy_shadow ? glsl_type_vec(GLSL_BT_FLOAT, 4) : glsl_type_float();
        r.vgpr = vres;
        r.nregs = is_legacy_shadow ? 4u : 1u;
        *out = r;
        return 1;
    }

    uint32_t vres = alloc_vgprs(c, 4u);
    emit_mimg(c, op, vres, 4u, vaddr, acnt, srsrc, ssamp, 0xFu, unorm, da);
    emit_waitcnt(c, WAITCNT_VMCNT0);

    CG_VAL r = val_zero();
    r.type = glsl_type_vec(GLSL_BT_FLOAT, 4);
    r.vgpr = vres;
    r.nregs = 4u;
    *out = r;
    return 1;
}

static int
can_promote_value(const CG_STAGE *c, const GLSL_TYPE *from, const GLSL_TYPE *to)
{
    return !from->array_len && !to->array_len &&
           !from->is_unsized_array && !to->is_unsized_array &&
           from->cols == 1u && to->cols == 1u && from->rows == to->rows &&
           to->base == GLSL_BT_FLOAT &&
           ((from->base == GLSL_BT_INT && c->unit->version >= 120) ||
            (from->base == GLSL_BT_UINT && c->unit->version >= 130));
}

static const AST_NODE *
find_user_func(CG_STAGE *c, const char *name, uint32_t argc, const CG_VAL *args)
{
    const AST_NODE *converted = NULL;
    int ambiguous = 0;
    for (uint32_t i = 0u; i < c->func_count; ++i)
    {
        const AST_NODE *fn = c->funcs[i];
        if (!fn->u.func_def.body) continue;
        if (strcmp(fn->u.func_def.name, name) != 0) continue;
        if (fn->u.func_def.param_count != argc) continue;
        int exact = 1;
        int viable = 1;
        for (uint32_t p = 0u; p < argc; ++p)
        {
            const AST_PARAM *param = &fn->u.func_def.params[p];
            const GLSL_TYPE *at = &args[p].type;
            if (glsl_same_value_type(&param->type, at))
                continue;
            exact = 0;
            if ((param->dir != GLSL_STOR_OUT && !can_promote_value(c, at, &param->type)) ||
                ((param->dir == GLSL_STOR_OUT || param->dir == GLSL_STOR_INOUT) &&
                 !can_promote_value(c, &param->type, at)))
            {
                viable = 0;
                break;
            }
        }
        if (exact) return fn;
        if (viable)
        {
            ambiguous |= converted != NULL;
            converted = fn;
        }
    }
    if (ambiguous)
    {
        cg_fail(c, "ambiguous overload for '%s' (%u args)", name, argc);
        return NULL;
    }
    return converted;
}

static CG_VAL
emit_call_expr(CG_STAGE *c, const AST_NODE *n)
{
    if (!n || c->failed) return val_zero();
    const char *name = n->u.call.name;
    uint32_t argc = n->u.call.args.count;
    if (argc > GLSL_MAX_PARAMS)
    {
        cg_fail(c, "too many arguments to '%s' (%u)", name, argc);
        return val_zero();
    }

    uint32_t out_mask = 0u;
    if (argc == 2u && (strcmp(name, "modf") == 0 || strcmp(name, "frexp") == 0))
        out_mask = 1u << 1;
    for (uint32_t i = 0u; i < c->func_count; ++i)
    {
        const AST_NODE *fn = c->funcs[i];
        if (!fn->u.func_def.body || fn->u.func_def.param_count != argc ||
            strcmp(fn->u.func_def.name, name) != 0)
            continue;
        for (uint32_t p = 0u; p < argc; ++p)
        {
            GLSL_STORAGE dir = fn->u.func_def.params[p].dir;
            if (dir == GLSL_STOR_OUT || dir == GLSL_STOR_INOUT)
                out_mask |= 1u << p;
        }
    }

    CG_VAL args[GLSL_MAX_PARAMS];
    CG_ARG_INDEX *indices[GLSL_MAX_PARAMS] = {0};
    CG_VAL res = val_zero();
    const AST_NODE *fn = NULL;
    CG_LVAL out_lvals[GLSL_MAX_PARAMS];
    for (uint32_t i = 0u; i < argc; ++i)
    {
        args[i] = emit_expr_with_indices(c, n->u.call.args.items[i],
                                        (out_mask & (1u << i)) ? &indices[i] : NULL);
        if (c->failed) goto cleanup_indices;
    }

    if (try_emit_constructor(c, name, args, argc, &res) ||
        try_emit_deriv_builtin(c, name, args, argc, &res) ||
        try_emit_texture_builtin(c, name, args, argc, &res) ||
        try_emit_math_builtin(c, n, name, args, argc, indices[1], &res))
        goto cleanup_indices;

    /* User-defined function inlining */
    fn = find_user_func(c, name, argc, args);
    if (!fn)
    {
        if (!c->failed)
            cg_fail(c, "no matching overload for '%s' (%u args)", name, argc);
        goto cleanup_indices;
    }
    if (c->func_depth >= CG_MAX_CALL_DEPTH)
    {
        cg_fail(c, "function call/inlining depth exceeded (>%u) at '%s'", CG_MAX_CALL_DEPTH, name);
        goto cleanup_indices;
    }

    /* Copy-out destinations belong to the caller, including their evaluated indices. */
    for (uint32_t i = 0u; i < argc; ++i)
    {
        const AST_PARAM *pr = &fn->u.func_def.params[i];
        if (pr->dir == GLSL_STOR_OUT || pr->dir == GLSL_STOR_INOUT)
        {
            out_lvals[i] = emit_lval_with_indices(c, n->u.call.args.items[i], indices[i]);
            if (c->failed) break;
        }
    }

cleanup_indices:
    for (uint32_t i = 0u; i < argc; ++i)
        while (indices[i])
        {
            CG_ARG_INDEX *next = indices[i]->next;
            free(indices[i]);
            indices[i] = next;
        }
    if (c->failed) return val_zero();
    if (!fn) return res;

    uint32_t param_vgprs[GLSL_MAX_PARAMS] = {0};
    uint32_t saved_var_count = c->var_count;
    uint32_t saved_scope = c->scope_depth;
    uint32_t saved_function_var_base = c->function_var_base;
    c->function_var_base = saved_var_count;
    c->scope_depth++;

    for (uint32_t i = 0u; i < argc; ++i)
    {
        const AST_PARAM *pr = &fn->u.func_def.params[i];
        if (pr->type.base == GLSL_BT_SAMPLER)
        {
            CG_VAR *v = add_var(c, pr->name, &pr->type, VAR_UNIFORM_SAMPLER);
            if (v) v->sampler_slot = args[i].sampler_slot;
        }
        else
        {
            uint32_t pn = type_scalar_count(c->unit, &pr->type);
            uint32_t pv = alloc_vgprs(c, pn);
            param_vgprs[i] = pv;
            CG_VAR *v = add_var(c, pr->name, &pr->type, VAR_LOCAL);
            if (v) v->vgpr_base = pv;

            if (pr->dir != GLSL_STOR_OUT)
            {
                CG_VAL av = args[i];
                if (av.type.base != pr->type.base && pr->type.base != GLSL_BT_STRUCT)
                    av = convert_val_base(c, av, pr->type.base);
                for (uint32_t k = 0u; k < pn; ++k)
                    emit_vop1(c, VOP1_MOV_B32, pv + k, GCN_VSRC(av.vgpr + ((k < av.nregs) ? k : 0u)));
            }
            else
            {
                for (uint32_t k = 0u; k < pn; ++k)
                    emit_v_mov_imm(c, pv + k, 0u);
            }
        }
    }

    uint32_t ret_n = type_scalar_count(c->unit, &fn->u.func_def.ret_type);
    uint32_t ret_v = (ret_n > 0u) ? alloc_vgprs(c, ret_n) : 0u;
    for (uint32_t k = 0u; k < ret_n; ++k)
        emit_v_mov_imm(c, ret_v + k, 0u);

    uint32_t s_caller_exec = alloc_cf_sgpr_pair(c);
    uint32_t s_ret_mask    = alloc_cf_sgpr_pair(c);
    emit_sop1(c, SOP1_MOV_B64, s_caller_exec, GCN_SRC_EXEC_LO);
    emit_sop1(c, SOP1_MOV_B64, s_ret_mask, GCN_SRC_ZERO);

    CG_FUNC_FRAME *ff = &c->func_stack[c->func_depth++];
    ff->ret_type = fn->u.func_def.ret_type;
    ff->ret_vgpr = ret_v;
    ff->ret_nregs = ret_n;
    ff->sgpr_ret_mask = s_ret_mask;
    ff->has_ret_mask = 1u;

    emit_stmt(c, fn->u.func_def.body);

    c->func_depth--;
    /* Restore EXEC for lanes that returned normally (preserving PS discard kill if non-WQM) */
    if (c->has_live_mask && !c->layout->ps_needs_wqm)
        emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, s_caller_exec, c->sgpr_live_mask);
    else
        emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_caller_exec);

    free_cf_sgpr_pair(c, s_ret_mask);
    free_cf_sgpr_pair(c, s_caller_exec);

    /* Copy out/inout parameters back to caller lvalues */
    for (uint32_t i = 0u; i < argc; ++i)
    {
        const AST_PARAM *pr = &fn->u.func_def.params[i];
        if (pr->dir == GLSL_STOR_OUT || pr->dir == GLSL_STOR_INOUT)
        {
            CG_VAL ov = val_zero();
            ov.type = pr->type;
            ov.vgpr = param_vgprs[i];
            ov.nregs = type_scalar_count(c->unit, &pr->type);
            store_lval(c, &out_lvals[i], ov);
        }
    }

    c->var_count = saved_var_count;
    c->scope_depth = saved_scope;
    c->function_var_base = saved_function_var_base;

    res.type = fn->u.func_def.ret_type;
    res.vgpr = ret_v;
    res.nregs = ret_n;
    return res;
}

/* ============================================================================
 * Section 5a: Statement Lowering & Structured GCN EXEC-Mask Control Flow
 * ============================================================================ */

static void
emit_cf_apply_exit_masks(CG_STAGE *c)
{
    if (c->func_depth > 0u && c->func_stack[c->func_depth - 1u].has_ret_mask)
        emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO,
                  c->func_stack[c->func_depth - 1u].sgpr_ret_mask);

    for (uint32_t i = 0u; i < c->loop_depth; ++i)
    {
        emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->loop_stack[i].sgpr_break);
        if (!c->loop_stack[i].is_switch)
            emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->loop_stack[i].sgpr_cont);
    }

    if (c->has_live_mask && !c->layout->ps_needs_wqm)
        emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->sgpr_live_mask);
}

static void
emit_cf_restore_exec(CG_STAGE *c, uint32_t s_save)
{
    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_save);
    emit_cf_apply_exit_masks(c);
}

static void
emit_local_var_decl(CG_STAGE *c, const AST_NODE *d)
{
    for (; d != NULL && !c->failed; d = d->u.var_decl.next_decl)
    {
        const GLSL_TYPE *ty = &d->u.var_decl.type;
        uint32_t n = type_scalar_count(c->unit, ty);
        uint32_t base = alloc_vgprs(c, n);
        CG_VAL iv = val_zero();
        if (d->u.var_decl.init)
        {
            iv = emit_expr(c, d->u.var_decl.init);
            if (c->failed) return;
        }

        CG_VAR *v = add_var(c, d->u.var_decl.name, ty,
                            (d->u.var_decl.storage == GLSL_STOR_CONST) ? VAR_CONST : VAR_LOCAL);
        if (!v) return;
        v->vgpr_base = base;

        if (d->u.var_decl.init)
        {
            if (iv.type.base != ty->base && ty->base != GLSL_BT_STRUCT)
                iv = convert_val_base(c, iv, ty->base);
            for (uint32_t k = 0u; k < n; ++k)
                emit_vop1(c, VOP1_MOV_B32, base + k,
                          GCN_VSRC(iv.vgpr + ((k < iv.nregs) ? k : 0u)));
            /* The initializer temporaries are dead once copied to the local. */
            c->vgpr_cur = base + n;
            if (d->u.var_decl.storage == GLSL_STOR_CONST && n == 1u)
            {
                if (iv.is_const_i32) { v->has_const_i32 = 1u; v->const_i32 = iv.const_i32; }
                if (iv.is_const_f32) { v->has_const_f32 = 1u; v->const_f32 = iv.const_f32; }
            }
        }
        else
        {
            for (uint32_t k = 0u; k < n; ++k)
                emit_v_mov_imm(c, base + k, 0u);
        }
    }
}

static void
emit_scoped_stmt(CG_STAGE *c, const AST_NODE *n)
{
    uint32_t saved_vars = c->var_count;
    uint32_t mark = c->vgpr_cur;
    emit_stmt(c, n);
    c->var_count = saved_vars;
    c->vgpr_cur = mark;
}

static void
emit_stmt(CG_STAGE *c, const AST_NODE *n)
{
    if (!n || c->failed)
        return;

    switch (n->kind)
    {
        case AST_BLOCK:
        {
            uint32_t saved_vars = c->var_count;
            uint32_t mark = c->vgpr_cur;
            c->scope_depth++;
            for (uint32_t i = 0u; i < n->u.block.stmts.count && !c->failed; ++i)
                emit_stmt(c, n->u.block.stmts.items[i]);
            c->scope_depth--;
            c->var_count = saved_vars;
            c->vgpr_cur = mark;
            break;
        }

        case AST_VAR_DECL:
            emit_local_var_decl(c, n);
            break;

        case AST_EXPR_STMT:
            if (n->u.expr_stmt.expr)
            {
                uint32_t mark = c->vgpr_cur;
                (void)emit_expr(c, n->u.expr_stmt.expr);
                c->vgpr_cur = mark;
            }
            break;

        case AST_IF:
        {
            uint32_t mark = c->vgpr_cur;
            CG_VAL cond = emit_expr(c, n->u.if_stmt.cond);
            if (!validate_scalar_condition(c, &cond, "if")) return;
            uint32_t s_save = alloc_cf_sgpr_pair(c);
            uint32_t s_else = n->u.if_stmt.else_s ? alloc_cf_sgpr_pair(c) : 0u;
            if (c->failed) return;

            emit_bool_to_vcc(c, cond.vgpr);
            c->vgpr_cur = mark;
            emit_sop1(c, SOP1_AND_SAVEEXEC_B64, s_save, GCN_SRC_VCC_LO);
            if (n->u.if_stmt.else_s)
                emit_sop2(c, SOP2_ANDN2_B64, s_else, s_save, GCN_SRC_EXEC_LO);

            uint32_t br_then = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
            emit_scoped_stmt(c, n->u.if_stmt.then_s);
            patch_sopp_branch(c, br_then, c->code_len);

            if (n->u.if_stmt.else_s)
            {
                emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_else);
                if (c->has_live_mask && !c->layout->ps_needs_wqm)
                    emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, c->sgpr_live_mask);
                uint32_t br_else = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
                emit_scoped_stmt(c, n->u.if_stmt.else_s);
                patch_sopp_branch(c, br_else, c->code_len);
            }

            emit_cf_restore_exec(c, s_save);
            if (n->u.if_stmt.else_s) free_cf_sgpr_pair(c, s_else);
            free_cf_sgpr_pair(c, s_save);
            break;
        }

        case AST_FOR:
        {
            if (c->loop_depth >= CG_MAX_CF_DEPTH)
            {
                cg_fail(c, "loop nesting depth exceeded (>%u)", CG_MAX_CF_DEPTH);
                return;
            }
            uint32_t saved_vars = c->var_count;
            c->scope_depth++;
            if (n->u.for_stmt.init)
                emit_stmt(c, n->u.for_stmt.init);

            uint32_t s_save  = alloc_cf_sgpr_pair(c);
            uint32_t s_break = alloc_cf_sgpr_pair(c);
            uint32_t s_cont  = alloc_cf_sgpr_pair(c);
            if (c->failed) return;

            emit_sop1(c, SOP1_MOV_B64, s_save, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, s_break, GCN_SRC_ZERO);
            emit_sop1(c, SOP1_MOV_B64, s_cont, GCN_SRC_ZERO);

            CG_LOOP_FRAME *lf = &c->loop_stack[c->loop_depth++];
            lf->sgpr_break = s_break;
            lf->sgpr_cont  = s_cont;
            lf->is_switch  = 0;

            uint32_t hdr_pc = c->code_len;

            uint32_t br_exit = 0xFFFFFFFFu;
            if (n->u.for_stmt.cond)
            {
                uint32_t mark = c->vgpr_cur;
                CG_VAL cond = emit_expr(c, n->u.for_stmt.cond);
                if (!validate_scalar_condition(c, &cond, "for")) return;
                emit_bool_to_vcc(c, cond.vgpr);
                c->vgpr_cur = mark;
                emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
                br_exit = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
            }

            emit_scoped_stmt(c, n->u.for_stmt.body);

            /* Consume continue before the step can restore nested EXEC masks. */
            emit_sop2(c, SOP2_OR_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, s_cont);
            emit_sop1(c, SOP1_MOV_B64, s_cont, GCN_SRC_ZERO);
            if (n->u.for_stmt.step)
            {
                uint32_t mark = c->vgpr_cur;
                (void)emit_expr(c, n->u.for_stmt.step);
                c->vgpr_cur = mark;
            }
            uint32_t br_back = emit_sopp(c, SOPP_CBRANCH_EXECNZ, 0u);
            patch_sopp_branch(c, br_back, hdr_pc);

            if (br_exit != 0xFFFFFFFFu)
                patch_sopp_branch(c, br_exit, c->code_len);

            c->loop_depth--;
            emit_cf_restore_exec(c, s_save);
            free_cf_sgpr_pair(c, s_cont);
            free_cf_sgpr_pair(c, s_break);
            free_cf_sgpr_pair(c, s_save);

            c->scope_depth--;
            c->var_count = saved_vars;
            break;
        }

        case AST_WHILE:
        {
            if (c->loop_depth >= CG_MAX_CF_DEPTH)
            {
                cg_fail(c, "loop nesting depth exceeded (>%u)", CG_MAX_CF_DEPTH);
                return;
            }
            uint32_t s_save  = alloc_cf_sgpr_pair(c);
            uint32_t s_break = alloc_cf_sgpr_pair(c);
            uint32_t s_cont  = alloc_cf_sgpr_pair(c);
            if (c->failed) return;

            emit_sop1(c, SOP1_MOV_B64, s_save, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, s_break, GCN_SRC_ZERO);

            CG_LOOP_FRAME *lf = &c->loop_stack[c->loop_depth++];
            lf->sgpr_break = s_break;
            lf->sgpr_cont  = s_cont;
            lf->is_switch  = 0;

            uint32_t hdr_pc = c->code_len;
            emit_sop1(c, SOP1_MOV_B64, s_cont, GCN_SRC_ZERO);

            uint32_t mark = c->vgpr_cur;
            CG_VAL cond = emit_expr(c, n->u.while_stmt.cond);
            if (!validate_scalar_condition(c, &cond, "while")) return;
            emit_bool_to_vcc(c, cond.vgpr);
            c->vgpr_cur = mark;
            emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
            uint32_t br_exit = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);

            emit_scoped_stmt(c, n->u.while_stmt.body);

            emit_sop2(c, SOP2_OR_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, s_cont);
            uint32_t br_back = emit_sopp(c, SOPP_CBRANCH_EXECNZ, 0u);
            patch_sopp_branch(c, br_back, hdr_pc);
            patch_sopp_branch(c, br_exit, c->code_len);

            c->loop_depth--;
            emit_cf_restore_exec(c, s_save);
            free_cf_sgpr_pair(c, s_cont);
            free_cf_sgpr_pair(c, s_break);
            free_cf_sgpr_pair(c, s_save);
            break;
        }

        case AST_DO_WHILE:
        {
            if (c->loop_depth >= CG_MAX_CF_DEPTH)
            {
                cg_fail(c, "loop nesting depth exceeded (>%u)", CG_MAX_CF_DEPTH);
                return;
            }
            uint32_t s_save  = alloc_cf_sgpr_pair(c);
            uint32_t s_break = alloc_cf_sgpr_pair(c);
            uint32_t s_cont  = alloc_cf_sgpr_pair(c);
            if (c->failed) return;

            emit_sop1(c, SOP1_MOV_B64, s_save, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, s_break, GCN_SRC_ZERO);
            emit_sop1(c, SOP1_MOV_B64, s_cont, GCN_SRC_ZERO);

            CG_LOOP_FRAME *lf = &c->loop_stack[c->loop_depth++];
            lf->sgpr_break = s_break;
            lf->sgpr_cont  = s_cont;
            lf->is_switch  = 0;

            uint32_t hdr_pc = c->code_len;

            uint32_t saved_vars = c->var_count;
            emit_stmt(c, n->u.while_stmt.body);

            emit_sop2(c, SOP2_OR_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, s_cont);
            emit_sop1(c, SOP1_MOV_B64, s_cont, GCN_SRC_ZERO);
            uint32_t br_exit = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);

            uint32_t mark = c->vgpr_cur;
            CG_VAL cond = emit_expr(c, n->u.while_stmt.cond);
            if (!validate_scalar_condition(c, &cond, "do-while")) return;
            emit_bool_to_vcc(c, cond.vgpr);
            c->vgpr_cur = mark;
            emit_sop2(c, SOP2_AND_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO, GCN_SRC_VCC_LO);
            uint32_t br_back = emit_sopp(c, SOPP_CBRANCH_EXECNZ, 0u);
            patch_sopp_branch(c, br_back, hdr_pc);
            patch_sopp_branch(c, br_exit, c->code_len);

            c->loop_depth--;
            emit_cf_restore_exec(c, s_save);
            free_cf_sgpr_pair(c, s_cont);
            free_cf_sgpr_pair(c, s_break);
            free_cf_sgpr_pair(c, s_save);
            c->var_count = saved_vars;
            break;
        }

        case AST_SWITCH:
        {
            if (c->loop_depth >= CG_MAX_CF_DEPTH)
            {
                cg_fail(c, "switch/loop nesting depth exceeded (>%u)", CG_MAX_CF_DEPTH);
                return;
            }
            uint32_t mark = c->vgpr_cur;
            CG_VAL sw_val = emit_expr(c, n->u.switch_stmt.expr);
            if (c->failed) return;
            if ((sw_val.type.base != GLSL_BT_INT && sw_val.type.base != GLSL_BT_UINT) ||
                !is_scalar_value(&sw_val.type))
            {
                cg_fail(c, "switch selector must be a scalar integer");
                return;
            }

            uint32_t s_save = alloc_cf_sgpr_pair(c);
            uint32_t s_brk  = alloc_cf_sgpr_pair(c);
            uint32_t s_fall = alloc_cf_sgpr_pair(c);
            uint32_t s_any  = alloc_cf_sgpr_pair(c);
            if (c->failed) return;

            emit_sop1(c, SOP1_MOV_B64, s_save, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, s_brk,  GCN_SRC_ZERO);
            emit_sop1(c, SOP1_MOV_B64, s_fall, GCN_SRC_ZERO);
            emit_sop1(c, SOP1_MOV_B64, s_any,  GCN_SRC_ZERO);

            /* Precompute mask of lanes matching any explicit case label */
            for (uint32_t i = 0u; i < n->u.switch_stmt.cases.count; ++i)
            {
                const AST_NODE *cs = n->u.switch_stmt.cases.items[i];
                if (cs->u.case_stmt.is_default) continue;
                uint32_t ic = gcn_inline_const_u32((uint32_t)cs->u.case_stmt.val);
                if (ic != GCN_SRC_LITERAL)
                    emit_vop3(c, VOP3_CMP_EQ_I32, GCN_SRC_VCC_LO, ic, GCN_VSRC(sw_val.vgpr), 0u, 0u, 0u, 0u);
                else
                {
                    uint32_t vt = alloc_vgprs(c, 1u);
                    emit_v_mov_imm(c, vt, (uint32_t)cs->u.case_stmt.val);
                    emit_vop3(c, VOP3_CMP_EQ_I32, GCN_SRC_VCC_LO, GCN_VSRC(vt), GCN_VSRC(sw_val.vgpr), 0u, 0u, 0u, 0u);
                    c->vgpr_cur--;
                }
                emit_sop2(c, SOP2_OR_B64, s_any, s_any, GCN_SRC_VCC_LO);
            }

            CG_LOOP_FRAME *lf = &c->loop_stack[c->loop_depth++];
            lf->sgpr_break = s_brk;
            lf->sgpr_cont  = 0u;
            lf->is_switch  = 1;

            uint32_t saved_vars = c->var_count;
            for (uint32_t i = 0u; i < n->u.switch_stmt.cases.count && !c->failed; ++i)
            {
                const AST_NODE *cs = n->u.switch_stmt.cases.items[i];
                emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_save);
                if (cs->u.case_stmt.is_default)
                {
                    emit_sop2(c, SOP2_ANDN2_B64, GCN_SRC_VCC_LO, s_save, s_any);
                }
                else
                {
                    uint32_t ic = gcn_inline_const_u32((uint32_t)cs->u.case_stmt.val);
                    if (ic != GCN_SRC_LITERAL)
                        emit_vop3(c, VOP3_CMP_EQ_I32, GCN_SRC_VCC_LO, ic, GCN_VSRC(sw_val.vgpr), 0u, 0u, 0u, 0u);
                    else
                    {
                        uint32_t vt = alloc_vgprs(c, 1u);
                        emit_v_mov_imm(c, vt, (uint32_t)cs->u.case_stmt.val);
                        emit_vop3(c, VOP3_CMP_EQ_I32, GCN_SRC_VCC_LO, GCN_VSRC(vt), GCN_VSRC(sw_val.vgpr), 0u, 0u, 0u, 0u);
                        c->vgpr_cur--;
                    }
                }
                emit_sop2(c, SOP2_OR_B64, GCN_SRC_EXEC_LO, s_fall, GCN_SRC_VCC_LO);
                emit_cf_apply_exit_masks(c);

                uint32_t br_skip = emit_sopp(c, SOPP_CBRANCH_EXECZ, 0u);
                for (uint32_t s = 0u; s < cs->u.case_stmt.stmts.count && !c->failed; ++s)
                    emit_stmt(c, cs->u.case_stmt.stmts.items[s]);
                patch_sopp_branch(c, br_skip, c->code_len);
                emit_sop1(c, SOP1_MOV_B64, s_fall, GCN_SRC_EXEC_LO);
            }

            c->loop_depth--;
            emit_cf_restore_exec(c, s_save);
            free_cf_sgpr_pair(c, s_any);
            free_cf_sgpr_pair(c, s_fall);
            free_cf_sgpr_pair(c, s_brk);
            free_cf_sgpr_pair(c, s_save);
            c->var_count = saved_vars;
            c->vgpr_cur = mark;
            break;
        }

        case AST_BREAK:
        {
            if (c->loop_depth == 0u)
            {
                cg_fail(c, "'break' outside loop or switch");
                return;
            }
            uint32_t s_brk = c->loop_stack[c->loop_depth - 1u].sgpr_break;
            emit_sop2(c, SOP2_OR_B64, s_brk, s_brk, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            break;
        }

        case AST_CONTINUE:
        {
            int target = -1;
            for (int i = (int)c->loop_depth - 1; i >= 0; --i)
            {
                if (!c->loop_stack[i].is_switch) { target = i; break; }
            }
            if (target < 0)
            {
                cg_fail(c, "'continue' outside loop");
                return;
            }
            uint32_t s_cnt = c->loop_stack[target].sgpr_cont;
            emit_sop2(c, SOP2_OR_B64, s_cnt, s_cnt, GCN_SRC_EXEC_LO);
            emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            break;
        }

        case AST_RETURN:
        {
            if (c->func_depth > 0u)
            {
                CG_FUNC_FRAME *ff = &c->func_stack[c->func_depth - 1u];
                if (n->u.ret_stmt.expr && ff->ret_nregs > 0u)
                {
                    uint32_t mark = c->vgpr_cur;
                    CG_VAL rv = emit_expr(c, n->u.ret_stmt.expr);
                    const GLSL_TYPE *rt = &ff->ret_type;
                    if (c->failed)
                        return;
                    if ((!glsl_same_value_type(&rv.type, rt) && !can_promote_value(c, &rv.type, rt)) ||
                        rv.nregs != ff->ret_nregs)
                    {
                        cg_fail(c, "return expression type does not match function return type");
                        return;
                    }
                    if (rv.type.base != rt->base)
                        rv = convert_val_base(c, rv, rt->base);
                    for (uint32_t k = 0u; k < ff->ret_nregs; ++k)
                        emit_vop1(c, VOP1_MOV_B32, ff->ret_vgpr + k,
                                  GCN_VSRC(rv.vgpr + k));
                    c->vgpr_cur = mark;
                }
                if (ff->has_ret_mask)
                    emit_sop2(c, SOP2_OR_B64, ff->sgpr_ret_mask, ff->sgpr_ret_mask, GCN_SRC_EXEC_LO);
                emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            }
            break;
        }

        case AST_DISCARD:
        {
            if (!c->is_ps)
            {
                cg_fail(c, "'discard' is only valid in fragment shaders");
                return;
            }
            if (c->has_live_mask)
            {
                emit_sop2(c, SOP2_ANDN2_B64, c->sgpr_live_mask, c->sgpr_live_mask, GCN_SRC_EXEC_LO);
                if (!c->layout->ps_needs_wqm)
                    emit_sop1(c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, GCN_SRC_ZERO);
            }
            break;
        }

        default:
            cg_fail(c, "unexpected AST statement kind %d", (int)n->kind);
            break;
    }
}

/* ============================================================================
 * Public Entry Points (temporary stubs until Sections 4-5 are appended)
 * ============================================================================ */

void
GlslGcnFreeProgram(GLSL_GCN_PROGRAM_OUT *Out)
{
    if (!Out)
        return;
    free(Out->Vs.Code);
    free(Out->Ps.Code);
    free(Out->PsBlend.Code);
    memset(Out, 0, sizeof(*Out));
}

/* ============================================================================
 * Section 5b: Stage Setup, VS/PS Prologues & Epilogues, PGM_RSRC1/2 & Linker
 * ============================================================================ */

static int
find_first_struct_leaf_offset(const GLSL_GCN_PROGRAM_OUT *out,
                              const GLSL_PARSE_UNIT *unit,
                              const char *prefix,
                              const GLSL_TYPE *ty,
                              uint32_t *out_off)
{
    if (ty->base == GLSL_BT_STRUCT)
    {
        if (!unit || ty->struct_idx < 0 || (uint32_t)ty->struct_idx >= unit->struct_count)
            return 0;
        const GLSL_STRUCT_DEF *sd = &unit->structs[ty->struct_idx];
        if (sd->field_count == 0u)
            return 0;
        char fname[96];
        if (ty->array_len > 0u)
            snprintf(fname, sizeof(fname), "%s[0].%s", prefix, sd->fields[0].name);
        else
            snprintf(fname, sizeof(fname), "%s.%s", prefix, sd->fields[0].name);
        return find_first_struct_leaf_offset(out, unit, fname, &sd->fields[0].type, out_off);
    }
    int idx = find_uniform_by_name(out, prefix);
    if (idx < 0)
        return 0;
    *out_off = out->Uniforms[idx].CbOffset;
    return 1;
}

static uint32_t
varying_slot_elem_regs(const GLSL_PARSE_UNIT *unit, const GLSL_TYPE *ty)
{
    if (ty->base == GLSL_BT_STRUCT)
    {
        uint32_t total = type_scalar_count(unit, ty);
        return (total > 4u) ? 4u : (total ? total : 1u);
    }
    if (ty->cols > 1u)
        return ty->rows ? ty->rows : 4u;
    return ty->rows ? ty->rows : 1u;
}

static const AST_NODE *
register_stage_common_decls(CG_STAGE *c)
{
    const AST_NODE *main_fn = NULL;
    const GLSL_GCN_PROGRAM_OUT *out = c->layout->out;

    /* 1. Collect function definitions (skip forward prototypes without body) */
    for (uint32_t i = 0u; i < c->unit->root->u.unit.decls.count; ++i)
    {
        const AST_NODE *d = c->unit->root->u.unit.decls.items[i];
        if (d->kind != AST_FUNC_DEF || !d->u.func_def.body)
            continue;
        if (c->func_count < CG_MAX_FUNCS)
            c->funcs[c->func_count++] = d;
        if (strcmp(d->u.func_def.name, "main") == 0)
            main_fn = d;
    }

    /* 2. Register referenced built-in matrix uniforms in CB0 */
    for (uint32_t i = 0u; i < out->UniformCount; ++i)
    {
        const GLSL_GCN_UNIFORM_DESC *u = &out->Uniforms[i];
        if (u->BuiltIn == GLSL_BUILTIN_NONE ||
            u->BuiltIn == GLSL_BUILTIN_FRAGCOORD_PARAMS ||
            u->BuiltIn == GLSL_BUILTIN_DEPTH_RANGE)
            continue;
        if (strncmp(u->Name, "gl_TextureMatrix[", 17) == 0)
            continue;
        if (find_var(c, u->Name))
            continue;
        GLSL_TYPE bt = glsl_type_make((uint8_t)u->BaseType, (uint8_t)u->Rows, (uint8_t)u->Cols);
        CG_VAR *v = add_var(c, u->Name, &bt, VAR_UNIFORM_CB0);
        if (!v) return NULL;
        v->cb_slot = 0u;
        v->byte_off = u->CbOffset;
        v->elem_stride = u->ElementStride;
    }

    /* 3. Register user uniforms and UBOs declared in this stage */
    for (uint32_t i = 0u; i < c->unit->root->u.unit.decls.count; ++i)
    {
        const AST_NODE *d = c->unit->root->u.unit.decls.items[i];
        if (d->kind == AST_VAR_DECL)
        {
            for (const AST_NODE *vd = d; vd; vd = vd->u.var_decl.next_decl)
            {
                if (vd->u.var_decl.storage != GLSL_STOR_UNIFORM)
                    continue;
                if (find_var(c, vd->u.var_decl.name))
                    continue;

                const GLSL_TYPE *ty = &vd->u.var_decl.type;
                if (ty->base == GLSL_BT_SAMPLER)
                {
                    int ui = find_uniform_by_name(out, vd->u.var_decl.name);
                    if (ui < 0)
                    {
                        cg_fail(c, "unlinked sampler uniform '%s'", vd->u.var_decl.name);
                        return NULL;
                    }
                    CG_VAR *v = add_var(c, vd->u.var_decl.name, ty, VAR_UNIFORM_SAMPLER);
                    if (!v) return NULL;
                    v->sampler_slot = out->Uniforms[ui].SamplerSlot;
                }
                else if (ty->base == GLSL_BT_STRUCT)
                {
                    uint32_t off = 0u;
                    if (!find_first_struct_leaf_offset(out, c->unit, vd->u.var_decl.name, ty, &off))
                    {
                        cg_fail(c, "unlinked struct uniform '%s'", vd->u.var_decl.name);
                        return NULL;
                    }
                    CG_VAR *v = add_var(c, vd->u.var_decl.name, ty, VAR_UNIFORM_STRUCT);
                    if (!v) return NULL;
                    v->cb_slot = 0u;
                    v->byte_off = off;
                    GLSL_TYPE elem = *ty;
                    elem.array_len = 0u;
                    v->elem_stride = cb0_struct_size(c->unit, &elem);
                }
                else
                {
                    int ui = find_uniform_by_name(out, vd->u.var_decl.name);
                    if (ui < 0)
                    {
                        cg_fail(c, "unlinked uniform '%s'", vd->u.var_decl.name);
                        return NULL;
                    }
                    CG_VAR *v = add_var(c, vd->u.var_decl.name, ty, VAR_UNIFORM_CB0);
                    if (!v) return NULL;
                    v->cb_slot = 0u;
                    v->byte_off = out->Uniforms[ui].CbOffset;
                    v->elem_stride = out->Uniforms[ui].ElementStride;
                }
            }
        }
        else if (d->kind == AST_INTERFACE_BLOCK && d->u.iface_block.storage == GLSL_STOR_UNIFORM)
        {
            int ubo_idx = -1;
            for (uint32_t u = 0u; u < c->layout->ubo_count; ++u)
            {
                if (strcmp(c->layout->ubos[u].block_name, d->u.iface_block.block_name) == 0)
                {
                    ubo_idx = (int)u;
                    break;
                }
            }
            if (ubo_idx < 0)
            {
                cg_fail(c, "unlinked UBO '%s'", d->u.iface_block.block_name);
                return NULL;
            }
            const CG_UBO_INFO *ub = &c->layout->ubos[ubo_idx];
            if (d->u.iface_block.inst_name[0] != '\0')
            {
                GLSL_TYPE bt = glsl_type_void();
                CG_VAR *v = add_var(c, d->u.iface_block.inst_name, &bt, VAR_UBO_BLOCK);
                if (!v) return NULL;
                v->cb_slot = ub->cb_slot;
                v->ubo_idx = (uint32_t)ubo_idx;
            }
            else
            {
                for (uint32_t f = 0u; f < ub->field_count; ++f)
                {
                    if (find_var(c, ub->fields[f].name))
                        continue;
                    CG_VAR *v = add_var(c, ub->fields[f].name, &ub->fields[f].type, VAR_UBO_FIELD);
                    if (!v) return NULL;
                    v->cb_slot = ub->cb_slot;
                    v->ubo_idx = (uint32_t)ubo_idx;
                    v->ubo_field_idx = f;
                    v->byte_off = ub->fields[f].byte_offset;
                    v->elem_stride = ub->fields[f].array_stride;
                }
            }
        }
    }

    return main_fn;
}

static void
emit_stage_global_inits(CG_STAGE *c)
{
    for (uint32_t i = 0u; i < c->unit->root->u.unit.decls.count && !c->failed; ++i)
    {
        const AST_NODE *d = c->unit->root->u.unit.decls.items[i];
        if (d->kind != AST_VAR_DECL)
            continue;
        if (d->u.var_decl.storage == GLSL_STOR_NONE ||
            d->u.var_decl.storage == GLSL_STOR_CONST)
        {
            emit_local_var_decl(c, d);
        }
    }
}

static void
finalize_stage_rsrc(CG_STAGE *c)
{
    GLSL_GCN_STAGE_OUT *out = c->stage_out;
    uint32_t num_vgprs, vgpr_blocks, num_sgprs, sgpr_blocks;

    num_vgprs = c->max_vgpr_used + 1u;
    if (num_vgprs < 4u)
        num_vgprs = 4u;
    vgpr_blocks = ((num_vgprs + 3u) / 4u) - 1u;
    if (vgpr_blocks > 63u)
        vgpr_blocks = 63u;

    /* Include +4 SGPRs for VCC / EXEC / system SGPRs on CIK (matches dxbc_gcn.c) */
    num_sgprs = c->max_sgpr_used + 1u + 4u;
    if (c->is_ps && num_sgprs < 21u)
        num_sgprs = 21u;
    if (!c->is_ps && num_sgprs < 20u)
        num_sgprs = 20u;
    if (num_sgprs > 104u)
        num_sgprs = 104u;
    sgpr_blocks = ((num_sgprs + 7u) / 8u) - 1u;
    if (sgpr_blocks > 15u)
        sgpr_blocks = 15u;

    out->Code       = c->code;
    out->CodeDwords = c->code_len;
    out->CodeBytes  = c->code_len * 4u;
    out->PgmRsrc1   = 0x002C0000u | (sgpr_blocks << 6) | vgpr_blocks;
    out->PgmRsrc2   = 0x00000020u; /* USER_SGPR = 16 */
    out->NumVgprs   = (vgpr_blocks + 1u) * 4u;
    out->NumSgprs   = (sgpr_blocks + 1u) * 8u;
    c->code = NULL;
}

static GLSL_TYPE
vs_attrib_ast_type(const GLSL_PARSE_UNIT *vs_u, const GLSL_GCN_ATTRIB_DESC *a)
{
    if (a->BuiltIn == GLSL_ATTRIB_GENERIC && vs_u && vs_u->root)
    {
        for (uint32_t i = 0u; i < vs_u->root->u.unit.decls.count; ++i)
        {
            const AST_NODE *d = vs_u->root->u.unit.decls.items[i];
            if (d->kind != AST_VAR_DECL) continue;
            for (const AST_NODE *v = d; v; v = v->u.var_decl.next_decl)
            {
                if (v->u.var_decl.storage == GLSL_STOR_IN &&
                    strcmp(v->u.var_decl.name, a->Name) == 0)
                    return v->u.var_decl.type;
            }
        }
    }
    uint8_t base = GLSL_BT_FLOAT;
    if (a->IsInt)
    {
        /* GL_UNSIGNED_INT (0x1405), GL_UNSIGNED_INT_VEC2..4 (0x8DC6..0x8DC8) */
        base = (a->GlType == 0x1405u || a->GlType == 0x8DC6u ||
                a->GlType == 0x8DC7u || a->GlType == 0x8DC8u)
               ? GLSL_BT_UINT : GLSL_BT_INT;
    }
    uint8_t rows = (uint8_t)(a->Components ? a->Components : 4u);
    return glsl_type_vec(base, rows);
}

static int
compile_vs_stage(CG_PROGRAM_LAYOUT *L, const GLSL_PARSE_UNIT *vs_u,
                 GLSL_GCN_STAGE_OUT *out, char *err, size_t err_sz)
{
    CG_STAGE c;
    memset(&c, 0, sizeof(c));
    c.is_ps = 0;
    c.unit = vs_u;
    c.layout = L;
    c.stage_out = out;
    c.vgpr_cur = 4u;       /* Hardware v0=VertexID, v3=InstanceID */
    c.max_vgpr_used = 3u;
    c.max_sgpr_used = 15u; /* USER_SGPR = 16: s[0:15] */
    c.sgpr_cf_cursor = SGPR_CF_BASE;

    /* 1. Align inline CB0 V# (s[2:5] -> s[20:23]) and VB0 V# (s[6:9] -> s[24:27]) */
    for (uint32_t i = 0u; i < 4u; ++i)
        emit_sop1(&c, SOP1_MOV_B32, SGPR_CB0 + i, GCN_SRC_SGPR(SGPR_IN_CB0 + i));
    if (L->out->AttribCount > 0u)
    {
        for (uint32_t i = 0u; i < 4u; ++i)
            emit_sop1(&c, SOP1_MOV_B32, SGPR_VB0 + i, GCN_SRC_SGPR(SGPR_IN_VB0 + i));
    }

    /* 2. Compute BaseVertex-adjusted VertexID and StartInstance-adjusted InstanceID */
    if (L->vs_uses_vertex_id || L->out->AttribCount > 0u)
    {
        c.v_vertex_id = alloc_vgprs(&c, 1u);
        emit_vop2(&c, VOP2_ADD_I32, c.v_vertex_id, GCN_SRC_SGPR(SGPR_VS_BASE_VERTEX), 0u);
    }
    if (L->vs_uses_instance_id)
    {
        c.v_instance_id = alloc_vgprs(&c, 1u);
        emit_vop2(&c, VOP2_ADD_I32, c.v_instance_id, GCN_SRC_SGPR(SGPR_VS_START_INST), 3u);
    }
    out->UsesVertexId   = L->vs_uses_vertex_id;
    out->UsesInstanceId = L->vs_uses_instance_id;

    /* 3. Fetch packed float4 vertex attributes from VB0 */
    if (L->out->AttribCount > 0u)
    {
        uint32_t v_voff = alloc_vgprs(&c, 1u);
        emit_vop3(&c, VOP3_MUL_LO_U32, v_voff, GCN_SRC_SGPR(SGPR_VS_VB0_STRIDE),
                  GCN_VSRC(c.v_vertex_id), 0u, 0u, 0u, 0u);
        out->UsedVbMask |= 1u;

        for (uint32_t i = 0u; i < L->out->AttribCount && !c.failed; ++i)
        {
            const GLSL_GCN_ATTRIB_DESC *a = &L->out->Attribs[i];
            uint32_t va = alloc_vgprs(&c, 4u);
            emit_mubuf(&c, MUBUF_LOAD_DWORDX4, va, v_voff, SGPR_VB0,
                       GCN_SRC_ZERO, 1u, 0u, a->SlotIndex * 16u);
            GLSL_TYPE at = vs_attrib_ast_type(vs_u, a);
            CG_VAR *v = add_var(&c, a->Name, &at, VAR_ATTRIB);
            if (v) v->vgpr_base = va;
        }
        emit_waitcnt(&c, WAITCNT_VMCNT0);
    }

    /* 4. Allocate gl_Position (default 0,0,0,1) and all VS->PS varyings */
    c.v_pos_out = alloc_vgprs(&c, 4u);
    emit_v_mov_imm(&c, c.v_pos_out + 0u, 0u);
    emit_v_mov_imm(&c, c.v_pos_out + 1u, 0u);
    emit_v_mov_imm(&c, c.v_pos_out + 2u, 0u);
    emit_v_mov_imm(&c, c.v_pos_out + 3u, F32_BITS_ONE);

    uint32_t vary_vgprs[GLSL_GCN_MAX_VARYINGS];
    for (uint32_t vi = 0u; vi < L->varying_count && !c.failed; ++vi)
    {
        const CG_VARYING_INFO *vy = &L->varyings[vi];
        uint32_t nregs = type_scalar_count(vs_u, &vy->type);
        if (nregs == 0u) nregs = 1u;
        uint32_t alloc_n = (vy->slot_count == 1u && nregs < 4u) ? 4u : nregs;
        uint32_t vb = alloc_vgprs(&c, alloc_n);
        vary_vgprs[vi] = vb;
        for (uint32_t k = 0u; k < alloc_n; ++k)
        {
            uint32_t def = (vy->slot_count == 1u && k == 3u && vy->type.base == GLSL_BT_FLOAT)
                           ? F32_BITS_ONE : 0u;
            emit_v_mov_imm(&c, vb + k, def);
        }
        CG_VAR *v = add_var(&c, vy->name, &vy->type, VAR_VARYING_OUT);
        if (v) v->vgpr_base = vb;
    }

    /* 5. Register uniforms, UBOs, functions, global initializers */
    const AST_NODE *main_fn = register_stage_common_decls(&c);
    if (!c.failed && !main_fn)
        cg_fail(&c, "vertex shader missing main() function");
    if (!c.failed)
        emit_stage_global_inits(&c);

    /* 6. Compile main() body with early-return EXEC mask guard */
    if (!c.failed)
    {
        uint32_t s_entry = alloc_cf_sgpr_pair(&c);
        uint32_t s_ret   = alloc_cf_sgpr_pair(&c);
        emit_sop1(&c, SOP1_MOV_B64, s_entry, GCN_SRC_EXEC_LO);
        emit_sop1(&c, SOP1_MOV_B64, s_ret, GCN_SRC_ZERO);

        CG_FUNC_FRAME *ff = &c.func_stack[c.func_depth++];
        memset(ff, 0, sizeof(*ff));
        ff->ret_type = glsl_type_void();
        ff->sgpr_ret_mask = s_ret;
        ff->has_ret_mask = 1u;

        emit_stmt(&c, main_fn->u.func_def.body);

        c.func_depth--;
        emit_sop1(&c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_entry);
        free_cf_sgpr_pair(&c, s_ret);
        free_cf_sgpr_pair(&c, s_entry);
    }

    /* 7. VS Epilogue: export pos0 (DONE=1), then param0..N-1 (DONE=0), then s_endpgm */
    if (!c.failed)
    {
        emit_exp(&c, EXP_TGT_POS(0),
                 c.v_pos_out + 0u, c.v_pos_out + 1u,
                 c.v_pos_out + 2u, c.v_pos_out + 3u,
                 0xFu, 1u, 0u);

        uint32_t v_zero = 0u;
        int have_zero = 0;
        for (uint32_t vi = 0u; vi < L->varying_count; ++vi)
        {
            const CG_VARYING_INFO *vy = &L->varyings[vi];
            uint32_t vb = vary_vgprs[vi];
            uint32_t total_regs = type_scalar_count(vs_u, &vy->type);
            if (vy->slot_count == 1u)
            {
                emit_exp(&c, EXP_TGT_PARAM(vy->param_slot),
                         vb + 0u, vb + 1u, vb + 2u, vb + 3u,
                         0xFu, 0u, 0u);
            }
            else
            {
                uint32_t stride = varying_slot_elem_regs(vs_u, &vy->type);
                for (uint32_t s = 0u; s < vy->slot_count; ++s)
                {
                    uint32_t chv[4];
                    for (uint32_t ch = 0u; ch < 4u; ++ch)
                    {
                        uint32_t idx = s * stride + ch;
                        if (ch < stride && idx < total_regs)
                        {
                            chv[ch] = vb + idx;
                        }
                        else
                        {
                            if (!have_zero)
                            {
                                v_zero = alloc_vgprs(&c, 1u);
                                emit_v_mov_imm(&c, v_zero, 0u);
                                have_zero = 1;
                            }
                            chv[ch] = v_zero;
                        }
                    }
                    emit_exp(&c, EXP_TGT_PARAM(vy->param_slot + s),
                             chv[0], chv[1], chv[2], chv[3],
                             0xFu, 0u, 0u);
                }
            }
        }
        out->ParamCount = L->total_param_slots;
        emit_sopp(&c, SOPP_ENDPGM, 0);
    }

    if (c.failed)
    {
        snprintf(err, err_sz, "VS codegen error: %s", c.error);
        free(c.code);
        return 0;
    }

    finalize_stage_rsrc(&c);
    return 1;
}

static uint32_t
ps_output_slots(const CG_PS_OUT_INFO *po)
{
    uint32_t size = po->decl ? po->decl->u.var_decl.type.array_len : 0u;
    return size ? size : 1u;
}

static int
ps_output_binding(const GLSL_GCN_LINK_INPUT *in, const AST_NODE *decl)
{
    const char *name = decl->u.var_decl.name;
    size_t len = strlen(name);

    if (decl->u.var_decl.location >= 0)
        return decl->u.var_decl.location;

    for (uint32_t i = 0u; i < in->FragBindingCount; ++i)
    {
        const GLSL_GCN_FRAG_BINDING *binding = &in->FragBindings[i];
        if (strncmp(binding->Name, name, len) == 0 &&
            (binding->Name[len] == '\0' ||
             (decl->u.var_decl.type.array_len && strcmp(binding->Name + len, "[0]") == 0)))
            return binding->Location;
    }
    return -1;
}

static void
reflect_ps_outputs(CG_STAGE *c)
{
    GLSL_GCN_PROGRAM_OUT *out = c->layout->out;
    for (uint32_t i = 0u; i < c->ps_out_count; ++i)
    {
        const CG_PS_OUT_INFO *po = &c->ps_outs[i];
        if (po->written && po->decl)
        {
            GLSL_GCN_FRAG_OUTPUT *output = &out->FragOutputs[out->FragOutputCount++];
            snprintf(output->Name, sizeof(output->Name), "%s", po->decl->u.var_decl.name);
            output->Location = (uint32_t)po->mrt_index;
            output->ArraySize = po->decl->u.var_decl.type.array_len;
        }
    }
}

static int
assign_ps_outputs(CG_PS_OUT_INFO **outputs, uint32_t count, uint32_t used)
{
    if (count == 0u)
        return 1;

    CG_PS_OUT_INFO *po = outputs[0];
    uint32_t slots = ps_output_slots(po);
    uint32_t mask = (1u << slots) - 1u;
    for (uint32_t loc = 0u; loc <= GLSL_GCN_MAX_FRAG_OUTPUTS - slots; ++loc)
    {
        uint32_t range = mask << loc;
        if (!(used & range) && assign_ps_outputs(outputs + 1, count - 1u, used | range))
        {
            po->mrt_index = (int)loc;
            return 1;
        }
    }
    return 0;
}

static void
link_ps_outputs(CG_STAGE *c, const GLSL_GCN_LINK_INPUT *in)
{
    CG_PS_OUT_INFO *implicit[GLSL_GCN_MAX_FRAG_OUTPUTS];
    uint32_t implicit_count = 0u;
    uint32_t total_slots = 0u;
    uint32_t used = 0u;

    /* Explicit output ranges must be reserved before allocating implicit locations. */
    for (uint32_t i = 0u; i < c->ps_out_count; ++i)
    {
        CG_PS_OUT_INFO *po = &c->ps_outs[i];
        if (!po->written)
            continue;
        uint32_t slots = ps_output_slots(po);
        if (slots > GLSL_GCN_MAX_FRAG_OUTPUTS)
        {
            cg_fail(c, "fragment output '%s' exceeds the draw buffer range", po->decl->u.var_decl.name);
            return;
        }
        total_slots += slots;
        if (total_slots > GLSL_GCN_MAX_FRAG_OUTPUTS)
        {
            cg_fail(c, "active fragment outputs exceed the draw buffer count");
            return;
        }
        if (po->decl)
            po->mrt_index = ps_output_binding(in, po->decl);
        if (po->mrt_index >= 0)
        {
            uint32_t loc = (uint32_t)po->mrt_index;
            if (loc >= GLSL_GCN_MAX_FRAG_OUTPUTS || slots > GLSL_GCN_MAX_FRAG_OUTPUTS - loc)
            {
                cg_fail(c, "fragment output '%s' exceeds the draw buffer range", po->decl->u.var_decl.name);
                return;
            }
            uint32_t mask = ((1u << slots) - 1u) << loc;
            if (used & mask)
            {
                cg_fail(c, "overlapping fragment outputs at location %u", loc);
                return;
            }
            used |= mask;
        }
        else
            implicit[implicit_count++] = po;
    }

    if (!assign_ps_outputs(implicit, implicit_count, used))
    {
        cg_fail(c, "no contiguous draw buffer locations for implicit fragment outputs");
        return;
    }
    reflect_ps_outputs(c);
}

static void
emit_fp16_mrt0(CG_STAGE *c, uint32_t rg, uint32_t ba)
{
    emit_dw(c, 0xF8000000u | (1u << 12) | (1u << 11) | (1u << 10) | 0xFu);
    emit_dw(c, ((ba & 0xFFu) << 8) | (rg & 0xFFu));
    c->stage_out->PackedMrt0 = 1u;
}

static void
emit_ps_outputs(CG_STAGE *c, uint32_t limit, uint32_t pack_mrt0)
{
    const CG_PS_OUT_INFO *exports[GLSL_GCN_MAX_FRAG_OUTPUTS] = {0};
    uint32_t remaining = 0u;
    uint32_t mrt = 0u;
    int has_color_outputs = 0;

    if (limit == 0u)
        limit = GLSL_GCN_MAX_FRAG_OUTPUTS;

    for (uint32_t i = 0u; i < c->ps_out_count; ++i)
    {
        const CG_PS_OUT_INFO *po = &c->ps_outs[i];
        if (!po->written)
            continue;
        has_color_outputs = 1;
        uint32_t slots = ps_output_slots(po);
        uint32_t loc = (uint32_t)po->mrt_index;
        for (uint32_t j = 0u; j < slots && loc + j < limit; ++j)
        {
            exports[loc + j] = po;
            ++remaining;
        }
    }

    if (c->frag_depth_written)
        emit_exp(c, EXP_TGT_MRTZ, c->v_frag_depth, 0u, 0u, 0u, 0x1u, remaining == 0u, 1u);
    if (remaining == 0u && !c->frag_depth_written)
    {
        if (has_color_outputs || limit == GLSL_GCN_MAX_FRAG_OUTPUTS)
            emit_exp(c, EXP_TGT_NULL, 0u, 0u, 0u, 0u, 0u, 1u, 1u);
        else
        {
            uint32_t z = alloc_vgprs(c, 1u);
            emit_v_mov_imm(c, z, 0u);
            if (pack_mrt0)
                emit_fp16_mrt0(c, z, z);
            else
                emit_exp(c, EXP_TGT_MRT(0), z, z, z, z, 0xFu, 1u, 1u);
            c->stage_out->ColorExportMask = 1u;
            c->stage_out->CanPackMrt0 = 1u;
        }
    }

    for (uint32_t loc = 0u; loc < limit; ++loc)
    {
        const CG_PS_OUT_INFO *po = exports[loc];
        if (po)
        {
            const GLSL_TYPE *type = po->decl ? &po->decl->u.var_decl.type : NULL;
            uint32_t comps = type ? type->rows : 4u;
            uint32_t base = po->vgpr_base + (loc - (uint32_t)po->mrt_index) * comps;
            uint32_t src[4];
            uint32_t padding = 0u;
            if (comps < 4u)
            {
                padding = alloc_vgprs(c, 2u);
                emit_v_mov_imm(c, padding, 0u);
                emit_v_mov_imm(c, padding + 1u, type->base == GLSL_BT_FLOAT ? F32_BITS_ONE : 0u);
            }
            for (uint32_t k = 0u; k < 4u; ++k)
                src[k] = k < comps ? base + k : padding + (k == 3u);
            c->stage_out->ColorExportMask |= 1u << loc;
            if (loc == 0u && (!type || type->base == GLSL_BT_FLOAT))
                c->stage_out->CanPackMrt0 = 1u;
            if (pack_mrt0)
            {
                uint32_t pair;
                if (type && type->base != GLSL_BT_FLOAT)
                {
                    cg_fail(c, "FP16 MRT0 export requires a floating-point fragment output");
                    return;
                }
                pair = alloc_vgprs(c, 2u);
                emit_vop3(c, VOP3_CVT_PKRTZ_F16_F32, pair,
                          GCN_VSRC(src[0]), GCN_VSRC(src[1]), 0u, 0u, 0u, 0u);
                emit_vop3(c, VOP3_CVT_PKRTZ_F16_F32, pair + 1u,
                          GCN_VSRC(src[2]), GCN_VSRC(src[3]), 0u, 0u, 0u, 0u);
                emit_fp16_mrt0(c, pair, pair + 1u);
            }
            else
                emit_exp(c, EXP_TGT_MRT(mrt++), src[0], src[1], src[2], src[3],
                         0xFu, --remaining == 0u, 1u);
        }
    }
}

static int
compile_ps_stage(CG_PROGRAM_LAYOUT *L, const GLSL_PARSE_UNIT *fs_u,
                 const GLSL_GCN_LINK_INPUT *in,
                 GLSL_GCN_STAGE_OUT *out, char *err, size_t err_sz)
{
    CG_STAGE c;
    uint32_t ps_in_ena = (1u << 1); /* PS4_PS_IN_PERSP_CENTER (always enabled) */
    uint32_t next_v = 2u;
    uint32_t v_pos_hw = 0u;
    uint32_t v_ff_hw = 0u;

    memset(&c, 0, sizeof(c));
    c.is_ps = 1;
    c.unit = fs_u;
    c.layout = L;
    c.stage_out = out;
    c.max_sgpr_used = 16u; /* USER_SGPR = 16 + s16 (SPI prim_mask) */
    c.sgpr_cf_cursor = SGPR_CF_BASE;

    /* 1. Exact CIK SPI_PS_INPUT_ENA hardware VGPR packing order */
    c.v_persp_ij = 0u;
    if (L->ps_uses_linear)
    {
        ps_in_ena |= (1u << 5); /* PS4_PS_IN_LINEAR_CENTER */
        c.v_linear_ij = next_v;
        next_v += 2u;
    }
    if (L->ps_uses_frag_coord)
    {
        ps_in_ena |= (0xFu << 8); /* POS_X | POS_Y | POS_Z | POS_W */
        v_pos_hw = next_v;
        next_v += 4u;
    }
    if (L->ps_uses_front_facing)
    {
        ps_in_ena |= (1u << 12); /* FRONT_FACE */
        v_ff_hw = next_v;
        next_v += 1u;
    }
    c.vgpr_cur = next_v;
    c.max_vgpr_used = next_v - 1u;
    out->PsInputEna = ps_in_ena;

    /* 2. Hardware prologue: m0 = prim_mask, align CB0/SRV0, preload SAMP0 */
    emit_sop1(&c, SOP1_MOV_B32, GCN_SRC_M0, GCN_SRC_SGPR(SGPR_PS_PRIM_MASK));
    for (uint32_t i = 0u; i < 4u; ++i)
        emit_sop1(&c, SOP1_MOV_B32, SGPR_CB0 + i, GCN_SRC_SGPR(SGPR_IN_CB0 + i));
    for (uint32_t i = 0u; i < 8u; ++i)
        emit_sop1(&c, SOP1_MOV_B32, SGPR_PS_SRV0 + i, GCN_SRC_SGPR(SGPR_IN_SRV0 + i));
    if (L->out->SamplerCount > 0u)
    {
        emit_smrd_imm(&c, SMRD_LOAD_DWORDX4, SGPR_PS_SAMP0, SGPR_DESC_LO, DESC_PS_SAMP_DW(0));
        emit_waitcnt(&c, WAITCNT_LGKMCNT0);
    }

    /* 3. Live pixel mask + Whole Quad Mode (WQM) before v_interp_* for derivatives/mipmaps */
    if (L->ps_uses_kill || L->ps_needs_wqm)
    {
        c.sgpr_live_mask = alloc_cf_sgpr_pair(&c);
        c.has_live_mask = 1u;
        emit_sop1(&c, SOP1_MOV_B64, c.sgpr_live_mask, GCN_SRC_EXEC_LO);
    }
    if (L->ps_needs_wqm)
        emit_sop1(&c, SOP1_WQM_B64, GCN_SRC_EXEC_LO, GCN_SRC_EXEC_LO);

    /* 4. Interpolate all VS->PS varyings */
    for (uint32_t vi = 0u; vi < L->varying_count && !c.failed; ++vi)
    {
        const CG_VARYING_INFO *vy = &L->varyings[vi];
        uint32_t total_regs = type_scalar_count(fs_u, &vy->type);
        if (total_regs == 0u) total_regs = 1u;
        uint32_t vb = alloc_vgprs(&c, total_regs);
        uint32_t stride = (vy->slot_count == 1u) ? total_regs : varying_slot_elem_regs(fs_u, &vy->type);

        for (uint32_t s = 0u; s < vy->slot_count; ++s)
        {
            uint32_t attr = vy->param_slot + s;
            for (uint32_t ch = 0u; ch < 4u; ++ch)
            {
                uint32_t idx = s * stride + ch;
                if (ch >= stride || idx >= total_regs)
                    continue;
                uint32_t dst_v = vb + idx;
                if (vy->is_flat)
                {
                    emit_vintrp(&c, VINTRP_MOV_F32, dst_v, 2u, attr, ch);
                }
                else
                {
                    uint32_t ij = vy->is_nopersp ? c.v_linear_ij : c.v_persp_ij;
                    emit_vintrp(&c, VINTRP_P1_F32, dst_v, ij + 0u, attr, ch);
                    emit_vintrp(&c, VINTRP_P2_F32, dst_v, ij + 1u, attr, ch);
                }
            }
        }
        CG_VAR *v = add_var(&c, vy->name, &vy->type, VAR_VARYING_IN);
        if (v) v->vgpr_base = vb;
    }

    /* 5. Build gl_FragCoord (with OpenGL bottom-left Y-flip via CB0 FragCoordParams) */
    if (L->ps_uses_frag_coord)
    {
        c.v_frag_coord = alloc_vgprs(&c, 4u);
        GLSL_TYPE fc_t = glsl_type_vec(GLSL_BT_FLOAT, 2);
        CG_VAL fc = load_cb_value(&c, 0u, L->out->FragCoordParamsOffset, 0, 0u, &fc_t, 0);
        emit_vop1(&c, VOP1_MOV_B32, c.v_frag_coord + 0u, GCN_VSRC(v_pos_hw + 0u));
        emit_vop3(&c, VOP3_FMA_F32, c.v_frag_coord + 1u,
                  GCN_VSRC(v_pos_hw + 1u), GCN_VSRC(fc.vgpr + 0u), GCN_VSRC(fc.vgpr + 1u),
                  0u, 0u, 0u);
        emit_vop1(&c, VOP1_MOV_B32, c.v_frag_coord + 2u, GCN_VSRC(v_pos_hw + 2u));
        /* CIK POS_W already provides 1/w_clip, matching OpenGL gl_FragCoord.w */
        emit_vop1(&c, VOP1_MOV_B32, c.v_frag_coord + 3u, GCN_VSRC(v_pos_hw + 3u));
    }

    /* 6. Build gl_FrontFacing (canonical GLSL bool: -1 or 0) */
    if (L->ps_uses_front_facing)
    {
        c.v_front_facing = alloc_vgprs(&c, 1u);
        emit_vop3(&c, VOP3_CMP_NE_U32, GCN_SRC_VCC_LO, GCN_SRC_ZERO, GCN_VSRC(v_ff_hw),
                  0u, 0u, 0u, 0u);
        emit_vop3(&c, VOP3_CNDMASK_B32, c.v_front_facing, GCN_SRC_ZERO, GCN_SRC_NEG1_INT,
                  GCN_SRC_VCC_LO, 0u, 0u, 0u);
    }

    /* 7. Allocate gl_FragDepth and PS MRT outputs */
    if (L->ps_uses_depth_out)
    {
        c.v_frag_depth = alloc_vgprs(&c, 1u);
        emit_v_mov_imm(&c, c.v_frag_depth, 0u);
    }

    for (uint32_t i = 0u; i < fs_u->root->u.unit.decls.count && !c.failed; ++i)
    {
        const AST_NODE *d = fs_u->root->u.unit.decls.items[i];
        if (d->kind != AST_VAR_DECL) continue;
        for (const AST_NODE *vd = d; vd; vd = vd->u.var_decl.next_decl)
        {
            if (vd->u.var_decl.storage != GLSL_STOR_OUT) continue;
            if (strncmp(vd->u.var_decl.name, "gl_", 3) == 0) continue;
            const GLSL_TYPE *type = &vd->u.var_decl.type;
            uint32_t arr_n = type->array_len ? type->array_len : 1u;
            if (c.ps_out_count >= CG_MAX_VARS)
            {
                cg_fail(&c, "too many fragment output declarations");
                break;
            }
            if (type->cols != 1u || type->rows < 1u || type->rows > 4u ||
                (type->base != GLSL_BT_FLOAT && type->base != GLSL_BT_INT && type->base != GLSL_BT_UINT))
            {
                cg_fail(&c, "invalid type for fragment output '%s'", vd->u.var_decl.name);
                break;
            }
            uint32_t pidx = c.ps_out_count++;
            CG_PS_OUT_INFO *po = &c.ps_outs[pidx];
            po->decl = vd;
            po->mrt_index = -1;
            po->vgpr_base = alloc_vgprs(&c, arr_n * type->rows);
            if (c.failed)
                break;
            for (uint32_t k = 0u; k < arr_n; ++k)
            {
                for (uint32_t j = 0u; j < type->rows; ++j)
                    emit_v_mov_imm(&c, po->vgpr_base + k * type->rows + j,
                                   j == 3u && type->base == GLSL_BT_FLOAT ? F32_BITS_ONE : 0u);
            }
            CG_VAR *v = add_var(&c, vd->u.var_decl.name, type, VAR_PS_OUT);
            if (v)
            {
                v->vgpr_base = po->vgpr_base;
                v->ps_out_idx = pidx;
            }
        }
    }

    /* Compatibility PS without declared `out` vars: allocate gl_FragColor / gl_FragData[k] */
    if (c.ps_out_count == 0u && !c.failed)
    {
        uint32_t mask = L->ps_frag_data_mask | 1u;
        for (uint32_t k = 0u; k < GLSL_GCN_MAX_FRAG_OUTPUTS; ++k)
        {
            if ((mask & (1u << k)) == 0u) continue;
            uint32_t vb = alloc_vgprs(&c, 4u);
            emit_v_mov_imm(&c, vb + 0u, 0u);
            emit_v_mov_imm(&c, vb + 1u, 0u);
            emit_v_mov_imm(&c, vb + 2u, 0u);
            emit_v_mov_imm(&c, vb + 3u, F32_BITS_ONE);
            CG_PS_OUT_INFO *po = &c.ps_outs[c.ps_out_count++];
            po->mrt_index = (int)k;
            po->vgpr_base = vb;
        }
    }

    /* 8. Register uniforms, UBOs, functions, global initializers */
    const AST_NODE *main_fn = register_stage_common_decls(&c);
    if (!c.failed && !main_fn)
        cg_fail(&c, "fragment shader missing main() function");
    if (!c.failed)
        emit_stage_global_inits(&c);

    /* 9. Compile main() body with early-return EXEC mask guard */
    if (!c.failed)
    {
        uint32_t s_entry = alloc_cf_sgpr_pair(&c);
        uint32_t s_ret   = alloc_cf_sgpr_pair(&c);
        emit_sop1(&c, SOP1_MOV_B64, s_entry, GCN_SRC_EXEC_LO);
        emit_sop1(&c, SOP1_MOV_B64, s_ret, GCN_SRC_ZERO);

        CG_FUNC_FRAME *ff = &c.func_stack[c.func_depth++];
        memset(ff, 0, sizeof(*ff));
        ff->ret_type = glsl_type_void();
        ff->sgpr_ret_mask = s_ret;
        ff->has_ret_mask = 1u;

        emit_stmt(&c, main_fn->u.func_def.body);

        c.func_depth--;
        emit_sop1(&c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, s_entry);
        free_cf_sgpr_pair(&c, s_ret);
        free_cf_sgpr_pair(&c, s_entry);
    }

    if (!c.failed)
        link_ps_outputs(&c, in);

    /* 10. PS Epilogue: restore live mask, export mrtz + MRTs (VM=1, DONE=1 on last) */
    if (!c.failed)
    {
        if (c.has_live_mask)
            emit_sop1(&c, SOP1_MOV_B64, GCN_SRC_EXEC_LO, c.sgpr_live_mask);

        emit_ps_outputs(&c, in->FragExportLimit, in->FragPackMrt0);
        out->UsesKill     = L->ps_uses_kill;
        out->UsesDepthOut = c.frag_depth_written ? 1u : 0u;
        emit_sopp(&c, SOPP_ENDPGM, 0);
    }

    if (c.failed)
    {
        snprintf(err, err_sz, "PS codegen error: %s", c.error);
        free(c.code);
        return 0;
    }

    finalize_stage_rsrc(&c);
    return 1;
}

int
GlslGcnLinkProgram(const GLSL_GCN_LINK_INPUT *Input, GLSL_GCN_PROGRAM_OUT *Out)
{
    GLSL_ARENA vs_arena, fs_arena;
    GLSL_PARSE_UNIT vs_u, fs_u;
    CG_PROGRAM_LAYOUT layout;
    int ok = 0;

    if (!Out)
        return 0;
    memset(Out, 0, sizeof(*Out));

    if (!Input || !Input->VsSource || !Input->FsSource)
    {
        snprintf(Out->ErrorLog, sizeof(Out->ErrorLog), "missing vertex or fragment shader source");
        return 0;
    }
    if ((!Input->FragBindings && Input->FragBindingCount != 0u) ||
        Input->FragExportLimit > GLSL_GCN_MAX_FRAG_OUTPUTS ||
        (Input->FragPackMrt0 && Input->FragExportLimit != 1u))
    {
        snprintf(Out->ErrorLog, sizeof(Out->ErrorLog), "invalid fragment output link configuration");
        return 0;
    }

    memset(&vs_arena, 0, sizeof(vs_arena));
    memset(&fs_arena, 0, sizeof(fs_arena));
    memset(&vs_u, 0, sizeof(vs_u));
    memset(&fs_u, 0, sizeof(fs_u));

    if (!glsl_parse_shader(&vs_arena, Input->VsSource, 0, &vs_u))
    {
        snprintf(Out->ErrorLog, sizeof(Out->ErrorLog), "VS parse error: %s", vs_u.error);
        goto cleanup;
    }
    if (!glsl_parse_shader(&fs_arena, Input->FsSource, 1, &fs_u))
    {
        snprintf(Out->ErrorLog, sizeof(Out->ErrorLog), "FS parse error: %s", fs_u.error);
        goto cleanup;
    }

    if (!link_program_layout(Input, &vs_u, &fs_u, &layout, Out))
        goto cleanup;

    if (!compile_vs_stage(&layout, &vs_u, &Out->Vs, Out->ErrorLog, sizeof(Out->ErrorLog)))
        goto cleanup;

    if (!compile_ps_stage(&layout, &fs_u, Input, &Out->Ps, Out->ErrorLog, sizeof(Out->ErrorLog)))
    {
        free(Out->Vs.Code);
        Out->Vs.Code = NULL;
        goto cleanup;
    }

    if (Input->FragBuildBlendVariant && !Input->FragPackMrt0 &&
        Out->Ps.ColorExportMask == 1u && Out->Ps.CanPackMrt0)
    {
        GLSL_GCN_LINK_INPUT Packed = *Input;
        Packed.FragExportLimit = 1u;
        Packed.FragPackMrt0 = 1u;
        if (!compile_ps_stage(&layout, &fs_u, &Packed, &Out->PsBlend,
                              Out->ErrorLog, sizeof(Out->ErrorLog)))
            goto cleanup;
    }
    ok = 1;

cleanup:
    glsl_arena_free(&vs_arena);
    glsl_arena_free(&fs_arena);
    if (!ok)
    {
        free(Out->Vs.Code);
        free(Out->Ps.Code);
        free(Out->PsBlend.Code);
        Out->Vs.Code = NULL;
        Out->Ps.Code = NULL;
        Out->PsBlend.Code = NULL;
    }
    return ok;
}
