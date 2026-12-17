/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     D3D9 shader token constants shared with host tests
 */

#pragma once

#ifndef D3DSI_OPCODE_MASK
#define D3DSI_OPCODE_MASK       0x0000ffffu
#define D3DSI_INSTLENGTH_MASK   0x0f000000u
#define D3DSI_INSTLENGTH_SHIFT  24u
#define D3DSI_COMMENTSIZE_SHIFT 16u
#define D3DSI_COMMENTSIZE_MASK  0x7fff0000u
#define D3DSP_DCL_USAGE_MASK    0x0000000fu
#define D3DSP_REGNUM_MASK       0x000007ffu
#define D3DSP_WRITEMASK_ALL     0x000f0000u
#define D3DSP_DSTMOD_SHIFT      20u
#define D3DSP_DSTMOD_MASK       0x00f00000u
#define D3DSP_SWIZZLE_SHIFT     16u
#define D3DVS_SWIZZLE_SHIFT     16u
#define D3DSP_SWIZZLE_MASK      0x00ff0000u
#define D3DSP_SRCMOD_SHIFT      24u
#define D3DSP_SRCMOD_MASK       0x0f000000u
#define D3DSP_REGTYPE_SHIFT     28u
#define D3DSP_REGTYPE_MASK      0x70000000u
#define D3DSP_REGTYPE_SHIFT2    8u
#define D3DSP_REGTYPE_MASK2     0x00001800u
#define D3DSHADER_ADDRESSMODE_MASK 0x00002000u
#define D3DSHADER_VERSION_MAJOR(V) (((V) >> 8u) & 0xffu)
#define D3DSHADER_VERSION_MINOR(V) ((V) & 0xffu)
#endif

#ifndef D3DSIO_NOP
#define D3DSIO_NOP          0u
#define D3DSIO_MOV          1u
#define D3DSIO_ADD          2u
#define D3DSIO_SUB          3u
#define D3DSIO_MAD          4u
#define D3DSIO_MUL          5u
#define D3DSIO_RCP          6u
#define D3DSIO_RSQ          7u
#define D3DSIO_DP3          8u
#define D3DSIO_DP4          9u
#define D3DSIO_MIN         10u
#define D3DSIO_MAX         11u
#define D3DSIO_SLT         12u
#define D3DSIO_SGE         13u
#define D3DSIO_EXP         14u
#define D3DSIO_LOG         15u
#define D3DSIO_FRC         19u
#define D3DSIO_CALL        25u
#define D3DSIO_ENDLOOP     29u
#define D3DSIO_DCL         31u
#define D3DSIO_POW         32u
#define D3DSIO_ABS         35u
#define D3DSIO_DEF         81u
#define D3DSIO_TEX         66u
#define D3DSIO_DEFB        47u
#define D3DSIO_DEFI        48u
#define D3DSIO_TEXCOORD    64u
#define D3DSIO_PHASE       0xfffdu
#define D3DSIO_COMMENT     0xfffeu
#define D3DSIO_END         0xffffu
#endif

#ifndef D3DSPR_TEMP
#define D3DSPR_TEMP         0u
#define D3DSPR_INPUT        1u
#define D3DSPR_CONST        2u
#define D3DSPR_TEXTURE      3u
#define D3DSPR_RASTOUT      4u
#define D3DSPR_ATTROUT      5u
#define D3DSPR_TEXCRDOUT    6u
#define D3DSPR_OUTPUT       6u
#define D3DSPR_COLOROUT     8u
#define D3DSPR_DEPTHOUT     9u
#define D3DSPR_SAMPLER     10u
#endif
